#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "style_internal.h"

namespace oma::core::style {

Plane shapePlane(const Shape &shape, int margin) {
    Plane plane(shape.x - margin, shape.y - margin, shape.w + 2 * margin, shape.h + 2 * margin);
    for (int y = 0; y < shape.h; ++y) {
        const float *in = shape.alpha + std::size_t(y) * shape.w;
        float *out = plane.row(shape.y + y) + margin;
        for (int x = 0; x < shape.w; ++x) out[x] = clampf(in[x], 0.f, 1.f);
    }
    return plane;
}

constexpr int kContourTable = 1024;

Contour::Contour(const std::vector<Point> &points) {
    double x[64], y[64];
    int corner[64], n = 0;
    for (const Point &p : points) {
        if (n >= 64) break;
        if (n && p.x <= x[n - 1]) continue;
        x[n] = p.x / 255.0;
        y[n] = p.y / 255.0;
        corner[n] = !p.smooth;
        ++n;
    }
    if (n < 2) return;
    m_table.assign(kContourTable, 0.f);
    int start = 0;
    while (start < n - 1) {
        int stop = start + 1;
        while (stop < n - 1 && !corner[stop]) ++stop;
        // One spline piece over [start, stop]: second derivatives, ends 0.
        const int k = stop - start + 1;
        double m[64] = {0}, c[64] = {0}, d[64] = {0};
        for (int i = 1; i < k - 1; ++i) {
            const double *X = x + start, *Y = y + start;
            const double a = (X[i] - X[i - 1]) / 6, b = (X[i + 1] - X[i - 1]) / 3, e = (X[i + 1] - X[i]) / 6;
            const double r = (Y[i + 1] - Y[i]) / (X[i + 1] - X[i]) - (Y[i] - Y[i - 1]) / (X[i] - X[i - 1]);
            const double w = b - (i > 1 ? a * c[i - 1] : 0);
            c[i] = e / w;
            d[i] = (r - (i > 1 ? a * d[i - 1] : 0)) / w;
        }
        for (int i = k - 2; i > 0; --i) m[i] = d[i] - c[i] * m[i + 1];
        for (int t = 0; t < kContourTable; ++t) {
            const double u = double(t) / (kContourTable - 1);
            if ((start > 0 && u < x[start]) || (stop < n - 1 && u > x[stop])) continue;
            double v;
            if (u <= x[0]) v = y[0];
            else if (u >= x[n - 1]) v = y[n - 1];
            else {
                int s = start;
                while (s < stop - 1 && u > x[s + 1]) ++s;
                const double h = x[s + 1] - x[s], A = (x[s + 1] - u) / h, B = (u - x[s]) / h;
                v = A * y[s] + B * y[s + 1] + ((A * A * A - A) * m[s - start] + (B * B * B - B) * m[s + 1 - start]) * h * h / 6;
            }
            m_table[std::size_t(t)] = float(clampd(v, 0.0, 1.0));
        }
        start = stop;
    }
}

float Contour::at(float v) const {
    if (m_table.empty()) return v;
    const float f = clampf(v, 0.f, 1.f) * (kContourTable - 1);
    const int i = std::min(int(f), kContourTable - 2);
    return m_table[std::size_t(i)] + (m_table[std::size_t(i) + 1] - m_table[std::size_t(i)]) * (f - i);
}

// One line of the triangle blur as running sums, in time independent of S. A window holding
// nothing but zeros gives exactly zero and clears what rounding has left in the sums.
namespace {
struct TriangleWeights {
    int r;          // the last nonzero weight is at +-r
    double edge;    // and it is this
    double total;
    explicit TriangleWeights(double S) {
        const int n = int(std::ceil(S));
        r = std::max(n - 1, 0);
        edge = S - r;
        total = S;
        for (int k = 1; k <= r; ++k) total += 2 * (S - k);
    }
};
}  // namespace

void trianglePass(const float *in, float *out, int w, int h, double S, bool vertical) {
    if (w <= 0 || h <= 0) return;
    const TriangleWeights weights(S);
    const int r = weights.r;
    const double edge = weights.edge, norm = 1.0 / weights.total;
    if (!vertical) {
        for (int y = 0; y < h; ++y) {
            const float *f = in + std::size_t(y) * w;
            float *o = out + std::size_t(y) * w;
            const auto sample = [&](int x) -> double { return x >= 0 && x < w ? double(f[x]) : 0.0; };
            double total = 0, right = 0, left = 0;
            int live = 0;
            for (int k = -r; k <= r; ++k) {
                const double v = sample(k);
                total += (S - std::abs(k)) * v;
                if (v != 0) ++live;
                if (k >= 1) right += v;
                if (k <= 0 && k > -r) left += v;
            }
            for (int x = 0; x < w; ++x) {
                o[x] = live ? float(total * norm) : 0.f;
                const double enter = sample(x + r + 1), leave = sample(x - r);
                const double next = sample(x + 1), oldest = sample(x - r + 1);
                total += right + edge * enter - left - edge * leave;
                right += enter - next;
                left += next - oldest;
                live += (enter != 0) - (leave != 0);
                if (!live) total = right = left = 0;
            }
        }
        return;
    }
    // Down the columns, walking the plane row by row: one set of sums per column.
    std::vector<double> total(static_cast<std::size_t>(w), 0.0), right(static_cast<std::size_t>(w), 0.0), left(static_cast<std::size_t>(w), 0.0);
    std::vector<int> live(static_cast<std::size_t>(w), 0);
    for (int k = -r; k <= r; ++k) {
        if (k < 0 || k >= h) continue;
        const float *row = in + std::size_t(k) * w;
        const double weight = S - std::abs(k);
        for (int x = 0; x < w; ++x) {
            const double v = row[x];
            total[std::size_t(x)] += weight * v;
            if (v != 0) ++live[std::size_t(x)];
            if (k >= 1) right[std::size_t(x)] += v;
            if (k <= 0 && k > -r) left[std::size_t(x)] += v;
        }
    }
    const auto rowAt = [&](int y) -> const float * { return y >= 0 && y < h ? in + std::size_t(y) * w : nullptr; };
    for (int y = 0; y < h; ++y) {
        float *o = out + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) o[x] = live[std::size_t(x)] ? float(total[std::size_t(x)] * norm) : 0.f;
        const float *enter = rowAt(y + r + 1), *leave = rowAt(y - r), *next = rowAt(y + 1), *oldest = rowAt(y - r + 1);
        for (int x = 0; x < w; ++x) {
            const double e = enter ? double(enter[x]) : 0.0, l = leave ? double(leave[x]) : 0.0;
            const double n = next ? double(next[x]) : 0.0, q = oldest ? double(oldest[x]) : 0.0;
            total[std::size_t(x)] += right[std::size_t(x)] + edge * e - left[std::size_t(x)] - edge * l;
            right[std::size_t(x)] += e - n;
            left[std::size_t(x)] += n - q;
            live[std::size_t(x)] += (e != 0) - (l != 0);
            if (!live[std::size_t(x)]) total[std::size_t(x)] = right[std::size_t(x)] = left[std::size_t(x)] = 0;
        }
    }
}

