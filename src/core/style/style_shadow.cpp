// Drop Shadow and Inner Shadow.
#include <algorithm>
#include <cfloat>
#include <cmath>

#include "style_internal.h"
#include "../psd/psd-shadow-byte.h"

namespace oma::core::style {

// Offsets round in single precision, as the settings are stored: cos(120) x 5 lands just below 2.5
// in double precision and at exactly 2.5 in single.
static int roundedOffset(double v) { return int(std::lroundf(float(v))); }

// ---- Exact 8-bit shadow blur -------------------------------------------------------------

// Integer sizes in an 8-bit document: keep both triangle numerators exact, then round once, after
// both axes. Rounding each pass gives different edge pixels. O(w h), including wide radii.
static void byteShadowBlur(std::vector<uint8_t> &plane, int width, int height, unsigned radius) {
    if (!radius) return;
    std::vector<uint64_t> scratch(plane.size());
    oma_psd_shadow_byte_blur(plane.data(), plane.data(), width, height, radius, scratch.data());
}

// ---- Drop Shadow -------------------------------------------------------------------------

// The shadow is the Outer Glow's surface at Range 100%, cast from the shape moved by the offset:
// the spread grows it along the chamfer in whole pixels, the rest of Size blurs it.
Plane dropShadowCoverage(const Shape &shape, const ShadowSpec &spec, bool byteArithmetic) {
    const double g = std::max(spec.grow, 0.0), r = std::max(spec.radius, 0.0);
    const double grow = std::min(std::floor(g + 0.5 + 1e-6), g + r);
    double radius = g + r - grow;
    if (radius > 0) radius = std::max(radius, 2.0);
    const int m = int(std::ceil(grow)) + int(std::ceil(radius)) + 3;
    const int ox = roundedOffset(spec.offsetX), oy = roundedOffset(spec.offsetY);
    Plane plane = shapePlane(shape, m);
    std::vector<float> tmp;
    const int w = plane.w, h = plane.h;
    const std::size_t n = plane.size();
    // A contour other than Linear keeps the continuous rule, unless Noise applies it afterwards.
    const bool byteShadow = byteArithmetic && spec.grow <= 0 && spec.radius >= 0 && spec.radius <= 1000 &&
                            spec.radius == std::floor(spec.radius) && (spec.contour.linear() || spec.noise > 0);
    const float opacity = float(clampd(spec.opacity, 0, 1));
    const bool plainByte = byteShadow && spec.contour.linear() && spec.noise <= 0;
    if (byteShadow) {
        std::vector<uint8_t> bytes(n);
        for (std::size_t i = 0; i < n; ++i) bytes[i] = uint8_t(std::floor(plane.v[i] * 255 + .5f));
        byteShadowBlur(bytes, w, h, unsigned(radius));
        for (std::size_t i = 0; i < n; ++i) plane.v[i] = bytes[i] / 255.f;
    } else {
        tmp.resize(n);
        if (grow > 0) {
            for (float &v : plane.v) v = 1.f - v;
            glowChamfer(plane.v.data(), tmp.data(), w, h, float(grow + 2));
            for (std::size_t i = 0; i < n; ++i) plane.v[i] = float(clampd(grow + 1 - tmp[i], 0, 1));
        }
        if (radius > 0) triangleBlur(plane.v, tmp, w, h, radius);
    }
    const float amount = noiseAmount(spec.noise);
    const unsigned opacityByte = unsigned(std::floor(clampd(spec.opacity, 0, 1) * 255 + .5));
    plane.x += ox;
    plane.y += oy;
    for (int y = 0; y < h; ++y) {
        const uint32_t row = noiseRow(plane.y + y);
        float *line = plane.v.data() + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            const float v = clampf(line[x], 0.f, 1.f);
            if (plainByte) {
                const unsigned level = unsigned(std::floor(v * 255 + .5f));
                line[x] = float((level * opacityByte + 127) / 255) / 255.f;
                continue;
            }
            float a = std::min(spec.contour.at(v), 8 * v);
            // Noise goes on after the contour and before the opacity, held to v / 0.12.
            if (amount > 0) a = v > 0 ? std::min(clampf(a + amount * noiseAt(row, plane.x + x), 0.f, 1.f), v / 0.12f) : 0.f;
            line[x] = a * opacity;
        }
    }
    return plane;
}

