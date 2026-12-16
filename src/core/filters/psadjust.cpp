#include "psadjust.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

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

constexpr int64_t kInvert = 0x496E7672;   // 'Invr': Invert keeps no settings

void put16(std::vector<uint8_t> &out, int value) {
    out.push_back(uint8_t(uint16_t(value) >> 8));
    out.push_back(uint8_t(uint16_t(value)));
}

const Descriptor *objectAt(const std::vector<DescriptorValue> &list, std::size_t i) {
    return i < list.size() && list[i].kind == DescriptorValue::Object ? list[i].object.get() : nullptr;
}

const std::vector<DescriptorValue> *items(const Descriptor &d, const char *key) {
    const DescriptorValue *v = d.find(key);
    return v && v->kind == DescriptorValue::List ? &v->list : nullptr;
}

// An adjustment's channel reference ("Chnl": one Enmr item) as 0 composite, 1-3 red, green, blue;
// -1 for anything else.
int channelOf(const Descriptor &adjustment) {
    const DescriptorValue *ref = adjustment.find("Chnl");
    if (!ref || ref->kind != DescriptorValue::Raw) return -1;
    const std::vector<uint8_t> &raw = ref->raw;
    std::size_t at = 0;
    bool ok = true;
    auto u32 = [&]() -> uint32_t {
        if (at + 4 > raw.size()) { ok = false; return 0; }
        const uint32_t v = uint32_t(raw[at]) << 24 | uint32_t(raw[at + 1]) << 16 | uint32_t(raw[at + 2]) << 8 | raw[at + 3];
        at += 4;
        return v;
    };
    auto id = [&]() -> std::string {
        uint32_t n = u32();
        if (!n) n = 4;
        if (!ok || at + n > raw.size()) { ok = false; return {}; }
        std::string s(raw.begin() + long(at), raw.begin() + long(at + n));
        at += n;
        return s;
    };
    if (u32() != 1 || !ok || at + 4 > raw.size() || std::memcmp(&raw[at], "Enmr", 4)) return -1;
    at += 4;
    const uint32_t chars = u32();   // the class's display name (UTF-16)
    if (!ok || at + std::size_t(chars) * 2 > raw.size()) return -1;
    at += std::size_t(chars) * 2;
    id();   // class
    id();   // enumeration type
    const std::string value = id();
    if (!ok) return -1;
    static const char *const names[4] = {"Cmps", "Rd  ", "Grn ", "Bl  "};
    for (int c = 0; c < 4; ++c)
        if (value == names[c]) return c;
    return -1;
}

bool curvesRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    std::vector<std::vector<std::pair<int, int>>> curve(4);
    // Pencil-drawn curves ("Mpng": 256 levels each) make a map record; a filter mixing them with
    // points is not one the reference editor’s record can hold.
    std::vector<std::vector<uint8_t>> maps(4);
    bool anyMap = false, anyPoints = false;
    if (const auto *list = items(filter, "Adjs"))
        for (std::size_t i = 0; i < list->size(); ++i) {
            const Descriptor *a = objectAt(*list, i);
            const int c = a ? channelOf(*a) : -1;
            if (const auto *levels = a ? items(*a, "Mpng") : nullptr) {
                if (c < 0 || levels->size() != 256 || !maps[std::size_t(c)].empty()) return false;
                for (const DescriptorValue &v : *levels) {
                    const double level = v.kind == DescriptorValue::Integer || v.kind == DescriptorValue::LargeInteger ? double(v.integer) : v.number;
                    if (!(level >= 0 && level <= 255)) return false;   // not a number fails too
                    maps[std::size_t(c)].push_back(uint8_t(level));
                }
                anyMap = true;
                continue;
            }
            const auto *points = a ? items(*a, "Crv ") : nullptr;
            anyPoints = true;
            if (c < 0 || !points || !curve[std::size_t(c)].empty() || points->size() < 2 || points->size() > 19) return false;
            for (std::size_t k = 0; k < points->size(); ++k) {
                const Descriptor *p = objectAt(*points, k);
                const double x = p ? p->number("Hrzn", -1) : -1, y = p ? p->number("Vrtc", -1) : -1;
                if (x < 0 || x > 255 || y < 0 || y > 255 || x != std::floor(x) || y != std::floor(y)) return false;
                curve[std::size_t(c)].push_back({int(x), int(y)});
            }
        }
    if (anyMap && anyPoints) return false;
    if (anyMap) {
        record = {1};
        put16(record, 1);
        uint32_t present = 0;
        for (int c = 0; c < 4; ++c)
            if (!maps[std::size_t(c)].empty()) present |= 1u << c;
        for (int shift = 24; shift >= 0; shift -= 8) record.push_back(uint8_t(present >> shift));
        for (const auto &levels : maps) record.insert(record.end(), levels.begin(), levels.end());
        return true;
    }
    record = {0};
    put16(record, 1);
    uint32_t present = 0;
    for (int c = 0; c < 4; ++c)
        if (!curve[std::size_t(c)].empty()) present |= 1u << c;
    for (int shift = 24; shift >= 0; shift -= 8) record.push_back(uint8_t(present >> shift));
    for (const auto &points : curve) {
        if (points.empty()) continue;
        put16(record, int(points.size()));
        for (const auto &[x, y] : points) {
            put16(record, y);
            put16(record, x);
        }
    }
    return true;
}

