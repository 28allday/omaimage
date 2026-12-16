// Reads a style's settings from its descriptors and the older lrFX block.
#include <algorithm>
#include <cmath>
#include <cstring>

#include <lcms2.h>

#include "style_internal.h"

namespace oma::core::style {

using psd::Descriptor;
using psd::DescriptorValue;

double readNumber(const Descriptor &d, const char *key, double fallback) {
    const DescriptorValue *v = d.find(key);
    if (!v) return fallback;
    switch (v->kind) {
    case DescriptorValue::Boolean: return v->flag ? 1 : 0;
    // The file's own bits: a number that is not one reads as absent.
    case DescriptorValue::Double: case DescriptorValue::Unit: case DescriptorValue::Integer: case DescriptorValue::LargeInteger:
        return std::isfinite(v->number) ? v->number : fallback;
    default: return fallback;
    }
}

static cmsHTRANSFORM labTransform(bool toSrgb) {
    cmsHPROFILE lab = cmsCreateLab4Profile(nullptr), srgb = cmsCreate_sRGBProfile();
    const cmsHTRANSFORM t = toSrgb ? cmsCreateTransform(lab, TYPE_Lab_DBL, srgb, TYPE_RGB_DBL, INTENT_PERCEPTUAL, 0)
                                   : cmsCreateTransform(srgb, TYPE_RGB_DBL, lab, TYPE_Lab_DBL, INTENT_PERCEPTUAL, 0);
    cmsCloseProfile(lab);
    cmsCloseProfile(srgb);
    return t;
}

void labToSrgb(const double lab[3], double rgb[3]) {
    static const cmsHTRANSFORM transform = labTransform(true);
    const cmsCIELab in{lab[0], lab[1], lab[2]};
    if (transform) cmsDoTransform(transform, &in, rgb, 1);
    else rgb[0] = rgb[1] = rgb[2] = lab[0] / 100;
    for (int c = 0; c < 3; ++c) rgb[c] = clampd(rgb[c], 0, 1);
}

void srgbToLab(const double rgb[3], double lab[3]) {
    static const cmsHTRANSFORM transform = labTransform(false);
    cmsCIELab out{rgb[0] * 100, 0, 0};
    if (transform) cmsDoTransform(transform, rgb, &out, 1);
    lab[0] = out.L; lab[1] = out.a; lab[2] = out.b;
}

static double decodeGamma(double v) { return v > .04045 ? std::pow((v + .055) / 1.055, 2.4) : v / 12.92; }

float toDocument(float gamma, bool documentLinear) { return documentLinear ? float(decodeGamma(gamma)) : gamma; }

// Descriptor colours are the document's encoded values: a 32-bit document's are linear, value / 255.
// Grey and CMYK fields are gamma values in any document.
static bool readColourAsGamma(const Descriptor *effect, const char *key, const ReadContext &context, double rgb[3], bool *gamma) {
    const Descriptor *c = effect ? effect->child(key) : nullptr;
    if (!c) return false;
    *gamma = false;
    if (c->classId == "RGBC" && c->find("redFloat")) {
        rgb[0] = readNumber(*c, "redFloat", 0);
        rgb[1] = readNumber(*c, "greenFloat", 0);
        rgb[2] = readNumber(*c, "blueFloat", 0);
    } else if (c->classId == "RGBC") {
        rgb[0] = readNumber(*c, "Rd  ", 0) / 255;
        rgb[1] = readNumber(*c, "Grn ", 0) / 255;
        rgb[2] = readNumber(*c, "Bl  ", 0) / 255;
    } else if (c->classId == "HSBC") {
        const double h = std::fmod(readNumber(*c, "H   ", 0), 360) / 60, s = readNumber(*c, "Strt", 0) / 100, v = readNumber(*c, "Brgh", 0) / 100;
        const int i = int(std::floor(h)) % 6;
        const double f = h - std::floor(h);
        const double p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
        const double tab[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
        std::memcpy(rgb, tab[i < 0 ? 0 : i], sizeof(double) * 3);
    } else if (c->classId == "Grsc") {
        rgb[0] = rgb[1] = rgb[2] = clampd(1 - readNumber(*c, "Gry ", 0) / 100, 0, 1);
        // A grey in a greyscale document is in the document's own encoding, linear at 32 bits.
        *gamma = context.mode != psd::kGrayscale;
    } else if (c->classId == "LbCl") {
        const double lab[3] = {readNumber(*c, "Lmnc", 0), readNumber(*c, "A   ", 0), readNumber(*c, "B   ", 0)};
        labToSrgb(lab, rgb);
        *gamma = true;
    } else if (c->classId == "CMYC") {
        const double k = 1 - readNumber(*c, "Blck", 0) / 100;
        rgb[0] = (1 - readNumber(*c, "Cyn ", 0) / 100) * k;
        rgb[1] = (1 - readNumber(*c, "Mgnt", 0) / 100) * k;
        rgb[2] = (1 - readNumber(*c, "Ylw ", 0) / 100) * k;
        *gamma = true;
    } else {
        return false;
    }
    for (int i = 0; i < 3; ++i) rgb[i] = clampd(rgb[i], 0, 1);
    return true;
}

bool readColour(const Descriptor *effect, const char *key, const ReadContext &context, float out[3]) {
    double rgb[3];
    bool gamma = false;
    if (!readColourAsGamma(effect, key, context, rgb, &gamma)) return false;
    for (int i = 0; i < 3; ++i) out[i] = float(gamma && context.documentLinear ? decodeGamma(rgb[i]) : rgb[i]);
    return true;
}

static double encodeGamma(double v) { return v > 0.0031308 ? 1.055 * std::pow(v, 1 / 2.4) - 0.055 : 12.92 * v; }

Gradient readGradient(const Descriptor &effect, const ReadContext &context) {
    Gradient gradient;
    std::string method = effect.enumValue("gradientsInterpolationMethod");
    if (method.empty()) method = effect.enumValue("gs99");
    gradient.method = method == "Perc" || method == "perceptual" ? kPerceptual
                    : method == "Lnr " || method == "linear" ? kLinear
                    : method == "Smoo" || method == "smooth" ? kSmooth
                    : context.documentLinear ? kLinear : kClassic;
    const Descriptor *grad = effect.child("Grad");
    if (!grad) return gradient;
    const bool labDocument = gradient.method == kClassic && context.mode == psd::kLab;
    if (labDocument) gradient.method = kLab;
    gradient.smoothness = clampd(readNumber(*grad, "Intr", 4096) / 4096, 0, 1);
    if (const auto *list = grad->list("Clrs")) {
        bool first = true;
        for (const DescriptorValue &value : *list) {
            if (value.kind != DescriptorValue::Object || !value.object) continue;
            const Descriptor &stop = *value.object;
            double rgb[3] = {0, 0, 0};
            bool gamma = true;
            // The table is built on gamma values; a 32-bit document's come back from them.
            if (readColourAsGamma(&stop, "Clr ", context, rgb, &gamma) && !gamma && context.documentLinear)
                for (double &c : rgb) c = encodeGamma(c);
            if (first) std::memcpy(gradient.first, rgb, sizeof rgb);
            std::memcpy(gradient.last, rgb, sizeof rgb);
            first = false;
            ColourStop out{readNumber(stop, "Lctn", 0) / 4096, readNumber(stop, "Mdpn", 50) / 100, {rgb[0], rgb[1], rgb[2]}, 0};
            if (labDocument) {
                // A Lab document interpolates between its stops in Lab: keep a Lab stop's own values.
                double lab[3];
                const Descriptor *c = stop.child("Clr ");
                if (c && c->classId == "LbCl") {
                    lab[0] = readNumber(*c, "Lmnc", 0); lab[1] = readNumber(*c, "A   ", 0); lab[2] = readNumber(*c, "B   ", 0);
                } else {
                    srgbToLab(rgb, lab);
                }
                out.c[0] = lab[0] / 100; out.c[1] = (lab[1] + 128) / 255; out.c[2] = (lab[2] + 128) / 255;
            }
            gradient.colours.push_back(out);
        }
    }
    if (const auto *list = grad->list("Trns")) {
        for (const DescriptorValue &value : *list) {
            if (value.kind != DescriptorValue::Object || !value.object) continue;
            const Descriptor &stop = *value.object;
            gradient.opacities.push_back({readNumber(stop, "Lctn", 0) / 4096, readNumber(stop, "Mdpn", 50) / 100, readNumber(stop, "Opct", 100) / 100});
        }
    }
    if (grad->enumValue("GrdF") == "ClNs") {
        const std::string model = grad->enumValue("ClrS");
        const double seed = readNumber(*grad, "RndS", -1), rough = readNumber(*grad, "Smth", -1);
        const auto *low = grad->list("Mnm "), *high = grad->list("Mxm ");
        if ((model == "RGBC" || model == "HSBl" || model == "LbCl") && seed >= 0 && seed <= 2147483647.0 && std::floor(seed) == seed &&
            rough >= 0 && rough <= 4096 && low && high && low->size() == 4 && high->size() == 4) {
            NoiseGradient noise;
            noise.seed = uint32_t(seed);
            noise.roughness = rough;
            noise.hsb = model == "HSBl";
            noise.lab = model == "LbCl";
            noise.restricted = readNumber(*grad, "VctC", 0) != 0;
            noise.transparency = readNumber(*grad, "ShTr", 0) != 0;
            bool ok = true;
            for (int c = 0; c < 4; ++c) {
                const double a = (*low)[std::size_t(c)].number, b = (*high)[std::size_t(c)].number;
                if (!(a >= 0 && a <= 100 && b >= 0 && b <= 100 && b >= a)) ok = false;
                noise.minimum[c] = a / 100;
                noise.maximum[c] = b / 100;
            }
            if (ok) {
                gradient.noise = noise;
                gradient.hasNoise = true;
            }
        }
    }
    return gradient;
}

Contour readContour(const Descriptor &effect, const char *key) {
    const Descriptor *shape = effect.child(key);
    const auto *points = shape ? shape->list("Crv ") : nullptr;
    if (!points) return {};
    std::vector<Contour::Point> out;
    bool linear = points->size() == 2;
    for (const DescriptorValue &value : *points) {
        if (value.kind != DescriptorValue::Object || !value.object) continue;
        const double x = readNumber(*value.object, "Hrzn", 0), y = readNumber(*value.object, "Vrtc", 0);
        if (linear && std::fabs(x - y) > 0.5) linear = false;
        out.push_back({x, y, readNumber(*value.object, "Cnty", 1) != 0});
    }
    if (linear || out.empty()) return {};
    return Contour(out);
}

Blend readBlend(const Descriptor &effect, const char *key, Blend fallback) {
    const std::string name = effect.enumValue(key);
    if (name.empty()) return fallback;
    static const struct { const char *name; Blend mode; } table[] = {
        {"Nrml", Blend::Normal}, {"Dslv", Blend::Dissolve}, {"Drkn", Blend::Darken}, {"Mltp", Blend::Multiply},
        {"CBrn", Blend::ColorBurn}, {"linearBurn", Blend::LinearBurn}, {"darkerColor", Blend::DarkerColor}, {"Lghn", Blend::Lighten},
        {"Scrn", Blend::Screen}, {"CDdg", Blend::ColorDodge}, {"linearDodge", Blend::LinearDodge}, {"lighterColor", Blend::LighterColor},
        {"Ovrl", Blend::Overlay}, {"SftL", Blend::SoftLight}, {"HrdL", Blend::HardLight}, {"vividLight", Blend::VividLight},
        {"linearLight", Blend::LinearLight}, {"pinLight", Blend::PinLight}, {"hardMix", Blend::HardMix}, {"Dfrn", Blend::Difference},
        {"Xclu", Blend::Exclusion}, {"blendSubtraction", Blend::Subtract}, {"blendDivide", Blend::Divide}, {"H   ", Blend::Hue},
        {"Strt", Blend::Saturation}, {"Clr ", Blend::Color}, {"Lmns", Blend::Luminosity},
        // The string ids newer files write for the same modes.
        {"normal", Blend::Normal}, {"dissolve", Blend::Dissolve}, {"darken", Blend::Darken}, {"multiply", Blend::Multiply},
        {"colorBurn", Blend::ColorBurn}, {"lighten", Blend::Lighten}, {"screen", Blend::Screen}, {"colorDodge", Blend::ColorDodge},
        {"overlay", Blend::Overlay}, {"softLight", Blend::SoftLight}, {"hardLight", Blend::HardLight}, {"difference", Blend::Difference},
        {"exclusion", Blend::Exclusion}, {"hue", Blend::Hue}, {"saturation", Blend::Saturation}, {"color", Blend::Color},
        {"luminosity", Blend::Luminosity}};
    for (const auto &entry : table) if (name == entry.name) return entry.mode;
    bool known = false;
    if (name.size() == 4) {
        const Blend mode = blendFromKey(name.c_str(), &known);
        if (known) return mode;
    }
    return fallback;
}

// ---- Pattern tiles -----------------------------------------------------------------------

static uint32_t u32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
static uint16_t u16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }

// One channel of a pattern's virtual memory array: PackBits rows behind a table of row lengths
// (compression 1), or raw (0). False when short.
static bool patternRows(const uint8_t *d, std::size_t n, int compression, int w, int h, uint8_t *out) {
    if (compression == 0) {
        if (n < std::size_t(w) * h) return false;
        std::memcpy(out, d, std::size_t(w) * h);
        return true;
    }
    if (compression != 1 || n < std::size_t(2) * h) return false;
    std::size_t o = std::size_t(2) * h;
    for (int y = 0; y < h; ++y) {
        const std::size_t end = o + u16(d + std::size_t(2) * y);
        if (end > n) return false;
        int x = 0;
        while (o < end && x < w) {
            const int k = d[o++];
            if (k < 128) {
                const int run = k + 1;
                if (o + std::size_t(run) > end || run > w - x) return false;
                for (int i = 0; i < run; ++i) out[std::size_t(y) * w + x++] = d[o + std::size_t(i)];
                o += std::size_t(run);
            } else if (k > 128) {
                if (o >= end) return false;
                const int run = 257 - k;
                if (run > w - x) return false;
                for (int i = 0; i < run; ++i) out[std::size_t(y) * w + x++] = d[o];
                ++o;
            }
        }
        if (x != w) return false;
        o = end;
    }
    return true;
}

// The pattern with this id among the document's Patt, Pat2 and Pat3 blocks: 8-bit RGB, grey or
// Indexed. An Indexed tile (the reference editor’s library patterns are) has its colour table first.
bool readPatternTile(const std::vector<psd::InfoBlock> *globals, const std::string &id, bool documentLinear, PatternTile &tile) {
    if (!globals || id.empty()) return false;
    for (const psd::InfoBlock &block : *globals) {
        if (std::strcmp(block.key, "Patt") && std::strcmp(block.key, "Pat2") && std::strcmp(block.key, "Pat3")) continue;
        const uint8_t *b = block.data.data;
        const std::size_t n = block.data.size;
        for (std::size_t position = 0; position + 4 <= n;) {
            const uint32_t length = u32(b + position);
            position += 4;
            if (length < 26 || length > n - position) break;
            const uint8_t *p = b + position, *end = p + length;
            position += length + ((4 - (length & 3)) & 3);
            const uint32_t version = u32(p), mode = u32(p + 4);
            const int h = u16(p + 8), w = u16(p + 10);
            const uint8_t *q = p + 12;
            if (version != 1 || end - q < 4) continue;
            const uint32_t nameLength = u32(q);
            q += 4;
            if (std::size_t(end - q) < std::size_t(2) * nameLength) continue;
            q += std::size_t(2) * nameLength;
            if (end - q < 1) continue;
            const int idLength = *q++;
            if (end - q < idLength) continue;
            const bool match = std::size_t(idLength) == id.size() && !std::memcmp(q, id.data(), id.size());
            q += idLength;
            if (!match) continue;
            const uint8_t *palette = nullptr;
            if (mode == 2) {
                if (end - q < 772) return false;
                palette = q;
                q += 772;
            }
            if (mode != 3 && mode != 1 && mode != 2) return false;
            if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || end - q < 28) return false;
            const uint32_t channels = u32(q + 24);
            q += 28;
            if (channels > 256) return false;
            const int colours = mode == 3 ? 3 : 1;
            std::vector<uint8_t> plane[4];
            bool ok = true;
            for (uint32_t c = 0; c < channels + 2 && end - q >= 4; ++c) {
                const uint32_t written = u32(q);
                q += 4;
                if (!written) continue;
                if (end - q < 27) {
                    ok = false;
                    break;
                }
                const uint32_t channelLength = u32(q), depth = u32(q + 4);
                const int top = int32_t(u32(q + 8)), left = int32_t(u32(q + 12)), bottom = int32_t(u32(q + 16)), right = int32_t(u32(q + 20));
                const int compression = q[26];
                const uint8_t *data = q + 27;
                if (channelLength < 23 || std::size_t(end - q) < std::size_t(4) + channelLength) {
                    ok = false;
                    break;
                }
                const int slot = int(c) < colours ? int(c) : 3;
                if (depth == 8 && bottom - top == h && right - left == w && plane[slot].empty()) {
                    plane[slot].resize(std::size_t(w) * h);
                    if (!patternRows(data, channelLength - 23, compression, w, h, plane[slot].data())) plane[slot].clear();
                }
                q += std::size_t(4) + channelLength;
            }
            if (!ok || plane[0].empty()) return false;
            tile.w = w;
            tile.h = h;
            tile.rgba.resize(std::size_t(w) * h * 4);
            const auto channel = [&](uint8_t value) { return toDocument(value / 255.f, documentLinear); };
            for (std::size_t i = 0; i < std::size_t(w) * h; ++i) {
                float *out = tile.rgba.data() + i * 4;
                if (palette) {
                    const unsigned k = plane[0][i];
                    for (int c = 0; c < 3; ++c) out[c] = channel(palette[3 * k + unsigned(c)]);
                } else {
                    out[0] = channel(plane[0][i]);
                    out[1] = channel(colours == 3 && !plane[1].empty() ? plane[1][i] : plane[0][i]);
                    out[2] = channel(colours == 3 && !plane[2].empty() ? plane[2][i] : plane[0][i]);
                }
                out[3] = plane[3].empty() ? 1.f : plane[3][i] / 255.f;
            }
            return true;
        }
    }
    return false;
}

