#include "transform.h"
#include "transformrows.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace oma::core::transform {

namespace {

void parallelRows(int count, const std::function<void(int)> &body) {
    static detail::RowWorkers workers;
    workers.run(count, body);
}

// Solves a n x n system in place (row major, augmented with the right-hand side). False when singular.
bool solve(std::vector<double> &a, int n, double *x) {
    for (int c = 0; c < n; ++c) {
        int pivot = c;
        for (int r = c + 1; r < n; ++r)
            if (std::fabs(a[r * (n + 1) + c]) > std::fabs(a[pivot * (n + 1) + c])) pivot = r;
        if (std::fabs(a[pivot * (n + 1) + c]) < 1e-12) return false;
        if (pivot != c)
            for (int k = 0; k <= n; ++k) std::swap(a[c * (n + 1) + k], a[pivot * (n + 1) + k]);
        for (int r = 0; r < n; ++r) {
            if (r == c) continue;
            const double f = a[r * (n + 1) + c] / a[c * (n + 1) + c];
            if (f == 0) continue;
            for (int k = c; k <= n; ++k) a[r * (n + 1) + k] -= f * a[c * (n + 1) + k];
        }
    }
    for (int r = 0; r < n; ++r) x[r] = a[r * (n + 1) + n] / a[r * (n + 1) + r];
    return true;
}

// Moves points to their centroid and scales them to an average distance of sqrt 2, for a
// well-conditioned solve; the map that does it.
Projective normalising(const double p[8], double out[8]) {
    double cx = 0, cy = 0;
    for (int i = 0; i < 8; i += 2) cx += p[i] / 4, cy += p[i + 1] / 4;
    double spread = 0;
    for (int i = 0; i < 8; i += 2) spread += std::hypot(p[i] - cx, p[i + 1] - cy) / 4;
    const double s = spread > 1e-12 ? std::sqrt(2.0) / spread : 1;
    for (int i = 0; i < 8; i += 2) out[i] = (p[i] - cx) * s, out[i + 1] = (p[i + 1] - cy) * s;
    Projective t;
    t.m[0] = s, t.m[2] = -cx * s, t.m[4] = s, t.m[5] = -cy * s;
    return t;
}

double cross(double ax, double ay, double bx, double by) { return ax * by - ay * bx; }

// The corners in drawing order (around the quad): top left, top right, bottom right, bottom left.
void ring(const double q[8], double r[8]) {
    const int order[4] = {0, 1, 3, 2};
    for (int i = 0; i < 4; ++i) r[i * 2] = q[order[i] * 2], r[i * 2 + 1] = q[order[i] * 2 + 1];
}

bool insideRing(const double r[8], double x, double y, double sign) {
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        if (cross(r[j * 2] - r[i * 2], r[j * 2 + 1] - r[i * 2 + 1], x - r[i * 2], y - r[i * 2 + 1]) * sign < -1e-9) return false;
    }
    return true;
}

// Keys' cubic, a = -0.5 (Catmull-Rom).
inline float cubicWeight(float t) {
    t = std::fabs(t);
    if (t < 1) return (1.5f * t - 2.5f) * t * t + 1;
    if (t < 2) return ((-0.5f * t + 2.5f) * t - 4) * t + 2;
    return 0;
}

}  // namespace

bool Projective::map(double x, double y, double *ox, double *oy) const {
    const double w = m[6] * x + m[7] * y + m[8];
    if (!(std::fabs(w) > 1e-300)) return false;
    *ox = (m[0] * x + m[1] * y + m[2]) / w;
    *oy = (m[3] * x + m[4] * y + m[5]) / w;
    return std::isfinite(*ox) && std::isfinite(*oy);
}