void triangleBlur(std::vector<float> &plane, std::vector<float> &scratch, int w, int h, double S) {
    scratch.resize(plane.size());
    trianglePass(plane.data(), scratch.data(), w, h, S, false);
    trianglePass(scratch.data(), plane.data(), w, h, S, true);
}

void chamferFrom(float *d, int w, int h) {
    static const int dx[8] = {-1, 0, 1, -1, -2, -1, 1, 2}, dy[8] = {-1, -1, -1, 0, -1, -2, -2, -1};
    const float r2 = float(std::sqrt(2.0)), r5 = std::sqrt(5.f);
    const float step[8] = {r2, 1, r2, 1, r5, r5, r5, r5};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < 8; ++k) {
                const int xx = x + dx[k], yy = y + dy[k];
                if (xx < 0 || yy < 0 || xx >= w) continue;
                d[std::size_t(y) * w + x] = std::min(d[std::size_t(y) * w + x], d[std::size_t(yy) * w + xx] + step[k]);
            }
    for (int y = h - 1; y >= 0; --y)
        for (int x = w - 1; x >= 0; --x)
            for (int k = 0; k < 8; ++k) {
                const int xx = x - dx[k], yy = y - dy[k];
                if (xx < 0 || xx >= w || yy >= h) continue;
                d[std::size_t(y) * w + x] = std::min(d[std::size_t(y) * w + x], d[std::size_t(yy) * w + xx] + step[k]);
            }
}