AdjustmentPtr curves(const Descriptor &filter, const AdjustmentContext &context) {
    std::vector<uint8_t> record;
    return curvesRecord(filter, record) ? adjust::makeCurves(record.data(), record.size(), context) : nullptr;
}

// the reference editor’s Levels clamps to the input range, as the adjustment layer's model does.
bool levelsRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    int rows[4][5];
    for (auto &row : rows) {
        row[0] = 0; row[1] = 255; row[2] = 0; row[3] = 255; row[4] = 100;
    }
    if (const auto *list = items(filter, "Adjs"))
        for (std::size_t i = 0; i < list->size(); ++i) {
            const Descriptor *a = objectAt(*list, i);
            const int c = a ? channelOf(*a) : -1;
            const auto *in = a ? items(*a, "Inpt") : nullptr, *out = a ? items(*a, "Otpt") : nullptr;
            if (c < 0 || (in && in->size() != 2) || (out && out->size() != 2)) return false;
            auto value = [](const DescriptorValue &v) { return v.kind == DescriptorValue::Integer ? double(v.integer) : std::isfinite(v.number) ? v.number : 0.0; };
            for (int k = 0; k < 2; ++k) {
                if (in) rows[c][k] = int(std::lround(std::clamp(value((*in)[std::size_t(k)]), 0.0, 255.0)));
                if (out) rows[c][2 + k] = int(std::lround(std::clamp(value((*out)[std::size_t(k)]), 0.0, 255.0)));
            }
            rows[c][4] = int(std::lround(std::clamp(a->number("Gmm ", 1), 0.1, 9.99) * 100));
        }
    record.clear();
    put16(record, 2);
    for (const auto &row : rows)
        for (int v : row) put16(record, v);
    return true;
}

AdjustmentPtr levels(const Descriptor &filter, const AdjustmentContext &context) {
    std::vector<uint8_t> record;
    return levelsRecord(filter, record) ? adjust::makeLevels(record.data(), record.size(), context) : nullptr;
}

bool hueSaturationRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    OmaPsdHueSat r;
    oma_psd_hue_sat_default(&r);
    r.colorize = filter.boolean("Clrz") ? 1 : 0;
    if (const auto *list = items(filter, "Adjs"))
        for (std::size_t i = 0; i < list->size(); ++i) {
            const Descriptor *a = objectAt(*list, i);
            if (!a) return false;
            // Whatever the file says, within what sixteen bits hold; the record's own check follows.
            const auto word = [&](const char *key, double fallback = 0) { return int16_t(std::clamp(a->number(key, fallback), -32768.0, 32767.0)); };
            const OmaPsdHueSatHsl hsl = {word("H   "), word("Strt"), word("Lght")};
            if (!a->find("LclR")) {
                (r.colorize ? r.colorize_amount : r.master) = hsl;
                continue;
            }
            const int range = word("LclR");
            if (range < 1 || range > 6) return false;
            OmaPsdHueSatRange &g = r.ranges[range - 1];
            g.amount = hsl;
            g.begin_ramp = word("BgnR", g.begin_ramp);
            g.begin_sustain = word("BgnS", g.begin_sustain);
            g.end_sustain = word("EndS", g.end_sustain);
            g.end_ramp = word("EndR", g.end_ramp);
        }
    if (!oma_psd_hue_sat_valid(&r)) return false;
    record.assign(OMA_PSD_HUE_SAT_SIZE + OMA_PSD_HUE_SAT_TAIL_SIZE, 0);
    record.resize(oma_psd_hue_sat_serialize(&r, record.data()));
    return true;
}

AdjustmentPtr hueSaturation(const Descriptor &filter, const AdjustmentContext &context) {
    std::vector<uint8_t> record;
    return hueSaturationRecord(filter, record) ? adjust::makeHueSaturation(record.data(), record.size(), context) : nullptr;
}