bool Projective::inverse(Projective *out) const {
    const double *a = m;
    const double c0 = a[4] * a[8] - a[5] * a[7], c1 = a[5] * a[6] - a[3] * a[8], c2 = a[3] * a[7] - a[4] * a[6];
    const double det = a[0] * c0 + a[1] * c1 + a[2] * c2;
    if (!std::isfinite(det) || std::fabs(det) < 1e-300) return false;
    Projective r;
    r.m[0] = c0, r.m[1] = a[2] * a[7] - a[1] * a[8], r.m[2] = a[1] * a[5] - a[2] * a[4];
    r.m[3] = c1, r.m[4] = a[0] * a[8] - a[2] * a[6], r.m[5] = a[2] * a[3] - a[0] * a[5];
    r.m[6] = c2, r.m[7] = a[1] * a[6] - a[0] * a[7], r.m[8] = a[0] * a[4] - a[1] * a[3];
    for (double &v : r.m) v /= det;
    *out = r;
    return true;
}

Projective Projective::then(const Projective &after) const {
    Projective r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double s = 0;
            for (int k = 0; k < 3; ++k) s += after.m[i * 3 + k] * m[k * 3 + j];
            r.m[i * 3 + j] = s;
        }
    const double scale = r.m[8];
    if (std::fabs(scale) > 1e-300 && std::isfinite(scale))
        for (double &v : r.m) v /= scale;
    return r;
}

bool Projective::affine() const {
    return std::fabs(m[6]) < 1e-12 * std::fabs(m[8]) && std::fabs(m[7]) < 1e-12 * std::fabs(m[8]);
}

void Projective::affine6(double a[6]) const {
    for (int i = 0; i < 6; ++i) a[i] = m[i] / m[8];
}

Projective Projective::translation(double dx, double dy) {
    Projective t;
    t.m[2] = dx;
    t.m[5] = dy;
    return t;
}

bool Projective::fromPoints(const double from[8], const double to[8], Projective *out) {
    // A parallelogram onto a parallelogram is affine: exact, with no perspective terms at all.
    auto parallelogram = [](const double q[8]) {
        const double tol = 1e-9 * (1 + std::fabs(q[0]) + std::fabs(q[1]) + std::fabs(q[6]) + std::fabs(q[7]));
        return std::fabs(q[0] + q[6] - q[2] - q[4]) < tol && std::fabs(q[1] + q[7] - q[3] - q[5]) < tol;
    };
    if (parallelogram(from) && parallelogram(to)) {
        // Solve with three points: (0 TL, 1 TR, 2 BL).
        const double ux = from[2] - from[0], uy = from[3] - from[1], vx = from[4] - from[0], vy = from[5] - from[1];
        const double det = ux * vy - uy * vx;
        if (std::fabs(det) < 1e-12) return false;
        const double pu[2] = {to[2] - to[0], to[3] - to[1]}, pv[2] = {to[4] - to[0], to[5] - to[1]};
        // M [u v] = [pu pv]  =>  M = [pu pv] [u v]^-1
        const double i00 = vy / det, i01 = -vx / det, i10 = -uy / det, i11 = ux / det;
        Projective r;
        r.m[0] = pu[0] * i00 + pv[0] * i10;
        r.m[1] = pu[0] * i01 + pv[0] * i11;
        r.m[3] = pu[1] * i00 + pv[1] * i10;
        r.m[4] = pu[1] * i01 + pv[1] * i11;
        r.m[2] = to[0] - r.m[0] * from[0] - r.m[1] * from[1];
        r.m[5] = to[1] - r.m[3] * from[0] - r.m[4] * from[1];
        *out = r;
        return true;
    }
    double f[8], t[8];
    const Projective tf = normalising(from, f), tt = normalising(to, t);
    std::vector<double> a(8 * 9, 0.0);
    for (int i = 0; i < 4; ++i) {
        const double x = f[i * 2], y = f[i * 2 + 1], X = t[i * 2], Y = t[i * 2 + 1];
        double *r0 = &a[(i * 2) * 9], *r1 = &a[(i * 2 + 1) * 9];
        r0[0] = x, r0[1] = y, r0[2] = 1, r0[6] = -x * X, r0[7] = -y * X, r0[8] = X;
        r1[3] = x, r1[4] = y, r1[5] = 1, r1[6] = -x * Y, r1[7] = -y * Y, r1[8] = Y;
    }
    double h[8];
    if (!solve(a, 8, h)) return false;
    Projective n;
    std::copy(h, h + 8, n.m);
    n.m[8] = 1;
    Projective back;
    if (!tt.inverse(&back)) return false;
    *out = tf.then(n).then(back);
    for (double v : out->m)
        if (!std::isfinite(v)) return false;
    return true;
}