void glowChamfer(const float *alpha, float *d, int w, int h, float cap) {
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i) d[i] = alpha[i] >= 254.5f / 255 ? cap : std::max(alpha[i], 0.f);
    chamferFrom(d, w, h);
}

// Felzenszwalb and Huttenlocher's lower envelope of parabolas, one pass per axis.
static void edt1d(const float *f, float *d, int n, int *v, float *z) {
    int k = 0;
    v[0] = 0;
    z[0] = -1e20f;
    z[1] = 1e20f;
    for (int q = 1; q < n; ++q) {
        float s;
        while (true) {
            s = ((f[q] + float(q) * q) - (f[v[k]] + float(v[k]) * v[k])) / (2.f * (q - v[k]));
            if (s > z[k]) break;
            if (--k < 0) {
                k = 0;
                break;
            }
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q) ++k;
        d[q] = float(q - v[k]) * (q - v[k]) + f[v[k]];
    }
}

void euclidean(float *d, const uint8_t *seed, int w, int h) {
    const int m = std::max(w, h);
    std::vector<float> f(static_cast<std::size_t>(m)), o(static_cast<std::size_t>(m)), z(static_cast<std::size_t>(m) + 1);
    std::vector<int> v(static_cast<std::size_t>(m));
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i) d[i] = seed[i] ? 0.f : 1e12f;
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) f[std::size_t(y)] = d[std::size_t(y) * w + x];
        edt1d(f.data(), o.data(), h, v.data(), z.data());
        for (int y = 0; y < h; ++y) d[std::size_t(y) * w + x] = o[std::size_t(y)];
    }
    for (int y = 0; y < h; ++y) {
        edt1d(d + std::size_t(y) * w, o.data(), w, v.data(), z.data());
        for (int x = 0; x < w; ++x) d[std::size_t(y) * w + x] = std::sqrt(o[std::size_t(x)]);
    }
}

// The table is 131072 signed bytes, in the order the row key reads it.
static const unsigned char kNoiseTable[] = {
#embed "style_noise.bin"
};
static constexpr uint32_t kNoiseSize = 1u << 17;
static_assert(sizeof kNoiseTable == kNoiseSize);

uint32_t noiseRow(int y) { return ((12345u + 413293u * uint32_t(y)) >> 3) & (kNoiseSize - 1); }
int noiseAt(uint32_t row, int x) { return int8_t(kNoiseTable[(uint32_t(x) ^ row) & (kNoiseSize - 1)]); }
float noiseAmount(double percent) {
    const double n = std::floor((clampd(percent, 0.0, 100.0) * 255 + 50) / 100 + 1e-9);
    return float(n / (128.0 * 255.0));
}


