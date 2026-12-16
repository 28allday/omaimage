// Hue/Saturation, Selective Color, Channel Mixer, Photo Filter, Exposure and Black &
// White. The adjacent headers describe their record formats.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "channel-mixer.h"
#include "exposure.h"
#include "hue-saturation-render.h"
#include "photo-filter.h"
#include "selective-color.h"

#include "../psd/descriptor.h"
#include "adjust.h"

namespace oma::core::adjust {

// ---- The document's colour space -----------------------------------------------------------

namespace {

// What Photo Filter and Exposure need from the document's profile.
struct DocumentSpace {
    OmaPsdRgbSpace rgb = OMA_PSD_RGB_SPACE_SRGB;
    double exposureGamma = 2.2;    // sRGB documents use a plain 2.2 here, not their curve
};

double s15Fixed16(const uint8_t *p) { return int32_t(be32(p)) / 65536.0; }

// A gamma for a sampled curve, or -1 when it is the sRGB curve.
double gammaOfTable(const uint8_t *samples, uint32_t count) {
    double worst = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const double x = double(i) / (count - 1), y = be16(samples + i * 2) / 65535.0;
        const double srgb = x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
        worst = std::max(worst, std::abs(y - srgb));
    }
    if (worst < 0.002) return -1;
    const uint32_t middle = (count - 1) / 2;
    const double y = be16(samples + middle * 2) / 65535.0, x = double(middle) / (count - 1);
    return y > 0 && x > 0 ? std::log(y) / std::log(x) : 0;
}

// An RGB matrix-shaper profile's colourants and curve. Grey, device-link and table profiles, and
// damaged ones, read as sRGB.
DocumentSpace documentSpace(const AdjustmentContext &context) {
    DocumentSpace space;
    const uint8_t *icc = context.icc;
    const std::size_t size = context.iccSize;
    if (context.depth == 32) {
        // A 32-bit document stores linear light, whatever its profile's curve.
        space.rgb.gamma = 1;
        space.exposureGamma = 1;
    }
    if (!icc || size < 132) return space;
    const uint32_t tags = be32(icc + 128);
    if (tags > (size - 132) / 12) return space;
    const auto find = [&](const char *signature, uint32_t *length) -> const uint8_t * {
        for (uint32_t i = 0; i < tags; ++i) {
            const uint8_t *entry = icc + 132 + i * 12;
            if (std::memcmp(entry, signature, 4)) continue;
            const uint32_t offset = be32(entry + 4), bytes = be32(entry + 8);
            if (offset > size || bytes > size - offset) return nullptr;
            *length = bytes;
            return icc + offset;
        }
        return nullptr;
    };
    if (context.gray) {
        // A grey profile's curve is Exposure's gamma too (Dot Gain 20% is a table near 1.75).
        uint32_t length = 0;
        const uint8_t *curve = find("kTRC", &length);
        if (context.depth == 32 || !curve || length < 12 || std::memcmp(curve, "curv", 4)) return space;
        const uint32_t count = be32(curve + 8);
        double gamma = 0;
        if (count == 0) gamma = 1;
        else if (count == 1 && length >= 14) gamma = be16(curve + 12) / 256.0;
        else if (count > 1 && count <= (length - 12) / 2) gamma = gammaOfTable(curve + 12, count);
        if (gamma > 0) space.exposureGamma = gamma;
        return space;
    }
    OmaPsdRgbSpace rgb = space.rgb;
    static const char *const colourants[3] = {"rXYZ", "gXYZ", "bXYZ"};
    for (int c = 0; c < 3; ++c) {
        uint32_t length = 0;
        const uint8_t *tag = find(colourants[c], &length);
        if (!tag || length < 20 || std::memcmp(tag, "XYZ ", 4)) return space;
        for (int row = 0; row < 3; ++row) rgb.rgb_to_xyz[row][c] = s15Fixed16(tag + 8 + row * 4);
    }
    uint32_t length = 0;
    const uint8_t *curve = find("rTRC", &length);
    if (!curve || length < 12) return space;
    double gamma = 0;    // -1: the sRGB curve
    if (!std::memcmp(curve, "curv", 4)) {
        const uint32_t count = be32(curve + 8);
        if (count == 0) gamma = 1;
        else if (count == 1 && length >= 14) gamma = be16(curve + 12) / 256.0;
        else if (count > 1 && count <= (length - 12) / 2) gamma = gammaOfTable(curve + 12, count);
    } else if (!std::memcmp(curve, "para", 4) && length >= 16) {
        const int type = be16(curve + 8);
        const double g = s15Fixed16(curve + 12);
        if (type == 0) gamma = g;
        else if (type >= 3 && std::abs(g - 2.4) < 0.01) gamma = -1;
    }
    rgb.gamma = space.rgb.gamma;
    space.rgb = rgb;
    if (context.depth == 32) return space;
    if (gamma > 0) {
        space.rgb.gamma = gamma;
        space.exposureGamma = gamma;
    }
    return space;
}

}  // namespace