bool convexQuad(const double quad[8]) {
    for (int i = 0; i < 8; ++i)
        if (!std::isfinite(quad[i])) return false;
    double r[8];
    ring(quad, r);
    double sign = 0;
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4, k = (i + 2) % 4;
        const double c = cross(r[j * 2] - r[i * 2], r[j * 2 + 1] - r[i * 2 + 1], r[k * 2] - r[j * 2], r[k * 2 + 1] - r[j * 2 + 1]);
        if (std::fabs(c) < 1e-9) return false;
        if (sign == 0) sign = c;
        else if ((c > 0) != (sign > 0)) return false;
    }
    return true;
}

void rectQuad(const Rect &r, double q[8]) {
    const double x0 = r.x, y0 = r.y, x1 = double(r.x) + r.w, y1 = double(r.y) + r.h;
    const double c[8] = {x0, y0, x1, y0, x0, y1, x1, y1};
    std::copy(c, c + 8, q);
}

Rect targetRect(const Projective &map, const Rect &source, int clip) {
    if (source.empty()) return {};
    if (clip == 1) return source;
    double s[8], q[8];
    rectQuad(source, s);
    for (int i = 0; i < 8; i += 2)
        if (!map.map(s[i], s[i + 1], &q[i], &q[i + 1])) return {};
    double left = q[0], right = q[0], top = q[1], bottom = q[1];
    for (int i = 0; i < 8; i += 2) {
        left = std::min(left, q[i]), right = std::max(right, q[i]);
        top = std::min(top, q[i + 1]), bottom = std::max(bottom, q[i + 1]);
    }
    const double limit = 300000;
    if (left < -limit || top < -limit || right > limit || bottom > limit) return {};
    if (clip == 0) {
        const int x0 = int(std::floor(left + 1e-6)), y0 = int(std::floor(top + 1e-6));
        const int x1 = int(std::ceil(right - 1e-6)), y1 = int(std::ceil(bottom - 1e-6));
        return {x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
    }
    double r[8];
    ring(q, r);
    double sign = 0;
    for (int i = 0; i < 4 && sign == 0; ++i) {
        const int j = (i + 1) % 4, k = (i + 2) % 4;
        sign = cross(r[j * 2] - r[i * 2], r[j * 2 + 1] - r[i * 2 + 1], r[k * 2] - r[j * 2], r[k * 2 + 1] - r[j * 2 + 1]);
    }
    if (sign == 0) return {};
    auto inside = [&](double x, double y) { return insideRing(r, x, y, sign); };
    if (clip == 3) {
        // The source's shape, as large as fits, about the quad's centre.
        double cx = 0, cy = 0;
        for (int i = 0; i < 8; i += 2) cx += q[i] / 4, cy += q[i + 1] / 4;
        const double aspect = double(source.w) / source.h;
        auto fits = [&](double hw) {
            const double hh = hw / aspect;
            return inside(cx - hw, cy - hh) && inside(cx + hw, cy - hh) && inside(cx - hw, cy + hh) && inside(cx + hw, cy + hh);
        };
        double lo = 0, hi = (right - left) / 2;
        for (int i = 0; i < 60; ++i) {
            const double mid = (lo + hi) / 2;
            (fits(mid) ? lo : hi) = mid;
        }
        const double hh = lo / aspect;
        const int x0 = int(std::ceil(cx - lo - 1e-6)), x1 = int(std::floor(cx + lo + 1e-6));
        const int y0 = int(std::ceil(cy - hh - 1e-6)), y1 = int(std::floor(cy + hh + 1e-6));
        return x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
    }
    // Crop to result: the largest upright rect of whole cells inside the quad (the largest
    // rectangle under a histogram, row by row), cells a pixel or a little more on huge results.
    const int x0 = int(std::floor(left)), y0 = int(std::floor(top));
    const int span = std::max(int(std::ceil(right)) - x0, int(std::ceil(bottom)) - y0);
    const int cell = std::max(1, (span + 2047) / 2048);
    const int cols = (int(std::ceil(right)) - x0 + cell - 1) / cell, rows = (int(std::ceil(bottom)) - y0 + cell - 1) / cell;
    if (cols <= 0 || rows <= 0) return {};
    std::vector<uint8_t> corner(std::size_t(cols + 1) * (rows + 1));
    for (int y = 0; y <= rows; ++y)
        for (int x = 0; x <= cols; ++x) corner[std::size_t(y) * (cols + 1) + x] = inside(x0 + double(x) * cell, y0 + double(y) * cell);
    std::vector<int> height(cols, 0);
    long long best = 0;
    Rect found;
    std::vector<int> stack;
    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
            const std::size_t a = std::size_t(y) * (cols + 1) + x, b = a + cols + 1;
            const bool full = corner[a] && corner[a + 1] && corner[b] && corner[b + 1];
            height[x] = full ? height[x] + 1 : 0;
        }
        stack.clear();
        for (int x = 0; x <= cols; ++x) {
            const int h = x < cols ? height[x] : 0;
            while (!stack.empty() && height[stack.back()] >= h) {
                const int top = height[stack.back()];
                stack.pop_back();
                const int start = stack.empty() ? 0 : stack.back() + 1;
                const long long area = (long long) top * (x - start);
                if (area > best) {
                    best = area;
                    found = {x0 + start * cell, y0 + (y - top + 1) * cell, (x - start) * cell, top * cell};
                }
            }
            stack.push_back(x);
        }
    }
    return found;
}

