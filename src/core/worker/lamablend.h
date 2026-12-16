#pragma once
#include "../api/fillprotocol.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace oma::inference {

// LaMa predicts a little beyond the hole, where we also have real
// background samples. Estimate small colour offsets in this overlap and
// diffuse them inward. Work in the model's bounded display space, before
// the inverse highlight transform. Never write into known pixels.
inline void matchLamaBoundary(int width, int height, const float *rgba, const float *encoded,
                              const float *blind, float *prediction) {
    constexpr int side = OMA_LAMA_SIDE, plane = side * side;
    std::vector<std::array<float, 3>> offset(plane);
    std::vector<int> holes;
    bool overlap = false;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int i = y * side + x;
            if (rgba[4 * (y * width + x) + 3] == 0) {
                holes.push_back(i);
                continue;
            }
            if (!blind[i]) continue;
            // A large disagreement usually indicates structure crossing
            // the boundary. Do not smear that colour along the repair.
            float peak = 0;
            for (int c = 0; c < 3; ++c) {
                const int p = i + c * plane;
                offset[i][c] = 255.f * encoded[p] - prediction[p];
                peak = std::max(peak, std::abs(offset[i][c]));
            }
            if (peak >= 24.f || !std::isfinite(offset[i][0] + offset[i][1] + offset[i][2])) {
                offset[i] = {};
                continue;
            }
            const float weight = std::min((24.f - peak) / 16.f, 1.f);
            for (float &v : offset[i]) v *= weight;
            overlap = true;
        }
    }
    if (!overlap) return;
    // A damped four-neighbour solve. Alternate sweep directions to keep
    // the transition local and avoid a directional bias at the photo edge.
    for (int pass = 0; pass < 24; ++pass) {
        for (std::size_t n = 0; n < holes.size(); ++n) {
            const int i = holes[pass & 1 ? holes.size() - 1 - n : n];
            const int x = i % side, y = i / side;
            const auto &left = offset[x ? i - 1 : i];
            const auto &right = offset[x + 1 < width ? i + 1 : i];
            const auto &top = offset[y ? i - side : i];
            const auto &bottom = offset[y + 1 < height ? i + side : i];
            for (int c = 0; c < 3; ++c)
                offset[i][c] = .245f * (left[c] + right[c] + top[c] + bottom[c]);
        }
    }
    for (int i : holes)
        for (int c = 0; c < 3; ++c)
            prediction[i + c * plane] += offset[i][c];
}
} // namespace oma::inference
