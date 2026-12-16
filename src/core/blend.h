#pragma once
#include <algorithm>
#include <cmath>

namespace oma::core {

enum class Blend {
    Normal, Dissolve, Darken, Multiply, ColorBurn, LinearBurn, DarkerColor, Lighten, Screen, ColorDodge,
    LinearDodge, LighterColor, Overlay, SoftLight, HardLight, VividLight, LinearLight, PinLight, HardMix,
    Difference, Exclusion, Subtract, Divide, Hue, Saturation, Color, Luminosity
};

namespace blendmath {
inline float clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
inline float burn(float a, float d) { return a >= 1.f ? 1.f : d <= 0.f ? 0.f : clamp01(1.f - (1.f - a) / d); }
inline float dodge(float a, float d) { return a <= 0.f ? 0.f : d <= 0.f ? 1.f : clamp01(a / d); }
inline float vivid(float a, float b) {
    // The two ends divide by zero in the reference editor: white dodges anything to white,
    // black burns anything to black.
    if (b >= 1.f) return 1.f;
    if (b <= 0.f) return 0.f;
    return b < 128.f / 255.f ? burn(a, 2.f * b - 1.f / 255.f) : dodge(a, 2.f - 2.f * b + 1.f / 255.f);
}
inline float softLight(float a, float b) {
    if (b <= .5f) return a - (1.f - 2.f * b) * a * (1.f - a);
    const float d = a <= .25f ? ((16.f * a - 12.f) * a + 4.f) * a : std::sqrt(std::max(a, 0.f));
    return a + (2.f * b - 1.f) * (d - a);
}
inline float luma(const float *c) { return .30f * c[0] + .59f * c[1] + .11f * c[2]; }
inline void clipColour(float *c) {
    const float l = luma(c), low = std::min({c[0], c[1], c[2]});
    if (low < 0.f && l - low > 1e-9f) for (int i = 0; i < 3; ++i) c[i] = l + (c[i] - l) * l / (l - low);
    const float high = std::max({c[0], c[1], c[2]});
    if (high > 1.f && high - l > 1e-9f) for (int i = 0; i < 3; ++i) c[i] = l + (c[i] - l) * (1.f - l) / (high - l);
}
inline void setLum(const float *c, float l, float *out) {
    const float d = l - luma(c);
    for (int i = 0; i < 3; ++i) out[i] = c[i] + d;
    clipColour(out);
}
inline float sat(const float *c) { return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}); }
inline void setSat(const float *c, float s, float *out) {
    const float high = std::max({c[0], c[1], c[2]}), low = std::min({c[0], c[1], c[2]});
    // A grey has no hue: float noise between its channels must not become a colour.
    for (int i = 0; i < 3; ++i) out[i] = high - low > 1e-4f ? (c[i] - low) * s / (high - low) : 0.f;
}
inline float channel(Blend mode, float a, float b, bool byte = true) {
    switch (mode) {
    case Blend::Darken: return std::min(a, b);
    case Blend::Multiply: return a * b;
    case Blend::ColorBurn: return burn(a, b);
    case Blend::LinearBurn: return std::max(a + b - 1.f, 0.f);
    case Blend::Lighten: return std::max(a, b);
    case Blend::Screen: return a + b - a * b;
    case Blend::ColorDodge: return dodge(a, 1.f - b);
    case Blend::LinearDodge: return std::min(a + b, 1.f);
    case Blend::Overlay: return a < .5f ? 2.f * a * b : 1.f - 2.f * (1.f - a) * (1.f - b);
    case Blend::SoftLight: return softLight(a, b);
    case Blend::HardLight: return b < .5f ? 2.f * a * b : 1.f - 2.f * (1.f - a) * (1.f - b);
    case Blend::VividLight:
        if (byte) return vivid(a, b);
        // PSD works on 0..32768 input codes at 16 bits. Dividing by a near-black
        // source amplifies the difference from the 0..65535 sample stored in the file.
        a = std::nearbyint(a * 32768.f) / 32768.f;
        b = std::nearbyint(b * 32768.f) / 32768.f;
        if (b <= 0.f) return 0.f;
        if (b >= 1.f) return 1.f;
        return b < .5f ? burn(a, 2.f * b) : dodge(a, 2.f - 2.f * b);
    case Blend::LinearLight: return clamp01(a + 2.f * b - (byte ? 256.f / 255.f : 1.f));
    case Blend::PinLight: return b < .5f ? std::min(a, 2.f * b) : std::max(a, 2.f * b - 1.f);
    case Blend::HardMix: return a + b >= (b < 128.f / 255.f ? 254.5f : 255.5f) / 255.f ? 1.f : 0.f;
    case Blend::Difference: return std::fabs(a - b);
    case Blend::Exclusion: return a + b - 2.f * a * b;
    case Blend::Subtract: return std::max(a - b, 0.f);
    case Blend::Divide: return a <= 0.f ? 0.f : b <= 0.f ? 1.f : clamp01(a / b);
    default: return b;
    }
}
}  // namespace blendmath

