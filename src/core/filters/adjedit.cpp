#include "adjedit.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

#include "../adjust/adjust.h"
#include "../adjust/channel-mixer.h"
#include "../adjust/exposure.h"
#include "../adjust/hue-saturation.h"
#include "../adjust/photo-filter.h"
#include "../adjust/selective-color.h"
#include "../psd/descriptor.h"

namespace oma::core::filters {

namespace {

using psd::Descriptor;
using psd::DescriptorValue;

Param integer(const char *name, const char *label, double minimum, double maximum, double fallback) {
    return {name, label, kInt, minimum, maximum, fallback, nullptr, {}, {}};
}
Param real(const char *name, const char *label, double minimum, double maximum, double fallback) {
    return {name, label, kDouble, minimum, maximum, fallback, nullptr, {}, {}};
}
Param flag(const char *name, const char *label, bool fallback) { return {name, label, kBool, 0, 1, fallback ? 1.0 : 0.0, nullptr, {}, {}}; }

uint16_t be16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }
void put16(std::vector<uint8_t> &out, int value) {
    out.push_back(uint8_t(uint16_t(value) >> 8));
    out.push_back(uint8_t(uint16_t(value)));
}

double clampTo(const Param &p, double v) {
    v = std::clamp(v, p.minimum, p.maximum);
    return p.type == kDouble ? v : std::round(v);
}

// Settings that live in named fields: each setting a getter and a setter on a decoded record.
template <class Record> class FieldEditor final : public AdjustmentEditor {
public:
    using Get = std::function<double(const Record &)>;
    using Set = std::function<void(Record &, double)>;
    FieldEditor(Record record, std::function<AdjustmentRecord(const Record &)> write) : m_record(record), m_write(std::move(write)) {}
    void add(Param p, Get get, Set set) {
        m_params.push_back(p);
        m_get.push_back(std::move(get));
        m_set.push_back(std::move(set));
    }
    double get(int i) const override { return i >= 0 && i < int(m_get.size()) ? m_get[std::size_t(i)](m_record) : 0; }
    void set(int i, double v) override {
        if (i >= 0 && i < int(m_set.size())) m_set[std::size_t(i)](m_record, clampTo(m_params[std::size_t(i)], v));
    }
    AdjustmentRecord record() const override { return m_write(m_record); }
    // Integer settings on the reference editor’s grid of whole units (Color Balance).
    bool codeGrid(int i, int *minimum, int *maximum, int *divisor) const override {
        if (!m_grid || i < 0 || i >= int(m_params.size()) || m_params[std::size_t(i)].type != kInt) return false;
        *minimum = int(m_params[std::size_t(i)].minimum);
        *maximum = int(m_params[std::size_t(i)].maximum);
        *divisor = 1;
        return true;
    }
    void useGrid() { m_grid = true; }
    Record &value() { return m_record; }
private:
    bool m_grid = false;
    Record m_record;
    std::function<AdjustmentRecord(const Record &)> m_write;
    std::vector<Get> m_get;
    std::vector<Set> m_set;
};

// ---- descriptors ----

DescriptorValue *findMutable(Descriptor &d, const char *key) {
    for (auto &[k, v] : d.items)
        if (k == key) return &v;
    return nullptr;
}

void setNumber(Descriptor &d, const char *key, double value, bool integer) {
    DescriptorValue *v = findMutable(d, key);
    if (!v) {
        DescriptorValue made;
        made.kind = integer ? DescriptorValue::Integer : DescriptorValue::Double;
        d.items.emplace_back(key, std::move(made));
        v = &d.items.back().second;
    }
    if (v->kind == DescriptorValue::Integer || v->kind == DescriptorValue::LargeInteger) v->integer = int64_t(std::llround(value));
    else v->number = value;
}

void setFlag(Descriptor &d, const char *key, bool value) {
    DescriptorValue *v = findMutable(d, key);
    if (!v) {
        DescriptorValue made;
        made.kind = DescriptorValue::Boolean;
        d.items.emplace_back(key, std::move(made));
        v = &d.items.back().second;
    }
    v->kind = DescriptorValue::Boolean;
    v->flag = value;
}

// A descriptor record: version (4 bytes), then the descriptor.
std::shared_ptr<Descriptor> readVersioned(const std::vector<uint8_t> &data) {
    return data.size() > 4 ? psd::parseDescriptor(data.data() + 4, data.size() - 4) : nullptr;
}
std::vector<uint8_t> writeVersioned(const std::vector<uint8_t> &version, const Descriptor &d) {
    std::vector<uint8_t> out(version.begin(), version.begin() + 4);
    const std::vector<uint8_t> body = psd::writeDescriptor(d);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Black & White and Vibrance keep their settings in a versioned descriptor; Brightness/Contrast
// in its CgEd generator record.
struct VersionedDescriptor {
    std::vector<uint8_t> version;
    std::shared_ptr<Descriptor> descriptor;
};

std::unique_ptr<AdjustmentEditor> descriptorEditor(const AdjustmentRecord &record) {
    const bool generator = record.key == "brit";
    const std::vector<uint8_t> &bytes = generator ? record.generator : record.data;
    VersionedDescriptor v{std::vector<uint8_t>(bytes.begin(), bytes.begin() + std::min<std::size_t>(4, bytes.size())), readVersioned(bytes)};
    if (!v.descriptor || v.version.size() < 4) return nullptr;
    const AdjustmentRecord base = record;
    auto editor = std::make_unique<FieldEditor<VersionedDescriptor>>(v, [base, generator](const VersionedDescriptor &r) {
        AdjustmentRecord out = base;
        (generator ? out.generator : out.data) = writeVersioned(r.version, *r.descriptor);
        return out;
    });
    auto number = [&](Param p, const char *key, bool integer) {
        editor->add(p, [key, p](const VersionedDescriptor &r) { return r.descriptor->number(key, p.fallback); },
                    [key, integer](VersionedDescriptor &r, double x) { setNumber(*r.descriptor, key, x, integer); });
    };
    auto boolean = [&](Param p, const char *key) {
        editor->add(p, [key, p](const VersionedDescriptor &r) { return r.descriptor->boolean(key, p.fallback != 0) ? 1.0 : 0.0; },
                    [key](VersionedDescriptor &r, double x) { setFlag(*r.descriptor, key, x != 0); });
    };
    if (record.key == "brit") {
        number(real("brightness", "Brightness", -150, 150, 0), "Brgh", true);
        number(real("contrast", "Contrast", -100, 100, 0), "Cntr", true);
        boolean(flag("legacy", "Use legacy", false), "useLegacy");
    } else if (record.key == "blwh") {
        static const char *const names[6] = {"red", "yellow", "green", "cyan", "blue", "magenta"};
        static const char *const keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
        static const double defaults[6] = {40, 60, 40, 60, 20, 80};
        for (int i = 0; i < 6; ++i) number(real(names[i], names[i], -200, 300, defaults[i]), keys[i], true);
        boolean(flag("use-tint", "Tint", false), "useTint");
    } else if (record.key == "vibA") {
        number(real("vibrance", "Vibrance", -100, 100, 0), "vibrance", true);
        number(real("saturation", "Saturation", -100, 100, 0), "Strt", true);
    } else {
        return nullptr;
    }
    return editor;
}

// ---- binary records ----

std::unique_ptr<AdjustmentEditor> exposureEditor(const AdjustmentRecord &record) {
    OmaPsdExposure r;
    if (!oma_psd_exposure_parse(record.data.data(), record.data.size(), &r)) return nullptr;
    auto editor = std::make_unique<FieldEditor<OmaPsdExposure>>(r, [record](const OmaPsdExposure &x) {
        AdjustmentRecord out = record;
        out.data.assign(64, 0);
        out.data.resize(oma_psd_exposure_serialize(&x, out.data.data()));
        return out;
    });
    auto field = [&](Param p, uint32_t OmaPsdExposure::*bits) {
        editor->add(p, [bits](const OmaPsdExposure &x) { return double(oma_psd_exposure_float(x.*bits)); },
                    [bits](OmaPsdExposure &x, double v) {
                        const float f = float(v);
                        std::memcpy(&(x.*bits), &f, 4);
                    });
    };
    field(real("exposure", "Exposure", -20, 20, 0), &OmaPsdExposure::exposure_bits);
    field(real("offset", "Offset", -0.5, 0.5, 0), &OmaPsdExposure::offset_bits);
    field(real("gamma", "Gamma correction", 0.01, 9.99, 1), &OmaPsdExposure::gamma_bits);
    return editor;
}

std::unique_ptr<AdjustmentEditor> photoFilterEditor(const AdjustmentRecord &record) {
    OmaPsdPhotoFilter r;
    if (!oma_psd_photo_filter_parse(record.data.data(), record.data.size(), &r) || r.version != 2) return nullptr;
    // An RGB or HSB colour is shown, and kept once edited, as Lab (as The reference editor saves it).
    double lab[3] = {67, 32, 64};
    if (!oma_psd_photo_filter_get_lab(&r, lab)) {
        const OmaPsdRgbSpace srgb = OMA_PSD_RGB_SPACE_SRGB;
        double f[3];
        if (oma_psd_photo_filter_colour(&r, &srgb, f)) {
            double t[3];
            for (int i = 0; i < 3; ++i) t[i] = f[i] > 216.0 / 24389 ? std::cbrt(f[i]) : (24389.0 / 27 * f[i] + 16) / 116;
            lab[0] = 116 * t[1] - 16;
            lab[1] = 500 * (t[0] - t[1]);
            lab[2] = 200 * (t[1] - t[2]);
        }
    }
    auto editor = std::make_unique<FieldEditor<OmaPsdPhotoFilter>>(r, [record](const OmaPsdPhotoFilter &x) {
        AdjustmentRecord out = record;
        out.data.assign(OMA_PSD_PHOTO_FILTER_SIZE + OMA_PSD_PHOTO_FILTER_TAIL_MAX, 0);
        out.data.resize(oma_psd_photo_filter_serialize(&x, out.data.data()));
        return out;
    });
    auto component = [&](Param p, int k) {
        editor->add(p, [k](const OmaPsdPhotoFilter &x) {
                        double l[3] = {67, 32, 64};
                        oma_psd_photo_filter_get_lab(&x, l);
                        return l[k];
                    },
                    [k, lab](OmaPsdPhotoFilter &x, double v) {
                        double l[3] = {lab[0], lab[1], lab[2]};
                        oma_psd_photo_filter_get_lab(&x, l);
                        l[k] = v;
                        oma_psd_photo_filter_set_lab(&x, l);
                    });
    };
    editor->add(integer("density", "Density", 0, 100, 25), [](const OmaPsdPhotoFilter &x) { return double(x.density); },
                [](OmaPsdPhotoFilter &x, double v) { x.density = uint32_t(v); });
    editor->add(flag("preserve-luminosity", "Preserve luminosity", true), [](const OmaPsdPhotoFilter &x) { return x.luminosity ? 1.0 : 0.0; },
                [](OmaPsdPhotoFilter &x, double v) { x.luminosity = v != 0; });
    component(real("lightness", "Lightness", 0, 100, 67), 0);
    component(real("a", "a", -128, 127, 32), 1);
    component(real("b", "b", -128, 127, 64), 2);
    return editor;
}

std::unique_ptr<AdjustmentEditor> mixerEditor(const AdjustmentRecord &record) {
    OmaPsdChannelMixer r;
    if (!oma_psd_channel_mixer_parse(record.data.data(), record.data.size(), &r)) return nullptr;
    auto editor = std::make_unique<FieldEditor<OmaPsdChannelMixer>>(r, [record](const OmaPsdChannelMixer &x) {
        AdjustmentRecord out = record;
        out.data.assign(OMA_PSD_CHANNEL_MIXER_SIZE + OMA_PSD_CHANNEL_MIXER_TAIL_MAX, 0);
        out.data.resize(oma_psd_channel_mixer_serialize(&x, out.data.data()));
        return out;
    });
    editor->add(flag("monochrome", "Monochrome", false), [](const OmaPsdChannelMixer &x) { return x.monochrome ? 1.0 : 0.0; },
                [](OmaPsdChannelMixer &x, double v) { x.monochrome = v != 0; });
    static const char *const channels[3] = {"red", "green", "blue"}, *const sources[4] = {"red", "green", "blue", "constant"};
    static const int column[4] = {0, 1, 2, 4};
    static std::vector<std::string> names;
    if (names.empty())
        for (int o = 0; o < 3; ++o)
            for (int k = 0; k < 4; ++k) names.push_back(std::string(channels[o]) + "-" + sources[k]);
    for (int o = 0; o < 3; ++o)
        for (int k = 0; k < 4; ++k) {
            const char *name = names[std::size_t(o * 4 + k)].c_str();
            const int c = column[k];
            editor->add(integer(name, name, -200, 200, o == k ? 100 : 0), [o, c](const OmaPsdChannelMixer &x) { return double(x.rows[o][c]); },
                        [o, c](OmaPsdChannelMixer &x, double v) { x.rows[o][c] = int16_t(v); });
        }
    return editor;
}

std::unique_ptr<AdjustmentEditor> selectiveEditor(const AdjustmentRecord &record) {
    OmaPsdSelectiveColor r;
    if (!oma_psd_selective_color_parse(record.data.data(), record.data.size(), &r)) return nullptr;
    auto editor = std::make_unique<FieldEditor<OmaPsdSelectiveColor>>(r, [record](const OmaPsdSelectiveColor &x) {
        AdjustmentRecord out = record;
        out.data.assign(OMA_PSD_SELECTIVE_COLOR_SIZE + OMA_PSD_SELECTIVE_COLOR_TAIL_MAX, 0);
        out.data.resize(oma_psd_selective_color_serialize(&x, out.data.data()));
        return out;
    });
    editor->add(flag("absolute", "Absolute", false), [](const OmaPsdSelectiveColor &x) { return x.method ? 1.0 : 0.0; },
                [](OmaPsdSelectiveColor &x, double v) { x.method = v != 0 ? 1 : 0; });
    static const char *const ranges[OMA_PSD_SELECTIVE_COLOR_RANGES] = {"reds", "yellows", "greens", "cyans", "blues",
                                                                       "magentas", "whites", "neutrals", "blacks"};
    static const char *const inks[4] = {"cyan", "magenta", "yellow", "black"};
    static std::vector<std::string> names;
    if (names.empty())
        for (const char *range : ranges)
            for (const char *ink : inks) names.push_back(std::string(range) + "-" + ink);
    for (int n = 0; n < OMA_PSD_SELECTIVE_COLOR_RANGES; ++n)
        for (int k = 0; k < 4; ++k) {
            const char *name = names[std::size_t(n * 4 + k)].c_str();
            editor->add(integer(name, name, -100, 100, 0), [n, k](const OmaPsdSelectiveColor &x) { return double(x.ranges[n][k]); },
                        [n, k](OmaPsdSelectiveColor &x, double v) { x.ranges[n][k] = int16_t(v); });
        }
    return editor;
}

std::unique_ptr<AdjustmentEditor> hueSatEditor(const AdjustmentRecord &record) {
    OmaPsdHueSat r;
    if (!oma_psd_hue_sat_parse(record.data.data(), record.data.size(), &r)) return nullptr;
    auto editor = std::make_unique<FieldEditor<OmaPsdHueSat>>(r, [record](const OmaPsdHueSat &x) {
        AdjustmentRecord out = record;
        out.data.assign(OMA_PSD_HUE_SAT_SIZE + OMA_PSD_HUE_SAT_TAIL_SIZE, 0);
        out.data.resize(oma_psd_hue_sat_serialize(&x, out.data.data()));
        return out;
    });
    editor->add(integer("hue", "Hue", -180, 180, 0), [](const OmaPsdHueSat &x) { return double(x.master.hue); },
                [](OmaPsdHueSat &x, double v) { x.master.hue = int16_t(v); });
    editor->add(integer("saturation", "Saturation", -100, 100, 0), [](const OmaPsdHueSat &x) { return double(x.master.saturation); },
                [](OmaPsdHueSat &x, double v) { x.master.saturation = int16_t(v); });
    editor->add(integer("lightness", "Lightness", -100, 100, 0), [](const OmaPsdHueSat &x) { return double(x.master.lightness); },
                [](OmaPsdHueSat &x, double v) { x.master.lightness = int16_t(v); });
    editor->add(flag("colorize", "Colorize", false), [](const OmaPsdHueSat &x) { return x.colorize ? 1.0 : 0.0; },
                [](OmaPsdHueSat &x, double v) { x.colorize = v != 0; });
    editor->add(integer("colorize-hue", "Colorize hue", -180, 360, 0), [](const OmaPsdHueSat &x) { return double(x.colorize_amount.hue); },
                // PSD stores it within -180..180 (217 as -143).
                [](OmaPsdHueSat &x, double v) { x.colorize_amount.hue = int16_t(v > 180 ? v - 360 : v); });
    editor->add(integer("colorize-saturation", "Colorize saturation", 0, 100, 25),
                [](const OmaPsdHueSat &x) { return double(x.colorize_amount.saturation); },
                [](OmaPsdHueSat &x, double v) { x.colorize_amount.saturation = int16_t(v); });
    editor->add(integer("colorize-lightness", "Colorize lightness", -100, 100, 0),
                [](const OmaPsdHueSat &x) { return double(x.colorize_amount.lightness); },
                [](OmaPsdHueSat &x, double v) { x.colorize_amount.lightness = int16_t(v); });
    static const char *const ranges[6] = {"reds", "yellows", "greens", "cyans", "blues", "magentas"};
    static const char *const fields[7] = {"hue", "saturation", "lightness", "begin-ramp", "begin-sustain", "end-sustain", "end-ramp"};
    static std::vector<std::string> names;
    if (names.empty())
        for (const char *range : ranges)
            for (const char *field : fields) names.push_back(std::string(range) + "-" + field);
    for (int i = 0; i < 6; ++i)
        for (int f = 0; f < 7; ++f) {
            const char *name = names[std::size_t(i * 7 + f)].c_str();
            auto slot = [i, f](OmaPsdHueSat &x) -> int16_t & {
                OmaPsdHueSatRange &g = x.ranges[i];
                switch (f) {
                case 0: return g.amount.hue;
                case 1: return g.amount.saturation;
                case 2: return g.amount.lightness;
                case 3: return g.begin_ramp;
                case 4: return g.begin_sustain;
                case 5: return g.end_sustain;
                default: return g.end_ramp;
                }
            };
            const Param p = f < 3 ? integer(name, name, f == 0 ? -180 : -100, f == 0 ? 180 : 100, 0) : integer(name, name, 0, 360, 0);
            editor->add(p, [slot](const OmaPsdHueSat &x) { return double(slot(const_cast<OmaPsdHueSat &>(x))); },
                        [slot](OmaPsdHueSat &x, double v) { slot(x) = int16_t(v); });
        }
    return editor;
}

// Posterize and Threshold: one word.
std::unique_ptr<AdjustmentEditor> wordEditor(const AdjustmentRecord &record, Param p) {
    if (record.data.size() < 2) return nullptr;
    struct Word { int value; };
    auto editor = std::make_unique<FieldEditor<Word>>(Word{be16(record.data.data())}, [record](const Word &x) {
        AdjustmentRecord out = record;
        out.data[0] = uint8_t(x.value >> 8);
        out.data[1] = uint8_t(x.value);
        return out;
    });
    editor->add(p, [](const Word &x) { return double(x.value); }, [](Word &x, double v) { x.value = int(v); });
    return std::unique_ptr<AdjustmentEditor>(std::move(editor));
}

// Color Balance: nine signed words and Preserve Luminosity.
std::unique_ptr<AdjustmentEditor> balanceEditor(const AdjustmentRecord &record) {
    if (record.data.size() < 20) return nullptr;
    struct Balance { int amount[9]; bool preserve; };
    Balance b;
    for (int i = 0; i < 9; ++i) b.amount[i] = int16_t(be16(record.data.data() + 2 * i));
    b.preserve = be16(record.data.data() + 18) != 0;
    auto editor = std::make_unique<FieldEditor<Balance>>(b, [record](const Balance &x) {
        AdjustmentRecord out = record;
        std::vector<uint8_t> head;
        for (int v : x.amount) put16(head, v);
        put16(head, x.preserve ? 1 : 0);
        std::copy(head.begin(), head.end(), out.data.begin());
        return out;
    });
    static const char *const names[9] = {"shadows-cyan-red", "shadows-magenta-green", "shadows-yellow-blue",
                                         "midtones-cyan-red", "midtones-magenta-green", "midtones-yellow-blue",
                                         "highlights-cyan-red", "highlights-magenta-green", "highlights-yellow-blue"};
    for (int i = 0; i < 9; ++i)
        editor->add(integer(names[i], names[i], -100, 100, 0), [i](const Balance &x) { return double(x.amount[i]); },
                    [i](Balance &x, double v) { x.amount[i] = int(v); });
    editor->add(flag("preserve-luminosity", "Preserve luminosity", true), [](const Balance &x) { return x.preserve ? 1.0 : 0.0; },
                [](Balance &x, double v) { x.preserve = v != 0; });
    editor->useGrid();
    return editor;
}


// Levels: version 2, then rows of input black and white, output black and white (0..255) and
// gamma x 100; the composite first, then red, green, blue. The dialog edits the current
// channel's row through the legacy engine’s names, on 0..1.
class LevelsEditor final : public AdjustmentEditor {
public:
    explicit LevelsEditor(const AdjustmentRecord &record) : m_base(record) {
        m_valid = record.data.size() >= 2 + 4 * 10 && be16(record.data.data()) == 2;
        m_params = {{"channel", "Channel", kEnum, 0, 3, 0, nullptr, {"Value", "Red", "Green", "Blue"}, {}},
                    real("low-input", "Low input", 0, 1, 0), real("high-input", "High input", 0, 1, 1),
                    real("gamma", "Gamma", 0.1, 10, 1), real("low-output", "Low output", 0, 1, 0), real("high-output", "High output", 0, 1, 1)};
    }
    bool valid() const { return m_valid; }
    double get(int i) const override {
        if (i == 0) return m_channel;
        const int v = word(i);
        return i == 3 ? v / 100.0 : v / 255.0;
    }
    void set(int i, double value) override {
        if (i == 0) {
            m_channel = std::clamp(int(std::lround(value)), 0, 3);
            return;
        }
        int code = i == 3 ? int(std::lround(value * 100)) : int(std::lround(value * 255));
        int low = 0, high = 255, divisor = 255;
        codeGrid(i, &low, &high, &divisor);
        code = std::clamp(code, low, high);
        uint8_t *p = m_base.data.data() + 2 + std::size_t(m_channel) * 10 + std::size_t(field(i)) * 2;
        p[0] = uint8_t(code >> 8);
        p[1] = uint8_t(code);
    }
    AdjustmentRecord record() const override { return m_base; }
    // the reference editor’s: input black 0..253, input white 2..255, gamma 0.10..9.99, outputs 0..255.
    bool codeGrid(int i, int *minimum, int *maximum, int *divisor) const override {
        switch (i) {
        case 1: *minimum = 0; *maximum = 253; *divisor = 255; return true;
        case 2: *minimum = 2; *maximum = 255; *divisor = 255; return true;
        case 3: *minimum = 10; *maximum = 999; *divisor = 100; return true;
        case 4: case 5: *minimum = 0; *maximum = 255; *divisor = 255; return true;
        default: return false;
        }
    }
    int channel() const override { return m_channel; }
private:
    // The settings' order in a row: input low, input high, output low, output high, gamma.
    static int field(int i) { return i == 1 ? 0 : i == 2 ? 1 : i == 3 ? 4 : i == 4 ? 2 : 3; }
    int word(int i) const { return be16(m_base.data.data() + 2 + std::size_t(m_channel) * 10 + std::size_t(field(i)) * 2); }
    AdjustmentRecord m_base;
    bool m_valid = false;
    int m_channel = 0;
};

}  // namespace

// ---- Curves ----

CurvesEditor::CurvesEditor(const AdjustmentRecord &record) : m_base(record) {
    m_params = {{"channel", "Channel", kEnum, 0, 3, 0, nullptr, {"Value", "Red", "Green", "Blue"}, {}}};
    const std::vector<uint8_t> &d = record.data;
    if (d.size() < 7) return;
    const int version = be16(d.data() + 1);
    if (version != 1 && version != 4) return;
    const uint32_t present = uint32_t(d[3]) << 24 | uint32_t(d[4]) << 16 | uint32_t(d[5]) << 8 | d[6];
    std::size_t at = 7;
    m_mapped = d[0] == 1;
    for (auto &levels : m_map)
        for (int i = 0; i < 256; ++i) levels[std::size_t(i)] = uint8_t(i);
    for (int bit = 0; bit < 32; ++bit) {
        if (!(present & (1u << bit))) continue;
        if (m_mapped) {   // a pencil-drawn map: 256 levels
            if (d.size() < at + 256) return;
            if (bit < 4) std::copy_n(d.data() + at, 256, m_map[std::size_t(bit)].begin());
            at += 256;
            continue;
        }
        if (d.size() < at + 2) return;
        const int count = be16(d.data() + at);
        at += 2;
        if (count < 2 || count > 19 || d.size() < at + std::size_t(count) * 4) return;
        std::vector<std::pair<int, int>> points;
        for (int i = 0; i < count; ++i, at += 4) points.push_back({be16(d.data() + at + 2), be16(d.data() + at)});
        if (bit < 4) m_points[bit] = std::move(points);
    }
    for (auto &points : m_points)
        if (points.empty()) points = {{0, 0}, {255, 255}};
    m_valid = true;
}

double CurvesEditor::get(int i) const { return i == 0 ? m_channel : 0; }
void CurvesEditor::set(int i, double value) {
    if (i == 0) m_channel = std::clamp(int(std::lround(value)), 0, 3);
}

AdjustmentRecord CurvesEditor::record() const {
    AdjustmentRecord out = m_base;
    if (m_mapped) {
        // As The reference writer writes a pencil-drawn Curves: the maps that are not the identity, then its
        // 'Crv ' block (version 3) with each one's channel index.
        out.data = {1};
        put16(out.data, 1);
        uint32_t present = 0;
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 256; ++i)
                if (m_map[std::size_t(c)][std::size_t(i)] != i) present |= 1u << c;
        for (int shift = 24; shift >= 0; shift -= 8) out.data.push_back(uint8_t(present >> shift));
        int count = 0;
        for (int c = 0; c < 4; ++c)
            if (present & (1u << c)) {
                out.data.insert(out.data.end(), m_map[std::size_t(c)].begin(), m_map[std::size_t(c)].end());
                ++count;
            }
        for (char ch : std::string("Crv ")) out.data.push_back(uint8_t(ch));
        put16(out.data, 3);
        for (int shift = 24; shift >= 0; shift -= 8) out.data.push_back(uint8_t(uint32_t(count) >> shift));
        for (int c = 0; c < 4; ++c)
            if (present & (1u << c)) {
                put16(out.data, c);
                out.data.insert(out.data.end(), m_map[std::size_t(c)].begin(), m_map[std::size_t(c)].end());
            }
        return out;
    }
    out.data = {0};
    put16(out.data, 1);
    uint32_t present = 0;
    for (int c = 0; c < 4; ++c)
        if (m_points[c] != std::vector<std::pair<int, int>>{{0, 0}, {255, 255}}) present |= 1u << c;
    for (int shift = 24; shift >= 0; shift -= 8) out.data.push_back(uint8_t(present >> shift));
    for (int c = 0; c < 4; ++c) {
        if (!(present & (1u << c))) continue;
        put16(out.data, int(m_points[c].size()));
        for (const auto &[x, y] : m_points[c]) {
            put16(out.data, y);
            put16(out.data, x);
        }
    }
    return out;
}

