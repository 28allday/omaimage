// Stroke bands use axial, diagonal and knight-step distances between pixel centres.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "style_internal.h"

namespace oma::core::style {

static void cone(float *d, const float *alpha, int w, int h, bool inward) {
    static const int dx[] = {-1, -2, -1, 0, 1, 2, -1, 1};
    static const int dy[] = {0, -1, -1, -1, -1, -1, -2, -2};
    static const float cost[] = {1, 2.2360679775f, 1.4142135624f, 1, 1.4142135624f, 2.2360679775f, 2.2360679775f, 2.2360679775f};
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i) {
        const float height = inward ? 1 - alpha[i] : alpha[i];
        d[i] = height > 0 ? -height : 1e9f;
    }
    for (int pass = 0; pass < 2; ++pass) {
        const int direction = pass ? -1 : 1;
        for (int y = pass ? h - 1 : 0; y >= 0 && y < h; y += direction)
            for (int x = pass ? w - 1 : 0; x >= 0 && x < w; x += direction) {
                const std::size_t i = std::size_t(y) * w + x;
                for (int k = 0; k < 8; ++k) {
                    const int xx = x + direction * dx[k], yy = y + direction * dy[k];
                    if (xx >= 0 && xx < w && yy >= 0 && yy < h) d[i] = std::min(d[i], d[std::size_t(yy) * w + xx] + cost[k]);
                }
            }
    }
}

static void patternAt(const PatternTile &tile, double phaseX, double phaseY, double scalePercent, double angle, double x, double y, float rgba[4]) {
    const int w = tile.w, h = tile.h;
    const double scale = scalePercent / 100.0;
    const double ca = std::cos(angle * 3.14159265358979323846 / 180), sa = std::sin(angle * 3.14159265358979323846 / 180);
    x -= phaseX;
    y -= phaseY;
    const double tx = (ca * x - sa * y) / scale, ty = (sa * x + ca * y) / scale;
    const int px = int(std::fmod(std::fmod(std::floor(tx), w) + w, w)), py = int(std::fmod(std::fmod(std::floor(ty), h) + h, h));
    const double fx = tx - std::floor(tx), fy = ty - std::floor(ty);
    const float *a = tile.rgba.data() + (std::size_t(py) * w + px) * 4;
    const float *b = tile.rgba.data() + (std::size_t(py) * w + (px + 1) % w) * 4;
    const float *c = tile.rgba.data() + (std::size_t((py + 1) % h) * w + px) * 4;
    const float *d = tile.rgba.data() + (std::size_t((py + 1) % h) * w + (px + 1) % w) * 4;
    for (int k = 0; k < 4; ++k) rgba[k] = float((1 - fy) * ((1 - fx) * a[k] + fx * b[k]) + fy * ((1 - fx) * c[k] + fx * d[k]));
}

