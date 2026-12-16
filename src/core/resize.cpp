#include "resize.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>

namespace oma::core::resize {

namespace {

// A tap set for one output sample: weights over source samples first .. first + count - 1.
// average: sum the samples and divide once (an exact half code stays a tie).
struct Weights {
    int first = 0, count = 0;
    std::vector<double> w;
    bool average = false;
};
using WeightList = std::vector<Weights>;

double cubic(double x, double a) {
    x = std::fabs(x);
    if (x < 1) return ((a + 2) * x - (a + 3)) * x * x + 1;
    if (x < 2) return a * (x - 1) * (x - 2) * (x - 2);
    return 0;
}

// the reference editor’s Bicubic taps: signed Q14 coefficients, the rounding remainder on the largest.
bool cubicWeights(WeightList &out, int count, int sourceSize, double original, double target, double sourceOrigin,
                  double destOrigin, double support, double a = -.75, bool repeatSingle = true) {
    if (!std::isfinite(support) || support < 1 || support > (INT_MAX - 1) / 4) return false;
    out.assign(std::size_t(count), {});
    // A one-sample axis repeats that sample, alpha too, at every output position.
    if (sourceSize == 1 && repeatSingle) {
        for (Weights &w : out) {
            w.count = 1;
            w.w = {1};
        }
        return true;
    }
    const int radius = int(std::ceil(support * 2));
    for (int i = 0; i < count; ++i) {
        double coordinate = std::clamp((destOrigin + i + .5) / target * original - .5 - sourceOrigin, 0.0, double(sourceSize - 1));
        coordinate = std::floor(coordinate * 128 + .5) / 128;
        Weights &w = out[std::size_t(i)];
        w.first = int(std::floor(coordinate)) - radius;
        w.count = radius * 2 + 1;
        w.w.resize(std::size_t(w.count));
        double total = 0;
        for (int j = 0; j < w.count; ++j) total += w.w[std::size_t(j)] = cubic((coordinate - w.first - j) / support, a);
        int peak = 0;
        for (int j = 1; j < w.count; ++j)
            if (w.w[std::size_t(j)] > w.w[std::size_t(peak)]) peak = j;
        double integerSum = 0;
        for (int j = 0; j < w.count; ++j) integerSum += w.w[std::size_t(j)] = std::trunc(w.w[std::size_t(j)] / total * 16384.);
        w.w[std::size_t(peak)] += 16384. - integerSum;
        for (double &v : w.w) v /= 16384.;
    }
    return true;
}

// Bilinear, and every float resize: two taps on the 1/128 grid above half size; below it, the
// average of the whole source samples each output covers.
void linearWeights(WeightList &out, int count, int sourceSize, int original, int target, int sourceOrigin, int destOrigin) {
    out.assign(std::size_t(count), {});
    const double scale = double(target) / original;
    // PSD rounds the scale and the scaled length to float, then derives the axis scale.
    const double boxScale = double(float(sourceSize * float(scale))) / double(sourceSize);
    const bool box = scale < .5;
    const double firstEnd = (double(destOrigin) + 1) / boxScale - sourceOrigin;
    const double lastStart = (double(destOrigin) + count - 1) / boxScale - sourceOrigin;
    const bool fit = box && (std::floor(firstEnd) <= 0 || std::floor(lastStart) >= sourceSize);
    for (int i = 0; i < count; ++i) {
        Weights &w = out[std::size_t(i)];
        if (box) {
            const double start = fit ? double(i) * sourceSize / count : (double(destOrigin) + i) / boxScale - sourceOrigin;
            const double end = fit ? double(i + 1) * sourceSize / count : (double(destOrigin) + i + 1) / boxScale - sourceOrigin;
            const int lo = int(std::clamp(std::floor(start), 0.0, double(sourceSize - 1)));
            const int hi = i + 1 == count ? sourceSize : int(std::clamp(std::floor(end), double(lo + 1), double(sourceSize)));
            w.first = lo;
            w.count = hi - lo;
            w.average = true;
            w.w.assign(std::size_t(hi - lo), 1. / (hi - lo));
        } else {
            double coordinate = std::clamp((double(destOrigin) + i + .5) / target * original - .5 - sourceOrigin, 0.0, double(sourceSize - 1));
            coordinate = std::floor(coordinate * 128 + .5) / 128;
            w.first = int(std::floor(coordinate));
            w.count = 2;
            w.w = {1 - (coordinate - w.first), coordinate - w.first};
        }
    }
}

// One axis: a box pre-filter to at most four samples an output for severe integer reductions,
// then the finishing filter.
struct Axis {
    WeightList pre, filter;
};

// Bicubic Automatic placement uses its own kernel and a fixed horizontal,
// then vertical order. At less than quarter size the first pass averages the
// two ends of each source interval on a grid of four samples per output pixel.
bool placementAxis(Axis &axis, int count, int size, int original, double scale, double translation, int origin, int dest) {
    if (std::abs(scale - 1) < 1e-12) {
        axis.filter.resize(std::size_t(count));
        for (int i = 0; i < count; ++i) {
            Weights &w = axis.filter[std::size_t(i)];
            w.first = int(std::clamp(std::floor(dest + i + .5 - translation - origin), 0., double(size - 1)));
            w.count = 1;
            w.w = {1};
        }
        return true;
    }
    if (scale < .25) {
        const double step = 4 * scale, first = std::floor(origin * step);
        const double end = std::min(std::ceil(4 * (double(dest) + count - translation) - 1e-9), std::ceil((double(origin) + size) * step));
        if (!std::isfinite(end - first) || end - first < 1 || end - first > INT_MAX / 4) return false;
        axis.pre.resize(std::size_t(end - first));
        for (std::size_t i = 0; i < axis.pre.size(); ++i) {
            const double k = first + i;
            const int lo = int(std::clamp(std::floor(k / step) - origin, 0., double(size - 1)));
            const int hi = int(std::clamp(std::floor((k + 1) / step) - 1 - origin, double(lo), double(size - 1)));
            Weights &w = axis.pre[i];
            w.first = lo;
            w.count = hi - lo + 1;
            w.w.assign(std::size_t(w.count), 0.);
            w.w.front() += .5;
            w.w.back() += .5;
        }
        size = int(axis.pre.size());
        origin = int(first);
        scale = .25;
    }
    const double support = scale < 1 ? 1.05 / scale : 1.15, a = scale < 1 ? 1.6 * scale - 2.6 : -.625;
    return cubicWeights(axis.filter, count, size, original, original * scale, origin, dest - translation, support, a, false);
}

bool axisPrepare(Axis &axis, int count, int sourceSize, int original, int target, int origin, int dest, double support, bool linear) {
    axis = {};
    if (linear) {
        linearWeights(axis.filter, count, sourceSize, original, target, origin, dest);
        return true;
    }
    if (sourceSize == count || sourceSize == 1) {
        // An unchanged axis is copied; a single sample repeated.
        axis.filter.assign(std::size_t(count), {});
        for (int i = 0; i < count; ++i) {
            axis.filter[std::size_t(i)].first = sourceSize == 1 ? 0 : i;
            axis.filter[std::size_t(i)].count = 1;
            axis.filter[std::size_t(i)].w = {1};
        }
        return true;
    }
    if (double(target) / original >= .25) {
        if (count == 1) {
            linearWeights(axis.filter, count, sourceSize, original, target, origin, dest);
            return true;
        }
        return cubicWeights(axis.filter, count, sourceSize, original, target, origin, dest, support);
    }
    const int pre = int(std::min<int64_t>(int64_t(count) * 4, sourceSize));
    if (pre == sourceSize) {
        if (count == 1) {
            linearWeights(axis.filter, count, sourceSize, original, target, origin, dest);
            return true;
        }
        return cubicWeights(axis.filter, count, sourceSize, original, target, origin, dest, 4);
    }
    const double boxScale = double(target) * 4 / original;
    const double preOrigin = double(dest) * 4;
    // Double division here, unlike Bilinear's float32 scale.
    const bool fit = std::floor((preOrigin + 1) / boxScale - origin) <= 0 || std::floor((preOrigin + pre - 1) / boxScale - origin) >= sourceSize;
    axis.pre.assign(std::size_t(pre), {});
    for (int i = 0; i < pre; ++i) {
        const double start = fit ? double(i) * sourceSize / pre : (preOrigin + i) / boxScale - origin;
        const double end = fit ? double(i + 1) * sourceSize / pre : (preOrigin + i + 1) / boxScale - origin;
        const int lo = int(std::clamp(std::floor(start), 0.0, double(sourceSize - 1)));
        const int hi = i + 1 == pre ? sourceSize : int(std::clamp(std::floor(end), double(lo + 1), double(sourceSize)));
        Weights &w = axis.pre[std::size_t(i)];
        w.first = lo;
        w.count = hi - lo;
        w.average = true;
        w.w.assign(std::size_t(hi - lo), 1. / (hi - lo));
    }
    if (count == 1) {
        axis.filter.assign(1, {});
        axis.filter[0].count = pre;
        axis.filter[0].average = true;
        axis.filter[0].w.assign(std::size_t(pre), 1. / pre);
        return true;
    }
    if (fit) return cubicWeights(axis.filter, count, pre, double(original) * pre / sourceSize, target, double(origin) * pre / sourceSize, dest, 4);
    return cubicWeights(axis.filter, count, pre, 4, 1, preOrigin, dest, 4);
}

// How a pass reads past the edge and rounds.
enum class Mode {
    Paint,   // colour repeats the edge, alpha is clear past it; integer codes, rounded and clipped
    Mask,    // past the edge is the mask's exterior; integer codes
    Float,   // every channel repeats the edge; values kept
};

Plane pass(const Plane &source, const WeightList &weights, bool horizontal, Mode mode, int quantum, float exterior) {
    const int w = source.w, h = source.h, c = source.channels;
    const int count = int(weights.size());
    Plane out(0, 0, horizontal ? count : w, horizontal ? h : count, c);
    auto finish = [&](double v) { return mode == Mode::Float ? float(v) : float(std::floor(std::clamp(v, 0.0, double(quantum)) + .5)); };
    if (horizontal) {
        for (int y = 0; y < h; ++y) {
            const float *in = source.row(y);
            float *o = out.row(y);
            for (int x = 0; x < count; ++x) {
                const Weights &wt = weights[std::size_t(x)];
                double values[4] = {0, 0, 0, 0};
                for (int j = 0; j < wt.count; ++j) {
                    const int index = wt.first + j;
                    const bool inside = index >= 0 && index < w;
                    const int sample = std::clamp(index, 0, w - 1);
                    const double weight = wt.average && mode != Mode::Float ? 1. : wt.w[std::size_t(j)];
                    for (int k = 0; k < c; ++k) {
                        if (mode == Mode::Mask) values[k] += weight * (inside ? in[index] : exterior);
                        else if (mode == Mode::Float || k < 3 || inside) values[k] += weight * in[std::size_t(sample) * c + k];
                    }
                }
                for (int k = 0; k < c; ++k) {
                    if (wt.average && mode != Mode::Float) values[k] /= wt.count;
                    o[std::size_t(x) * c + k] = finish(values[k]);
                }
            }
        }
        return out;
    }
    std::vector<double> sum(std::size_t(w) * c);
    for (int y = 0; y < count; ++y) {
        const Weights &wt = weights[std::size_t(y)];
        std::fill(sum.begin(), sum.end(), 0.0);
        for (int j = 0; j < wt.count; ++j) {
            const int index = wt.first + j;
            const bool inside = index >= 0 && index < h;
            const double weight = wt.average && mode != Mode::Float ? 1. : wt.w[std::size_t(j)];
            if (weight == 0) continue;
            if (mode == Mode::Mask && !inside) {
                for (double &s : sum) s += weight * exterior;
                continue;
            }
            const float *in = source.row(std::clamp(index, 0, h - 1));
            for (int x = 0; x < w; ++x)
                for (int k = 0; k < c; ++k)
                    if (mode != Mode::Paint || k < 3 || inside) sum[std::size_t(x) * c + k] += weight * in[std::size_t(x) * c + k];
        }
        float *o = out.row(y);
        for (std::size_t i = 0; i < sum.size(); ++i) o[i] = finish(wt.average && mode != Mode::Float ? sum[i] / wt.count : sum[i]);
    }
    return out;
}

Plane axisPass(const Plane &source, const Axis &axis, bool horizontal, Mode mode, int quantum, float exterior) {
    if (axis.pre.empty()) return pass(source, axis.filter, horizontal, mode, quantum, exterior);
    return pass(pass(source, axis.pre, horizontal, mode, quantum, exterior), axis.filter, horizontal, mode, quantum, exterior);
}

// The rect of pixels whose alpha is above zero, in the plane's own coordinates. False when none.
bool visibleBounds(const Plane &p, Rect *out) {
    int left = p.w, top = p.h, right = 0, bottom = 0;
    for (int y = 0; y < p.h; ++y) {
        const float *r = p.row(y);
        for (int x = 0; x < p.w; ++x)
            if (r[std::size_t(x) * 4 + 3] > 0) {
                left = std::min(left, x);
                right = std::max(right, x + 1);
                top = std::min(top, y);
                bottom = std::max(bottom, y + 1);
            }
    }
    *out = {left, top, std::max(0, right - left), std::max(0, bottom - top)};
    return right > left && bottom > top;
}

// The plane's pixels over rect (image coordinates); outside them, fill.
Plane extract(const Plane &p, const Rect &rect, float fill) {
    Plane out(rect.x, rect.y, rect.w, rect.h, p.channels, fill);
    const Rect inside = rect.intersected(p.rect());
    for (int y = inside.y; y < inside.y + inside.h; ++y)
        std::copy_n(p.row(y - p.y) + std::size_t(inside.x - p.x) * p.channels, std::size_t(inside.w) * p.channels,
                    out.row(y - rect.y) + std::size_t(inside.x - rect.x) * p.channels);
    return out;
}

// Padded paint: PSD rounds the extruded corner colours to 8-bit values. quantum 1: float.
void cornerColours(Plane &p, const Rect &domain, const Rect &item, int quantum) {
    const int w = domain.w, h = domain.h;
    const int ox = item.x, oy = item.y, sw = item.w, sh = item.h;
    const bool leftPad = domain.x != ox, topPad = domain.y != oy;
    const bool rightPad = double(domain.x) + domain.w != double(ox) + sw, bottomPad = double(domain.y) + domain.h != double(oy) + sh;
    for (int y = 0; y < h; ++y) {
        const double py = double(domain.y) + y;
        if (py > oy && py < double(oy) + sh - 1) continue;
        float *row = p.row(y);
        for (int x = 0; x < w; ++x) {
            const double px = double(domain.x) + x;
            const bool corner = (px <= ox && py <= oy && (leftPad || topPad)) || (px <= ox && py >= double(oy) + sh - 1 && (leftPad || bottomPad)) ||
                                (px >= double(ox) + sw - 1 && py <= oy && (rightPad || topPad)) ||
                                (px >= double(ox) + sw - 1 && py >= double(oy) + sh - 1 && (rightPad || bottomPad));
            if (!corner) continue;
            for (int c = 0; c < 3; ++c) {
                float &v = row[std::size_t(x) * 4 + c];
                const double byte = std::floor(std::clamp(double(v) / quantum, 0.0, 1.0) * 255. + .5);
                v = float(quantum == 1 ? byte / 255. : std::floor(byte * quantum / 255. + .5));
            }
        }
    }
}

// Crops paint to its visible pixels, as PSD stores a resized layer.
void trim(Plane &p) {
    Rect v;
    if (!visibleBounds(p, &v) || (v.x == 0 && v.y == 0 && v.w == p.w && v.h == p.h)) return;
    Plane t = extract(p, {p.x + v.x, p.y + v.y, v.w, v.h}, 0);
    p = std::move(t);
}

// Nearest for paint with no linked mask: samples the common grid, clamped to the visible pixels.
bool nearestPaint(const Grid &g, const Plane &src, Plane *out) {
    Rect bounds;
    if (!scaleRect(g, src.rect(), &bounds)) return false;
    *out = Plane(bounds.x, bounds.y, bounds.w, bounds.h, 4);
    Rect v;
    if (!visibleBounds(src, &v)) return true;
    const int left = v.x, top = v.y, right = v.x + v.w, bottom = v.y + v.h, ox = src.x, oy = src.y;
    const int x1 = int(std::max(0., edge(g, ox + double(left), true, false) - bounds.x));
    const int y1 = int(std::max(0., edge(g, oy + double(top), false, false) - bounds.y));
    const int x2 = int(std::min(double(bounds.w), edge(g, ox + double(right), true, true) - bounds.x));
    const int y2 = int(std::min(double(bounds.h), edge(g, oy + double(bottom), false, true) - bounds.y));
    for (int row = y1; row < y2; ++row) {
        const int sy = int(std::clamp(std::floor((bounds.y + row + .5) / g.sy - oy), double(top), double(bottom - 1)));
        const float *in = src.row(sy);
        float *o = out->row(row);
        for (int col = x1; col < x2; ++col) {
            const int sx = int(std::clamp(std::floor((bounds.x + col + .5) / g.sx - ox), double(left), double(right - 1)));
            std::copy_n(in + std::size_t(sx) * 4, 4, o + std::size_t(col) * 4);
        }
    }
    return true;
}

// Nearest across a shared domain: a linked mask's paint, or a mask. A mask keeps its own scaled
// rect; paint takes the scaled domain, then is trimmed.
bool nearestDomain(const Grid &g, const Plane &src, const Rect &domain, bool isMask, float exterior, Plane *out) {
    Rect sampled, bounds;
    if (!scaleRect(g, domain, &sampled) || !scaleRect(g, isMask ? src.rect() : domain, &bounds)) return false;
    *out = Plane(bounds.x, bounds.y, bounds.w, bounds.h, src.channels, isMask ? exterior : 0.f);
    for (int y = 0; y < bounds.h; ++y) {
        const int dy = bounds.y + y;
        const int sy = int(std::clamp(std::floor((dy + .5) / g.sy), double(domain.y), double(domain.y) + domain.h - 1)) - src.y;
        const bool rowIn = sy >= 0 && sy < src.h && dy >= sampled.y && double(dy) < double(sampled.y) + sampled.h;
        float *o = out->row(y);
        for (int x = 0; x < bounds.w; ++x) {
            const int dx = bounds.x + x;
            const int sx = int(std::clamp(std::floor((dx + .5) / g.sx), double(domain.x), double(domain.x) + domain.w - 1)) - src.x;
            const bool inside = rowIn && sx >= 0 && sx < src.w && dx >= sampled.x && double(dx) < double(sampled.x) + sampled.w;
            if (inside) std::copy_n(src.row(sy) + std::size_t(sx) * src.channels, src.channels, o + std::size_t(x) * src.channels);
        }
    }
    if (!isMask) trim(*out);
    return true;
}

double support(const Grid &g) { return std::max(1., 1. / (std::fabs(g.sx - g.sy) < .01 ? g.sx : g.sy)); }

// Integer Bicubic or Bilinear paint: channel codes in two separable passes.
bool integerPaint(const Grid &g, const Plane &src, const Rect *domain, Plane *out, bool *unbounded) {
    Rect bounds;
    if (!scaleRect(g, domain ? *domain : src.rect(), &bounds)) return false;
    *out = Plane(bounds.x, bounds.y, bounds.w, bounds.h, 4);
    Rect visible;   // in image coordinates
    if (domain) {
        visible = *domain;
    } else {
        Rect local;
        if (!visibleBounds(src, &local)) return true;
        visible = {src.x + local.x, src.y + local.y, local.w, local.h};
    }
    const int x1 = int(edge(g, visible.x, true, false)), y1 = int(edge(g, visible.y, false, false));
    const int x2 = int(edge(g, double(visible.x) + visible.w, true, true)), y2 = int(edge(g, double(visible.y) + visible.h, false, true));
    const int dw = x2 - x1, dh = y2 - y1, w = visible.w, h = visible.h;
    const int q = g.quantum;
    Plane codes = extract(src, visible, 0);
    bool hidden = false, coverage = false;
    for (std::size_t i = 0; i < codes.v.size(); ++i) {
        float &v = codes.v[i];
        if (!std::isfinite(v)) return false;
        if (v < -.0001f || v > 1.0001f) {
            *unbounded = true;
            return false;
        }
        v = float(std::floor(std::clamp(double(v), 0.0, 1.0) * q + .5));
        if (i % 4 == 3) {
            hidden = hidden || v == 0;
            coverage = coverage || v > 0;
        }
    }
    if (!coverage) return true;
    if (hidden && !fillHiddenColour(codes)) return false;
    if (domain) cornerColours(codes, *domain, src.rect(), q);
    const bool linear = g.method == Bilinear;
    const bool verticalFirst = linear ? g.sy < g.sx : int64_t(dh) * w < int64_t(dw) * h;
    Axis ax, ay;
    if (!axisPrepare(ax, dw, w, g.sourceW, g.targetW, visible.x, x1, support(g), linear) ||
        !axisPrepare(ay, dh, h, g.sourceH, g.targetH, visible.y, y1, support(g), linear))
        return false;
    const Plane first = axisPass(codes, verticalFirst ? ay : ax, !verticalFirst, Mode::Paint, q, 0);
    const Plane second = axisPass(first, verticalFirst ? ax : ay, verticalFirst, Mode::Paint, q, 0);
    for (int y = 0; y < dh; ++y) {
        const int oy = y1 + y - bounds.y;
        if (oy < 0 || oy >= bounds.h) continue;
        const float *in = second.row(y);
        float *o = out->row(oy);
        for (int x = 0; x < dw; ++x) {
            const int ox = x1 + x - bounds.x;
            if (ox < 0 || ox >= bounds.w) continue;
            for (int c = 0; c < 4; ++c) o[std::size_t(ox) * 4 + c] = in[std::size_t(x) * 4 + c] / q;
        }
    }
    if (domain) trim(*out);
    return true;
}

// Float paint or masks, and the native kernels' stand-in: linear weights in two passes.
bool floatResize(const Grid &g, const Plane &src, const Rect *domain, bool isMask, float exterior, Plane *out, bool trimPaint = true) {
    Rect bounds;
    if (!scaleRect(g, domain ? *domain : src.rect(), &bounds)) return false;
    *out = Plane(bounds.x, bounds.y, bounds.w, bounds.h, src.channels, isMask ? exterior : 0.f);
    Rect visible = src.rect();
    bool nonempty = true;
    if (domain) {
        visible = *domain;
    } else if (!isMask) {
        Rect local;
        nonempty = visibleBounds(src, &local);
        if (nonempty) visible = {src.x + local.x, src.y + local.y, local.w, local.h};
    }
    if (!nonempty) return true;
    Rect sampled;
    if (!scaleRect(g, visible, &sampled)) return false;
    const int dw = sampled.w, dh = sampled.h;
    Plane source = extract(src, visible, isMask ? exterior : 0.f);
    bool hidden = false, coverage = false;
    for (std::size_t i = 0; i < source.v.size(); ++i) {
        if (!std::isfinite(source.v[i])) return false;
        if (!isMask && i % 4 == 3) {
            hidden = hidden || source.v[i] <= 0;
            coverage = coverage || source.v[i] > 0;
        }
    }
    if (!isMask && hidden && coverage && !fillHiddenColour(source)) return false;
    if (!isMask && domain && coverage) cornerColours(source, *domain, src.rect(), 1);
    WeightList wx, wy;
    linearWeights(wx, dw, visible.w, g.sourceW, g.targetW, visible.x, sampled.x);
    linearWeights(wy, dh, visible.h, g.sourceH, g.targetH, visible.y, sampled.y);
    const bool verticalFirst = g.sy < g.sx;
    const Plane first = pass(source, verticalFirst ? wy : wx, !verticalFirst, Mode::Float, 0, 0);
    const Plane second = pass(first, verticalFirst ? wx : wy, verticalFirst, Mode::Float, 0, 0);
    for (int y = 0; y < dh; ++y)
        std::copy_n(second.row(y), std::size_t(dw) * src.channels,
                    out->row(sampled.y + y - bounds.y) + std::size_t(sampled.x - bounds.x) * src.channels);
    if (domain && !isMask && trimPaint) trim(*out);
    return true;
}

// Integer Bicubic or Bilinear mask codes across its domain.
bool integerMask(const Grid &g, const Plane &src, float exterior, const Rect &domain, Plane *out, bool *unbounded) {
    Rect bounds;
    if (!scaleRect(g, domain, &bounds)) return false;
    const int q = g.quantum, w = domain.w, h = domain.h, dw = bounds.w, dh = bounds.h;
    const float outside = float(std::floor(double(exterior) * q + .5));
    Plane codes = extract(src, domain, exterior);
    for (float &v : codes.v) {
        if (!std::isfinite(v)) return false;
        if (v < 0 || v > 1) {
            *unbounded = true;
            return false;
        }
        v = float(std::floor(double(v) * q + .5));
    }
    const bool linear = g.method == Bilinear;
    const bool verticalFirst = linear ? g.sy < g.sx : int64_t(dh) * w < int64_t(dw) * h;
    Axis ax, ay;
    if (!axisPrepare(ax, dw, w, g.sourceW, g.targetW, domain.x, bounds.x, support(g), linear) ||
        !axisPrepare(ay, dh, h, g.sourceH, g.targetH, domain.y, bounds.y, support(g), linear))
        return false;
    const Plane first = axisPass(codes, verticalFirst ? ay : ax, !verticalFirst, Mode::Mask, q, outside);
    Plane second = axisPass(first, verticalFirst ? ax : ay, verticalFirst, Mode::Mask, q, outside);
    for (float &v : second.v) v /= q;
    second.x = bounds.x;
    second.y = bounds.y;
    *out = std::move(second);
    return true;
}

}  // namespace

double edge(const Grid &g, double v, bool horizontal, bool up) {
    const int target = horizontal ? g.targetW : g.targetH, source = horizontal ? g.sourceW : g.sourceH;
    if (source > 0 && target > 0 && v == std::floor(v) && std::fabs(v) <= INT_MAX) {
        const int64_t n = int64_t(v) * target, q = n / source, r = n % source;
        return double(up ? q + (r && n > 0) : q - (r && n < 0));
    }
    const double scaled = v * (horizontal ? g.sx : g.sy);
    return up ? std::ceil(scaled) : std::floor(scaled);
}

bool scaleRect(const Grid &g, const Rect &source, Rect *out) {
    const double left = edge(g, source.x, true, false), top = edge(g, source.y, false, false);
    const double right = edge(g, double(source.x) + source.w, true, true), bottom = edge(g, double(source.y) + source.h, false, true);
    if (left < INT_MIN || top < INT_MIN || right > INT_MAX || bottom > INT_MAX || right - left > INT_MAX || bottom - top > INT_MAX ||
        right <= left || bottom <= top)
        return false;
    *out = {int(left), int(top), int(right - left), int(bottom - top)};
    return true;
}

bool fillHiddenColour(Plane &p) {
    const int w = p.w, h = p.h;
    if (w <= 0 || h <= 0) return true;
    // City-block distance to the nearest visible pixel, then each hidden pixel follows a path down
    // it and takes that pixel's colour, as the whole path does.
    const float infinity = float(w + h);
    std::vector<float> d(std::size_t(w) * h);
    auto at = [&](int x, int y) -> float & { return d[std::size_t(y) * w + x]; };
    auto alpha = [&](int x, int y) { return p.row(y)[std::size_t(x) * 4 + 3]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            at(x, y) = alpha(x, y) > 0 ? 0 : std::min(y ? at(x, y - 1) + 1 : infinity, x ? at(x - 1, y) + 1 : infinity);
    for (int y = h - 1; y >= 0; --y)
        for (int x = w - 1; x >= 0; --x)
            at(x, y) = std::min(at(x, y), std::min(y + 1 < h ? at(x, y + 1) + 1 : infinity, x + 1 < w ? at(x + 1, y) + 1 : infinity));
    const int dx[] = {0, 0, 1, -1}, dy[] = {1, -1, 0, 0};
    struct Step { int x, y; float distance; };
    std::vector<Step> path;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (at(x, y) <= 0) continue;
            int px = x, py = y;
            float dist = at(px, py);
            path.clear();
            while (dist > 0) {
                if (int(path.size()) >= w + h || dist >= infinity) return false;
                path.push_back({px, py, dist});
                bool found = false;
                for (int k = 0; k < 4 && !found; ++k) {
                    const int nx = px + dx[k], ny = py + dy[k];
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                    const float next = at(nx, ny);
                    if (std::fabs(next) == dist - 1) {
                        px = nx;
                        py = ny;
                        dist = next;
                        found = true;
                    }
                }
                if (!found) return false;
            }
            float colour[4];
            std::copy_n(p.row(py) + std::size_t(px) * 4, 4, colour);
            colour[3] = 0;
            for (const Step &s : path) {
                std::copy_n(colour, 4, p.row(s.y) + std::size_t(s.x) * 4);
                at(s.x, s.y) = -s.distance;   // filled
            }
        }
    return true;
}

// A rotation shears each source row, then each resulting column. PSD rounds each
// line's origin and length to 1/256 px and uses the preceding 1/128 phase at exact ties.
static void affineLine(const float *src, int count, std::size_t stride, float *destSamples, int length, std::size_t outStride,
                       int origin, int dest, double scale, double shift, int quantum) {
    static const auto phases = [] {
        std::array<std::array<int, 5>, 128> result{};
        for (int phase = 0; phase < 128; ++phase) {
            std::array<double, 5> weights;
            double total = 0;
            for (int j = 0; j < 5; ++j) total += weights[j] = cubic(phase / 128. + 2 - j, -.75);
            const auto peak = std::max_element(weights.begin(), weights.end()) - weights.begin();
            int sum = 0;
            for (int j = 0; j < 5; ++j) sum += result[phase][j] = int(weights[j] / total * 16384.);
            result[phase][peak] += 16384 - sum;
        }
        return result;
    }();
    const double start = std::floor((shift + origin * scale) * 256. + .5) / 256.;
    const double extent = std::floor(count * scale * 256. + .5) / 256.;
    for (int i = 0; i < length; ++i) {
        float *out = destSamples + std::size_t(i) * outStride;
        const double pos = (std::ceil((dest + double(i) - start) / extent * count * 128.) - 1.) / 128.;
        if (pos < -2 || pos > count + 1.) {
            std::copy_n(src + (pos < 0 ? 0 : std::size_t(count - 1) * stride), 3, out);
            out[3] = 0;
            continue;
        }
        const int center = int(std::floor(pos));
        const auto &weights = phases[int((pos - center) * 128.)];
        double sum[4] = {};
        for (int j = 0; j < 5; ++j) {
            const int at = center - 2 + j;
            const float *p = src + std::size_t(std::clamp(at, 0, count - 1)) * stride;
            for (int c = 0; c < 3; ++c) sum[c] += double(p[c]) * weights[j];
            if (at >= 0 && at < count) sum[3] += double(p[3]) * weights[j];
        }
        for (int c = 0; c < 4; ++c) out[c] = float(std::floor(std::clamp(sum[c] / 16384., 0., double(quantum)) + .5));
    }
}

bool placement(const Plane &source, const std::array<double, 6> &affine, int quantum, Plane *out) {
    if (source.channels != 4 || (quantum != 255 && quantum != 32768)) return false;
    const auto [sx, kx, tx, ky, sy, ty] = affine;
    const bool upright = std::abs(kx) < 1e-12 && std::abs(ky) < 1e-12 && sx > 0 && sy > 0;
    const bool quarter = std::abs(sx) < 1e-12 && std::abs(sy) < 1e-12 && std::abs(kx + 1) < 1e-12 && std::abs(ky - 1) < 1e-12;
    const bool rotated = !upright && !quarter && sx >= 1e-6 && std::abs(sx - sy) < 1e-10 &&
                         std::abs(kx + ky) < 1e-10 && std::abs(sx * sx + ky * ky - 1.) < 1e-10;
    if (!(upright || quarter || rotated)) return false;
    Rect visible;
    if (!visibleBounds(source, &visible)) return false;
    double left = INFINITY, right = -INFINITY, top = INFINITY, bottom = -INFINITY;
    for (int y : {visible.y, visible.y + visible.h})
        for (int x : {visible.x, visible.x + visible.w}) {
            const double px = tx + x * sx + y * kx, py = ty + x * ky + y * sy;
            left = std::min(left, px); right = std::max(right, px);
            top = std::min(top, py); bottom = std::max(bottom, py);
        }
    left = std::floor(left + .5); right = std::floor(right + .5);
    const double verticalScale = rotated ? sy - ky * kx / sx : 0;
    top = rotated ? std::floor(top - 2 * verticalScale) : std::floor(top + .5);
    bottom = rotated ? std::ceil(bottom + 2 * verticalScale) : std::floor(bottom + .5);
    if (!(left >= INT_MIN && top >= INT_MIN && right <= INT_MAX && bottom <= INT_MAX &&
          right > left && bottom > top && (right - left) * (bottom - top) <= 268435456.)) return false;
    const int w = int(right - left), h = int(bottom - top);
    if (rotated && (std::floor(visible.w * sx * 256. + .5) == 0 || double(w) * visible.h > 268435456.)) return false;
    Plane codes = extract(source, visible, 0);
    bool hidden = false;
    for (std::size_t i = 0; i < codes.v.size(); ++i) {
        float &v = codes.v[i];
        if (!std::isfinite(v) || v < -.5 / 255 || v > 1 + .5 / 255) return false;
        v = float(std::floor(std::clamp(double(v), 0., 1.) * quantum + .5));
        if (i % 4 == 3 && v == 0) hidden = true;
    }
    if (hidden && !fillHiddenColour(codes)) return false;
    if (upright) {
        Axis x, y;
        if (!placementAxis(x, w, visible.w, source.w, sx, tx, visible.x, int(left)) ||
            !placementAxis(y, h, visible.h, source.h, sy, ty, visible.y, int(top))) return false;
        *out = axisPass(axisPass(codes, x, true, Mode::Paint, quantum, 0), y, false, Mode::Paint, quantum, 0);
    } else if (quarter) {
        *out = Plane(int(left), int(top), w, h, 4);
        for (int y = 0; y < h; ++y) {
            const int col = int(std::clamp(std::floor(top + y + .5 - ty - visible.x), 0., double(codes.w - 1)));
            for (int x = 0; x < w; ++x) {
                const int row = codes.h - 1 - int(std::clamp(std::floor(left + x + .5 - tx + visible.y + codes.h), 0., double(codes.h - 1)));
                std::copy_n(codes.row(row) + col * 4, 4, out->row(y) + x * 4);
            }
        }
    } else {
        Plane first(0, 0, w, codes.h, 4);
        *out = Plane(int(left), int(top), w, h, 4);
        for (int y = 0; y < codes.h; ++y)
            affineLine(codes.row(y), codes.w, 4, first.row(y), w, 4, visible.x, int(left), sx, tx + kx * (visible.y + y + .5), quantum);
        for (int x = 0; x < w; ++x)
            affineLine(first.v.data() + x * 4, codes.h, std::size_t(w) * 4, out->v.data() + x * 4, h, std::size_t(w) * 4,
                       visible.y, int(top), verticalScale, ty - ky * tx / sx + (ky / sx) * (left + x + .5), quantum);
    }
    out->x = int(left);
    out->y = int(top);
    // A newly rasterized placement stores transparent black and representable PSD samples.
    // PSD blends at 0..32768 but a 16-bit PSD actually stores 0..65535.
    const double storage = quantum == 255 ? 255. : 65535.;
    for (std::size_t i = 0; i < out->v.size(); i += 4) {
        if (!out->v[i + 3]) std::fill_n(out->v.data() + i, 3, 0.f);
        for (int c = 0; c < 4; ++c) out->v[i + c] = float(std::nearbyint(out->v[i + c] / double(quantum) * storage) / storage);
    }
    return true;
}

bool paint(const Grid &g, const Plane &source, const Rect *domain, Plane *out, bool *unbounded) {
    switch (g.method) {
    case Nearest: return domain ? nearestDomain(g, source, *domain, false, 0, out) : nearestPaint(g, source, out);
    case NoHalo:
    case LoHalo: {
        // the legacy engine’s own kernels in the old engine; each item keeps its whole scaled rect.
        const Rect own = source.rect();
        return floatResize(g, source, &own, false, 0, out, false);
    }
    default:
        if (g.quantum) return integerPaint(g, source, domain, out, unbounded);
        return floatResize(g, source, domain, false, 0, out);
    }
}

bool mask(const Grid &g, const Plane &source, float exterior, const Rect *domain, Plane *out, bool *unbounded) {
    const Rect own = source.rect();
    const Rect &d = domain ? *domain : own;
    switch (g.method) {
    case Nearest: return nearestDomain(g, source, d, true, exterior, out);
    case NoHalo:
    case LoHalo: return floatResize(g, source, &own, true, exterior, out);
    default:
        if (g.quantum) return integerMask(g, source, exterior, d, out, unbounded);
        return floatResize(g, source, &d, true, exterior, out);
    }
}

bool canvas(const Grid &g, const Plane &source, Plane *out) {
    const Rect whole{0, 0, g.sourceW, g.sourceH};
    if (g.method == Nearest) return nearestDomain(g, source, whole, true, 0, out);
    return floatResize(g, source, &whole, true, 0, out);
}

}  // namespace oma::core::resize