// The blended colour of a layer value (top) over a backdrop value (under).
inline void blendColour(Blend mode, const float *under, const float *top, float *out, bool byte = true) {
    using namespace blendmath;
    switch (mode) {
    case Blend::DarkerColor: { const float *c = luma(top) < luma(under) ? top : under; out[0] = c[0]; out[1] = c[1]; out[2] = c[2]; return; }
    case Blend::LighterColor: { const float *c = luma(top) > luma(under) ? top : under; out[0] = c[0]; out[1] = c[1]; out[2] = c[2]; return; }
    case Blend::Hue: { float t[3]; setSat(top, sat(under), t); setLum(t, luma(under), out); return; }
    case Blend::Saturation: { float t[3]; setSat(under, sat(top), t); setLum(t, luma(under), out); return; }
    case Blend::Color: setLum(top, luma(under), out); return;
    case Blend::Luminosity: setLum(under, luma(top), out); return;
    default: for (int c = 0; c < 3; ++c) out[c] = channel(mode, under[c], top[c], byte); return;
    }
}

namespace blendkeys {
struct Entry { const char *key; Blend mode; };
inline const Entry table[] = {
        {"norm", Blend::Normal}, {"diss", Blend::Dissolve}, {"dark", Blend::Darken}, {"mul ", Blend::Multiply},
        {"idiv", Blend::ColorBurn}, {"lbrn", Blend::LinearBurn}, {"dkCl", Blend::DarkerColor}, {"lite", Blend::Lighten},
        {"scrn", Blend::Screen}, {"div ", Blend::ColorDodge}, {"lddg", Blend::LinearDodge}, {"lgCl", Blend::LighterColor},
        {"over", Blend::Overlay}, {"sLit", Blend::SoftLight}, {"hLit", Blend::HardLight}, {"vLit", Blend::VividLight},
        {"lLit", Blend::LinearLight}, {"pLit", Blend::PinLight}, {"hMix", Blend::HardMix}, {"diff", Blend::Difference},
        {"smud", Blend::Exclusion}, {"fsub", Blend::Subtract}, {"fdiv", Blend::Divide}, {"hue ", Blend::Hue},
        {"sat ", Blend::Saturation}, {"colr", Blend::Color}, {"lum ", Blend::Luminosity}};
}  // namespace blendkeys

// the reference editor’s stored key, or Normal for one we do not know.
inline Blend blendFromKey(const char *key, bool *known = nullptr) {
    for (const auto &entry : blendkeys::table) {
        if (key[0] == entry.key[0] && key[1] == entry.key[1] && key[2] == entry.key[2] && key[3] == entry.key[3]) {
            if (known) *known = true;
            return entry.mode;
        }
    }
    if (known) *known = false;
    return Blend::Normal;
}

// The key PSD stores for a mode.
inline const char *keyFromBlend(Blend mode) {
    for (const auto &entry : blendkeys::table)
        if (entry.mode == mode) return entry.key;
    return "norm";
}

}  // namespace oma::core