bool CurvesEditor::point(int i, double *x, double *y) const {
    if (m_mapped) return false;   // a drawn map has no points
    const auto &points = m_points[m_channel];
    if (i < 0 || i >= int(points.size())) return false;
    *x = points[std::size_t(i)].first / 255.0;
    *y = points[std::size_t(i)].second / 255.0;
    return true;
}

int CurvesEditor::add(double x, double y) {
    if (m_mapped) return -1;   // a drawn map has no points
    auto &points = m_points[m_channel];
    const int ix = std::clamp(int(std::lround(x * 255)), 0, 255), iy = std::clamp(int(std::lround(y * 255)), 0, 255);
    if (points.size() >= 19) return -1;
    for (const auto &p : points)
        if (p.first == ix) return -1;
    points.push_back({ix, iy});
    std::sort(points.begin(), points.end());
    for (int i = 0; i < int(points.size()); ++i)
        if (points[std::size_t(i)].first == ix) return i;
    return -1;
}

bool CurvesEditor::move(int i, double x, double y) {
    if (m_mapped) return false;   // a drawn map has no points
    auto &points = m_points[m_channel];
    if (i < 0 || i >= int(points.size())) return false;
    const int ix = std::clamp(int(std::lround(x * 255)), 0, 255), iy = std::clamp(int(std::lround(y * 255)), 0, 255);
    // A point stays between its neighbours.
    const int low = i > 0 ? points[std::size_t(i - 1)].first + 1 : 0, high = i + 1 < int(points.size()) ? points[std::size_t(i + 1)].first - 1 : 255;
    if (low > high) return false;
    points[std::size_t(i)] = {std::clamp(ix, low, high), iy};
    return true;
}

