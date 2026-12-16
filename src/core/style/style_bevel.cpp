// Bevel & Emboss.
#include <algorithm>
#include <cmath>

#include "style_internal.h"

namespace oma::core::style {

// A Chisel surface in units of S + 1: a signed 5x5 chamfer distance from the edge, positive in,
// negative out, at half the smooth bevel's height. Outer Bevel lifts it by one height.
static void chiselSurface(const BevelSpec &spec, const float *alpha, float *t, float *tmp, int w, int h, double S) {
    const std::size_t n = std::size_t(w) * h;
    const float top = float(S + 1), opaque = 254.5f / 255;
    if (spec.technique == 1) {
        // Hard: in from the nearest pixel that is not fully opaque, a partial pixel at its own alpha;
        // out from the nearest covered pixel, one of alpha a at -a.
        for (std::size_t i = 0; i < n; ++i) t[i] = alpha[i] >= opaque ? 1e9f : alpha[i];
        chamferFrom(t, w, h);
        for (std::size_t i = 0; i < n; ++i) tmp[i] = alpha[i] > 0.001f ? -alpha[i] : 1e9f;
        chamferFrom(tmp, w, h);
        for (std::size_t i = 0; i < n; ++i) if (alpha[i] < opaque) t[i] = -tmp[i];
    } else {
        // Soft: the distance from the half-alpha edge. A pixel within a couple of levels of half
        // seeds both sides and sits at 0; one within 10 levels steps only part of the way off it.
        const float lo = 125.5f / 255, hi = 129.5f / 255, ramp = 10.f / 255;
        for (std::size_t i = 0; i < n; ++i) t[i] = alpha[i] < hi ? 0.f : 1e9f;
        chamferFrom(t, w, h);
        for (std::size_t i = 0; i < n; ++i) tmp[i] = alpha[i] >= lo ? 0.f : 1e9f;
        chamferFrom(tmp, w, h);
        for (std::size_t i = 0; i < n; ++i) {
            const float off = 1 - std::min(std::fabs(alpha[i] - 0.5f) / ramp, 1.f);
            t[i] -= tmp[i];
            t[i] += t[i] > 0 ? -off : t[i] < 0 ? off : 0;
        }
    }
    const float lift = spec.style == kOuterBevel ? top : 0;
    for (std::size_t i = 0; i < n; ++i) t[i] = clampf(t[i] + lift, lift - top, lift + top) / top;
}

void drawBevel(const Shape &shape, const BevelSpec &spec, double fill, BevelImages &out) {
    // Emboss, Pillow Emboss and a Stroke Emboss on a centre stroke split the size across the edge.
    const double s = std::max(spec.size, 0.5);
    const bool split = spec.style == kEmboss || spec.style == kPillow || (spec.style == kStrokeEmboss && spec.strokePosition == 2);
    const double S = split ? std::max(s / 2, 0.5) : s;
    const int softenMargin = int(std::ceil(std::max(spec.soften, 0.0)));
    const int reach = int(std::ceil(S)) * 2 + softenMargin + 3;
    // Soften reads past what it draws: the flat lit value must carry on under its blur.
    const int m = reach + softenMargin;
    Plane plane = shapePlane(shape, m);
    const int w = plane.w, h = plane.h;
    const std::size_t n = plane.size();
    std::vector<float> z(n), tmp(n), v(n), vout;
    const bool pillow = spec.style == kPillow;
    if (pillow) vout.resize(n);
    const double depth = spec.depth / 100.0;
    const double theta = spec.angle * 3.14159265358979323846 / 180.0, phi = clampd(spec.altitude, 0, 90) * 3.14159265358979323846 / 180.0;
    const float Lx = float(std::cos(theta) * std::cos(phi)), Ly = float(-std::sin(theta) * std::cos(phi)), Lz = float(std::sin(phi));
    const bool chisel = spec.technique == 1 || spec.technique == 2;
    if (chisel) {
        chiselSurface(spec, plane.v.data(), z.data(), tmp.data(), w, h, S);
    } else {
        trianglePass(plane.v.data(), tmp.data(), w, h, S, false);
        trianglePass(tmp.data(), z.data(), w, h, S, true);
    }
    const double range = clampd(spec.shapeRange, 0.01, 1.0), height = chisel ? S / 2 : S;
    for (std::size_t i = 0; i < n; ++i) {
        float b = z[i];
        if (!spec.shapeContour.linear()) b = spec.shapeContour.at(float(clampd((b - (1 - range)) / range, 0, 1)));
        z[i] = float(b * height * depth) * (spec.down ? -1 : 1);
    }
    // The light's slope is a 3x3 Prewitt of the surface, n.L at Angle and Altitude.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            const int x0 = std::max(x - 1, 0), x1 = std::min(x + 1, w - 1), y0 = std::max(y - 1, 0), y1 = std::min(y + 1, h - 1);
            const auto Z = [&](int yy, int xx) { return z[std::size_t(yy) * w + xx]; };
            const float gx = ((Z(y0, x1) + Z(y, x1) + Z(y1, x1)) - (Z(y0, x0) + Z(y, x0) + Z(y1, x0))) / 6;
            const float gy = ((Z(y1, x0) + Z(y1, x) + Z(y1, x1)) - (Z(y0, x0) + Z(y0, x) + Z(y0, x1))) / 6;
            const float length = std::sqrt(1 + gx * gx + gy * gy);
            v[i] = (-gx * Lx - gy * Ly + Lz) / length;
            if (pillow) vout[i] = (gx * Lx + gy * Ly + Lz) / length;
        }
    // Soften blurs the lit value, held to 0..1 first, across the edge.
    if (spec.soften > 0) {
        for (float &value : v) value = clampf(value, 0.f, 1.f);
        triangleBlur(v, tmp, w, h, spec.soften);
        if (pillow) {
            for (float &value : vout) value = clampf(value, 0.f, 1.f);
            triangleBlur(vout, tmp, w, h, spec.soften);
        }
    }

