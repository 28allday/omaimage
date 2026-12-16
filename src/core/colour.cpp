#include "colour.h"

#include <lcms2.h>

#include <algorithm>
#include <cmath>
#include <vector>

extern "C" __attribute__((weak)) bool oma_core_profile_is_srgb(const unsigned char *, std::size_t);
extern "C" __attribute__((weak)) bool oma_core_convert_srgb(float *, std::size_t, bool);

namespace oma::core {

static float decodeSrgb(float v) {
    if (v <= 0.04045f) return v / 12.92f;
    return float(std::pow((double(v) + 0.055) / 1.055, 2.4));
}

std::shared_ptr<const ColourEncoding> ColourEncoding::linear() {
    static const std::shared_ptr<const ColourEncoding> shared(new ColourEncoding);
    return shared;
}

std::shared_ptr<const ColourEncoding> ColourEncoding::srgb() {
    static const std::shared_ptr<const ColourEncoding> shared = [] {
        auto *encoding = new ColourEncoding;
        encoding->m_kind = Kind::Srgb;
        return std::shared_ptr<const ColourEncoding>(encoding);
    }();
    return shared;
}

std::shared_ptr<const ColourEncoding> ColourEncoding::duotone(const uint8_t table[256][3]) {
    auto encoding = std::shared_ptr<ColourEncoding>(new ColourEncoding);
    encoding->m_kind = Kind::Duotone;
    encoding->m_inks.reserve(256 * 3);
    for (int i = 0; i < 256; ++i)
        for (int c = 0; c < 3; ++c) encoding->m_inks.push_back(decodeSrgb(table[i][c] / 255.f));
    return encoding;
}

static cmsHPROFILE workingProfile() {
    cmsCIExyY white{0.3127, 0.3290, 1.0};
    const cmsCIExyYTRIPLE primaries = {{0.64, 0.33, 1.0}, {0.30, 0.60, 1.0}, {0.15, 0.06, 1.0}};
    cmsToneCurve *curve = cmsBuildGamma(nullptr, 1.0);
    cmsToneCurve *curves[3] = {curve, curve, curve};
    cmsHPROFILE profile = cmsCreateRGBProfile(&white, &primaries, curves);
    cmsFreeToneCurve(curve);
    return profile;
}

static std::vector<uint8_t> profileBytes(cmsHPROFILE profile) {
    cmsUInt32Number size = 0;
    if (!cmsSaveProfileToMem(profile, nullptr, &size) || !size) return {};
    std::vector<uint8_t> data(size);
    if (!cmsSaveProfileToMem(profile, data.data(), &size)) return {};
    return data;
}

// A profile describing linear sRGB: straight tone curves and the colorants of the profile this
// engine writes for linear documents. The colorants (which make the matrix every relative
// conversion uses) match within 0.001, as babl matches known spaces: profiles that other software
// computes for the same space differ by a few units of their 16.16 encoding.
static bool sameAsLinear(const uint8_t *icc, std::size_t size) {
    static const std::vector<uint8_t> own = ColourEncoding::linear()->describingProfile();
    if (own.empty()) return false;
    cmsHPROFILE a = cmsOpenProfileFromMem(icc, cmsUInt32Number(size));
    cmsHPROFILE b = cmsOpenProfileFromMem(own.data(), cmsUInt32Number(own.size()));
    bool same = a && b && cmsGetColorSpace(a) == cmsSigRgbData;
    static const cmsTagSignature points[] = {cmsSigRedColorantTag, cmsSigGreenColorantTag, cmsSigBlueColorantTag};
    for (cmsTagSignature tag : points) {
        if (!same) break;
        const auto *x = static_cast<const cmsCIEXYZ *>(cmsReadTag(a, tag));
        const auto *y = static_cast<const cmsCIEXYZ *>(cmsReadTag(b, tag));
        same = x && y && std::fabs(x->X - y->X) <= 0.001 && std::fabs(x->Y - y->Y) <= 0.001 && std::fabs(x->Z - y->Z) <= 0.001;
    }
    static const cmsTagSignature curves[] = {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
    for (cmsTagSignature tag : curves) {
        if (!same) break;
        const auto *curve = static_cast<const cmsToneCurve *>(cmsReadTag(a, tag));
        same = curve && cmsIsToneCurveLinear(curve);
    }
    if (a) cmsCloseProfile(a);
    if (b) cmsCloseProfile(b);
    return same;
}

std::shared_ptr<const ColourEncoding> ColourEncoding::fromProfile(const uint8_t *icc, std::size_t size, bool gray) {
    if (!icc || !size) return nullptr;
    if (!gray && oma_core_profile_is_srgb && oma_core_profile_is_srgb(icc, size)) {
        auto encoding = std::shared_ptr<ColourEncoding>(new ColourEncoding);
        encoding->m_kind = Kind::Srgb;
        encoding->m_profile.assign(icc, icc + size);
        return encoding;
    }
    cmsHPROFILE from = cmsOpenProfileFromMem(icc, cmsUInt32Number(size));
    if (!from) return nullptr;
    const cmsColorSpaceSignature space = cmsGetColorSpace(from);
    if ((gray && space != cmsSigGrayData) || (!gray && space != cmsSigRgbData)) {
        cmsCloseProfile(from);
        return nullptr;
    }
    // Paint can add colour to a grayscale document. Use the gray tone curve
    // on each Rec.709 channel so neutral paint keeps its codes and a colour
    // edit can later be saved as RGB. The PSD retains its original gray ICC.
    if (gray) {
        const auto *curve = static_cast<const cmsToneCurve *>(cmsReadTag(from, cmsSigGrayTRCTag));
        if (curve && cmsIsToneCurveLinear(curve)) {
            cmsCloseProfile(from);
            return linear();
        }
        if (curve) {
            cmsHPROFILE rgb = workingProfile();
            std::vector<uint8_t> bytes;
            if (rgb) {
                if (cmsWriteTag(rgb, cmsSigRedTRCTag, curve) && cmsWriteTag(rgb, cmsSigGreenTRCTag, curve) &&
                    cmsWriteTag(rgb, cmsSigBlueTRCTag, curve)) bytes = profileBytes(rgb);
                cmsCloseProfile(rgb);
            }
            cmsCloseProfile(from);
            return bytes.empty() ? nullptr : fromProfile(bytes.data(), bytes.size(), false);
        }
    }
    void *curves[3] = {nullptr, nullptr, nullptr}, *reverse[3] = {nullptr, nullptr, nullptr};
    static const cmsTagSignature tags[3] = {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
    for (int c = 0; c < 3; ++c) {
        const auto *curve = static_cast<const cmsToneCurve *>(cmsReadTag(from, gray ? cmsSigGrayTRCTag : tags[c]));
        if (!curve) continue;
        curves[c] = cmsDupToneCurve(curve);
        reverse[c] = curves[c] ? cmsReverseToneCurve(static_cast<cmsToneCurve *>(curves[c])) : nullptr;
    }
    cmsHPROFILE to = workingProfile();
    cmsHTRANSFORM transform = cmsCreateTransform(from, gray ? TYPE_GRAY_FLT : TYPE_RGB_FLT, to, TYPE_RGB_FLT,
                                                 INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOOPTIMIZE);
    cmsHTRANSFORM inverse = transform ? cmsCreateTransform(to, TYPE_RGB_FLT, from, gray ? TYPE_GRAY_FLT : TYPE_RGB_FLT,
                                                           INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOOPTIMIZE) : nullptr;
    cmsCloseProfile(from);
    cmsCloseProfile(to);
    if (!transform || !inverse) {
        if (transform) cmsDeleteTransform(transform);
        if (inverse) cmsDeleteTransform(inverse);
        for (int c = 0; c < 3; ++c) {
            if (curves[c]) cmsFreeToneCurve(static_cast<cmsToneCurve *>(curves[c]));
            if (reverse[c]) cmsFreeToneCurve(static_cast<cmsToneCurve *>(reverse[c]));
        }
        return nullptr;
    }
    // The profile this engine writes for linear documents, or any profile with exactly its
    // colorimetry (the same stored colorants and white, straight tone curves): the working space
    // itself, so a file reopens exactly. Any other profile converts as it says.
    if (!gray && sameAsLinear(icc, size)) {
        cmsDeleteTransform(transform);
        cmsDeleteTransform(inverse);
        for (int c = 0; c < 3; ++c) {
            if (curves[c]) cmsFreeToneCurve(static_cast<cmsToneCurve *>(curves[c]));
            if (reverse[c]) cmsFreeToneCurve(static_cast<cmsToneCurve *>(reverse[c]));
        }
        return linear();
    }
    auto *encoding = new ColourEncoding;
    encoding->m_kind = Kind::Profile;
    encoding->m_gray = gray;
    encoding->m_profile.assign(icc, icc + size);
    encoding->m_transform = transform;
    encoding->m_inverse = inverse;
    for (int c = 0; c < 3; ++c) {
        encoding->m_curves[c] = curves[c];
        encoding->m_reverse[c] = reverse[c];
    }
    return std::shared_ptr<const ColourEncoding>(encoding);
}

ColourEncoding::~ColourEncoding() {
    if (m_transform) cmsDeleteTransform(static_cast<cmsHTRANSFORM>(m_transform));
    if (m_inverse) cmsDeleteTransform(static_cast<cmsHTRANSFORM>(m_inverse));
    for (int c = 0; c < 3; ++c) {
        if (m_curves[c]) cmsFreeToneCurve(static_cast<cmsToneCurve *>(m_curves[c]));
        if (m_reverse[c]) cmsFreeToneCurve(static_cast<cmsToneCurve *>(m_reverse[c]));
    }
}

static float encodeSrgb(float v) {
    if (v <= 0.0031308f) return v * 12.92f;
    return float(1.055 * std::pow(double(v), 1 / 2.4) - 0.055);
}

static void convertSrgb(float *rgba, std::size_t count, bool output) {
    while (count) {
        const std::size_t n = std::min<std::size_t>(count, 65536);
        if (!oma_core_convert_srgb || !oma_core_convert_srgb(rgba, n, output)) {
            for (std::size_t i = 0; i < n; ++i)
                for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = output ? encodeSrgb(rgba[i * 4 + c]) : decodeSrgb(rgba[i * 4 + c]);
        }
        rgba += n * 4;
        count -= n;
    }
}

float ColourEncoding::toLight(float v, int channel) const {
    if (m_kind == Kind::Linear) return v;
    if (m_kind == Kind::Profile && m_curves[channel] && m_reverse[channel])
        return cmsEvalToneCurveFloat(static_cast<cmsToneCurve *>(m_curves[channel]), v);
    return decodeSrgb(v);
}

float ColourEncoding::fromLight(float v, int channel) const {
    if (m_kind == Kind::Linear) return v;
    if (m_kind == Kind::Profile && m_curves[channel] && m_reverse[channel])
        return cmsEvalToneCurveFloat(static_cast<cmsToneCurve *>(m_reverse[channel]), v);
    return encodeSrgb(v);
}

void ColourEncoding::toLinear(float *rgba, std::size_t pixels) const {
    switch (m_kind) {
    case Kind::Linear:
        return;
    case Kind::Duotone:
        for (std::size_t i = 0; i < pixels; ++i) {
            const float gray = rgba[i * 4];
            const int code = std::isfinite(gray) ? int(std::lround(std::clamp(gray, 0.f, 1.f) * 255)) : 0;
            std::copy_n(m_inks.data() + 3 * code, 3, rgba + i * 4);
        }
        return;
    case Kind::Srgb:
        convertSrgb(rgba, pixels, false);
        return;
    case Kind::Profile: {
        std::vector<float> in(pixels * (m_gray ? 1 : 3)), out(pixels * 3);
        for (std::size_t i = 0; i < pixels; ++i) {
            if (m_gray) in[i] = rgba[i * 4];
            else for (int c = 0; c < 3; ++c) in[i * 3 + c] = rgba[i * 4 + c];
        }
        cmsDoTransform(static_cast<cmsHTRANSFORM>(m_transform), in.data(), out.data(), cmsUInt32Number(pixels));
        for (std::size_t i = 0; i < pixels; ++i)
            for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = out[i * 3 + c];
        return;
    }
    }
}

void ColourEncoding::fromLinear(float *rgba, std::size_t pixels) const {
    switch (m_kind) {
    case Kind::Linear:
        return;
    case Kind::Duotone:
        for (std::size_t i = 0; i < pixels; ++i) {
            float *p = rgba + i * 4;
            int nearest = 0;
            float best = INFINITY;
            for (int code = 0; code < 256; ++code) {
                const float *ink = m_inks.data() + 3 * code;
                const float r = p[0] - ink[0], g = p[1] - ink[1], b = p[2] - ink[2];
                const float distance = r*r + g*g + b*b;
                if (distance < best) { nearest = code; best = distance; }
                if (best == 0) break;
            }
            p[0] = p[1] = p[2] = nearest / 255.f;
        }
        return;
    case Kind::Srgb:
        convertSrgb(rgba, pixels, true);
        return;
    case Kind::Profile: {
        std::vector<float> in(pixels * 3), out(pixels * (m_gray ? 1 : 3));
        for (std::size_t i = 0; i < pixels; ++i)
            for (int c = 0; c < 3; ++c) in[i * 3 + c] = rgba[i * 4 + c];
        cmsDoTransform(static_cast<cmsHTRANSFORM>(m_inverse), in.data(), out.data(), cmsUInt32Number(pixels));
        for (std::size_t i = 0; i < pixels; ++i)
            for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = m_gray ? out[i] : out[i * 3 + c];
        return;
    }
    }
}

void ColourEncoding::convertSrgbSwatch(double rgb[3], bool toDocument) const {
    if (isSrgb()) return;
    float colour[4] = {float(rgb[0]), float(rgb[1]), float(rgb[2]), 1.f};
    if (toDocument) {
        for (int c = 0; c < 3; ++c) colour[c] = decodeSrgb(colour[c]);
        fromLinear(colour, 1);
    } else {
        toLinear(colour, 1);
        for (int c = 0; c < 3; ++c) colour[c] = encodeSrgb(colour[c]);
    }
    std::copy_n(colour, 3, rgb);
}

bool ColourEncoding::linearLight() const {
    if (m_kind == Kind::Linear) return true;
    if (m_kind != Kind::Profile) return false;
    for (int c = 0; c < (m_gray ? 1 : 3); ++c)
        if (!m_curves[c] || !cmsIsToneCurveLinear(static_cast<const cmsToneCurve *>(m_curves[c]))) return false;
    return true;
}

std::vector<uint8_t> ColourEncoding::describingProfile() const {
    if (!m_profile.empty()) return m_profile;
    const bool linearLight = m_kind == Kind::Linear;
    cmsHPROFILE profile = nullptr;
    if (linearLight) {
        cmsCIExyY white;
        cmsWhitePointFromTemp(&white, 6504);
        white.x = 0.3127;
        white.y = 0.3290;
        white.Y = 1.0;
        // The sRGB primaries, nudged so that after Bradford adaptation to D50 the stored colorants are
        // the sRGB specification's own (the values other linear sRGB profiles carry).
        const cmsCIExyYTRIPLE primaries = {{0.639998686, 0.330010138, 1.0}, {0.300003784, 0.600003357, 1.0},
                                           {0.150002046, 0.059997204, 1.0}};
        cmsToneCurve *curve = cmsBuildGamma(nullptr, 1.0);
        cmsToneCurve *curves[3] = {curve, curve, curve};
        profile = cmsCreateRGBProfile(&white, &primaries, curves);
        cmsFreeToneCurve(curve);
    } else {
        profile = cmsCreate_sRGBProfile();
    }
    if (!profile) return {};
    // PSD sets aside a profile with no description.
    cmsMLU *description = cmsMLUalloc(nullptr, 1);
    cmsMLUsetASCII(description, "en", "US", linearLight ? "OmaImage Linear sRGB" : "sRGB IEC61966-2.1");
    cmsWriteTag(profile, cmsSigProfileDescriptionTag, description);
    cmsMLUfree(description);
    auto out = profileBytes(profile);
    cmsCloseProfile(profile);
    return out;
}

}  // namespace oma::core