bool CurvesEditor::remove(int i) {
    if (m_mapped) return false;   // a drawn map has no points
    auto &points = m_points[m_channel];
    if (i < 0 || i >= int(points.size()) || points.size() <= 2) return false;
    points.erase(points.begin() + i);
    return true;
}

bool CurvesEditor::replace(const double *xy, int n) {
    if (m_mapped) return false;   // a drawn map has no points
    if (n < 2 || n > 19 || !xy) return false;
    std::vector<std::pair<int, int>> points;
    for (int i = 0; i < n; ++i)
        points.push_back({std::clamp(int(std::lround(xy[2 * i] * 255)), 0, 255), std::clamp(int(std::lround(xy[2 * i + 1] * 255)), 0, 255)});
    std::sort(points.begin(), points.end());
    for (std::size_t i = 1; i < points.size(); ++i)
        if (points[i].first == points[i - 1].first) return false;
    m_points[m_channel] = std::move(points);
    return true;
}

int CurvesEditor::closest(double x, double y, double reach) const {
    const auto &points = m_points[m_channel];
    int best = -1;
    double nearest = reach;
    for (int i = 0; i < int(points.size()); ++i) {
        const double d = std::hypot(points[std::size_t(i)].first / 255.0 - x, points[std::size_t(i)].second / 255.0 - y);
        if (d <= nearest) {
            nearest = d;
            best = i;
        }
    }
    return best;
}