    const float sa = Lz;
    const bool stroke = spec.style == kStrokeEmboss;
    const bool drawsIn = stroke ? spec.strokePosition != 0 : spec.style != kOuterBevel;
    const bool drawsOut = stroke ? spec.strokePosition != 1 : spec.style != kInnerBevel;
    const float highlight = float(spec.highlight), shadow = float(spec.shadow);
    // Over the layer: shadow then highlight, each in its mode at its opacity. Beneath it (the part
    // outside an Outer Bevel, Emboss or Pillow): one Normal image. A Stroke Emboss lights the
    // stroke's pixels: over the layer's inside, and on the band beyond it, over what is under.
    Plane shadowIn(plane.x, plane.y, w, h), highlightIn(plane.x, plane.y, w, h);
    std::vector<float> beneath;
    if (stroke && drawsOut) {
        out.strokeShadow = Plane(plane.x, plane.y, w, h);
        out.strokeHighlight = Plane(plane.x, plane.y, w, h);
    } else if (!stroke && drawsOut) {
        beneath.assign(n * 4, 0.f);
    }
    for (int y = softenMargin; y < h - softenMargin; ++y)
        for (int x = softenMargin; x < w - softenMargin; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            const float ap = plane.v[i];
            const float lit = spec.gloss.at(v[i]);
            const float hl = sa < 1 ? clampf((lit - sa) / (1 - sa), 0.f, 1.f) : 0.f;
            const float sh = sa > 0 ? clampf((sa - lit) / sa, 0.f, 1.f) : 0.f;
            if (stroke) {
                if (drawsIn && ap > 0) {
                    highlightIn.v[i] = hl * ap;
                    shadowIn.v[i] = sh * ap;
                }
                if (drawsOut && ap < 1) {
                    out.strokeHighlight.v[i] = hl * highlight;
                    out.strokeShadow.v[i] = sh * shadow;
                }
                continue;
            }
            if (drawsIn && ap > 0) {
                highlightIn.v[i] = hl * ap;
                shadowIn.v[i] = sh * ap;
            }
            if (drawsOut && ap < 1) {
                const float lito = pillow ? spec.gloss.at(vout[i]) : lit;
                const float oh = (sa < 1 ? clampf((lito - sa) / (1 - sa), 0.f, 1.f) : 0.f) * highlight;
                const float os = (sa > 0 ? clampf((sa - lito) / sa, 0.f, 1.f) : 0.f) * shadow;
                const float ea = oh + os * (1 - oh);
                if (ea > 0) {
                    float *o = beneath.data() + i * 4;
                    for (int c = 0; c < 3; ++c) o[c] = (spec.highlightColour[c] * oh + spec.shadowColour[c] * os * (1 - oh)) / ea;
                    o[3] = ea * concealment(ap, fill);
                }
            }
        }
    EffectImage a = imageFromCoverage(shadowIn, spec.shadowColour, spec.shadowBlend, shadow, false);
    if (!isEmpty(a)) out.inside.push_back(std::move(a));
    EffectImage b = imageFromCoverage(highlightIn, spec.highlightColour, spec.highlightBlend, highlight, false);
    if (!isEmpty(b)) out.inside.push_back(std::move(b));
    if (!beneath.empty()) {
        EffectImage c = imageFromPixels(plane.x, plane.y, w, h, beneath.data(), Blend::Normal, 1.f, true);
        c.concealedByShape = true;
        if (!isEmpty(c)) out.outside.push_back(std::move(c));
    }
}