// The descriptor as a content generator record (version 1, then the descriptor), where the
// Brightness/Contrast and Vibrance models read their amounts.
std::vector<uint8_t> versioned(const Descriptor &filter, int version) {
    std::vector<uint8_t> out = {0, 0, 0, uint8_t(version)};
    const std::vector<uint8_t> body = psd::writeDescriptor(filter);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

AdjustmentPtr exposure(const Descriptor &filter, const AdjustmentContext &context) {
    OmaPsdExposure r;
    std::memset(&r, 0, sizeof r);
    r.version = 1;
    auto bits = [](double v) {
        const float f = float(v);
        uint32_t b;
        std::memcpy(&b, &f, 4);
        return b;
    };
    r.exposure_bits = bits(filter.number("Exps"));
    r.offset_bits = bits(filter.number("Ofst"));
    r.gamma_bits = bits(filter.number("gammaCorrection", 1));
    std::vector<uint8_t> record(64);
    record.resize(oma_psd_exposure_serialize(&r, record.data()));
    return adjust::makeExposure(record.data(), record.size(), context);
}

bool channelMixerRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    OmaPsdChannelMixer r;
    std::memset(&r, 0, sizeof r);
    r.version = 1;
    for (int o = 0; o < 3; ++o) r.rows[o][o] = 100;
    r.monochrome = filter.boolean("Mnch") ? 1 : 0;
    static const char *const rows[3] = {"Rd  ", "Grn ", "Bl  "}, *const cols[4] = {"Rd  ", "Grn ", "Bl  ", "Cnst"};
    static const int col[4] = {0, 1, 2, 4};
    for (int o = 0; o < 3; ++o) {
        // Monochrome keeps its one row as "Gry " and draws it in every channel.
        const Descriptor *row = filter.child(r.monochrome ? "Gry " : rows[o]);
        if (!row) continue;
        for (int k = 0; k < 4; ++k) r.rows[o][col[k]] = int16_t(std::lround(row->number(cols[k], o == k ? 100 : 0)));
    }
    record.assign(OMA_PSD_CHANNEL_MIXER_SIZE + OMA_PSD_CHANNEL_MIXER_TAIL_MAX, 0);
    record.resize(oma_psd_channel_mixer_serialize(&r, record.data()));
    return true;
}

AdjustmentPtr channelMixer(const Descriptor &filter) {
    std::vector<uint8_t> record;
    return channelMixerRecord(filter, record) ? adjust::makeChannelMixer(record.data(), record.size()) : nullptr;
}

// The filter colour from an RGBC descriptor, 0..1.
bool colour(const Descriptor &filter, const char *key, double rgb[3]) {
    const Descriptor *c = filter.child(key);
    if (!c || c->classId != "RGBC") return false;
    if (c->find("redFloat")) {
        rgb[0] = c->number("redFloat");
        rgb[1] = c->number("greenFloat");
        rgb[2] = c->number("blueFloat");
    } else {
        rgb[0] = c->number("Rd  ") / 255;
        rgb[1] = c->number("Grn ") / 255;
        rgb[2] = c->number("Bl  ") / 255;
    }
    return true;
}

// Photo Filter converts its RGB colour to Lab through sRGB.
bool photoFilterRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    double rgb[3];
    if (!colour(filter, "Clr ", rgb)) return false;
    OmaPsdPhotoFilter r;
    std::memset(&r, 0, sizeof r);
    r.version = 2;
    r.space = OMA_PSD_PHFL_SPACE_RGB;
    for (int i = 0; i < 3; ++i) r.components[i] = uint16_t(std::lround(std::clamp(rgb[i], 0.0, 1.0) * 65535));
    r.density = uint32_t(std::clamp(filter.number("Dnst", 25), 0.0, 100.0));
    r.luminosity = filter.boolean("PrsL", true) ? 1 : 0;
    const OmaPsdRgbSpace srgb = OMA_PSD_RGB_SPACE_SRGB;
    double f[3];
    if (!oma_psd_photo_filter_colour(&r, &srgb, f)) return false;
    double t[3], lab[3];
    for (int i = 0; i < 3; ++i) t[i] = f[i] > 216.0 / 24389 ? std::cbrt(f[i]) : (24389.0 / 27 * f[i] + 16) / 116;
    lab[0] = 116 * t[1] - 16;
    lab[1] = 500 * (t[0] - t[1]);
    lab[2] = 200 * (t[1] - t[2]);
    oma_psd_photo_filter_set_lab(&r, lab);
    record.assign(OMA_PSD_PHOTO_FILTER_SIZE + OMA_PSD_PHOTO_FILTER_TAIL_MAX, 0);
    record.resize(oma_psd_photo_filter_serialize(&r, record.data()));
    return true;
}