// ---- lrFX --------------------------------------------------------------------------------

namespace {

void setNumber(Descriptor &d, const char *key, double value) {
    DescriptorValue v;
    v.kind = DescriptorValue::Double;
    v.number = value;
    d.items.emplace_back(key, std::move(v));
}
void setFlag(Descriptor &d, const char *key, bool value) {
    DescriptorValue v;
    v.kind = DescriptorValue::Boolean;
    v.flag = value;
    d.items.emplace_back(key, std::move(v));
}
void setEnum(Descriptor &d, const char *key, const std::string &value) {
    DescriptorValue v;
    v.kind = DescriptorValue::Enum;
    v.text = value;
    d.items.emplace_back(key, std::move(v));
}

// A colour as stored here: a space id and four 16-bit components.
void setColour(Descriptor &d, const char *key, const uint8_t *p) {
    const uint16_t space = u16(p);
    const double a = u16(p + 2) / 65535.0, b = u16(p + 4) / 65535.0, c = u16(p + 6) / 65535.0, k = u16(p + 8) / 65535.0;
    double rgb[3];
    if (space == 1) {
        const double h = a * 6, s = b, v = c;
        const int i = int(std::floor(h)) % 6;
        const double f = h - std::floor(h);
        const double pp = v * (1 - s), q = v * (1 - s * f), r = v * (1 - s * (1 - f));
        const double tab[6][3] = {{v, r, pp}, {q, v, pp}, {pp, v, r}, {pp, q, v}, {r, pp, v}, {v, pp, q}};
        std::memcpy(rgb, tab[i < 0 ? 0 : i], sizeof rgb);
    } else if (space == 2) {
        rgb[0] = a * k;
        rgb[1] = b * k;
        rgb[2] = c * k;
    } else if (space == 8) {
        rgb[0] = rgb[1] = rgb[2] = clampd(u16(p + 2) / 10000.0, 0, 1);
    } else {
        rgb[0] = a;
        rgb[1] = b;
        rgb[2] = c;
    }
    DescriptorValue v;
    v.kind = DescriptorValue::Object;
    v.object = std::make_shared<Descriptor>();
    v.object->classId = "RGBC";
    setNumber(*v.object, "Rd  ", rgb[0] * 255);
    setNumber(*v.object, "Grn ", rgb[1] * 255);
    setNumber(*v.object, "Bl  ", rgb[2] * 255);
    d.items.emplace_back(key, std::move(v));
}

std::string keyAt(const uint8_t *p) { return std::string(reinterpret_cast<const char *>(p), 4); }

// Sizes and angles are stored as whole numbers in 16.16 fixed point.
double fixedAt(const uint8_t *p) { return int32_t(u32(p)) / 65536.0; }

}  // namespace

