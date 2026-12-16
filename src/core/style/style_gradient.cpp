// Gradients as the reference editor’s styles draw them: the colour spline per interpolation method, the
// opacity table, the layout over a box, a noise ramp, and the averaged tables of a gradient glow.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "style_internal.h"

namespace oma::core::style {

namespace {
constexpr double kPi = 3.14159265358979323846;

double srgbToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double linearToSrgb(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

void toOklab(const double *c, double *lab) {
    const double r = srgbToLinear(c[0]), g = srgbToLinear(c[1]), b = srgbToLinear(c[2]);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    lab[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
    lab[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    lab[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
}

void fromOklab(const double *lab, double *c, bool holdPositive) {
    const double l = std::pow(lab[0] + 0.3963377774 * lab[1] + 0.2158037573 * lab[2], 3);
    const double m = std::pow(lab[0] - 0.1055613458 * lab[1] - 0.0638541728 * lab[2], 3);
    const double s = std::pow(lab[0] - 0.0894841775 * lab[1] - 1.2914855480 * lab[2], 3);
    const double r = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    const double g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    const double b = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    c[0] = linearToSrgb(holdPositive ? std::max(r, 0.0) : r);
    c[1] = linearToSrgb(holdPositive ? std::max(g, 0.0) : g);
    c[2] = linearToSrgb(holdPositive ? std::max(b, 0.0) : b);
}

// Stable: two stops at one position keep the file's order, the first ending the segment before
// and the second starting the one after.
std::vector<ColourStop> sortedStops(const std::vector<ColourStop> &in) {
    std::vector<ColourStop> stops;
    stops.reserve(std::min<std::size_t>(in.size(), 256));
    for (const ColourStop &stop : in) {
        if (stops.size() >= 256) break;
        ColourStop s = stop;
        s.order = int(stops.size());
        s.pos = clampd(s.pos, 0, 1);
        s.mid = clampd(s.mid, 0.05, 0.95);
        for (double &c : s.c) c = clampd(c, 0, 1);
        stops.push_back(s);
    }
    std::stable_sort(stops.begin(), stops.end(), [](const ColourStop &a, const ColourStop &b) { return a.pos < b.pos; });
    return stops;
}
}  // namespace

// Each channel is a cubic Hermite through the stops with Catmull-Rom tangents in stop order, held
// between the two stop values of its segment, in the method's space.
void buildGradientTable(const std::vector<ColourStop> &in, int method, double smoothness, float *table) {
    std::vector<ColourStop> stops = sortedStops(in);
    if (stops.empty()) {
        stops.push_back({0, 0.5, {0, 0, 0}, 0});
        stops.push_back({1, 0.5, {1, 1, 1}, 1});
    }
    if (stops.size() == 1) {
        stops.push_back(stops[0]);
        stops[1].pos = 1;
        stops[0].pos = 0;
    }
    const int n = int(stops.size());
    for (ColourStop &stop : stops) {
        double w[3];
        if (method == kPerceptual || method == kSmooth) toOklab(stop.c, w);
        else if (method == kLinear) for (int c = 0; c < 3; ++c) w[c] = srgbToLinear(stop.c[c]);
        else std::memcpy(w, stop.c, sizeof w);
        std::memcpy(stop.c, w, sizeof w);
    }
    const double end = method == kSmooth ? 1.0 : 0.5;
    std::vector<double> tangent(std::size_t(n) * 3);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 3; ++c)
            tangent[std::size_t(i) * 3 + c] = i == 0 ? (stops[1].c[c] - stops[0].c[c]) * end
                                            : i == n - 1 ? (stops[std::size_t(n) - 1].c[c] - stops[std::size_t(n) - 2].c[c]) * end
                                            : (stops[std::size_t(i) + 1].c[c] - stops[std::size_t(i) - 1].c[c]) / 2;
    const double s = method == kClassic || method == kLab ? clampd(smoothness, 0, 1) : 1.0;
    for (int k = 0; k < kGradientTable; ++k) {
        const double x = double(k) / (kGradientTable - 1);
        double w[3];
        int i = 0;
        while (i < n - 2 && x >= stops[std::size_t(i) + 1].pos) ++i;
        const ColourStop &a = stops[std::size_t(i)], &b = stops[std::size_t(i) + 1];
        if (x <= a.pos) std::memcpy(w, a.c, sizeof w);
        else if (x >= b.pos || b.pos <= a.pos) std::memcpy(w, b.c, sizeof w);
        else {
            double u = (x - a.pos) / (b.pos - a.pos);
            u = u < b.mid ? 0.5 * u / b.mid : 0.5 + 0.5 * (u - b.mid) / (1 - b.mid);
            const double h00 = 2 * u * u * u - 3 * u * u + 1, h10 = u * u * u - 2 * u * u + u;
            const double h01 = -2 * u * u * u + 3 * u * u, h11 = u * u * u - u * u;
            for (int c = 0; c < 3; ++c) {
                const double lo = std::min(a.c[c], b.c[c]), hi = std::max(a.c[c], b.c[c]);
                const double spline = clampd(h00 * a.c[c] + h10 * tangent[std::size_t(i) * 3 + c] + h01 * b.c[c] +
                                             h11 * tangent[(std::size_t(i) + 1) * 3 + c], lo, hi);
                const double line = a.c[c] * (1 - u) + b.c[c] * u;
                w[c] = line + (spline - line) * s;
            }
        }
        double out[3];
        if (method == kLab) {
            const double lab[3] = {w[0] * 100, w[1] * 255 - 128, w[2] * 255 - 128};
            labToSrgb(lab, out);
        } else if (method == kPerceptual || method == kSmooth) fromOklab(w, out, false);
        else if (method == kLinear) for (int c = 0; c < 3; ++c) out[c] = linearToSrgb(std::max(w[c], 0.0));
        else std::memcpy(out, w, sizeof out);
        for (int c = 0; c < 3; ++c) table[k * 3 + c] = float(clampd(out[c], 0, 1));
    }
}

// Opacity along the gradient: the colour ramp's spline on the scalar opacity, half-step tangents
// at its ends, the ending stop's midpoint, blended toward straight lines by smoothness.
void buildOpacityTable(const std::vector<OpacityStop> &in, double smoothness, float *out) {
    std::vector<double> pos, mid, val;
    if (in.empty()) {
        pos = {0, 1};
        mid = {0.5, 0.5};
        val = {1, 1};
    } else {
        for (const OpacityStop &stop : in) {
            if (pos.size() >= 256) break;
            double p = clampd(stop.pos, 0, 1);
            if (!pos.empty() && p < pos.back()) p = pos.back();
            pos.push_back(p);
            mid.push_back(clampd(stop.mid, 0.05, 0.95));
            val.push_back(clampd(stop.value, 0, 1));
        }
    }
    const int n = int(pos.size());
    std::vector<double> tangent(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const std::size_t u = std::size_t(i);
        tangent[u] = n < 2 ? 0 : i == 0 ? (val[1] - val[0]) * .5 : i == n - 1 ? (val[u] - val[u - 1]) * .5 : (val[u + 1] - val[u - 1]) * .5;
    }
    smoothness = clampd(smoothness, 0, 1);
    for (int k = 0; k < kOpacityTable; ++k) {
        const double x = double(k) / (kOpacityTable - 1);
        double a = 1;
        if (n == 1 || (n && x < pos[0])) a = val[0];
        else if (n && x >= pos[std::size_t(n) - 1]) a = val[std::size_t(n) - 1];
        else {
            for (int j = 0; j + 1 < n; ++j) {
                const std::size_t i = std::size_t(j);
                if (x < pos[i + 1] && pos[i + 1] > pos[i]) {
                    double u = (x - pos[i]) / (pos[i + 1] - pos[i]);
                    const double m = mid[i + 1];
                    u = u < m ? .5 * u / m : .5 + .5 * (u - m) / (1 - m);
                    const double u2 = u * u, u3 = u2 * u;
                    const double spline = clampd((2 * u3 - 3 * u2 + 1) * val[i] + (u3 - 2 * u2 + u) * tangent[i] +
                                                 (-2 * u3 + 3 * u2) * val[i + 1] + (u3 - u2) * tangent[i + 1],
                                                 std::min(val[i], val[i + 1]), std::max(val[i], val[i + 1]));
                    const double line = val[i] + (val[i + 1] - val[i]) * u;
                    a = line + (spline - line) * smoothness;
                    break;
                }
            }
        }
        out[k] = float(a);
    }
}

// PSD truncates positioned endpoints towards zero. Values within trigonometric roundoff of
// an integer are that integer first.
static double fillEndpoint(double value) {
    const double nearest = std::round(value);
    return std::fabs(value - nearest) < 1e-9 ? nearest : std::trunc(value);
}

double GradientFill::position(double px, double py) const {
    if (vectorOverlay) { px += layerX; py += layerY; }
    const double cx = boxX + boxW / 2.0 + offsetX * boxW / 100.0;
    const double cy = boxY + boxH / 2.0 + offsetY * boxH / 100.0;
    const double ca = std::cos(angle * kPi / 180.0), sa = -std::sin(angle * kPi / 180.0);
    // Half the gradient's length: from the box centre along the angle to the box's edge.
    constexpr double kFar = 1.7976931348623157e308;
    double half = std::min(std::fabs(ca) > 1e-9 ? boxW / 2.0 / std::fabs(ca) : kFar,
                           std::fabs(sa) > 1e-9 ? boxH / 2.0 / std::fabs(sa) : kFar);
    const double s = clampd(scale, 1.0, 1000.0) / 100.0;
    if (half < 0.5) half = 0.5;
    double t;
    if (style == 0 || style == 3) {
        // Rasterized between integer endpoints, sampled at integer pixel positions.
        // When scaling a shape overlay, PSD positions its integer centre
        // and scales the two axes as signed displacements on either side of it.
        const bool scaledShape = vectorOverlay && scale != 100;
        const auto endpoint = [scaledShape](double centre, double delta) {
            return scaledShape ? fillEndpoint(centre) + fillEndpoint(delta) : fillEndpoint(centre + delta);
        };
        const double ex = half * s * ca, ey = half * s * sa;
        const double startX = endpoint(cx, style == 0 ? -ex : 0);
        const double startY = endpoint(cy, style == 0 ? -ey : 0);
        const double endX = endpoint(cx, ex);
        const double endY = endpoint(cy, ey);
        const double dx = endX - startX, dy = endY - startY;
        const double length2 = dx * dx + dy * dy;
        t = length2 > 0 ? ((px - 0.5 - startX) * dx + (py - 0.5 - startY) * dy) / length2 : 0;
        if (style == 3) t = std::fabs(t);
    } else {
        px -= cx;
        py -= cy;
        const double u = px * ca + py * sa, v = -px * sa + py * ca;
        switch (style) {
        case 1: t = std::hypot(px, py) / half; break;
        case 2: t = 1.0 - (std::atan2(v, u) + kPi) / (2 * kPi); break;
        case 4: t = (std::fabs(u) + std::fabs(v)) / half; break;
        default: t = 0.5 + u / (2.0 * half); break;
        }
        t = style == 2 ? 0.5 + (t - 0.5) / s : t / s;
    }
    t = clampd(t, 0, 1);
    return reverse ? 1.0 - t : t;
}

void GradientFill::at(double px, double py, float out[4]) const {
    const double t = position(px, py);
    if (table) {
        const float f = float(t) * (kGradientTable - 1);
        const int k = std::min(int(f), kGradientTable - 2);
        const float r = f - k;
        for (int c = 0; c < 3; ++c) out[c] = table[k * 3 + c] + (table[(k + 1) * 3 + c] - table[k * 3 + c]) * r;
        out[3] = opacity ? opacity[std::lround(t * (kOpacityTable - 1))] : 1.f;
        return;
    }
    for (int c = 0; c < 3; ++c) out[c] = float(c1[c] + (c2[c] - c1[c]) * t);
    out[3] = 1.f;
}

// The deterministic noise ramp: fifty-one sines per channel from a seeded generator.
static double noiseRandom(uint32_t &state) {
    state = uint32_t((uint64_t(state) * 16807) % 2147483647);
    return state / 2147483647.0;
}
// RGB documents use a fixed legacy Lab conversion for these, independent of their profile.
static double noiseLabGamma(double x) {
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    if (x > .125) return std::pow(x, 1 / 2.2);
    const double t = x * 8, a = .072549669, b = .876080900;
    const double c = .38860157044272986 - a - b;
    return t * (a + t * (b + t * c));
}
static void noiseLabRgb(const double *v, float *out) {
    const double fy = (100 * v[0] + 16) / 116;
    double n[3] = {fy + (v[1] - .5) * 256 / 500, fy, fy - (v[2] - .5) * 256 / 200};
    for (double &value : n) {
        const double t = value;
        value = clampd(t > 6. / 29 ? t * t * t : 3 * (6. / 29) * (6. / 29) * (t - 4. / 29), 0, 2);
    }
    const double scale = std::max(1.0, std::max(n[0], std::max(n[1], n[2])));
    const double x = n[0] / scale * .96422, y = n[1] / scale, z = n[2] / scale * .82521;
    const double rgb[3] = {1.9624274 * x - .6105343 * y - .3413404 * z, -.9787684 * x + 1.9161415 * y + .0334540 * z,
                           .0286869 * x - .1406752 * y + 1.3487655 * z};
    const double lo = std::min(rgb[0], std::min(rgb[1], rgb[2])), hi = std::max(rgb[0], std::max(rgb[1], rgb[2]));
    const double targetLo = clampd(lo, 0, 1), targetHi = clampd(hi, 0, 1);
    for (int c = 0; c < 3; ++c) {
        const double q = hi > lo ? targetLo + (rgb[c] - lo) / (hi - lo) * (targetHi - targetLo) : targetLo;
        out[c] = float(noiseLabGamma(q));
    }
}
void buildNoiseGradient(const NoiseGradient &noise, float *rgba) {
    double amplitudes[51][4], phases[51][4], frequencies[51];
    const double decay = std::pow(.2 + .7 * noise.roughness / 4096, .15);
    double gain = 1, frequency = .12;
    uint32_t state = noise.seed;
    for (int k = 0; k < 51; ++k) {
        for (int c = 0; c < 4; ++c) amplitudes[k][c] = gain * (.5 - noiseRandom(state));
        for (int c = 0; c < 4; ++c) phases[k][c] = 2 * kPi * noiseRandom(state);
        frequencies[k] = 2 * kPi * frequency;
        gain *= decay;
        frequency *= 1.18;
    }
    for (int i = 0; i < kNoiseGradientTable; ++i) {
        const double t = double(i) / kNoiseGradientTable;
        double v[4] = {.5, .5, .5, .5};
        for (int k = 0; k < 51; ++k)
            for (int c = 0; c < 4; ++c) v[c] += amplitudes[k][c] * std::sin(frequencies[k] * t + phases[k][c]);
        if (noise.restricted) {
            double length = 0;
            for (int c = 0; c < (noise.transparency ? 4 : 3); ++c) length += (v[c] - .5) * (v[c] - .5);
            if (length > .25) {
                const double scale = .5 / std::sqrt(length);
                for (double &value : v) value = .5 + (value - .5) * scale;
            }
        }
        for (int c = 0; c < 4; ++c) v[c] = noise.minimum[c] + clampd(v[c], 0, 1) * (noise.maximum[c] - noise.minimum[c]);
        float *out = rgba + std::size_t(i) * 4;
        if (noise.hsb) {
            const double hue = v[0] * 6, f = hue - std::floor(hue), sat = v[1], value = v[2];
            const double p = value * (1 - sat), q = value * (1 - sat * f), r = value * (1 - sat * (1 - f));
            const double colours[6][3] = {{value, r, p}, {q, value, p}, {p, value, r}, {p, q, value}, {r, p, value}, {value, p, q}};
            for (int c = 0; c < 3; ++c) out[c] = float(colours[int(std::floor(hue)) % 6][c]);
        } else if (noise.lab) {
            noiseLabRgb(v, out);
        } else {
            for (int c = 0; c < 3; ++c) out[c] = float(v[c]);
        }
        out[3] = noise.transparency ? float(v[3]) : 1.f;
    }
}

// ---- A gradient glow's tables ------------------------------------------------------------
//
// The colours are the gradient's, then, with more than two stops, averaged over a box of N 256ths
// of the gradient, kept as a table of the glow's 256 levels read without blending. The opacity
// stops run through Classic's spline on the opacity raised to 1 / gamma, and are averaged over the
// continuous gradient when there are more than two. Opacity 100% to 0% in two stops is the plain
// glow.
namespace {
constexpr int kGlowLevels = 256;

struct GlowStop { double pos, mid, val; int order; };
struct GlowColourStop { double pos, mid, c[3]; int order; };

void tableSmooth(float *table, int n, double h, bool reflect) {
    const int k = int(std::lround(h * (n - 1)));
    if (k < 1) return;
    std::vector<float> src(table, table + n);
    for (int i = 0; i < n; ++i) {
        double acc = 0;
        int count = 0;
        for (int j = i - k; j <= i + k; ++j) {
            int x = j;
            if (reflect) while (x < 0 || x >= n) x = x < 0 ? -x : 2 * (n - 1) - x;
            if (x < 0 || x >= n) continue;
            acc += src[std::size_t(x)];
            ++count;
        }
        table[i] = float(acc / std::max(count, 1));
    }
}

std::vector<float> tableReach(const float *table, int n, double h, bool reflect) {
    const int k = int(std::lround(h * (n - 1)));
    std::vector<float> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        float m = 0;
        for (int j = i - k; j <= i + k; ++j) {
            int x = j;
            if (reflect) while (x < 0 || x >= n) x = x < 0 ? -x : 2 * (n - 1) - x;
            if (x >= 0 && x < n) m = std::max(m, table[x]);
        }
        out[std::size_t(i)] = m;
    }
    return out;
}

// N = 2 floor(128 / (size x range)): a 1-pixel box along the glow's ramp in whole pairs of 256ths.
int glowWindow(double radius, double range) {
    const double x = 128 / (std::max(radius, 1.0) * clampd(range, 0.01, 1.0));
    return 2 * int(std::min(std::floor(x + 1e-9), 1024.0));
}

// Entry j (0..256) is the mean of the N samples at the middles of the gradient's 256ths
// j - N / 2 .. j + N / 2 - 1 that lie on the gradient; a glow at x reads entry round(256 x).
void glowLut(const float *raw, int N, float *lut) {
    std::vector<float> sample(std::size_t(kGlowLevels) * 3);
    for (int i = 0; i < kGlowLevels; ++i) {
        const float f = (i + 0.5f) / kGlowLevels * (kGradientTable - 1);
        const int k = std::min(int(f), kGradientTable - 2);
        for (int c = 0; c < 3; ++c) sample[std::size_t(i) * 3 + c] = raw[k * 3 + c] + (raw[(k + 1) * 3 + c] - raw[k * 3 + c]) * (f - k);
    }
    for (int j = 0; j <= kGlowLevels; ++j) {
        double acc[3] = {0, 0, 0};
        const int lo = N < 2 ? std::clamp(j - 1, 0, kGlowLevels - 1) : std::clamp(j - N / 2, 0, kGlowLevels - 1);
        const int hi = N < 2 ? lo : std::clamp(j + N / 2 - 1, lo, kGlowLevels - 1);
        for (int x = lo; x <= hi; ++x)
            for (int c = 0; c < 3; ++c) acc[c] += sample[std::size_t(x) * 3 + c];
        for (int c = 0; c < 3; ++c) lut[std::size_t(j) * 3 + c] = float(acc[c] / (hi - lo + 1));
    }
}

// An unaveraged gradient is read half a step of 256 in from either end.
void tableInset(float *table, int n, int channels) {
    std::vector<float> src(table, table + std::size_t(n) * channels);
    for (int i = 0; i < n; ++i) {
        const float f = (float(i) / (n - 1) * 255 + 0.5f) / 256 * (n - 1);
        const int k = std::min(int(f), n - 2);
        for (int c = 0; c < channels; ++c)
            table[i * channels + c] = src[std::size_t(k) * channels + c] + (src[(std::size_t(k) + 1) * channels + c] - src[std::size_t(k) * channels + c]) * (f - k);
    }
}

// Smooth's opacity also passes through every midpoint, at the value halfway between its stops.
std::vector<GlowStop> smoothKnots(const std::vector<GlowStop> &src) {
    std::vector<GlowStop> out;
    for (std::size_t i = 0; i < src.size(); ++i) {
        if (i > 0 && src[i].pos > src[i - 1].pos)
            out.push_back({src[i - 1].pos + clampd(src[i].mid, 0.05, 0.95) * (src[i].pos - src[i - 1].pos), 0.5,
                           (src[i - 1].val + src[i].val) / 2, int(out.size())});
        GlowStop stop = src[i];
        stop.mid = 0.5;
        stop.order = int(out.size());
        out.push_back(stop);
    }
    return out;
}

// Smooth's opacity curve through its knots: Hermite pieces with Catmull-Rom slopes over the knots'
// own spacing, half a step at the ends, each piece held between its two values.
void knotCurve(const std::vector<GlowStop> &k, float *out) {
    const int m = int(k.size());
    std::vector<double> slope(static_cast<std::size_t>(std::max(m, 1)));
    for (int i = 0; i < m; ++i) {
        const std::size_t a = std::size_t(std::max(i - 1, 0)), b = std::size_t(std::min(i + 1, m - 1));
        const double span = k[b].pos - k[a].pos;
        slope[std::size_t(i)] = span > 1e-9 ? (k[b].val - k[a].val) / span : 0;
        if (i == 0 || i == m - 1) slope[std::size_t(i)] *= 0.5;
    }
    for (int t = 0; t < kGradientTable; ++t) {
        const double x = double(t) / (kGradientTable - 1);
        std::size_t i = 0;
        while (int(i) < m - 2 && x >= k[i + 1].pos) ++i;
        double v;
        if (m < 2 || x <= k[i].pos) v = k[i].val;
        else if (x >= k[i + 1].pos || k[i + 1].pos <= k[i].pos) v = k[i + 1].val;
        else {
            const double L = k[i + 1].pos - k[i].pos, u = (x - k[i].pos) / L;
            const double h00 = 2 * u * u * u - 3 * u * u + 1, h10 = u * u * u - 2 * u * u + u, h01 = -2 * u * u * u + 3 * u * u, h11 = u * u * u - u * u;
            v = h00 * k[i].val + h10 * slope[i] * L + h01 * k[i + 1].val + h11 * slope[i + 1] * L;
            v = clampd(v, std::min(k[i].val, k[i + 1].val), std::max(k[i].val, k[i + 1].val));
        }
        out[t] = float(v);
    }
}

// Smooth's colours: Hermite pieces in Oklab whose tangents at an inner stop are a quarter of
// Catmull-Rom's plus 0.4 of the piece's own step, and 0.7 of it at the gradient's ends.
void smoothColours(const std::vector<ColourStop> &in, float *table) {
    std::vector<GlowColourStop> st;
    for (const ColourStop &stop : in) {
        GlowColourStop t;
        t.pos = clampd(stop.pos, 0, 1);
        t.mid = clampd(stop.mid, 0.05, 0.95);
        for (int c = 0; c < 3; ++c) t.c[c] = clampd(stop.c[c], 0, 1);
        t.order = int(st.size());
        st.push_back(t);
    }
    if (st.empty()) {
        st.push_back({0, 0.5, {0, 0, 0}, 0});
        st.push_back({1, 0.5, {1, 1, 1}, 1});
    }
    if (st.size() == 1) {
        st.push_back(st[0]);
        st[0].pos = 0;
        st[1].pos = 1;
    }
    std::stable_sort(st.begin(), st.end(), [](const GlowColourStop &a, const GlowColourStop &b) { return a.pos < b.pos; });
    const int n = int(st.size());
    std::vector<double> w(std::size_t(n) * 3);
    for (int i = 0; i < n; ++i) toOklab(st[std::size_t(i)].c, &w[std::size_t(i) * 3]);
    const auto W = [&](int i, int c) { return w[std::size_t(i) * 3 + c]; };
    for (int k = 0; k < kGradientTable; ++k) {
        const double x = double(k) / (kGradientTable - 1);
        double v[3], out[3];
        int i = 0;
        while (i < n - 2 && x >= st[std::size_t(i) + 1].pos) ++i;
        if (x <= st[std::size_t(i)].pos) for (int c = 0; c < 3; ++c) v[c] = W(i, c);
        else if (x >= st[std::size_t(i) + 1].pos || st[std::size_t(i) + 1].pos <= st[std::size_t(i)].pos) for (int c = 0; c < 3; ++c) v[c] = W(i + 1, c);
        else {
            double u = (x - st[std::size_t(i)].pos) / (st[std::size_t(i) + 1].pos - st[std::size_t(i)].pos);
            const double m = st[std::size_t(i) + 1].mid;
            u = u < m ? 0.5 * u / m : 0.5 + 0.5 * (u - m) / (1 - m);
            const double h00 = 2 * u * u * u - 3 * u * u + 1, h10 = u * u * u - 2 * u * u + u;
            const double h01 = -2 * u * u * u + 3 * u * u, h11 = u * u * u - u * u;
            for (int c = 0; c < 3; ++c) {
                const double d = W(i + 1, c) - W(i, c);
                const double t0 = i == 0 ? 0.7 * d : 0.25 * (W(i + 1, c) - W(i - 1, c)) / 2 + 0.4 * d;
                const double t1 = i + 1 == n - 1 ? 0.7 * d : 0.25 * (W(i + 2, c) - W(i, c)) / 2 + 0.4 * d;
                v[c] = h00 * W(i, c) + h10 * t0 + h01 * W(i + 1, c) + h11 * t1;
            }
        }
        fromOklab(v, out, true);
        for (int c = 0; c < 3; ++c) table[k * 3 + c] = float(clampd(out[c], 0, 1));
    }
}

// The opacity stops reach 0% before the gradient's end and stay there.
bool opacityClearTail(const std::vector<OpacityStop> &stops) {
    std::vector<std::pair<double, double>> sorted;
    for (const OpacityStop &stop : stops) {
        if (sorted.size() >= 256) break;
        std::size_t k = sorted.size();
        sorted.push_back({stop.pos, stop.value});
        while (k > 0 && sorted[k - 1].first > stop.pos) {
            sorted[k] = sorted[k - 1];
            --k;
        }
        sorted[k] = {clampd(stop.pos, 0, 1), stop.value};
    }
    int last = -1;
    const int n = int(sorted.size());
    for (int i = 0; i < n; ++i) if (sorted[std::size_t(i)].second > 0.0005) last = i;
    return n && last >= 0 && last < n - 1 && sorted[std::size_t(last) + 1].first < 1 - 1e-6;
}
}  // namespace

GlowGradient::GlowGradient(const Gradient &gradient, double radius, double range) {
    const int window = glowWindow(radius, range);
    shift = float(std::max(0.5 / clampd(range, 0.01, 1.0) - 0.625, 0.0) / kGlowLevels);
    colour.resize(std::size_t(kGradientTable) * 3);
    opacity.resize(kGradientTable);
    const int method = gradient.method;
    const double gamma = method == kLinear ? 0.57 : method == kClassic || method == kLab ? 1.0 : 1.73;
    if (method == kSmooth) smoothColours(gradient.colours, colour.data());
    else buildGradientTable(gradient.colours, method, 1.0, colour.data());
    if (gradient.colours.size() > 2) {
        lut.resize((std::size_t(kGlowLevels) + 1) * 3);
        glowLut(colour.data(), window, lut.data());
    } else {
        tableInset(colour.data(), kGradientTable, 3);
    }
    std::vector<OpacityStop> stops = gradient.opacities;
    if (stops.empty()) stops = {{0, 0.5, 1}, {1, 0.5, 1}};
    std::vector<GlowStop> a;
    for (const OpacityStop &stop : stops) a.push_back({clampd(stop.pos, 0, 1), stop.mid, clampd(stop.value, 0, 1), int(a.size())});
    const int n = int(a.size());
    plain = n == 2 && a[0].val >= 0.9995 && a[1].val <= 0.0005;
    std::stable_sort(a.begin(), a.end(), [](const GlowStop &x, const GlowStop &y) { return x.pos < y.pos; });
    for (GlowStop &stop : a) stop.val = std::pow(stop.val, 1.0 / gamma);
    const std::vector<GlowStop> knots = method == kSmooth && n > 1 ? smoothKnots(a) : a;
    if (method == kSmooth && knots.size() > 1) {
        knotCurve(knots, opacity.data());
        for (float &value : opacity) value = float(std::pow(clampf(value, 0.f, 1.f), gamma));
    } else {
        std::vector<ColourStop> grey;
        for (const GlowStop &knot : knots) grey.push_back({knot.pos, knot.mid, {knot.val, knot.val, knot.val}, 0});
        if (grey.empty()) grey.push_back({0, 0.5, {1, 1, 1}, 0});
        std::vector<float> table(std::size_t(kGradientTable) * 3);
        buildGradientTable(grey, kClassic, 1.0, table.data());
        for (int k = 0; k < kGradientTable; ++k) opacity[std::size_t(k)] = float(std::pow(clampf(table[std::size_t(k) * 3], 0.f, 1.f), gamma));
    }
    opacityAveraged = n > 2;
    if (n > 2) {
        const bool reflect = method != kLinear;
        reach = tableReach(opacity.data(), kGradientTable, window / (2.0 * kGlowLevels), reflect);
        tableSmooth(opacity.data(), kGradientTable, std::max(window - 1, 0) / (2.0 * kGlowLevels), reflect);
    } else {
        tableInset(opacity.data(), kGradientTable, 1);
    }
    clearTail = opacityClearTail(stops);
}

float GlowGradient::at(float x, float tie, float *col) const {
    const float xa = clampf(opacityAveraged ? x + shift : x, 0.f, 1.f) * (kGradientTable - 1);
    const int ka = std::min(int(xa), kGradientTable - 2);
    if (!lut.empty()) {
        const int j = std::clamp(int(std::floor(clampf(x + shift, 0.f, 1.f) * kGlowLevels + 0.5f - tie)), 0, kGlowLevels);
        for (int c = 0; c < 3; ++c) col[c] = lut[std::size_t(j) * 3 + c];
    } else {
        const float f = clampf(x, 0.f, 1.f) * (kGradientTable - 1);
        const int k = std::min(int(f), kGradientTable - 2);
        for (int c = 0; c < 3; ++c) col[c] = colour[std::size_t(k) * 3 + c] + (colour[(std::size_t(k) + 1) * 3 + c] - colour[std::size_t(k) * 3 + c]) * (f - k);
    }
    return opacity[std::size_t(ka)] + (opacity[std::size_t(ka) + 1] - opacity[std::size_t(ka)]) * (xa - ka);
}

// Where the glow reads it, the support of the averaged opacity, or the opacity when not averaged.
float GlowGradient::reachAt(float glow, float jitter) const {
    const std::vector<float> &t = reach.empty() ? opacity : reach;
    const float g = jitter != 0 ? clampf(glow + jitter, 0.f, 1.f) : glow;
    const float x = 1.f - g * (255.f / 256) + (reach.empty() ? 0.f : shift);
    const float f = clampf(x, 0.f, 1.f) * (kGradientTable - 1);
    const int k = std::min(int(f), kGradientTable - 2);
    return t[std::size_t(k)] + (t[std::size_t(k) + 1] - t[std::size_t(k)]) * (f - k);
}

}  // namespace oma::core::style