// The channel's own curve through the model: a record holding only it, on a grey pixel.
double CurvesEditor::map(double x) const {
    if (m_mapped) {
        const auto &levels = m_map[std::size_t(m_channel)];
        const double position = std::clamp(x, 0.0, 1.0) * 255;
        const int i = std::min(254, int(position));
        const double f = position - i;
        return (levels[std::size_t(i)] * (1 - f) + levels[std::size_t(i + 1)] * f) / 255.0;
    }
    return curveOf(m_channel, x);
}

double CurvesEditor::curveOf(int channel, double x) const {
    AdjustmentRecord one = m_base;
    one.data = {0};
    put16(one.data, 1);
    const uint32_t present = 1u << channel;
    for (int shift = 24; shift >= 0; shift -= 8) one.data.push_back(uint8_t(present >> shift));
    put16(one.data, int(m_points[channel].size()));
    for (const auto &[px, py] : m_points[channel]) {
        put16(one.data, py);
        put16(one.data, px);
    }
    AdjustmentContext context;
    context.depth = 16;
    const AdjustmentPtr curve = adjust::makeCurves(one.data.data(), one.data.size(), context);
    if (!curve) return x;
    float p[4] = {float(x), float(x), float(x), 1};
    curve->apply(p, 1);
    return p[channel ? channel - 1 : 0];
}