// ---- Hue/Saturation ------------------------------------------------------------------------

// the reference editor’s 8-bit path works on the stored bytes, its 16-bit path on 15-bit codes.
AdjustmentPtr makeHueSaturation(const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    OmaPsdHueSat record;
    if (!data || !oma_psd_hue_sat_parse(data, size, &record) || !oma_psd_hue_sat_valid(&record)) return nullptr;
    // Every amount zero, not colourising: nothing changes (at any depth, without its codes' rounding).
    bool still = !record.colorize && !record.master.hue && !record.master.saturation && !record.master.lightness;
    for (const OmaPsdHueSatRange &g : record.ranges) still = still && !g.amount.hue && !g.amount.saturation && !g.amount.lightness;
    if (still) return neutral();
    const bool bytes = context.depth == 8;
    const int top = bytes ? 255 : 32768;
    return make([record, bytes, top](float *p) {
        int in[3], out[3];
        for (int c = 0; c < 3; ++c) in[c] = storedCode(p[c], bytes);
        oma_hs_apply(&record, in, out, top);
        for (int c = 0; c < 3; ++c) p[c] = float(out[c]) / float(top);
    });
}

// ---- Selective Color -----------------------------------------------------------------------

// A record PSD would drop keeps a neutral operation.
AdjustmentPtr makeSelectiveColor(const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    OmaPsdSelectiveColor record;
    if (!data || !oma_psd_selective_color_parse(data, size, &record) || !oma_psd_selective_color_valid(&record)) return neutral();
    OmaPsdSelectiveColorPrep prep;
    oma_psd_selective_color_prepare(&record, context.depth == 8 ? 255 : 0, &prep);
    return make([prep](float *p) { oma_psd_selective_color_pixel(&prep, p, p); });
}

// ---- Channel Mixer -------------------------------------------------------------------------

AdjustmentPtr makeChannelMixer(const uint8_t *data, std::size_t size) {
    OmaPsdChannelMixer record;
    if (!data || !oma_psd_channel_mixer_parse(data, size, &record) || !oma_psd_channel_mixer_valid(&record)) return nullptr;
    OmaPsdChannelMixerPrep prep;
    oma_psd_channel_mixer_prepare(&record, &prep);
    return make([prep](float *p) { oma_psd_channel_mixer_pixel(&prep, p, p); });
}

// ---- Photo Filter --------------------------------------------------------------------------

// Version 2 in Lab, RGB or HSB. RGB and HSB colours become Lab, as the original save does.
// Version 3 and a density over 100 are not modelled and keep a neutral operation. 8-bit and 16-bit
// documents run the reference editor’s integer pipeline; only 32-bit ones take the float model.
AdjustmentPtr makePhotoFilter(const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    OmaPsdPhotoFilter record;
    if (!data || !oma_psd_photo_filter_parse(data, size, &record) || !oma_psd_photo_filter_valid(&record)) return neutral();
    const DocumentSpace space = documentSpace(context);
    double lab[3];
    if (!oma_psd_phfl_lab(&record, &space.rgb, lab)) return neutral();
    lab[0] = clampTo(lab[0], 0.0, 100.0);
    lab[1] = clampTo(lab[1], -128.0, 127.0);
    lab[2] = clampTo(lab[2], -128.0, 127.0);
    oma_psd_photo_filter_set_lab(&record, lab);
    OmaPsdPhotoFilterPrep prep;
    if (!oma_psd_photo_filter_prepare_depth(&record, &space.rgb, context.depth, &prep)) return neutral();
    const OmaPsdRgbSpace rgb = space.rgb;
    if (context.depth == 16)
        return make([prep](float *p) {
            int in[3], out[3];
            for (int c = 0; c < 3; ++c) in[c] = storedCode(p[c], false);
            oma_psd_photo_filter_pixel15(&prep, in, out);
            for (int c = 0; c < 3; ++c) p[c] = float(out[c]) / 32768.f;
        });
    return make([prep, rgb](float *p) {
        // The 8-bit path turns the value into a code, and a float document can hold anything.
        if (prep.codes8)
            for (int c = 0; c < 3; ++c) p[c] = unit(p[c]);
        oma_psd_photo_filter_pixel(&prep, &rgb, p, p);
    });
}

