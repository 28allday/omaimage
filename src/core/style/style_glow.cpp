// Noise and Jitter use the same canvas field as the shadow effects.
#include <algorithm>
#include <cmath>

#include "style_internal.h"

namespace oma::core::style {

// A glow takes Noise only where its coverage before Range rounds to a level or more.
static constexpr float kNoiseFloor = 0.5f / 255;
// An Inner Glow's halfway levels go up when reading the averaged gradient, an Outer Glow's down.
static constexpr float kTie = 2e-4f;

static inline float gradientPosition(float c) { return 1.f - c * (255.f / 256); }

static void gammaToDocument(float *c, bool documentLinear) {
    if (!documentLinear) return;
    for (int i = 0; i < 3; ++i) c[i] = toDocument(c[i], true);
}

void drawInnerGlow(const Shape &shape, const GlowSpec &spec, std::vector<EffectImage> &out) {
    // Whole pixels of choke, rounded half up, the rest of Size the ramp or blur; a Softer blur of
    // half-width 1 is drawn as 2.
    const double g = std::max(spec.grow, 0.0), size = g + std::max(spec.radius, 0.0);
    const double grow = std::min(std::floor(g + 0.5 + 1e-6), size);
    double radius = size - grow;
    if (spec.technique != 1 && radius > 0) radius = std::max(radius, 2.0);
    const int m = int(std::ceil(grow)) + int(std::ceil(radius)) + 3;
    const double range = clampd(spec.range, 0.01, 1.0);
    Plane plane = shapePlane(shape, m);
    std::vector<float> tmp(plane.size());
    const int w = plane.w, h = plane.h;
    // Choke: the shape eroded along the distance, a pixel's coverage the part of it more than the
    // choke in; either technique then works from that.
    if (grow > 0) {
        glowChamfer(plane.v.data(), tmp.data(), w, h, float(grow + 2));
        for (std::size_t i = 0; i < plane.size(); ++i) plane.v[i] = float(clampd(tmp[i] - grow, 0, 1));
    }
    if (spec.technique == 1) glowChamfer(plane.v.data(), tmp.data(), w, h, float(radius + 2));
    else if (radius > 0) triangleBlur(plane.v, tmp, w, h, radius);

    std::unique_ptr<GlowGradient> gradient;
    if (spec.gradient) gradient = std::make_unique<GlowGradient>(*spec.gradient, radius, range);
    const float noise = noiseAmount(spec.noise), jitter = noiseAmount(spec.jitter);
    std::vector<float> rgba;
    Plane coverage;
    if (gradient) rgba.assign(std::size_t(shape.w) * shape.h * 4, 0.f);
    else coverage = Plane(shape.x, shape.y, shape.w, shape.h);
    for (int y = 0; y < shape.h; ++y) {
        const int iy = shape.y + y;
        const uint32_t row = noiseRow(iy);
        for (int x = 0; x < shape.w; ++x) {
            const int ix = shape.x + x;
            const float ap = clampf(shape.alpha[std::size_t(y) * shape.w + x], 0.f, 1.f);
            if (ap <= 0.f) continue;
            const std::size_t i = std::size_t(y + m) * w + x + m;
            const double glow = spec.technique == 1 ? 0.5 * (radius + 1 - tmp[i]) / ((radius + 1) * range) : (1.0 - plane.v[i]) / range;
            float v = spec.contour.at(float(clampd(glow, 0, 1)));
            if (spec.source == 1) v = 1.f - v;
            const int s = noise > 0 || jitter > 0 ? noiseAt(row, ix) : 0;
            // The coverage the Noise needs: the glow before Range (Edge), or after the contour (Center).
            const float cover = spec.source == 1 ? v : float(std::max(glow * range, 0.0));
            float colour[3] = {spec.colour[0], spec.colour[1], spec.colour[2]};
            if (gradient) {
                const float at = jitter > 0 ? clampf(v + jitter * s, 0.f, 1.f) : v;
                const float a = gradient->at(spec.source == 1 ? 1.f - at : gradientPosition(at), kTie, colour);
                gammaToDocument(colour, spec.documentLinear);
                if (!gradient->plain) v = a;
            }
            // On the glow's coverage, after the contour and Center and before the opacity, where it
            // has a level of coverage; a gradient glow, which covers the whole shape, everywhere.
            if (noise > 0 && (cover >= kNoiseFloor || (gradient && !gradient->plain))) v = clampf(v + noise * s, 0.f, 1.f);
            v *= float(clampd(spec.opacity, 0, 1));
            if (gradient) {
                float *o = rgba.data() + (std::size_t(y) * shape.w + x) * 4;
                o[0] = colour[0];
                o[1] = colour[1];
                o[2] = colour[2];
                o[3] = v * ap;
            } else {
                coverage.v[std::size_t(y) * shape.w + x] = v * ap;
            }
        }
    }
    EffectImage image = gradient ? imageFromPixels(shape.x, shape.y, shape.w, shape.h, rgba.data(), spec.blend, 1.f, false)
                                 : imageFromCoverage(coverage, spec.colour, spec.blend, 1.f, false);
    if (!isEmpty(image)) out.push_back(std::move(image));
}

void drawOuterGlow(const Shape &shape, const GlowSpec &spec, double fill, std::vector<EffectImage> &out) {
    const double g = std::max(spec.grow, 0.0), r = std::max(spec.radius, 0.0);
    const double grow = std::min(std::floor(g + 0.5 + 1e-6), g + r);
    double radius = g + r - grow;
    if (spec.technique != 1 && radius > 0) radius = std::max(radius, 2.0);
    const int m = int(std::ceil(grow)) + int(std::ceil(radius)) + 3;
    const double range = clampd(spec.range, 0.01, 1.0);
    Plane plane = shapePlane(shape, m);
    std::vector<float> tmp(plane.size());
    const int w = plane.w, h = plane.h;
    const std::size_t n = plane.size();
    // Spread: the shape grown along the Inner Glow's distance, out from every pixel with any
    // coverage, each seeded at one minus its alpha.
    if (grow > 0) {
        for (float &v : plane.v) v = 1.f - v;
        glowChamfer(plane.v.data(), tmp.data(), w, h, float(grow + 2));
        for (std::size_t i = 0; i < n; ++i) plane.v[i] = float(clampd(grow + 1 - tmp[i], 0, 1));
    }
    if (spec.technique == 1) {
        for (float &v : plane.v) v = 1.f - v;
        glowChamfer(plane.v.data(), tmp.data(), w, h, float(radius + 2));
        for (std::size_t i = 0; i < n; ++i) plane.v[i] = float(0.5 * (radius + 1 - tmp[i]) / ((radius + 1) * range));
    } else {
        if (radius > 0) triangleBlur(plane.v, tmp, w, h, radius);
        for (float &v : plane.v) v = float(v / range);
    }
    std::unique_ptr<GlowGradient> gradient;
    if (spec.gradient) gradient = std::make_unique<GlowGradient>(*spec.gradient, radius, range);
    const float noise = noiseAmount(spec.noise), jitter = noiseAmount(spec.jitter);
    const float opacity = float(clampd(spec.opacity, 0, 1));
    std::vector<float> rgba;
    Plane coverage;
    if (gradient) rgba.assign(n * 4, 0.f);
    else coverage = Plane(plane.x, plane.y, w, h);
    for (int y = 0; y < h; ++y) {
        const int iy = plane.y + y;
        const uint32_t row = noiseRow(iy);
        for (int x = 0; x < w; ++x) {
            const int ix = plane.x + x;
            const std::size_t i = std::size_t(y) * w + x;
            const float raw = plane.v[i];
            const int s = noise > 0 || jitter > 0 ? noiseAt(row, ix) : 0;
            const bool noisy = noise > 0 && raw * float(range) >= kNoiseFloor;
            // A contour that starts high fades out where the blur thins: capped at 8 x the value.
            const float v = clampf(raw, 0.f, 1.f);
            const float contour = spec.contour.at(v);
            float glow = std::min(contour, 8 * v) * opacity;
            float colour[3] = {spec.colour[0], spec.colour[1], spec.colour[2]};
            if (gradient) {
                // Colour and opacity of the gradient at one minus the glow. The alpha is the smaller
                // of that opacity and the coverage, the glow before Range over 0.12, except that a
                // gradient clear before its end takes its opacity alone.
                const float a = gradient->at(gradientPosition(jitter > 0 ? clampf(contour + jitter * s, 0.f, 1.f) : contour), 0.f, colour);
                gammaToDocument(colour, spec.documentLinear);
                const float cover = std::min(1.f, std::max(raw, 0.f) * float(range) / 0.12f);
                const float grain = noisy && gradient->reachAt(contour, jitter * s) > 0 ? noise * s : 0.f;
                if (!gradient->plain) glow = (gradient->clearTail ? clampf(a + grain, 0.f, 1.f) : std::min(clampf(a + grain, 0.f, 1.f), cover)) * opacity;
                else if (noisy) glow = std::min(clampf(std::min(contour, 8 * v) + noise * s, 0.f, 1.f), cover) * opacity;
            } else if (noisy) {
                const float cover = std::min(1.f, std::max(raw, 0.f) * float(range) / 0.12f);
                glow = std::min(clampf(std::min(contour, 8 * v) + noise * s, 0.f, 1.f), cover) * opacity;
            }
            // Concealed by the shape at any Fill: source-over supplies the rest of the cut.
            glow *= concealment(shape.at(ix, iy), fill);
            if (gradient) {
                float *o = rgba.data() + i * 4;
                o[0] = colour[0];
                o[1] = colour[1];
                o[2] = colour[2];
                o[3] = glow;
            } else {
                coverage.v[i] = glow;
            }
        }
    }
    EffectImage image = gradient ? imageFromPixels(plane.x, plane.y, w, h, rgba.data(), spec.blend, 1.f, true)
                                 : imageFromCoverage(coverage, spec.colour, spec.blend, 1.f, true);
    image.concealedByShape = true;
    image.hdrAddition = spec.documentLinear && spec.blend == Blend::LinearDodge;
    if (!isEmpty(image)) out.push_back(std::move(image));
}

// The alpha blurred by a triangle of half-width Size, taken through the contour at two whole-pixel
// points Distance either side of the pixel along Angle; the satin is the difference of the two.
void drawSatin(const Shape &shape, const SatinSpec &spec, std::vector<EffectImage> &out) {
    const double blur = spec.size > 0 ? std::max(spec.size, 2.0) : 0.0;
    const int m = int(std::ceil(spec.distance)) + int(std::ceil(blur)) + 3;
    const double theta = spec.angle * 3.14159265358979323846 / 180.0;
    // Halves away from zero; the nudge keeps ties such as 3 x cos 120 on the side PSD takes.
    const auto offset = [](double v) { return int(std::round(v + (v > 0 ? 1e-9 : -1e-9))); };
    const int dx = offset(std::cos(theta) * spec.distance), dy = offset(-std::sin(theta) * spec.distance);
    Plane plane = shapePlane(shape, m);
    const int w = plane.w, h = plane.h;
    if (blur > 0) {
        std::vector<float> tmp;
        triangleBlur(plane.v, tmp, w, h, blur);
    }
    const auto sample = [&](int x, int y) { return plane.v[std::size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]; };
    Plane coverage(shape.x, shape.y, shape.w, shape.h);
    for (int y = 0; y < shape.h; ++y)
        for (int x = 0; x < shape.w; ++x) {
            const float ap = clampf(shape.alpha[std::size_t(y) * shape.w + x], 0.f, 1.f);
            if (ap <= 0.f) continue;
            const int sx = x + m, sy = y + m;
            float f = std::fabs(spec.contour.at(sample(sx - dx, sy - dy)) - spec.contour.at(sample(sx + dx, sy + dy)));
            if (spec.invert) f = 1.f - f;
            coverage.v[std::size_t(y) * shape.w + x] = f * ap;
        }
    EffectImage image = imageFromCoverage(coverage, spec.colour, spec.blend, float(clampd(spec.opacity, 0, 1)), false);
    if (!isEmpty(image)) out.push_back(std::move(image));
}

}  // namespace oma::core::style