EffectImage imageFromPixels(int x, int y, int w, int h, const float *rgba, Blend blend, float opacity, bool exterior,
                            const float *knockout) {
    EffectImage image;
    image.blend = blend;
    image.opacity = opacity;
    image.exterior = exterior;
    int left = w, right = -1, top = h, bottom = -1;
    for (int row = 0; row < h; ++row) {
        const float *line = rgba + std::size_t(row) * w * 4;
        for (int column = 0; column < w; ++column) {
            if (line[std::size_t(column) * 4 + 3] <= 0.f && (!knockout || knockout[std::size_t(row) * w + column] <= 0.f)) continue;
            left = std::min(left, column);
            right = std::max(right, column);
            top = std::min(top, row);
            bottom = std::max(bottom, row);
        }
    }
    if (right < left) return image;
    const int width = right - left + 1, height = bottom - top + 1;
    image.x = x + left;
    image.y = y + top;
    image.image = Surface(width, height);
    if (knockout) image.knockout = Surface(width, height);
    std::vector<float> line(knockout ? std::size_t(kTileSize) * 4 : 0);
    for (int row = 0; row < image.image.rows(); ++row)
        for (int column = 0; column < image.image.columns(); ++column) {
            const Rect r = image.image.tileRect(column, row);
            bool any = false, anyKnockout = false;
            for (int yy = r.y; yy < r.y + r.h && (!any || (knockout && !anyKnockout)); ++yy) {
                const std::size_t start = std::size_t(yy + top) * w + r.x + left;
                for (int xx = 0; xx < r.w; ++xx) {
                    any = any || rgba[(start + xx) * 4 + 3] > 0.f;
                    anyKnockout = anyKnockout || (knockout && knockout[start + xx] > 0.f);
                    if (any && (!knockout || anyKnockout)) break;
                }
            }
            if (!any && !anyKnockout) continue;
            for (int yy = r.y; yy < r.y + r.h; ++yy) {
                const std::size_t start = std::size_t(yy + top) * w + r.x + left;
                if (any) image.image.write({r.x, yy, r.w, 1}, rgba + start * 4);
                if (anyKnockout) {
                    for (int xx = 0; xx < r.w; ++xx) line[std::size_t(xx) * 4 + 3] = knockout[start + xx];
                    image.knockout.write({r.x, yy, r.w, 1}, line.data());
                }
            }
        }
    return image;
}

EffectImage imageFromCoverage(const Plane &coverage, const float rgb[3], Blend blend, float opacity, bool exterior) {
    EffectImage image;
    image.blend = blend;
    image.opacity = opacity;
    image.exterior = exterior;
    const int w = coverage.w, h = coverage.h;
    int left = w, right = -1, top = h, bottom = -1;
    for (int row = 0; row < h; ++row) {
        const float *line = coverage.v.data() + std::size_t(row) * w;
        for (int column = 0; column < w; ++column) {
            if (line[column] <= 0.f) continue;
            left = std::min(left, column);
            right = std::max(right, column);
            top = std::min(top, row);
            bottom = std::max(bottom, row);
        }
    }
    if (right < left) return image;
    const int width = right - left + 1, height = bottom - top + 1;
    image.x = coverage.x + left;
    image.y = coverage.y + top;
    image.image = Surface(width, height);
    std::vector<float> pixels(std::size_t(kTileSize) * kTileSize * 4);
    for (int row = 0; row < image.image.rows(); ++row)
        for (int column = 0; column < image.image.columns(); ++column) {
            const Rect r = image.image.tileRect(column, row);
            float low = 2.f, high = -1.f;
            for (int yy = r.y; yy < r.y + r.h; ++yy) {
                const float *from = coverage.v.data() + std::size_t(yy + top) * w + (r.x + left);
                for (int xx = 0; xx < r.w; ++xx) {
                    low = std::min(low, from[xx]);
                    high = std::max(high, from[xx]);
                }
            }
            if (high <= 0.f) continue;
            if (low == high && r.w == kTileSize && r.h == kTileSize) {
                image.image.setSolidTile(column, row, {rgb[0], rgb[1], rgb[2], low});
                continue;
            }
            std::size_t i = 0;
            for (int yy = r.y; yy < r.y + r.h; ++yy) {
                const float *from = coverage.v.data() + std::size_t(yy + top) * w + (r.x + left);
                for (int xx = 0; xx < r.w; ++xx, i += 4) {
                    pixels[i] = rgb[0];
                    pixels[i + 1] = rgb[1];
                    pixels[i + 2] = rgb[2];
                    pixels[i + 3] = std::max(from[xx], 0.f);
                }
            }
            image.image.write(r, pixels.data());
        }
    return image;
}

}  // namespace oma::core::style