// ---- Exposure ------------------------------------------------------------------------------

// PSD opens an exposure past +-20 clamped. A record it cannot read keeps a neutral operation.
AdjustmentPtr makeExposure(const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    OmaPsdExposure record;
    if (!data || !oma_psd_exposure_parse(data, size, &record)) return neutral();
    oma_psd_exposure_normalize(&record);
    if (!oma_psd_exposure_valid(&record)) return neutral();
    if (context.depth == 32) {
        // 32-bit documents hold linear light, which Exposure scales without clipping: the
        // stops, then the offset, then the gamma (sign kept below zero).
        const double scale = std::exp2(double(oma_psd_exposure_float(record.exposure_bits)));
        const double offset = oma_psd_exposure_float(record.offset_bits);
        const double gamma = oma_psd_exposure_float(record.gamma_bits);
        if (scale == 1 && offset == 0 && gamma == 1) return neutral();
        const double inverse = gamma > 0 ? 1 / gamma : 1;
        return make([scale, offset, inverse](float *p) {
            for (int c = 0; c < 3; ++c) {
                const double y = p[c] * scale + offset;
                p[c] = float(inverse == 1 ? y : std::copysign(std::pow(std::fabs(y), inverse), y));
            }
        });
    }
    auto prep = std::make_shared<OmaPsdExposurePrep>();
    if (!oma_psd_exposure_prepare(&record, documentSpace(context).exposureGamma, prep.get()) || prep->identity) return neutral();
    return make([prep = std::shared_ptr<const OmaPsdExposurePrep>(prep)](float *p) { oma_psd_exposure_pixel(prep.get(), p, p); });
}

// ---- Black & White -------------------------------------------------------------------------

namespace {

// With the channels sorted, the grey is min + (mid - min) x the weight of the two largest
// channels' mix + (max - mid) x the largest channel's own weight. Weights: red, yellow, green,
// cyan, blue, magenta, percent.
inline float blackWhiteGrey(const float *rgb, const double *weights) {
    int hi = 0, lo = 0;
    for (int c = 1; c < 3; ++c) {
        if (rgb[c] > rgb[hi]) hi = c;
        if (rgb[c] < rgb[lo]) lo = c;
    }
    if (hi == lo) return rgb[0];
    const int mid = 3 - hi - lo;
    const int mix = (hi == 2 || mid == 2) ? ((hi == 0 || mid == 0) ? 5 : 3) : 1;
    const double primary = weights[hi * 2] / 100, secondary = weights[mix] / 100;
    return float(rgb[lo] + (rgb[mid] - rgb[lo]) * secondary + (rgb[hi] - rgb[mid]) * primary);
}

// the reference editor’s 8-bit grey: the same sectors, each weight a 12-bit fixed-point fraction truncated
// toward zero, the sum rounded half up and clamped only at the end.
inline int blackWhiteGrey8(const int *rgb, const int64_t *weights) {
    int hi = 0, lo = 0;
    for (int c = 1; c < 3; ++c) {
        if (rgb[c] > rgb[hi]) hi = c;
        if (rgb[c] < rgb[lo]) lo = c;
    }
    if (hi == lo) return rgb[0];
    const int mid = 3 - hi - lo;
    const int mix = (hi == 2 || mid == 2) ? ((hi == 0 || mid == 0) ? 5 : 3) : 1;
    const int64_t sum = int64_t(rgb[mid] - rgb[lo]) * weights[mix] + int64_t(rgb[hi] - rgb[mid]) * weights[hi * 2] + 2048;
    const int64_t grey = rgb[lo] + (sum >= 0 ? sum / 4096 : -((-sum + 4095) / 4096));   // floor
    return int(clampTo<int64_t>(grey, 0, 255));
}

// The tint as the reference editor’s Color blend over the grey. An adjustment layer's
// 8-bit path floors the tint's own luminosity and runs the integer Luminosity blend.
// floorLuminosity: the 8-bit tint's own luminosity floored, as an adjustment layer has it;
// a Smart Filter rounds it.
inline void blackWhiteTint(float grey, const std::array<double, 3> &tint, bool bytes, bool floorLuminosity, float *out) {
    if (bytes) {
        const int l = int(std::lrintf(unit(grey) * 255));
        int t[3], c[3];
        for (int k = 0; k < 3; ++k) t[k] = int(clampTo<long>(std::lrint(tint[std::size_t(k)]), 0, 255));
        const int tl = (4915 * t[0] + 9667 * t[1] + 1802 * t[2] + (floorLuminosity ? 0 : 8192)) >> 14;
        for (int k = 0; k < 3; ++k) c[k] = t[k] + l - tl;
        const int n = std::min({c[0], c[1], c[2]});
        if (n < 0)
            for (int k = 0; k < 3; ++k) c[k] = l + int(std::trunc(double(c[k] - l) * l / (l - n) + 0.5));
        const int x = std::max({c[0], c[1], c[2]});
        if (x > 255) {
            const double s = std::ceil(8192.0 * (255 - l) / (x - l)) / 8192;
            for (int k = 0; k < 3; ++k) c[k] = l + int(std::trunc((c[k] - l) * s + 0.5));
        }
        for (int k = 0; k < 3; ++k) out[k] = float(clampTo(c[k], 0, 255)) / 255.0f;
        return;
    }
    double t[3], c[3];
    for (int k = 0; k < 3; ++k) t[k] = clampTo(tint[std::size_t(k)], 0.0, 255.0) / 255;
    const double l = unit(grey), tl = 0.3 * t[0] + 0.59 * t[1] + 0.11 * t[2];
    for (int k = 0; k < 3; ++k) c[k] = t[k] + l - tl;
    const double n = std::min({c[0], c[1], c[2]});
    if (n < 0)
        for (int k = 0; k < 3; ++k) c[k] = l + (c[k] - l) * l / (l - n);
    const double x = std::max({c[0], c[1], c[2]});
    if (x > 1)
        for (int k = 0; k < 3; ++k) c[k] = l + (c[k] - l) * (1 - l) / (x - l);
    for (int k = 0; k < 3; ++k) out[k] = float(clampTo(c[k], 0.0, 1.0));
}

}  // namespace

