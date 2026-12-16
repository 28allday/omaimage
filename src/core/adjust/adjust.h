// What the adjustment kinds share. Every kernel works on the document's encoded values and is
// built once from its record, so apply() only reads and any number of threads can share it.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "../adjustment.h"

namespace oma::psd { struct Descriptor; }

namespace oma::core::adjust {

inline uint16_t be16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }
inline int16_t be16s(const uint8_t *p) { return int16_t(be16(p)); }
inline uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// Clamps to 0..1. NaN becomes 0.
inline float unit(float v) { return v > 0.f ? (v < 1.f ? v : 1.f) : 0.f; }
template <class T> inline T clampTo(T v, T low, T high) { return v > high ? high : (v < low ? low : v); }

// The stored integer code of a value: 8-bit, or the reference editor’s 15-bit code for a 16-bit sample
// (floor(v16 * 32768 / 65535), as it reads the file).
inline int storedCode(float v, bool bytes) {
    const float x = unit(v);
    if (bytes) return int(std::floor(x * 255.0f + 0.5f));
    return int(int64_t(std::floor(x * 65535.0f + 0.5f)) * 32768 / 65535);
}

// The sRGB curve used by the adjustment models.
inline float srgbEncode(float v) { return v > 0.0031308f ? 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f : 12.92f * v; }
inline float srgbDecode(float v) { return v > 0.04045f ? std::pow((v + 0.055f) / 1.055f, 2.4f) : v / 12.92f; }

// An adjustment from a kernel that rewrites one pixel's three colour values.
template <class Kernel> class PixelAdjustment final : public Adjustment {
public:
    explicit PixelAdjustment(Kernel kernel) : m_kernel(std::move(kernel)) {}
    void apply(float *rgba, std::size_t pixels) const override {
        for (std::size_t i = 0; i < pixels; ++i) m_kernel(rgba + i * 4);
    }
private:
    Kernel m_kernel;
};

template <class Kernel> AdjustmentPtr make(Kernel kernel) { return std::make_shared<const PixelAdjustment<Kernel>>(std::move(kernel)); }

// Leaves the pixels alone: a record PSD keeps but no model draws.
AdjustmentPtr neutral();

// Each returns null when its record is damaged.
AdjustmentPtr makeLevels(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeCurves(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeBrightnessContrast(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
// Legacy Brightness/Contrast scaling about pivot (0..255) instead of 128.
AdjustmentPtr makeLegacyBrightnessContrast(double brightness, double contrast, double pivot);
AdjustmentPtr makeColorBalance(const uint8_t *data, std::size_t size);
AdjustmentPtr makeInvert();
AdjustmentPtr makePosterize(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeThreshold(const uint8_t *data, std::size_t size, const AdjustmentContext &context);

AdjustmentPtr makeHueSaturation(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeSelectiveColor(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeChannelMixer(const uint8_t *data, std::size_t size);
AdjustmentPtr makePhotoFilter(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeExposure(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeBlackWhite(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
// From the descriptor itself, as a Smart Filter's Fltr holds it (smartFilter: its own 8-bit tint rounding).
AdjustmentPtr makeBlackWhite(const oma::psd::Descriptor &descriptor, const AdjustmentContext &context, bool smartFilter);

AdjustmentPtr makeGradientMap(const uint8_t *data, std::size_t size);
AdjustmentPtr makeColorLookup(const uint8_t *data, std::size_t size, const AdjustmentContext &context);
AdjustmentPtr makeVibrance(const uint8_t *data, std::size_t size);

}  // namespace oma::core::adjust