// The outer band goes beneath the layer's own pixels and over what lies outside them. The inner
// band takes its coverage out of the layer and paints that much of itself at its opacity.
void drawStroke(const Shape &shape, const StrokeSpec &spec, double fill, StrokeImages &out, StrokeMask *mask,
                const FillStrokeMask &fillStrokeMask, EffectImage *textBand) {
    double reachSize = 0;
    for (const StrokeBand &band : spec.bands) reachSize = std::max(reachSize, band.size);
    const int m = int(std::lround(reachSize)) + 2;
    Plane plane;
    if (fillStrokeMask.unbounded) {
        // The fill continues past the stored pixels. Only a change in its mask
        // within reach of the stroke can produce an edge.
        if (!fillStrokeMask.sample) return;
        plane = Plane(shape.x - m, shape.y - m, shape.w + 2 * m, shape.h + 2 * m, 1.f);
        fillStrokeMask.sample({plane.x, plane.y, plane.w, plane.h}, plane.v.data());
        if (std::all_of(plane.v.begin(), plane.v.end(), [&](float a) { return a == plane.v.front(); })) return;
    } else {
        plane = shapePlane(shape, m);
    }
    const int w = plane.w, h = plane.h;
    const std::size_t n = plane.size();
    // The layer's alpha at 8-bit precision: a solid pixel a resampling left at 0.9999 is solid.
    for (float &a : plane.v) a = std::round(a * 255.f) / 255.f;
    std::vector<float> dOut(n), dIn(n);
    cone(dOut.data(), plane.v.data(), w, h, false);
    cone(dIn.data(), plane.v.data(), w, h, true);
    std::vector<float> outside(n * 4, 0.f), inside(n * 4, 0.f);
    // The inner band replaces a share of the underlying paint. Keep that share separately
    // when the stroke is translucent or its geometry is independent of the gradient paint.
    bool separateKnockout = fillStrokeMask.unbounded || spec.gradient || spec.pattern;
    for (const StrokeBand &band : spec.bands) separateKnockout = separateKnockout || band.opacity < 1;
    std::vector<float> removed(separateKnockout ? n : 0), textPaint(textBand ? n * 4 : 0);
    if (mask) {
        mask->band = Plane(plane.x, plane.y, w, h);
        mask->paint = Plane(plane.x, plane.y, w, h);
    }
    std::vector<float> gradientTable, gradientOpacity, noiseTable;
    GradientFill gradientFill = spec.fill;
    if (spec.gradient) {
        if (spec.noisy) {
            noiseTable.resize(std::size_t(kNoiseGradientTable) * 4);
            buildNoiseGradient(spec.gradient->noise, noiseTable.data());
            if (spec.documentLinear)
                for (std::size_t i = 0; i < noiseTable.size(); i += 4)
                    for (std::size_t c = 0; c < 3; ++c) noiseTable[i + c] = toDocument(noiseTable[i + c], true);
        } else if (!spec.gradient->colours.empty()) {
            gradientTable.resize(std::size_t(kGradientTable) * 3);
            gradientOpacity.resize(kOpacityTable);
            buildGradientTable(spec.gradient->colours, spec.gradient->method, spec.gradient->smoothness, gradientTable.data());
            buildOpacityTable(spec.gradient->opacities, spec.gradient->smoothness, gradientOpacity.data());
            gradientFill.table = gradientTable.data();
            gradientFill.opacity = gradientOpacity.data();
        }
    }
    const bool patterned = spec.pattern && spec.pattern->w > 0 && spec.pattern->h > 0;
    const bool painted = patterned || !gradientTable.empty() || !noiseTable.empty();
    const int nb = int(spec.bands.size());
    bool concealed = true;
    for (const StrokeBand &band : spec.bands) concealed = concealed && band.position == 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t si = std::size_t(y) * w + x;
            const float a = plane.v[si];
            const bool solid = a >= 1.f, partial = a > 0.f && !solid;
            const int ix = plane.x + x, iy = plane.y + y;
            double exposed = 1;
            for (const StrokeOccluder &occluder : spec.occluders) {
                const double size = clampd(occluder.size, 0, 250), side = occluder.side;
                const double outer = side == 0 ? size : side == 2 ? size / 2 : 0;
                const double inner = side == 1 ? size : side == 2 ? size / 2 : 0;
                double cover = 0;
                if (outer > 0 && !solid) cover = clampd(outer - dOut[si], 0, 1);
                if (partial && side == 2) cover = clampd(outer + a, 0, 1) + clampd(inner + 1 - a, 0, 1) - 1;
                else if (inner > 0 && a > 0) cover = std::max(cover, partial ? a * clampd(inner + 1 - a, 0, 1) : clampd(inner - dIn[si], 0, 1));
                exposed *= 1 - cover * clampd(occluder.opacity, 0, 1);
            }
            double under[4] = {0, 0, 0, 0}, layer[4] = {0, 0, 0, 0}, knockout = 0, kept = 1;
            float gradient[4] = {0, 0, 0, 1};
            if (patterned) {
                patternAt(*spec.pattern, spec.patternPhaseX, spec.patternPhaseY, spec.patternScale, spec.patternAngle, ix, iy, gradient);
            } else if (!noiseTable.empty()) {
                const double t = gradientFill.position(ix - spec.layerX + .5, iy - spec.layerY + .5);
                const std::size_t index = std::min<std::size_t>(std::size_t(std::lround(t * kNoiseGradientTable)), kNoiseGradientTable - 1);
                std::memcpy(gradient, &noiseTable[index * 4], sizeof gradient);
            } else if (!gradientTable.empty()) {
                gradientFill.at(ix - spec.layerX + 0.5, iy - spec.layerY + 0.5, gradient);
                if (spec.documentLinear) for (int c = 0; c < 3; ++c) gradient[c] = toDocument(gradient[c], true);
            }
            for (int b = nb - 1; b >= 0; --b) {
                const StrokeBand &band = spec.bands[std::size_t(b)];
                const bool graded = b == 0 && painted;
                const float *colour = graded ? gradient : band.colour;
                const double size = band.size, op = band.opacity * (graded ? gradient[3] : 1.0);
                const double sOut = band.position == 0 ? size : band.position == 2 ? size / 2 : 0;
                const double sIn = band.position == 1 ? size : band.position == 2 ? size / 2 : 0;
                const double centre = partial && band.position == 2 ? std::max(0.0, clampd(sOut + a, 0, 1) + clampd(sIn + 1 - a, 0, 1) - 1) : -1;
                if (sOut > 0 && !solid) {
                    // It knocks out the lower strokes under its whole band, whatever its opacity,
                    // unless it overprints.
                    const double geo = (centre >= 0 ? centre : clampd(sOut - dOut[si], 0, 1)) * exposed;
                    double cov = geo * op;
                    const double cut = b == 0 && spec.overprint ? cov : geo;
                    // Paint the rest of a centered stroke beneath the surviving fill.
                    // The layer above covers both its retained fill and the inner stroke.
                    if (centre >= 0 && op < 1 && a > 0) {
                        const double inner = a * geo * op;
                        const double paintAlpha = inner + a * (1 - geo) * fill;
                        cov = paintAlpha < 1 ? geo * op * (1 - a) / (1 - paintAlpha) : 0;
                    }
                    knockout = std::max(knockout, geo);
                    for (int c = 0; c < 3; ++c) under[c] = colour[c] * cov + under[c] * (1.0 - cut);
                    under[3] = cov + under[3] * (1.0 - cut);
                }
                if (sIn > 0 && a > 0.f) {
                    const double knock = (centre >= 0 ? centre : partial ? clampd(sIn + 1 - a, 0, 1) : clampd(sIn - dIn[si], 0, 1)) * exposed;
                    knockout = std::max(knockout, knock);
                    const double paint = (partial ? a * knock : knock) * op;
                    kept *= 1.0 - knock;
                    for (int c = 0; c < 3; ++c) layer[c] = colour[c] * paint + layer[c] * (1.0 - knock);
                    layer[3] = paint + layer[3] * (1.0 - knock);
                }
            }
            if (mask) {
                mask->band.v[si] = float(knockout);
                mask->paint.v[si] = float(layer[3] + under[3] * (1.0 - layer[3]));
            }
            if (textBand && knockout > 0) {
                const StrokeBand &band = spec.bands.front();
                const float *colour = painted ? gradient : band.colour;
                float *pixel = textPaint.data() + si * 4;
                std::copy_n(colour, 3, pixel);
                pixel[3] = float(knockout * band.opacity * (painted ? gradient[3] : 1.f));
            }
            if (under[3] > 1e-6) {
                float *o = outside.data() + si * 4;
                for (int c = 0; c < 3; ++c) o[c] = float(under[c] / under[3]);
                // An outside stroke is concealed through the silhouette at reduced Fill.
                o[3] = float(under[3]) * (concealed ? concealment(a, fill) : 1.f);
            }
            if (layer[3] > 1e-6) {
                float *o = inside.data() + si * 4;
                for (int c = 0; c < 3; ++c) o[c] = float(layer[c] / layer[3]);
                o[3] = float(layer[3]);
            }
            if (separateKnockout) removed[si] = float(1.0 - kept);
        }
    EffectImage outer = imageFromPixels(plane.x, plane.y, w, h, outside.data(), spec.blend, 1.f, true);
    if (!painted && spec.bands.size() == 1 && spec.bands.front().position == 2)
        outer.solidStrokeOpacity = float(spec.bands.front().opacity);
    outer.outsidePaintStroke = concealed && !fillStrokeMask.unbounded;
    outer.concealedByShape = concealed;
    if (!isEmpty(outer)) out.outside.push_back(std::move(outer));
    EffectImage inner = imageFromPixels(plane.x, plane.y, w, h, inside.data(), spec.blend, 1.f, false,
                                       separateKnockout ? removed.data() : nullptr);
    if (!painted && spec.bands.size() == 1)
        inner.solidStrokeOpacity = float(spec.bands.front().opacity);
    if (!isEmpty(inner)) out.inside.push_back(std::move(inner));
    if (textBand && mask)
        *textBand = imageFromPixels(plane.x, plane.y, w, h, textPaint.data(), spec.blend, 1.f, false, mask->band.v.data());
}

}  // namespace oma::core::style