void CurvesEditor::setMapped(bool on) {
    if (on == m_mapped) return;
    if (on) {
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 256; ++i)
                m_map[std::size_t(c)][std::size_t(i)] = uint8_t(std::clamp(int(std::lround(curveOf(c, i / 255.0) * 255)), 0, 255));
    } else {
        // Points along each map: every 16 levels and the last (17), within the 19 a record holds.
        for (int c = 0; c < 4; ++c) {
            bool identity = true;
            for (int i = 0; i < 256; ++i) identity = identity && m_map[std::size_t(c)][std::size_t(i)] == i;
            if (identity) {
                m_points[c] = {{0, 0}, {255, 255}};
                continue;
            }
            m_points[c].clear();
            for (int i = 0; i < 256; i += 16) m_points[c].push_back({i, m_map[std::size_t(c)][std::size_t(i)]});
            m_points[c].push_back({255, m_map[std::size_t(c)][255]});
        }
    }
    m_mapped = on;
}

bool CurvesEditor::draw(double x1, double y1, double x2, double y2) {
    if (!m_mapped || !std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2)) return false;
    auto &levels = m_map[std::size_t(m_channel)];
    const double ax = std::clamp(x1, 0.0, 1.0) * 255, bx = std::clamp(x2, 0.0, 1.0) * 255;
    const double ay = std::clamp(y1, 0.0, 1.0) * 255, by = std::clamp(y2, 0.0, 1.0) * 255;
    const int from = int(std::lround(std::min(ax, bx))), to = int(std::lround(std::max(ax, bx)));
    for (int i = from; i <= to; ++i) {
        const double t = to == from ? 0 : (i - std::min(ax, bx)) / std::max(1e-9, std::fabs(bx - ax));
        const double y = ax <= bx ? ay + (by - ay) * t : by + (ay - by) * t;
        levels[std::size_t(i)] = uint8_t(std::clamp(int(std::lround(y)), 0, 255));
    }
    return true;
}