// Layer Knocks Out Drop Shadow cuts the source coverage once: the rest is what the layer's
// content supplies going over it at Fill. A stroke's band knocks the shadow out as the layer does,
// compensated by the paint it puts down, so an opaque stroke's soft rim keeps the shadow under it.
void cutShadow(Plane &coverage, const Shape &shape, double fill, const StrokeMask *stroke) {
    for (int y = coverage.y; y < coverage.y + coverage.h; ++y) {
        float *line = coverage.row(y);
        for (int x = coverage.x; x < coverage.x + coverage.w; ++x) {
            float &v = line[x - coverage.x];
            if (v <= 0.f) continue;
            const double a = shape.at(x, y);
            double k = 0, p = 0;
            if (stroke && stroke->present() && x >= stroke->band.x && y >= stroke->band.y &&
                x < stroke->band.x + stroke->band.w && y < stroke->band.y + stroke->band.h) {
                k = clampd(stroke->band.at(x, y), 0, 1);
                p = clampd(stroke->paint.at(x, y), 0, 1);
            }
            const double cover = 1 - (1 - a) * (1 - k), denominator = (1 - fill * a) * (1 - p);
            v *= denominator > 0 ? float(clampd((1 - cover) / denominator, 0, 1)) : 0.f;
        }
    }
}

// Repeated Normal shadows stack on the gamma values, the top of the list over the next, and are
// knocked out once. With any in another mode, each blends onto what lies beneath in its own mode,
// the bottom first, each cut by itself.
void drawDropShadows(const Shape &shape, const std::vector<ShadowSpec> &shadows, double fill, bool byteArithmetic, const StrokeMask *stroke, std::vector<EffectImage> &out) {
    bool folded = shadows.size() > 1;
    for (const ShadowSpec &shadow : shadows) if (shadow.blend != Blend::Normal) folded = false;
    if (!folded) {
        for (auto it = shadows.rbegin(); it != shadows.rend(); ++it) {
            Plane coverage = dropShadowCoverage(shape, *it, byteArithmetic);
            std::shared_ptr<std::vector<uint8_t>> uncut;
            if (byteArithmetic && shadows.size() == 1 && (!stroke || !stroke->present()) &&
                it->blend == Blend::Multiply && it->grow == 0 && it->noise == 0 && it->contour.linear() &&
                it->radius <= 1000 && it->radius == std::floor(it->radius) &&
                it->colour[0] == 0.f && it->colour[1] == 0.f && it->colour[2] == 0.f) {
                uncut = std::make_shared<std::vector<uint8_t>>(coverage.size());
                std::transform(coverage.v.begin(), coverage.v.end(), uncut->begin(),
                               [](float v) { return uint8_t(std::lround(v * 255)); });
            }
            if (it->knockout) cutShadow(coverage, shape, fill, stroke);
            EffectImage image = imageFromCoverage(coverage, it->colour, it->blend, 1.f, true);
            image.shadowCutByShape = it->knockout && fill == 0;
            image.concealedByShape = it->knockout;
            if (uncut) {
                image.byteShadow = std::move(uncut);
                image.byteShadowRect = {coverage.x - image.x, coverage.y - image.y, coverage.w, coverage.h};
                image.shadowKnockout = it->knockout;
            }
            if (!isEmpty(image)) out.push_back(std::move(image));
        }
        return;
    }
    // The stack, premultiplied, over the union of the shadows' rects.
    std::vector<Plane> planes;
    planes.reserve(shadows.size());
    int left = INT32_MAX, top = INT32_MAX, right = INT32_MIN, bottom = INT32_MIN;
    for (const ShadowSpec &shadow : shadows) {
        planes.push_back(dropShadowCoverage(shape, shadow, byteArithmetic));
        const Plane &p = planes.back();
        left = std::min(left, p.x);
        top = std::min(top, p.y);
        right = std::max(right, p.x + p.w);
        bottom = std::max(bottom, p.y + p.h);
    }
    const int w = right - left, h = bottom - top;
    std::vector<float> rgba(std::size_t(w) * h * 4, 0.f);
    for (int i = int(shadows.size()) - 1; i >= 0; --i) {
        const Plane &p = planes[std::size_t(i)];
        const float *colour = shadows[std::size_t(i)].colour;
        for (int y = p.y; y < p.y + p.h; ++y) {
            const float *from = p.row(y);
            float *to = rgba.data() + (std::size_t(y - top) * w + std::size_t(p.x - left)) * 4;
            for (int x = 0; x < p.w; ++x, to += 4) {
                const float a = from[x];
                if (a <= 0.f) continue;
                for (int c = 0; c < 3; ++c) to[c] = colour[c] * a + to[c] * (1 - a);
                to[3] = a + to[3] * (1 - a);
            }
        }
    }
    bool knockout = false;
    for (const ShadowSpec &shadow : shadows) knockout = knockout || shadow.knockout;
    Plane gate(left, top, w, h, 1.f);
    if (knockout) cutShadow(gate, shape, fill, stroke);
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i) {
        float *to = rgba.data() + i * 4;
        if (to[3] <= 0.f) continue;
        for (int c = 0; c < 3; ++c) to[c] /= to[3];
        to[3] *= gate.v[i];
    }
    EffectImage image = imageFromPixels(left, top, w, h, rgba.data(), Blend::Normal, 1.f, true);
    image.concealedByShape = knockout;
    if (!isEmpty(image)) out.push_back(std::move(image));
}