// A descriptor with the six weights as longs (the reference editor’s defaults where one is left out),
// useTint and the tintColor RGBC doubles, 0..255.
AdjustmentPtr makeBlackWhite(const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    if (size < 4) return nullptr;
    const auto descriptor = oma::psd::parseDescriptor(data + 4, size - 4);
    return descriptor ? makeBlackWhite(*descriptor, context, false) : nullptr;
}

AdjustmentPtr makeBlackWhite(const oma::psd::Descriptor &descriptor, const AdjustmentContext &context, bool smartFilter) {
    static const char *const keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
    static const double defaults[6] = {40, 60, 40, 60, 20, 80};
    std::array<double, 6> weights;
    std::array<int64_t, 6> weights8;
    for (std::size_t k = 0; k < 6; ++k) {
        weights[k] = clampTo(descriptor.number(keys[k], defaults[k]), -200.0, 300.0);
        weights8[k] = int64_t(std::trunc(weights[k] * 4096.0 / 100.0));
    }
    const bool useTint = descriptor.boolean("useTint");
    std::array<double, 3> tint = {225, 211, 179};   // the reference editor’s default
    if (useTint) {
        const auto *colour = descriptor.child("tintColor");
        if (!colour) return nullptr;
        tint[0] = clampTo(colour->number("Rd  ", tint[0]), 0.0, 255.0);
        tint[1] = clampTo(colour->number("Grn ", tint[1]), 0.0, 255.0);
        tint[2] = clampTo(colour->number("Bl  ", tint[2]), 0.0, 255.0);
    }
    const bool bytes = context.depth == 8, floorLuminosity = !smartFilter;
    return make([weights, weights8, useTint, tint, bytes, floorLuminosity](float *p) {
        float grey;
        if (bytes) {
            const int codes[3] = {int(std::lrintf(unit(p[0]) * 255)), int(std::lrintf(unit(p[1]) * 255)), int(std::lrintf(unit(p[2]) * 255))};
            grey = float(blackWhiteGrey8(codes, weights8.data())) / 255.0f;
        } else {
            grey = unit(blackWhiteGrey(p, weights.data()));
        }
        if (useTint) blackWhiteTint(grey, tint, bytes, floorLuminosity, p);
        else p[0] = p[1] = p[2] = grey;
    });
}

}  // namespace oma::core::adjust