namespace {

// ---- new records ----

std::shared_ptr<Descriptor> made(const char *classId) {
    auto d = std::make_shared<Descriptor>();
    d->classId = classId;
    return d;
}

std::vector<uint8_t> versionedRecord(uint32_t version, const Descriptor &d) {
    const std::vector<uint8_t> v = {uint8_t(version >> 24), uint8_t(version >> 16), uint8_t(version >> 8), uint8_t(version)};
    return writeVersioned(v, d);
}

}  // namespace

std::unique_ptr<AdjustmentEditor> editAdjustment(const AdjustmentRecord &record) {
    const std::string &k = record.key;
    if (k == "brit" || k == "blwh" || k == "vibA") return descriptorEditor(record);
    if (k == "expA") return exposureEditor(record);
    if (k == "phfl") return photoFilterEditor(record);
    if (k == "mixr") return mixerEditor(record);
    if (k == "selc") return selectiveEditor(record);
    if (k == "hue2") return hueSatEditor(record);
    if (k == "post") return wordEditor(record, integer("levels", "Levels", 2, 255, 4));
    if (k == "thrs") return wordEditor(record, integer("level", "Threshold level", 1, 255, 128));
    if (k == "blnc") return balanceEditor(record);
    if (k == "levl") {
        auto levels = std::make_unique<LevelsEditor>(record);
        return levels->valid() ? std::move(levels) : nullptr;
    }
    if (k == "curv") {
        auto curves = std::make_unique<CurvesEditor>(record);
        return curves->valid() ? std::move(curves) : nullptr;
    }
    return nullptr;
}