AdjustmentPtr photoFilter(const Descriptor &filter, const AdjustmentContext &context) {
    std::vector<uint8_t> record;
    return photoFilterRecord(filter, record) ? adjust::makePhotoFilter(record.data(), record.size(), context) : nullptr;
}

bool selectiveColorRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    OmaPsdSelectiveColor r;
    std::memset(&r, 0, sizeof r);
    r.version = 1;
    r.method = filter.enumValue("Mthd") == "Absl" ? 1 : 0;
    static const char *const names[OMA_PSD_SELECTIVE_COLOR_RANGES] = {"Rds ", "Ylws", "Grns", "Cyns", "Bls ", "Mgnt", "Whts", "Ntrl", "Blks"};
    static const char *const inks[4] = {"Cyn ", "Mgnt", "Ylw ", "Blck"};
    if (const auto *list = items(filter, "ClrC"))
        for (std::size_t i = 0; i < list->size(); ++i) {
            const Descriptor *a = objectAt(*list, i);
            const std::string which = a ? a->enumValue("Clrs") : std::string();
            int n = -1;
            for (int k = 0; k < OMA_PSD_SELECTIVE_COLOR_RANGES; ++k)
                if (which == names[k]) n = k;
            if (n < 0) return false;
            for (int k = 0; k < 4; ++k) r.ranges[n][k] = int16_t(std::lround(std::clamp(a->number(inks[k]), -100.0, 100.0)));
        }
    record.assign(OMA_PSD_SELECTIVE_COLOR_SIZE + OMA_PSD_SELECTIVE_COLOR_TAIL_MAX, 0);
    record.resize(oma_psd_selective_color_serialize(&r, record.data()));
    return true;
}

AdjustmentPtr selectiveColor(const Descriptor &filter, const AdjustmentContext &context) {
    std::vector<uint8_t> record;
    return selectiveColorRecord(filter, record) ? adjust::makeSelectiveColor(record.data(), record.size(), context) : nullptr;
}

// Color Balance: three levels lists (shadows, midtones, highlights) of cyan-red, magenta-green and
// yellow-blue, and Preserve Luminosity, as the adjustment layer's record holds them.
bool colorBalanceRecord(const Descriptor &filter, std::vector<uint8_t> &record) {
    record.clear();
    for (const char *key : {"ShdL", "MdtL", "HghL"}) {
        const auto *list = items(filter, key);
        for (std::size_t c = 0; c < 3; ++c) {
            double v = 0;
            if (list && c < list->size()) v = (*list)[c].kind == DescriptorValue::Integer ? double((*list)[c].integer) : (*list)[c].number;
            put16(record, int(std::lround(std::clamp(v, -100.0, 100.0))));
        }
    }
    put16(record, filter.boolean("PrsL", true) ? 1 : 0);
    return true;
}

AdjustmentPtr colorBalance(const Descriptor &filter) {
    std::vector<uint8_t> record;
    return colorBalanceRecord(filter, record) ? adjust::makeColorBalance(record.data(), record.size()) : nullptr;
}

std::string classOf(const Descriptor &item) {
    const Descriptor *filter = item.child("Fltr");
    if (filter) return filter->classId;
    return item.number("filterID") == double(kInvert) ? "Invr" : std::string();
}

}  // namespace

bool adjustmentSupports(const psd::Descriptor &item) {
    const std::string c = classOf(item);
    return c == "BrgC" || c == "ClrB" || c == "Invr" || c == "Crvs" || c == "Lvls" || c == "HStr" || c == "Exps" || c == "vibrance" || c == "ChnM" ||
           c == "photoFilter" || c == "SlcC" || c == "Pstr" || c == "Thrs";
}

