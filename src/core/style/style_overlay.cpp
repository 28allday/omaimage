// Color, Gradient and Pattern Overlay: the effect's colour over the layer's own coverage.
#include <algorithm>
#include <cmath>

#include "style_internal.h"

namespace oma::core::style {

void drawColourOverlay(const Shape &shape, const float rgb[3], double opacity, Blend blend, std::vector<EffectImage> &out) {
    Plane coverage(shape.x, shape.y, shape.w, shape.h);
    for (std::size_t i = 0; i < coverage.size(); ++i) coverage.v[i] = clampf(shape.alpha[i], 0.f, 1.f);
    EffectImage image = imageFromCoverage(coverage, rgb, blend, float(clampd(opacity, 0, 1)), false);
    if (!isEmpty(image)) out.push_back(std::move(image));
}

void drawGradientOverlay(const Shape &shape, const GradientFill &fill, bool documentLinear, double opacity, Blend blend, std::vector<EffectImage> &out) {
    std::vector<float> rgba(std::size_t(shape.w) * shape.h * 4);
    for (int y = 0; y < shape.h; ++y)
        for (int x = 0; x < shape.w; ++x) {
            float *o = rgba.data() + (std::size_t(y) * shape.w + x) * 4;
            const float a = clampf(shape.alpha[std::size_t(y) * shape.w + x], 0.f, 1.f);
            if (a <= 0.f) {
                o[0] = o[1] = o[2] = o[3] = 0.f;
                continue;
            }
            float colour[4];
            fill.at(x + 0.5, y + 0.5, colour);
            for (int c = 0; c < 3; ++c) o[c] = toDocument(colour[c], documentLinear);
            o[3] = a * colour[3];
        }
    EffectImage image = imageFromPixels(shape.x, shape.y, shape.w, shape.h, rgba.data(), blend, float(clampd(opacity, 0, 1)), false);
    if (!isEmpty(image)) out.push_back(std::move(image));
}

void drawPatternOverlay(const Shape &shape, const PatternSpec &spec, std::vector<EffectImage> &out) {
    if (!spec.tile || spec.tile->w <= 0 || spec.tile->h <= 0) return;
    const PatternTile &tile = *spec.tile;
    const double s = clampd(spec.scale, spec.minScale, spec.maxScale) / 100.0;
    // Scaled down, each pixel averages the tile under it: n by n samples across its footprint.
    const int n = s < 1.0 ? std::min(int(std::ceil(1.0 / s)), 16) : 1;
    const double ca = std::cos(spec.angle * 3.14159265358979323846 / 180), sa = std::sin(spec.angle * 3.14159265358979323846 / 180);
    const int pw = tile.w, ph = tile.h;
    std::vector<float> rgba(std::size_t(shape.w) * shape.h * 4);
    for (int y = 0; y < shape.h; ++y)
        for (int x = 0; x < shape.w; ++x) {
            float *o = rgba.data() + (std::size_t(y) * shape.w + x) * 4;
            const float a = clampf(shape.alpha[std::size_t(y) * shape.w + x], 0.f, 1.f);
            if (a <= 0.f) {
                o[0] = o[1] = o[2] = o[3] = 0.f;
                continue;
            }
            double sum[4] = {0, 0, 0, 0};
            for (int sy = 0; sy < n; ++sy)
                for (int sx = 0; sx < n; ++sx) {
                    const double gx = shape.x + x + (n > 1 ? (sx + .5) / n - .5 : 0) - spec.phaseX;
                    const double gy = shape.y + y + (n > 1 ? (sy + .5) / n - .5 : 0) - spec.phaseY;
                    const double tx = (ca * gx - sa * gy) / s, ty = (sa * gx + ca * gy) / s;
                    const double u = std::floor(tx), v = std::floor(ty);
                    const int pu = int(std::fmod(std::fmod(u, pw) + pw, pw)), pv = int(std::fmod(std::fmod(v, ph) + ph, ph));
                    const double fx = tx - u, fy = ty - v;
                    const float *p = tile.rgba.data() + (std::size_t(pv) * pw + pu) * 4;
                    const float *right = tile.rgba.data() + (std::size_t(pv) * pw + (pu + 1) % pw) * 4;
                    const float *below = tile.rgba.data() + (std::size_t((pv + 1) % ph) * pw + pu) * 4;
                    const float *diagonal = tile.rgba.data() + (std::size_t((pv + 1) % ph) * pw + (pu + 1) % pw) * 4;
                    double value[4];
                    for (int c = 0; c < 4; ++c) value[c] = (1 - fy) * ((1 - fx) * p[c] + fx * right[c]) + fy * ((1 - fx) * below[c] + fx * diagonal[c]);
                    // Colour averages weighted by its coverage.
                    for (int c = 0; c < 3; ++c) sum[c] += value[c] * value[3];
                    sum[3] += value[3];
                }
            for (int c = 0; c < 3; ++c) o[c] = sum[3] > 0 ? float(sum[c] / sum[3]) : 0.f;
            o[3] = float(sum[3] / (n * n)) * a;
        }
    EffectImage image = imageFromPixels(shape.x, shape.y, shape.w, shape.h, rgba.data(), spec.blend, float(clampd(spec.opacity, 0, 1)), false);
    if (!isEmpty(image)) out.push_back(std::move(image));
}

}  // namespace oma::core::style
