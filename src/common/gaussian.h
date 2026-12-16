#pragma once

#include "parallel.h"
#include <cmath>
#include <utility>

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#endif

namespace oma::gaussian {

inline int radius(double deviation) { return deviation <= 1e-6 ? 0 : 3 * int(std::ceil(deviation)); }

inline void premultiply(float *rgba, std::size_t components) {
    for (std::size_t i = 0; i < components; i += 4)
        for (int c = 0; c < 3; ++c) rgba[i + c] *= rgba[i + 3];
}

inline void unpremultiply(float *rgba, std::size_t components) {
    for (std::size_t i = 0; i < components; i += 4)
        for (int c = 0; c < 3; ++c) rgba[i + c] = rgba[i + 3] > 0.f ? rgba[i + c] / rgba[i + 3] : 0.f;
}

// One axis of a sampled Gaussian: weights over -reach..reach, summing to one.
inline std::vector<double> weights(double deviation, int reach) {
    std::vector<double> w(std::size_t(2 * reach + 1));
    double sum = 0;
    for (int k = -reach; k <= reach; ++k) sum += w[std::size_t(k + reach)] = std::exp(-double(k) * k / (2 * deviation * deviation));
    for (double &v : w) v /= sum;
    return w;
}

// Rows contain RGBA components, so count is a multiple of four.
inline void scalarRow(float *row, int count, const float *const *taps,
                      const double *weights, std::size_t tapCount) {
    constexpr int block = 64;
    for (int i = 0; i < count; i += block) {
        const int n = std::min(block, count - i);
        double sums[block]{};
        for (std::size_t k = 0; k < tapCount; ++k) {
            if (!taps[k]) continue;
            const float *p = taps[k] + i;
            for (int c = 0; c < n; ++c) sums[c] += weights[k] * p[c];
        }
        std::copy_n(sums, n, row + i);
    }
}
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
// Keep each double multiply and add separate, in the scalar tap order.
// Contracting them into FMA would change rounding and saved pixel values.
__attribute__((target("avx2,no-fma")))
inline void vectorRow(float *row, int count, const float *const *taps,
                      const double *weights, std::size_t tapCount) {
    constexpr int block = 64;
    for (int i = 0; i < count; i += block) {
        const int n = std::min(block, count - i);
        double sums[block]{};
        for (std::size_t k = 0; k < tapCount; ++k) {
            if (!taps[k]) continue;
            const float *p = taps[k] + i;
            const __m256d weight = _mm256_set1_pd(weights[k]);
            for (int c = 0; c < n; c += 4) {
                const __m256d values = _mm256_cvtps_pd(_mm_loadu_ps(p + c));
                const __m256d sum = _mm256_add_pd(_mm256_loadu_pd(sums + c), _mm256_mul_pd(weight, values));
                _mm256_storeu_pd(sums + c, sum);
            }
        }
        for (int c = 0; c < n; c += 4)
            _mm_storeu_ps(row + i + c, _mm256_cvtpd_ps(_mm256_loadu_pd(sums + c)));
    }
}
#endif
using ConvolveRow = void (*)(float *, int, const float *const *, const double *, std::size_t);
inline ConvolveRow convolveRow() {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    // The portable implementation remains available on every architecture.
    static const ConvolveRow selected = __builtin_cpu_supports("avx2") ? vectorRow : scalarRow;
    return selected;
#else
    return scalarRow;
#endif
}

enum class AlphaMode { Premultiplied, Straight };

// Read the source directly into the padded scanline used by the horizontal taps.
template<class Read>
inline void horizontalRow(float *dest, int width, const std::vector<double> &kernel,
                          bool clip, AlphaMode alpha, ConvolveRow convolve, Read read) {
    const int reach = int(kernel.size() / 2);
    const int margin = clip ? 0 : reach;
    const int pad = reach + margin;
    std::vector<float> padded(std::size_t(width + 2 * pad) * 4);
    float *row = padded.data() + std::size_t(pad) * 4;
    read(row);
    if (alpha == AlphaMode::Straight) premultiply(row, std::size_t(width) * 4);
    if (clip) for (int x = 0; x < pad; ++x) {
        std::copy_n(row, 4, padded.data() + x * 4);
        std::copy_n(row + (width - 1) * 4, 4, padded.data() + (pad + width + x) * 4);
    }
    std::vector<const float *> taps(kernel.size());
    for (std::size_t k = 0; k < taps.size(); ++k) taps[k] = padded.data() + k * 4;
    convolve(dest, (width + 2 * margin) * 4, taps.data(), kernel.data(), taps.size());
}

inline void verticalTaps(std::vector<const float *> &taps, const float *first, std::size_t stride,
                         int height, int centre, bool clip) {
    const int reach = int(taps.size() / 2);
    for (int k = -reach; k <= reach; ++k) {
        int y = centre + k;
        if (clip) y = std::clamp(y, 0, height - 1);
        taps[k + reach] = y >= 0 && y < height ? first + std::size_t(y) * stride : nullptr;
    }
}

// The straight-alpha path converts each input row before horizontal filtering
// and each result row after vertical filtering. Return the margin added on each side of this axis.
// The editor and its device calibration must time the same CPU implementation.
inline int axis(std::vector<float> &rgba, int width, int height, double deviation, bool vertical, bool clip,
                const std::atomic_bool *cancel = nullptr, AlphaMode alpha = AlphaMode::Premultiplied) {
    const int reach = radius(deviation);
    if (!reach) return 0;
    const auto w = weights(deviation, reach);
    const int margin = clip ? 0 : reach;
    const int outWidth = width + (vertical ? 0 : 2 * margin);
    const int outHeight = height + (vertical ? 2 * margin : 0);
    std::vector<float> dest(std::size_t(outWidth) * outHeight * 4);
    if (width == 0 || height == 0) {
        rgba.swap(dest);
        return margin;
    }
    const auto convolve = convolveRow();
    eachRow(outHeight, [&](int y) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return;
        float *row = dest.data() + std::size_t(y) * outWidth * 4;
        if (!vertical) {
            horizontalRow(row, width, w, clip, alpha, convolve, [&](float *input) {
                std::copy_n(rgba.data() + std::size_t(y) * width * 4, std::size_t(width) * 4, input);
            });
            return;
        }
        std::vector<const float *> taps(w.size());
        verticalTaps(taps, rgba.data(), std::size_t(width) * 4, height, y - margin, clip);
        convolve(row, outWidth * 4, taps.data(), w.data(), taps.size());
        if (alpha == AlphaMode::Straight) unpremultiply(row, std::size_t(outWidth) * 4);
    }, std::size_t(outWidth) * outHeight * w.size() >= 65536);
    rgba = std::move(dest);
    return margin;
}

// An identity axis has no row pass, but straight pixels still need both
// conversions, including transparent pixels with nonzero hidden colour.
inline std::pair<int, int> blurStraight(std::vector<float> &rgba, int width, int height,
                                        double sigmaX, double sigmaY, bool clip,
                                        const std::atomic_bool *cancel = nullptr) {
    if (!radius(sigmaX)) premultiply(rgba.data(), rgba.size());
    const int mx = axis(rgba, width, height, sigmaX, false, clip, cancel, AlphaMode::Straight);
    if (cancel && cancel->load(std::memory_order_relaxed)) return {mx, 0};
    const int my = axis(rgba, width + 2 * mx, height, sigmaY, true, clip, cancel, AlphaMode::Straight);
    if (!radius(sigmaY)) unpremultiply(rgba.data(), rgba.size());
    return {mx, my};
}

}  // namespace oma::gaussian