AdjustmentPtr makeAdjustmentFilter(const psd::Descriptor &item, const AdjustmentContext &context, const float *image, std::size_t pixels) {
    if (!adjustmentSupports(item)) return nullptr;
    const std::string c = classOf(item);
    if (c == "Invr") return adjust::makeInvert();
    const Descriptor &filter = *item.child("Fltr");
    if (c == "Crvs") return curves(filter, context);
    if (c == "ClrB") return colorBalance(filter);
    if (c == "Lvls") return levels(filter, context);
    if (c == "HStr") return hueSaturation(filter, context);
    if (c == "Exps") return exposure(filter, context);
    if (c == "ChnM") return channelMixer(filter);
    if (c == "photoFilter") return photoFilter(filter, context);
    if (c == "SlcC") return selectiveColor(filter, context);
    if (c == "vibrance") {
        const std::vector<uint8_t> record = versioned(filter, 16);
        return adjust::makeVibrance(record.data(), record.size());
    }
    if (c == "BrgC" && filter.boolean("useLegacy")) {
        // As a Smart Filter, legacy scales about the mean luma of the pixels it filters (those
        // at least half a level opaque), 128 when there are none.
        double sum = 0;
        std::size_t count = 0;
        for (std::size_t i = 0; image && i < pixels; ++i) {
            const float *p = image + i * 4;
            if (p[3] < 0.5f / 255) continue;
            sum += 0.299 * adjust::unit(p[0]) + 0.587 * adjust::unit(p[1]) + 0.114 * adjust::unit(p[2]);
            ++count;
        }
        return adjust::makeLegacyBrightnessContrast(std::clamp(filter.number("Brgh"), -100.0, 100.0),
                                                    std::clamp(filter.number("Cntr"), -100.0, 100.0), count ? sum / double(count) * 255 : 128);
    }
    if (c == "BrgC") {
        const std::vector<uint8_t> generator = versioned(filter, 1);
        AdjustmentContext withAmounts = context;
        withAmounts.contentGenerator = generator.data();
        withAmounts.contentGeneratorSize = generator.size();
        const uint8_t zeros[8] = {};
        return adjust::makeBrightnessContrast(zeros, sizeof zeros, withAmounts);
    }
    if (c == "Pstr" || c == "Thrs") {
        std::vector<uint8_t> record;
        put16(record, c == "Pstr" ? int(std::clamp(filter.number("Lvls", 4), 2.0, 255.0)) : int(std::clamp(filter.number("Lvl ", 128), 1.0, 255.0)));
        put16(record, 0);
        return c == "Pstr" ? adjust::makePosterize(record.data(), record.size(), context) : adjust::makeThreshold(record.data(), record.size(), context);
    }
    return nullptr;
}



namespace {

DescriptorValue integerValue(int64_t v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Integer;
    out.integer = v;
    out.number = double(v);
    return out;
}

DescriptorValue doubleValue(double v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Double;
    out.number = v;
    return out;
}

DescriptorValue percentValue(double v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Unit;
    out.unit = "#Prc";
    out.number = v;
    return out;
}

DescriptorValue flagValue(bool v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Boolean;
    out.flag = v;
    return out;
}

DescriptorValue enumValueOf(const char *type, const char *value) {
    DescriptorValue out;
    out.kind = DescriptorValue::Enum;
    out.unit = type;
    out.text = value;
    return out;
}

DescriptorValue objectOf(std::shared_ptr<Descriptor> d) {
    DescriptorValue out;
    out.kind = DescriptorValue::Object;
    out.object = std::move(d);
    return out;
}

DescriptorValue listOf(std::vector<DescriptorValue> items) {
    DescriptorValue out;
    out.kind = DescriptorValue::List;
    out.list = std::move(items);
    return out;
}

std::shared_ptr<Descriptor> madeClass(const char *classId) {
    auto d = std::make_shared<Descriptor>();
    d->classId = classId;
    return d;
}

// A channel reference as The reference writer writes one: one Enmr item, class and type Chnl.
DescriptorValue channelReference(int channel) {
    static const char *const names[4] = {"Cmps", "Rd  ", "Grn ", "Bl  "};
    DescriptorValue out;
    out.kind = DescriptorValue::Raw;
    out.type = "obj ";
    auto u32 = [&](uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8) out.raw.push_back(uint8_t(v >> shift));
    };
    auto id = [&](const char *four) {
        u32(0);
        out.raw.insert(out.raw.end(), four, four + 4);
    };
    u32(1);
    out.raw.insert(out.raw.end(), {'E', 'n', 'm', 'r'});
    u32(1);
    out.raw.push_back(0);
    out.raw.push_back(0);
    id("Chnl");
    id("Chnl");
    id(names[std::clamp(channel, 0, 3)]);
    return out;
}

DescriptorValue customPreset() { return enumValueOf("presetKindType", "presetKindCustom"); }

uint16_t word(const std::vector<uint8_t> &d, std::size_t at) { return at + 2 <= d.size() ? uint16_t(d[at] << 8 | d[at + 1]) : 0; }