PreparedSource::PreparedSource(resize::Plane source) : pixels(std::move(source)) {
    if (pixels.channels == 4)
        for (std::size_t i = 0; i < pixels.v.size(); i += 4)
            for (int k = 0; k < 3; ++k) pixels.v[i + k] *= pixels.v[i + 3];
}

bool warp(const resize::Plane &source, float exterior, const Projective &map, int method, const Rect &target, resize::Plane *out) {
    Projective back;
    if (target.empty() || uint64_t(target.w) * target.h > 268435456ull ||
        (source.channels != 1 && source.channels != 4) || !map.inverse(&back)) return false;
    return warp(PreparedSource(source), exterior, map, method, target, out);
}

static bool drawWarp(const resize::Plane &source, float exterior, const Projective &map, int method,
                     const Rect &target, resize::Plane *plane, Surface *surface) {
    if (target.empty() || uint64_t(target.w) * target.h > 268435456ull) return false;
    Projective back;
    if (!map.inverse(&back)) return false;
    const int channels = source.channels, sw = source.w, sh = source.h;
    if (channels != 4 && (surface || channels != 1)) return false;
    // Colour is sampled premultiplied, so clear pixels lend nothing.
    const std::vector<float> &src = source.v;
    const float outsideValue = channels == 4 ? 0.f : exterior;
    auto fetch = [&](int x, int y, int k) -> float {
        return x < 0 || y < 0 || x >= sw || y >= sh ? outsideValue : src[(std::size_t(y) * sw + x) * channels + k];
    };
    const bool nearest = method == resize::Nearest, linear = method == resize::Bilinear;
    // One sample at a source position (pixel centres on whole numbers), into v[channels].
    auto sample = [&](double u, double v, bool cubic, float *o) {
        // A clipped target can map far outside the source. Leave room for
        // the cubic kernel's neighbouring taps before converting to int.
        constexpr double low = std::numeric_limits<int>::min() + 1.0;
        constexpr double high = std::numeric_limits<int>::max() - 1.0;
        if (u < low || v < low || u >= high || v >= high) {
            std::fill_n(o, channels, outsideValue);
            return;
        }
        if (nearest) {
            const int ix = int(std::floor(u + .5)), iy = int(std::floor(v + .5));
            for (int k = 0; k < channels; ++k) o[k] = fetch(ix, iy, k);
            return;
        }
        const int ix = int(std::floor(u)), iy = int(std::floor(v));
        const float fx = float(u - ix), fy = float(v - iy);
        if (!cubic) {
            const auto interpolate = [&](float topLeft, float topRight, float bottomLeft, float bottomRight) {
                return (topLeft * (1 - fx) + topRight * fx) * (1 - fy) +
                       (bottomLeft * (1 - fx) + bottomRight * fx) * fy;
            };
            if (channels == 4 && ix >= 0 && iy >= 0 && ix < sw - 1 && iy < sh - 1) {
                // All four taps are in the image. Each row contains two adjacent RGBA pixels.
                const float *top = src.data() + (std::size_t(iy) * sw + ix) * 4;
                const float *bottom = top + std::size_t(sw) * 4;
                for (int k = 0; k < 4; ++k)
                    o[k] = interpolate(top[k], top[k + 4], bottom[k], bottom[k + 4]);
            } else {
                for (int k = 0; k < channels; ++k)
                    o[k] = interpolate(fetch(ix, iy, k), fetch(ix + 1, iy, k),
                                       fetch(ix, iy + 1, k), fetch(ix + 1, iy + 1, k));
            }
            return;
        }
        float wx[4], wy[4];
        for (int i = 0; i < 4; ++i) wx[i] = cubicWeight(fx - (i - 1)), wy[i] = cubicWeight(fy - (i - 1));
        for (int k = 0; k < channels; ++k) {
            float sum = 0, lo = 1e30f, hi = -1e30f;
            for (int j = 0; j < 4; ++j) {
                float row = 0;
                for (int i = 0; i < 4; ++i) row += wx[i] * fetch(ix - 1 + i, iy - 1 + j, k);
                sum += wy[j] * row;
            }
            // No ringing past the four nearest values.
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const float n = fetch(ix + i, iy + j, k);
                    lo = std::min(lo, n), hi = std::max(hi, n);
                }
            o[k] = std::clamp(sum, lo, hi);
        }
    };
    const double ox = source.x + .5, oy = source.y + .5;
    // Points across the map's horizon come back from behind: only the side the source is on counts.
    const double side = map.w(source.x + sw / 2.0, source.y + sh / 2.0);
    auto from = [&](double X, double Y, double *sx, double *sy) { return back.map(X, Y, sx, sy) && map.w(*sx, *sy) * side > 0; };
    // For an upright translation or enlargement, each source coordinate depends
    // on just one output axis. Reuse the exact mapped positions, retaining the
    // general path for reductions, rotation and perspective. Limit the temporary
    // coordinate tables to 1 MiB.
    std::vector<double> columns, rows;
    bool separable = back.m[1] == 0 && back.m[3] == 0 && back.m[6] == 0 && back.m[7] == 0 &&
                     map.m[6] == 0 && map.m[7] == 0 && int64_t(target.w) + target.h <= 131072;
    if (separable) {
        columns.resize(target.w);
        rows.resize(target.h);
        const double X = target.x + .5, Y = target.y + .5;
        for (int col = 0; col < target.w && separable; ++col) {
            double sy, ax, ay;
            separable = from(X + col, Y, &columns[col], &sy);
            if (separable && !nearest)
                separable = from(X + col + 1, Y, &ax, &ay) &&
                            std::ceil(std::hypot(ax - columns[col], ay - sy) - 1e-6) <= 1;
        }
        for (int row = 0; row < target.h && separable; ++row) {
            double sx, bx, by;
            separable = from(X, Y + row, &sx, &rows[row]);
            if (separable && !nearest)
                separable = from(X, Y + row + 1, &bx, &by) &&
                            std::ceil(std::hypot(bx - sx, by - rows[row]) - 1e-6) <= 1;
        }
    }
    auto drawSpan = [&](int row, int first, int last, float *o) {
        float acc[4], one[4];
        for (int col = first; col < last; ++col, o += channels) {
            const double X = target.x + col + .5, Y = target.y + row + .5;
            double sx, sy;
            if (separable) { sx = columns[col]; sy = rows[row]; }
            else if (!from(X, Y, &sx, &sy)) continue;
            // How far one target pixel reaches in the source: more than one, and several samples
            // are averaged so a reduction does not alias.
            int nx = 1, ny = 1;
            if (!nearest && !separable) {
                double ax, ay, bx, by;
                if (from(X + 1, Y, &ax, &ay) && from(X, Y + 1, &bx, &by)) {
                    const double fx = std::hypot(ax - sx, ay - sy), fy = std::hypot(bx - sx, by - sy);
                    nx = int(std::clamp(std::ceil(fx - 1e-6), 1.0, 8.0));
                    ny = int(std::clamp(std::ceil(fy - 1e-6), 1.0, 8.0));
                }
            }
            if (nx == 1 && ny == 1) {
                sample(sx - ox, sy - oy, !linear, o);
            } else {
                std::fill(acc, acc + 4, 0.f);
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        double px, py;
                        if (!from(target.x + col + (i + .5) / nx, target.y + row + (j + .5) / ny, &px, &py)) continue;
                        sample(px - ox, py - oy, false, one);
                        for (int k = 0; k < channels; ++k) acc[k] += one[k];
                    }
                for (int k = 0; k < channels; ++k) o[k] = acc[k] / float(nx * ny);
            }
            if (channels == 4) {
                const float a = std::clamp(o[3], 0.f, 1.f);
                for (int k = 0; k < 3; ++k) o[k] = a > 1e-7f ? o[k] / a : 0.f;
                o[3] = a;
            }
        }
    };
    if (plane) {
        *plane = resize::Plane(target.x, target.y, target.w, target.h, channels, outsideValue);
        parallelRows(target.h, [&](int row) { drawSpan(row, 0, target.w, plane->row(row)); });
    } else {
        Surface result(target.w, target.h);
        // Pin one band at a time. The tile store may evict completed bands while
        // the workers fill distinct rows of the current one.
        const int batch = int(std::clamp<std::size_t>(tileBudget() / (kTileSamples * sizeof(float)), 1, 16));
        std::vector<TilePin> pins;
        pins.reserve(std::min(batch, result.columns()));
        for (int ty = 0; ty < result.rows(); ++ty) {
            const int top = ty * kTileSize;
            const int height = std::min(kTileSize, target.h - top);
            for (int tx = 0; tx < result.columns(); tx += batch) {
                const int count = std::min(batch, result.columns() - tx);
                for (int i = 0; i < count; ++i) pins.push_back(result.writableTile(tx + i, ty));
                parallelRows(height, [&](int row) {
                    for (int i = 0; i < count; ++i) {
                        const int left = (tx + i) * kTileSize;
                        drawSpan(top + row, left, std::min(target.w, left + kTileSize),
                                 pins[i].samples() + std::size_t(row) * kTileSize * 4);
                    }
                });
                pins.clear();
            }
        }
        *surface = std::move(result);
    }
    return true;
}

bool warp(const PreparedSource &prepared, float exterior, const Projective &map, int method, const Rect &target, resize::Plane *out) {
    return drawWarp(prepared.pixels, exterior, map, method, target, out, nullptr);
}

bool warpToSurface(const PreparedSource &prepared, const Projective &map, int method, const Rect &target, Surface *out) {
    return drawWarp(prepared.pixels, 0, map, method, target, nullptr, out);
}

}  // namespace oma::core::transform