bool defaultAdjustment(const std::string &op, AdjustmentRecord *record) {
    AdjustmentRecord r;
    if (op == "gimp:levels") {
        r.key = "levl";
        put16(r.data, 2);
        for (int row = 0; row < 29; ++row)
            for (int v : {0, 255, 0, 255, 100}) put16(r.data, v);
        put16(r.data, 0);
    } else if (op == "oma:ps-curves" || op == "gimp:curves") {
        r.key = "curv";
        r.data = {0, 0, 1, 0, 0, 0, 0};   // no curves: identity
    } else if (op == "oma:ps-brightness-contrast" || op == "gimp:brightness-contrast") {
        r.key = "brit";
        r.data.assign(8, 0);
        auto d = made("null");
        setNumber(*d, "Vrsn", 1, true);
        setNumber(*d, "Brgh", 0, true);
        setNumber(*d, "Cntr", 0, true);
        setNumber(*d, "means", 127, true);
        setFlag(*d, "Lab ", false);
        setFlag(*d, "useLegacy", false);
        setFlag(*d, "Auto", false);
        r.generator = versionedRecord(1, *d);
    } else if (op == "oma:ps-hue-saturation" || op == "gimp:hue-saturation") {
        r.key = "hue2";
        OmaPsdHueSat h;
        oma_psd_hue_sat_default(&h);
        r.data.assign(OMA_PSD_HUE_SAT_SIZE + OMA_PSD_HUE_SAT_TAIL_SIZE, 0);
        r.data.resize(oma_psd_hue_sat_serialize(&h, r.data.data()));
    } else if (op == "oma:ps-black-white" || op == "gegl:mono-mixer") {   // the menu's name for it
        r.key = "blwh";
        auto d = made("null");
        static const char *const keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
        static const int defaults[6] = {40, 60, 40, 60, 20, 80};
        for (int i = 0; i < 6; ++i) setNumber(*d, keys[i], defaults[i], true);
        setFlag(*d, "useTint", false);
        auto tint = made("RGBC");
        setNumber(*tint, "Rd  ", 225, false);
        setNumber(*tint, "Grn ", 211, false);
        setNumber(*tint, "Bl  ", 179, false);
        DescriptorValue colour;
        colour.kind = DescriptorValue::Object;
        colour.object = tint;
        d->items.emplace_back("tintColor", std::move(colour));
        r.data = versionedRecord(16, *d);
    } else if (op == "oma:ps-color-balance" || op == "gimp:color-balance") {
        r.key = "blnc";
        for (int i = 0; i < 9; ++i) put16(r.data, 0);
        put16(r.data, 1);   // Preserve Luminosity on
        put16(r.data, 0);
    } else if (op == "oma:ps-selective-color") {
        r.key = "selc";
        OmaPsdSelectiveColor s;
        std::memset(&s, 0, sizeof s);
        s.version = 1;
        r.data.assign(OMA_PSD_SELECTIVE_COLOR_SIZE + OMA_PSD_SELECTIVE_COLOR_TAIL_MAX, 0);
        r.data.resize(oma_psd_selective_color_serialize(&s, r.data.data()));
    } else if (op == "oma:ps-channel-mixer") {
        r.key = "mixr";
        OmaPsdChannelMixer m;
        std::memset(&m, 0, sizeof m);
        m.version = 1;
        for (int o = 0; o < 3; ++o) m.rows[o][o] = 100;
        r.data.assign(OMA_PSD_CHANNEL_MIXER_SIZE + OMA_PSD_CHANNEL_MIXER_TAIL_MAX, 0);
        r.data.resize(oma_psd_channel_mixer_serialize(&m, r.data.data()));
    } else if (op == "oma:ps-photo-filter") {
        r.key = "phfl";
        OmaPsdPhotoFilter f;
        std::memset(&f, 0, sizeof f);
        const double lab[3] = {67, 32, 64};   // Warming Filter (85)
        oma_psd_photo_filter_set_lab(&f, lab);
        f.density = 25;
        f.luminosity = 1;
        r.data.assign(OMA_PSD_PHOTO_FILTER_SIZE + OMA_PSD_PHOTO_FILTER_TAIL_MAX, 0);
        r.data.resize(oma_psd_photo_filter_serialize(&f, r.data.data()));
    } else if (op == "oma:ps-exposure" || op == "gegl:exposure") {
        r.key = "expA";
        OmaPsdExposure e;
        std::memset(&e, 0, sizeof e);
        e.version = 1;
        const float one = 1;
        std::memcpy(&e.gamma_bits, &one, 4);
        r.data.assign(64, 0);
        r.data.resize(oma_psd_exposure_serialize(&e, r.data.data()));
    } else if (op == "oma:ps-posterize" || op == "gimp:posterize") {
        r.key = "post";
        put16(r.data, 4);
        put16(r.data, 0);
    } else if (op == "oma:ps-threshold" || op == "gimp:threshold") {
        r.key = "thrs";
        put16(r.data, 128);
        put16(r.data, 0);
    } else if (op == "gegl:invert-gamma") {
        r.key = "nvrt";
    } else if (op == "oma:vibrance" || op == "gegl:saturation") {
        r.key = "vibA";
        auto d = made("null");
        setNumber(*d, "vibrance", 0, true);
        setNumber(*d, "Strt", 0, true);
        r.data = versionedRecord(16, *d);
    } else {
        return false;
    }
    *record = std::move(r);
    return true;
}