std::shared_ptr<Descriptor> levelsSettings(const std::vector<uint8_t> &data) {
    if (data.size() < 2 + 4 * 10 || word(data, 0) != 2) return nullptr;
    auto d = madeClass("Lvls");
    d->items.emplace_back("presetKind", customPreset());
    std::vector<DescriptorValue> rows;
    for (int c = 0; c < 4; ++c) {
        int v[5];
        for (int k = 0; k < 5; ++k) v[k] = word(data, 2 + std::size_t(c) * 10 + std::size_t(k) * 2);
        const bool identity = v[0] == 0 && v[1] == 255 && v[2] == 0 && v[3] == 255 && v[4] == 100;
        if (identity && (c > 0 || rows.size())) continue;
        auto row = madeClass("LvlA");
        row->items.emplace_back("Chnl", channelReference(c));
        row->items.emplace_back("Inpt", listOf({integerValue(v[0]), integerValue(v[1])}));
        row->items.emplace_back("Gmm ", doubleValue(v[4] / 100.0));
        row->items.emplace_back("Otpt", listOf({integerValue(v[2]), integerValue(v[3])}));
        rows.push_back(objectOf(std::move(row)));
    }
    // Only the channels that change, the composite when none does.
    if (rows.size() > 1) {
        auto first = rows.front().object;
        const auto *in = items(*first, "Inpt"), *out = items(*first, "Otpt");
        const bool identity = in && out && (*in)[0].integer == 0 && (*in)[1].integer == 255 && (*out)[0].integer == 0 && (*out)[1].integer == 255 &&
                              first->number("Gmm ") == 1;
        if (identity && channelOf(*first) == 0) rows.erase(rows.begin());
    }
    d->items.emplace_back("Adjs", listOf(std::move(rows)));
    return d;
}

std::shared_ptr<Descriptor> curvesSettings(const std::vector<uint8_t> &data) {
    if (data.size() < 7) return nullptr;
    const int version = word(data, 1);
    if (version != 1 && version != 4) return nullptr;
    const uint32_t present = uint32_t(data[3]) << 24 | uint32_t(data[4]) << 16 | uint32_t(data[5]) << 8 | data[6];
    auto d = madeClass("Crvs");
    d->items.emplace_back("presetKind", customPreset());
    std::vector<DescriptorValue> curves;
    std::size_t at = 7;
    auto add = [&](int channel, const std::vector<std::pair<int, int>> &points) {
        auto curve = madeClass("CrvA");
        curve->items.emplace_back("Chnl", channelReference(channel));
        std::vector<DescriptorValue> list;
        for (const auto &[x, y] : points) {
            auto p = madeClass("Pnt ");
            p->items.emplace_back("Hrzn", doubleValue(x));
            p->items.emplace_back("Vrtc", doubleValue(y));
            list.push_back(objectOf(std::move(p)));
        }
        curve->items.emplace_back("Crv ", listOf(std::move(list)));
        curves.push_back(objectOf(std::move(curve)));
    };
    if (data[0] == 1) {   // pencil-drawn: each channel's 256 levels as "Mpng"
        for (int bit = 0; bit < 32; ++bit) {
            if (!(present & (1u << bit))) continue;
            if (data.size() < at + 256) return nullptr;
            if (bit < 4) {
                auto curve = madeClass("CrvA");
                curve->items.emplace_back("Chnl", channelReference(bit));
                std::vector<DescriptorValue> levels;
                for (int i = 0; i < 256; ++i) levels.push_back(integerValue(data[at + std::size_t(i)]));
                curve->items.emplace_back("Mpng", listOf(std::move(levels)));
                curves.push_back(objectOf(std::move(curve)));
            }
            at += 256;
        }
        if (curves.empty()) add(0, {{0, 0}, {255, 255}});
        d->items.emplace_back("Adjs", listOf(std::move(curves)));
        return d;
    }
    for (int bit = 0; bit < 32; ++bit) {
        if (!(present & (1u << bit))) continue;
        const int count = word(data, at);
        at += 2;
        if (count < 2 || count > 19 || data.size() < at + std::size_t(count) * 4) return nullptr;
        std::vector<std::pair<int, int>> points;
        for (int i = 0; i < count; ++i, at += 4) points.push_back({word(data, at + 2), word(data, at)});
        if (bit < 4) add(bit, points);
    }
    if (curves.empty()) add(0, {{0, 0}, {255, 255}});
    d->items.emplace_back("Adjs", listOf(std::move(curves)));
    return d;
}