// ---- Inner Shadow ------------------------------------------------------------------------

// The choke's cone, in place on the hole: each pixel becomes clamp(choke - min(d - h), 0, 1) over
// the pixels of hole h > 0 at Euclidean distance d. Over the fully uncovered pixels that is an
// exact distance transform less 1. Over the part-covered ones the nearest is carried in two raster
// sweeps with a back-sweep on each row, choosing by d - h rather than d, then checked.
static void chokeCone(std::vector<float> &holePlane, int w, int h, double choke) {
    float *hole = holePlane.data();
    const std::size_t n = std::size_t(w) * h;
    std::vector<int> seed(n);
    std::vector<float> cost(n);
    std::vector<uint8_t> full(n), any(n);
    bool partial = false;
    for (std::size_t i = 0; i < n; ++i) {
        full[i] = hole[i] >= 1.f;
        seed[i] = hole[i] > 0 && !full[i] ? int(i) : -1;
        cost[i] = seed[i] >= 0 ? -hole[i] : FLT_MAX;
        partial = partial || seed[i] >= 0;
        any[i] = hole[i] > 0;
    }
    const auto attempt = [&](std::size_t i, int x, int y, int nx, int ny) {
        if (nx < 0 || ny < 0 || nx >= w || ny >= h) return;
        const int s = seed[std::size_t(ny) * w + nx];
        if (s < 0) return;
        const float c = std::hypot(float(x - s % w), float(y - s / w)) - hole[s];
        if (c < cost[i]) {
            cost[i] = c;
            seed[i] = s;
        }
    };
    if (partial) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t i = std::size_t(y) * w + x;
                attempt(i, x, y, x - 1, y);
                attempt(i, x, y, x - 1, y - 1);
                attempt(i, x, y, x, y - 1);
                attempt(i, x, y, x + 1, y - 1);
            }
            for (int x = w - 1; x >= 0; --x) attempt(std::size_t(y) * w + x, x, y, x + 1, y);
        }
        for (int y = h - 1; y >= 0; --y) {
            for (int x = w - 1; x >= 0; --x) {
                const std::size_t i = std::size_t(y) * w + x;
                attempt(i, x, y, x + 1, y);
                attempt(i, x, y, x + 1, y + 1);
                attempt(i, x, y, x, y + 1);
                attempt(i, x, y, x - 1, y + 1);
            }
            for (int x = 0; x < w; ++x) attempt(std::size_t(y) * w + x, x, y, x - 1, y);
        }
    }
    // The sweeps can miss a farther pixel of more hole behind a nearer faint one. Where the result
    // is still open the part-covered pixels in reach are searched outright, up to a choke of 32 px.
    std::vector<float> dfull(n), dany;
    euclidean(dfull.data(), full.data(), w, h);
    if (partial) {
        dany.resize(n);
        euclidean(dany.data(), any.data(), w, h);
    }
    for (std::size_t i = 0; i < n; ++i) {
        float c = std::min(cost[i], dfull[i] < 1e5f ? dfull[i] - 1.f : FLT_MAX);
        if (partial && choke <= 32 && c > choke - 1 && dany[i] - 1 < choke) {
            const int x = int(i % std::size_t(w)), y = int(i / std::size_t(w));
            const int r = int(std::ceil(std::min(double(c), choke) + 1));
            for (int yy = std::max(y - r, 0); yy <= std::min(y + r, h - 1); ++yy)
                for (int xx = std::max(x - r, 0); xx <= std::min(x + r, w - 1); ++xx) {
                    const float v = hole[std::size_t(yy) * w + xx];
                    if (v <= 0 || v >= 1) continue;
                    c = std::min(c, std::hypot(float(xx - x), float(yy - y)) - v);
                }
        }
        cost[i] = c;
    }
    for (std::size_t i = 0; i < n; ++i) hole[i] = cost[i] == FLT_MAX ? 0.f : float(clampd(choke - cost[i], 0, 1));
}