const char *adjustmentOp(const std::string &key) {
    static const std::pair<const char *, const char *> ops[] = {
        {"levl", "gimp:levels"}, {"curv", "oma:ps-curves"}, {"brit", "oma:ps-brightness-contrast"}, {"blnc", "oma:ps-color-balance"},
        {"blwh", "oma:ps-black-white"}, {"hue2", "oma:ps-hue-saturation"}, {"hue ", "oma:ps-hue-saturation"},
        {"selc", "oma:ps-selective-color"}, {"mixr", "oma:ps-channel-mixer"}, {"grdm", "oma:gradient-map"},
        {"phfl", "oma:ps-photo-filter"}, {"expA", "oma:ps-exposure"}, {"nvrt", "gegl:invert-gamma"}, {"thrs", "oma:ps-threshold"},
        {"post", "oma:ps-posterize"}, {"vibA", "oma:vibrance"}, {"clrL", "oma:color-lookup"}};
    for (const auto &[k, op] : ops)
        if (key == k) return op;
    return "";
}

const char *adjustmentTitle(const std::string &key) {
    static const std::pair<const char *, const char *> titles[] = {
        {"levl", "Levels"}, {"curv", "Curves"}, {"brit", "Brightness/Contrast"}, {"blnc", "Color Balance"}, {"blwh", "Black & White"},
        {"hue2", "Hue/Saturation"}, {"hue ", "Hue/Saturation"}, {"selc", "Selective Color"}, {"mixr", "Channel Mixer"},
        {"grdm", "Gradient Map"}, {"phfl", "Photo Filter"}, {"expA", "Exposure"}, {"nvrt", "Invert"}, {"thrs", "Threshold"},
        {"post", "Posterize"}, {"vibA", "Vibrance"}, {"clrL", "Color Lookup"}};
    for (const auto &[k, title] : titles)
        if (key == k) return title;
    return "Adjustment";
}

}  // namespace oma::core::filters