std::shared_ptr<Descriptor> hueSaturationSettings(const std::vector<uint8_t> &data) {
    OmaPsdHueSat r;
    if (!oma_psd_hue_sat_parse(data.data(), data.size(), &r)) return nullptr;
    OmaPsdHueSat plain;
    oma_psd_hue_sat_default(&plain);
    auto d = madeClass("HStr");
    d->items.emplace_back("presetKind", customPreset());
    d->items.emplace_back("Clrz", flagValue(r.colorize != 0));
    std::vector<DescriptorValue> list;
    auto amounts = [](Descriptor &a, const OmaPsdHueSatHsl &hsl) {
        a.items.emplace_back("H   ", integerValue(hsl.hue));
        a.items.emplace_back("Strt", integerValue(hsl.saturation));
        a.items.emplace_back("Lght", integerValue(hsl.lightness));
    };
    auto master = madeClass("Hst2");
    amounts(*master, r.colorize ? r.colorize_amount : r.master);
    list.push_back(objectOf(std::move(master)));
    // Colorize keeps its one colour; otherwise the ranges that change something, or have moved.
    for (int k = 0; !r.colorize && k < 6; ++k) {
        const OmaPsdHueSatRange &g = r.ranges[k], &p = plain.ranges[k];
        const bool still = g.amount.hue == 0 && g.amount.saturation == 0 && g.amount.lightness == 0 && g.begin_ramp == p.begin_ramp &&
                           g.begin_sustain == p.begin_sustain && g.end_sustain == p.end_sustain && g.end_ramp == p.end_ramp;
        if (still) continue;
        auto a = madeClass("Hst2");
        a->items.emplace_back("LclR", integerValue(k + 1));
        a->items.emplace_back("BgnR", integerValue(g.begin_ramp));
        a->items.emplace_back("BgnS", integerValue(g.begin_sustain));
        a->items.emplace_back("EndS", integerValue(g.end_sustain));
        a->items.emplace_back("EndR", integerValue(g.end_ramp));
        amounts(*a, g.amount);
        list.push_back(objectOf(std::move(a)));
    }
    d->items.emplace_back("Adjs", listOf(std::move(list)));
    return d;
}

std::shared_ptr<Descriptor> channelMixerSettings(const std::vector<uint8_t> &data) {
    OmaPsdChannelMixer r;
    if (!oma_psd_channel_mixer_parse(data.data(), data.size(), &r)) return nullptr;
    auto d = madeClass("ChnM");
    d->items.emplace_back("presetKind", customPreset());
    d->items.emplace_back("Mnch", flagValue(r.monochrome != 0));
    static const char *const rows[3] = {"Rd  ", "Grn ", "Bl  "}, *const cols[4] = {"Rd  ", "Grn ", "Bl  ", "Cnst"};
    static const int col[4] = {0, 1, 2, 4};
    for (int o = 0; o < (r.monochrome ? 1 : 3); ++o) {
        auto row = madeClass("ChMx");
        for (int k = 0; k < 4; ++k) row->items.emplace_back(cols[k], percentValue(r.rows[o][col[k]]));
        d->items.emplace_back(r.monochrome ? "Gry " : rows[o], objectOf(std::move(row)));
    }
    return d;
}

std::shared_ptr<Descriptor> photoFilterSettings(const std::vector<uint8_t> &data) {
    OmaPsdPhotoFilter r;
    if (!oma_psd_photo_filter_parse(data.data(), data.size(), &r) || r.version != 2) return nullptr;
    // The colour as sRGB 0..255, the inverse of the reader's Lab through sRGB (D50).
    const OmaPsdRgbSpace srgb = OMA_PSD_RGB_SPACE_SRGB;
    double f[3], inverse[3][3];
    if (!oma_psd_photo_filter_colour(&r, &srgb, f) || !oma_psd_phfl_invert(srgb.rgb_to_xyz, inverse)) return nullptr;
    double xyz[3];
    for (int i = 0; i < 3; ++i) xyz[i] = f[i] * (srgb.rgb_to_xyz[i][0] + srgb.rgb_to_xyz[i][1] + srgb.rgb_to_xyz[i][2]);
    auto colour = madeClass("RGBC");
    static const char *const keys[3] = {"Rd  ", "Grn ", "Bl  "};
    for (int i = 0; i < 3; ++i) {
        double linear = 0;
        for (int j = 0; j < 3; ++j) linear += inverse[i][j] * xyz[j];
        colour->items.emplace_back(keys[i], doubleValue(std::clamp(oma_psd_phfl_encode(0, std::clamp(linear, 0.0, 1.0)), 0.0, 1.0) * 255));
    }
    auto d = madeClass("photoFilter");
    d->items.emplace_back("Clr ", objectOf(std::move(colour)));
    d->items.emplace_back("Dnst", integerValue(std::clamp<int64_t>(r.density, 0, 100)));
    d->items.emplace_back("PrsL", flagValue(r.luminosity != 0));
    return d;
}