std::vector<std::shared_ptr<Descriptor>> readLegacyEffects(const uint8_t *data, std::size_t size) {
    std::vector<std::shared_ptr<Descriptor>> effects;
    if (size < 4) return effects;
    const int count = u16(data + 2);
    std::size_t position = 4;
    for (int i = 0; i < count && position + 12 <= size; ++i) {
        if (std::memcmp(data + position, "8BIM", 4) && std::memcmp(data + position, "8B64", 4)) break;
        const std::string key = keyAt(data + position + 4);
        const uint32_t length = u32(data + position + 8);
        position += 12;
        if (length > size - position) break;
        const uint8_t *p = data + position;
        position += length;
        auto d = std::make_shared<Descriptor>();
        if ((key == "dsdw" || key == "isdw") && length >= 41) {
            d->classId = key == "dsdw" ? "DrSh" : "IrSh";
            setNumber(*d, "blur", fixedAt(p + 4));
            setNumber(*d, "lagl", fixedAt(p + 12));
            setNumber(*d, "Dstn", fixedAt(p + 16));
            setColour(*d, "Clr ", p + 20);
            setEnum(*d, "Md  ", keyAt(p + 34));
            setFlag(*d, "enab", p[38] != 0);
            setFlag(*d, "uglg", p[39] != 0);
            setNumber(*d, "Opct", p[40] * 100.0 / 255);
        } else if (key == "oglw" && length >= 32) {
            d->classId = "OrGl";
            setNumber(*d, "blur", fixedAt(p + 4));
            setColour(*d, "Clr ", p + 12);
            setEnum(*d, "Md  ", keyAt(p + 26));
            setFlag(*d, "enab", p[30] != 0);
            setNumber(*d, "Opct", p[31] * 100.0 / 255);
        } else if (key == "iglw" && length >= 32) {
            d->classId = "IrGl";
            setNumber(*d, "blur", fixedAt(p + 4));
            setColour(*d, "Clr ", p + 12);
            setEnum(*d, "Md  ", keyAt(p + 26));
            setFlag(*d, "enab", p[30] != 0);
            setNumber(*d, "Opct", p[31] * 100.0 / 255);
            setEnum(*d, "glwS", length >= 33 && p[32] ? "SrcC" : "SrcE");
        } else if (key == "bevl" && length >= 58) {
            static const char *const styles[] = {"OtrB", "InrB", "Embs", "PlEb", "strokeEmboss"};
            d->classId = "ebbl";
            setNumber(*d, "lagl", fixedAt(p + 4));
            // Its strength is in pixels: a Depth of 100% is the bevel's own Size.
            const double size = fixedAt(p + 12);
            setNumber(*d, "srgR", size > 0 ? fixedAt(p + 8) / size * 100 : 100);
            setNumber(*d, "blur", size);
            setEnum(*d, "hglM", keyAt(p + 20));
            setEnum(*d, "sdwM", keyAt(p + 28));
            setColour(*d, "hglC", p + 32);
            setColour(*d, "sdwC", p + 42);
            const int style = p[52];
            if (style >= 1 && style <= 5) setEnum(*d, "bvlS", styles[style - 1]);
            setNumber(*d, "hglO", p[53] * 100.0 / 255);
            setNumber(*d, "sdwO", p[54] * 100.0 / 255);
            setFlag(*d, "enab", p[55] != 0);
            setFlag(*d, "uglg", p[56] != 0);
            setEnum(*d, "bvlD", p[57] ? "Out " : "In  ");
        } else if (key == "sofi" && length >= 22) {
            d->classId = "SoFi";
            setEnum(*d, "Md  ", keyAt(p + 8));
            setColour(*d, "Clr ", p + 12);
            setNumber(*d, "Opct", p[22] * 100.0 / 255);
            setFlag(*d, "enab", length > 23 ? p[23] != 0 : true);
        } else {
            continue;
        }
        effects.push_back(std::move(d));
    }
    return effects;
}

}  // namespace oma::core::style