// s over b at weight f, as an effect's opacity is weighted: in these modes the colour is weighted
// before it blends, in the rest it mixes.
static float weighted(Blend mode, float b, float s, float f) {
    switch (mode) {
    case Blend::ColorDodge: { const float d = 1 - f * s; return d <= 0 ? 1 : std::min(b / d, 1.f); }
    case Blend::ColorBurn: { const float d = 1 - f * (1 - s); return d <= 0 ? 0 : 1 - std::min((1 - b) / d, 1.f); }
    case Blend::LinearDodge: return std::min(1.f, b + f * s);
    case Blend::LinearBurn: return std::max(0.f, b + f * (s - 1));
    case Blend::Difference: return std::fabs(b - f * s);
    case Blend::LinearLight: return clampf(b + f * (2 * s - 1), 0.f, 1.f);
    case Blend::VividLight: {
        const float d = 1 - f * std::fabs(2 * s - 1);
        return s <= 0.5f ? (d <= 0 ? 0 : 1 - std::min((1 - b) / d, 1.f)) : (d <= 0 ? 1 : std::min(b / d, 1.f));
    }
    case Blend::HardMix: return f >= 1 ? (b + s >= 1 ? 1.f : 0.f) : clampf((b + f * s - f) / (1 - f), 0.f, 1.f);
    default: return b;
    }
}

static void lit(Blend mode, float *colour, const float *light, float f) {
    if (f <= 0.f) return;
    switch (mode) {
    case Blend::ColorDodge: case Blend::ColorBurn: case Blend::LinearDodge: case Blend::LinearBurn: case Blend::Difference:
    case Blend::LinearLight: case Blend::VividLight: case Blend::HardMix:
        for (int c = 0; c < 3; ++c) colour[c] = weighted(mode, colour[c], light[c], f);
        return;
    default: {
        float mixed[3];
        if (mode == Blend::Normal || mode == Blend::Dissolve) for (int c = 0; c < 3; ++c) mixed[c] = light[c];
        else blendColour(mode, colour, light, mixed);
        for (int c = 0; c < 3; ++c) colour[c] += (mixed[c] - colour[c]) * f;
    }
    }
}

void lightStrokeBand(EffectImage &band, const BevelImages &emboss, const BevelSpec &spec) {
    if (emboss.strokeShadow.v.empty()) return;
    std::vector<float> row(std::size_t(band.image.width()) * 4);
    const Plane &sh = emboss.strokeShadow, &hl = emboss.strokeHighlight;
    for (int y = 0; y < band.image.height(); ++y) {
        const int iy = band.y + y;
        band.image.read({0, y, band.image.width(), 1}, row.data());
        bool changed = false;
        for (int x = 0; x < band.image.width(); ++x) {
            const int ix = band.x + x;
            float *o = row.data() + std::size_t(x) * 4;
            if (o[3] <= 0.f || ix < sh.x || iy < sh.y || ix >= sh.x + sh.w || iy >= sh.y + sh.h) continue;
            lit(spec.shadowBlend, o, spec.shadowColour, sh.at(ix, iy));
            lit(spec.highlightBlend, o, spec.highlightColour, hl.at(ix, iy));
            changed = true;
        }
        if (changed) band.image.write({0, y, band.image.width(), 1}, row.data());
    }
}

}  // namespace oma::core::style