std::shared_ptr<Descriptor> selectiveColorSettings(const std::vector<uint8_t> &data) {
    OmaPsdSelectiveColor r;
    if (!oma_psd_selective_color_parse(data.data(), data.size(), &r)) return nullptr;
    static const char *const names[OMA_PSD_SELECTIVE_COLOR_RANGES] = {"Rds ", "Ylws", "Grns", "Cyns", "Bls ", "Mgnt", "Whts", "Ntrl", "Blks"};
    static const char *const inks[4] = {"Cyn ", "Mgnt", "Ylw ", "Blck"};
    auto d = madeClass("SlcC");
    d->items.emplace_back("presetKind", customPreset());
    std::vector<DescriptorValue> list;
    for (int n = 0; n < OMA_PSD_SELECTIVE_COLOR_RANGES; ++n) {
        if (!r.ranges[n][0] && !r.ranges[n][1] && !r.ranges[n][2] && !r.ranges[n][3]) continue;
        auto range = madeClass("ClrC");
        range->items.emplace_back("Clrs", enumValueOf("Clrs", names[n]));
        for (int k = 0; k < 4; ++k) range->items.emplace_back(inks[k], percentValue(r.ranges[n][k]));
        list.push_back(objectOf(std::move(range)));
    }
    d->items.emplace_back("ClrC", listOf(std::move(list)));
    d->items.emplace_back("Mthd", enumValueOf("CrcM", r.method ? "Absl" : "Rltv"));
    return d;
}

// Color Balance: shadows, midtones and highlights, each cyan-red, magenta-green,
// yellow-blue, then Preserve Luminosity.
std::shared_ptr<Descriptor> colorBalanceSettings(const std::vector<uint8_t> &data) {
    if (data.size() < 20) return nullptr;
    auto d = madeClass("ClrB");
    int at = 0;
    for (const char *key : {"ShdL", "MdtL", "HghL"}) {
        std::vector<DescriptorValue> levels;
        for (int c = 0; c < 3; ++c, ++at) levels.push_back(integerValue(int16_t(word(data, std::size_t(at) * 2))));
        d->items.emplace_back(key, listOf(std::move(levels)));
    }
    d->items.emplace_back("PrsL", flagValue(word(data, 18) != 0));
    return d;
}

struct RecordClass {
    const char *key, *classId, *title;
};
constexpr RecordClass kRecordClasses[] = {{"levl", "Lvls", "Levels"},        {"curv", "Crvs", "Curves"},
                                          {"hue2", "HStr", "Hue/Saturation"}, {"mixr", "ChnM", "Channel Mixer"},
                                          {"phfl", "photoFilter", "Photo Filter"}, {"selc", "SlcC", "Selective Color"},
                                          {"blnc", "ClrB", "Color Balance"}};

}  // namespace

const char *recordFilterClass(const std::string &key, const char **title) {
    for (const RecordClass &c : kRecordClasses)
        if (key == c.key) {
            if (title) *title = c.title;
            return c.classId;
        }
    return nullptr;
}

std::shared_ptr<psd::Descriptor> recordFilterSettings(const AdjustmentRecord &record) {
    const std::string &k = record.key;
    std::shared_ptr<Descriptor> d;
    if (k == "levl") d = levelsSettings(record.data);
    else if (k == "curv") d = curvesSettings(record.data);
    else if (k == "hue2") d = hueSaturationSettings(record.data);
    else if (k == "mixr") d = channelMixerSettings(record.data);
    else if (k == "phfl") d = photoFilterSettings(record.data);
    else if (k == "selc") d = selectiveColorSettings(record.data);
    else if (k == "blnc") d = colorBalanceSettings(record.data);
    const char *title = nullptr;
    if (!d || !recordFilterClass(k, &title)) return nullptr;
    // PSD names the settings' class as the dialog is titled.
    d->className.assign(title, title + std::strlen(title));
    d->className.push_back(0);
    d->classNameRead = true;
    return d;
}

bool filterSettingsRecord(const psd::Descriptor &settings, AdjustmentRecord *record) {
    const std::string &c = settings.classId;
    AdjustmentRecord out;
    bool ok = false;
    for (const RecordClass &k : kRecordClasses)
        if (c == k.classId) out.key = k.key;
    if (c == "Lvls") ok = levelsRecord(settings, out.data);
    else if (c == "Crvs") ok = curvesRecord(settings, out.data);
    else if (c == "HStr") ok = hueSaturationRecord(settings, out.data);
    else if (c == "ChnM") ok = channelMixerRecord(settings, out.data);
    else if (c == "photoFilter") ok = photoFilterRecord(settings, out.data);
    else if (c == "SlcC") ok = selectiveColorRecord(settings, out.data);
    else if (c == "ClrB") ok = colorBalanceRecord(settings, out.data);
    if (!ok) return false;
    if (record) *record = std::move(out);
    return true;
}

}  // namespace oma::core::filters