void drawInnerShadow(const Shape &shape, const InnerShadowSpec &spec, std::vector<EffectImage> &out) {
    // The choke is whole pixels, Size x Choke rounded half up, the blur the rest of Size; a grow of
    // 1 or less is no choke.
    const double grow = std::max(spec.grow, 1.0), base = std::max(spec.radius, 0.0);
    const double choke = grow > 1 ? std::max(std::floor(grow + 0.5), 1.0) : 0;
    const double blur = grow > 1 ? std::max(base + grow - choke, 0.0) : base;
    const int m = int(std::ceil(choke)) + int(std::ceil(blur)) + 3;
    const int ox = roundedOffset(spec.offsetX), oy = roundedOffset(spec.offsetY);
    // The hole is read from where the shadow is cast from; beyond the layer it is 1.
    Plane plane(shape.x - m, shape.y - m, shape.w + 2 * m, shape.h + 2 * m);
    for (int y = plane.y; y < plane.y + plane.h; ++y) {
        float *line = plane.row(y);
        for (int x = plane.x; x < plane.x + plane.w; ++x) line[x - plane.x] = 1.f - shape.at(x - ox, y - oy);
    }
    if (choke > 0) chokeCone(plane.v, plane.w, plane.h, choke);
    if (blur > 0) {
        std::vector<float> tmp;
        triangleBlur(plane.v, tmp, plane.w, plane.h, blur);
    }
    const float amount = noiseAmount(spec.noise), opacity = float(clampd(spec.opacity, 0, 1));
    Plane coverage(shape.x, shape.y, shape.w, shape.h);
    for (int y = shape.y; y < shape.y + shape.h; ++y) {
        const uint32_t row = noiseRow(y);
        float *to = coverage.row(y);
        const float *from = shape.alpha + std::size_t(y - shape.y) * shape.w;
        for (int x = shape.x; x < shape.x + shape.w; ++x) {
            const float a = clampf(from[x - shape.x], 0.f, 1.f);
            if (a <= 0.f) continue;
            const float hole = clampf(plane.at(x, y), 0.f, 1.f);
            float v = spec.contour.at(hole);
            if (amount > 0) v = hole > 0 ? clampf(v + amount * noiseAt(row, x), 0.f, 1.f) : 0.f;
            to[x - shape.x] = v * opacity * a;
        }
    }
    EffectImage image = imageFromCoverage(coverage, spec.colour, spec.blend, 1.f, false);
    if (!isEmpty(image)) out.push_back(std::move(image));
}

}  // namespace oma::core::style
