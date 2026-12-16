// The Filter menu's filters that have no Smart Filter kernel (see psmenu.h). Each works on the
// layer's premultiplied encoded values over the layer and the canvas, and lays its geometry out
// over the frame (the selection's bounds, else the canvas); outside the frame a pixel is left as it
// was. Blurs repeat the edge of what they read; distortions sample bilinearly and take the reference editor’s
// choice of what lies past the frame.
#include "psmenu.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>

#include "../../common/parallel.h"
#include "../psd/descriptor.h"
#include "params.h"

namespace oma::core::filters {

namespace {

constexpr double kPi = 3.14159265358979323846;
// The largest region a filter works on (4 floats a pixel), and a smaller one for the filters that
// keep sums of every pixel.
constexpr std::size_t kMaxPixels = std::size_t(1) << 27;
constexpr std::size_t kMaxSummed = std::size_t(1) << 25;

uint32_t hash(uint32_t a) {
    a ^= a >> 16;
    a *= 0x7feb352dU;
    a ^= a >> 15;
    a *= 0x846ca68bU;
    a ^= a >> 16;
    return a;
}
// A repeatable random number in [0, 1) for a seed, a place and a use.
double random01(uint32_t seed, int x, int y, int k) {
    const uint32_t h = hash(seed ^ hash(uint32_t(x) * 0x9E3779B1U ^ hash(uint32_t(y) * 0x85EBCA6BU + uint32_t(k) * 0xC2B2AE35U + 1U)));
    return h / 4294967296.0;
}

double lerp(double a, double b, double t) { return a + (b - a) * t; }
float luminance(const float *p) { return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]; }

// The settings by their dialog names, within their bounds.
struct Settings {
    std::map<std::string, double> values;
    double operator()(const char *name) const {
        const auto it = values.find(name);
        return it == values.end() ? 0 : it->second;
    }
    int index(const char *name) const { return int(std::lround((*this)(name))); }
};

Settings readSettings(const psd::Descriptor &d) {
    Settings s;
    for (const Param &p : paramsFor(d.classId)) {
        double v = readParam(d, p);
        if (!std::isfinite(v)) v = p.fallback;
        s.values[p.name] = std::clamp(v, p.minimum, p.maximum);
    }
    return s;
}

// Premultiplied RGBA over a region.
struct Plane {
    Rect r;
    std::vector<float> p;
    Plane() = default;
    explicit Plane(const Rect &region) : r(region), p(std::size_t(region.w) * region.h * 4, 0.f) {}
    float *at(int x, int y) { return &p[(std::size_t(y - r.y) * r.w + std::size_t(x - r.x)) * 4]; }
    const float *at(int x, int y) const { return &p[(std::size_t(y - r.y) * r.w + std::size_t(x - r.x)) * 4]; }
    // The nearest pixel of the region: its edge repeats past it.
    const float *clamped(int x, int y) const { return at(std::clamp(x, r.x, r.x + r.w - 1), std::clamp(y, r.y, r.y + r.h - 1)); }
    bool contains(int x, int y) const { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
};

bool inside(const Rect &f, int x, int y) { return x >= f.x && y >= f.y && x < f.x + f.w && y < f.y + f.h; }

enum Edge { kTransparent, kRepeat, kWrap };

// Where coordinate v of a frame axis reads; false past the frame when that is transparent.
bool edgeCoord(int v, int start, int size, Edge edge, int *out) {
    if (edge == kWrap) {
        int m = (v - start) % size;
        if (m < 0) m += size;
        *out = start + m;
        return true;
    }
    if (edge == kRepeat) {
        *out = std::clamp(v, start, start + size - 1);
        return true;
    }
    *out = v;
    return v >= start && v < start + size;
}

// Bilinear, at (x, y) with pixel centres at half-integers, past the frame as each axis's edge says.
void sample(const Plane &p, double x, double y, const Rect &f, Edge ex, Edge ey, float o[4]) {
    o[0] = o[1] = o[2] = o[3] = 0.f;
    if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 1e8 || std::fabs(y) > 1e8) return;
    const double fx = x - 0.5, fy = y - 0.5;
    const double bx = std::floor(fx), by = std::floor(fy);
    const int x0 = int(bx), y0 = int(by);
    const float tx = float(fx - bx), ty = float(fy - by);
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const float w = (i ? tx : 1.f - tx) * (j ? ty : 1.f - ty);
            if (w <= 0.f) continue;
            int sx, sy;
            if (!edgeCoord(x0 + i, f.x, f.w, ex, &sx) || !edgeCoord(y0 + j, f.y, f.h, ey, &sy)) continue;
            const float *q = p.clamped(sx, sy);
            for (int c = 0; c < 4; ++c) o[c] += w * q[c];
        }
}

void copyPixel(const Plane &src, Plane &out, int x, int y) { std::memcpy(out.at(x, y), src.at(x, y), 4 * sizeof(float)); }

// Unassociated colour of a premultiplied pixel (black where it is clear).
void straight(const float *p, float c[3]) {
    for (int k = 0; k < 3; ++k) c[k] = p[3] > 0.f ? p[k] / p[3] : 0.f;
}

// ---- distortions ---------------------------------------------------------------------------------

// out(x, y) = src at where(x + .5, y + .5) inside the frame.
template <class F> void distort(const Plane &src, Plane &out, const Rect &f, Edge ex, Edge ey, F &&where) {
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            if (!inside(f, x, y)) {
                copyPixel(src, out, x, y);
                continue;
            }
            double sx = x + 0.5, sy = y + 0.5;
            if (!where(sx, sy)) {
                copyPixel(src, out, x, y);
                continue;
            }
            sample(src, sx, sy, f, ex, ey, out.at(x, y));
        }
    });
}

void polar(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const bool toPolar = s.index("conversion") == 0;
    const double cx = f.x + f.w / 2.0, cy = f.y + f.h / 2.0, rx = f.w / 2.0, ry = f.h / 2.0;
    if (toPolar) {
        // The top row becomes the centre and the bottom row the rim; across is round the circle.
        distort(src, out, f, kWrap, kRepeat, [&](double &x, double &y) {
            const double dx = (x - cx) / rx, dy = (y - cy) / ry;
            double angle = std::atan2(dx, -dy);
            if (angle < 0) angle += 2 * kPi;
            x = f.x + angle / (2 * kPi) * f.w;
            y = f.y + std::hypot(dx, dy) * f.h;
            return true;
        });
    } else {
        distort(src, out, f, kRepeat, kRepeat, [&](double &x, double &y) {
            const double angle = (x - f.x) / f.w * 2 * kPi, r = (y - f.y) / f.h;
            x = cx + r * std::sin(angle) * rx;
            y = cy - r * std::cos(angle) * ry;
            return true;
        });
    }
}

void ripple(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    static const double wavelengths[] = {8, 18, 36};
    const double wavelength = wavelengths[std::clamp(s.index("size"), 0, 2)];
    const double amplitude = s("amount") / 100.0 * wavelength / 4;
    auto wave = [&](double t) {
        const double a = 2 * kPi * t / wavelength;
        return (std::sin(a) + 0.3 * std::sin(2.7 * a + 1.3)) / 1.3;
    };
    distort(src, out, f, kRepeat, kRepeat, [&](double &x, double &y) {
        const double nx = x + amplitude * wave(y), ny = y + amplitude * wave(x);
        x = nx;
        y = ny;
        return true;
    });
}

void spherize(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const double amount = s("amount") / 100.0;
    const int mode = s.index("mode");
    const double cx = f.x + f.w / 2.0, cy = f.y + f.h / 2.0, rx = f.w / 2.0, ry = f.h / 2.0;
    // How far out a radius r (0 .. 1 of the frame's ellipse) reads from: nearer the centre to
    // swell it, further out to shrink it.
    auto scale = [&](double r) {
        if (r <= 0 || r >= 1) return 1.0;
        const double g = amount >= 0 ? r * (0.5 + 0.5 * r * r) : r * (1.5 - 0.5 * r * r);
        return (r + (g - r) * std::fabs(amount)) / r;
    };
    distort(src, out, f, kRepeat, kRepeat, [&](double &x, double &y) {
        const double dx = (x - cx) / rx, dy = (y - cy) / ry;
        if (mode == 1) {
            x = cx + dx * scale(std::fabs(dx)) * rx;
        } else if (mode == 2) {
            y = cy + dy * scale(std::fabs(dy)) * ry;
        } else {
            const double k = scale(std::hypot(dx, dy));
            x = cx + dx * k * rx;
            y = cy + dy * k * ry;
        }
        return true;
    });
}

void twirl(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const double angle = s("angle") * kPi / 180;
    const double cx = f.x + f.w / 2.0, cy = f.y + f.h / 2.0, radius = std::min(f.w, f.h) / 2.0;
    distort(src, out, f, kRepeat, kRepeat, [&](double &x, double &y) {
        const double dx = x - cx, dy = y - cy, d = std::hypot(dx, dy);
        if (d >= radius) return true;
        const double t = 1 - d / radius, a = angle * t * t, c = std::cos(a), si = std::sin(a);
        x = cx + dx * c - dy * si;
        y = cy + dx * si + dy * c;
        return true;
    });
}

void pinch(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const double amount = s("amount") / 100.0;
    const double cx = f.x + f.w / 2.0, cy = f.y + f.h / 2.0, rx = f.w / 2.0, ry = f.h / 2.0;
    distort(src, out, f, kRepeat, kRepeat, [&](double &x, double &y) {
        const double dx = (x - cx) / rx, dy = (y - cy) / ry, r = std::hypot(dx, dy);
        if (r <= 0 || r >= 1) return true;
        // Positive amounts pull the middle in, negative ones push it out (half GEGL's exponent, so
        // 100% shrinks the middle smoothly instead of to a point).
        const double k = std::pow(std::sin(kPi / 2 * r), -amount / 2);
        x = cx + dx * k * rx;
        y = cy + dy * k * ry;
        return true;
    });
}

void waves(const Settings &s, const Plane &src, Plane &out, const Rect &f, uint32_t seed) {
    const int type = s.index("type"), count = std::max(1, s.index("generators"));
    double wl0 = s("wavelength-min"), wl1 = s("wavelength-max"), am0 = s("amplitude-min"), am1 = s("amplitude-max");
    if (wl0 > wl1) std::swap(wl0, wl1);
    if (am0 > am1) std::swap(am0, am1);
    const double sx = s("scale-x") / 100, sy = s("scale-y") / 100;
    auto shape = [&](double t) {
        const double v = std::sin(t);
        return type == 1 ? 2 / kPi * std::asin(v) : type == 2 ? (v >= 0 ? 1.0 : -1.0) : v;
    };
    // Each generator moves pixels across by a wave down the frame and down by one across it.
    std::vector<double> across(std::size_t(f.h), 0.0), down(std::size_t(f.w), 0.0);
    const double norm = 1 / std::sqrt(double(count));
    for (int g = 0; g < count; ++g) {
        const double lx = lerp(wl0, wl1, random01(seed, g, 1, 0)), ly = lerp(wl0, wl1, random01(seed, g, 1, 1));
        const double ax = lerp(am0, am1, random01(seed, g, 1, 2)), ay = lerp(am0, am1, random01(seed, g, 1, 3));
        const double px = random01(seed, g, 1, 4) * 2 * kPi, py = random01(seed, g, 1, 5) * 2 * kPi;
        for (int i = 0; i < f.h; ++i) across[std::size_t(i)] += ax * shape(2 * kPi * (i + 0.5) / lx + px) * norm * sx;
        for (int i = 0; i < f.w; ++i) down[std::size_t(i)] += ay * shape(2 * kPi * (i + 0.5) / ly + py) * norm * sy;
    }
    const Edge edge = s.index("undefined-areas") == 0 ? kWrap : kRepeat;
    distort(src, out, f, edge, edge, [&](double &x, double &y) {
        const int col = std::clamp(int(x) - f.x, 0, f.w - 1), row = std::clamp(int(y) - f.y, 0, f.h - 1);
        x += across[std::size_t(row)];
        y += down[std::size_t(col)];
        return true;
    });
}

// ---- blurs ---------------------------------------------------------------------------------------

void radialBlur(const Settings &s, const Plane &src, Plane &out, const Rect &f, uint32_t seed, bool legacy) {
    const double amount = s("amount") / 100;
    const bool zoom = s.index("method") == 1;
    const int quality = std::clamp(s.index("quality"), 0, 2);
    const double cx = f.x + f.w * s("center-x") / 100, cy = f.y + f.h * s("center-y") / 100;
    static const double density[] = {0.35, 0.7, 1.4};
    static const int most[] = {24, 64, 160};
    // The 10-unit spin control covers ten degrees. Zoom spans about 5%
    // of the centre-to-pixel distance at the same setting.
    const double spin = amount * (legacy ? .7 : kPi/1.8), reach = amount * (legacy ? .6 : .5);
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            if (!inside(f, x, y)) {
                copyPixel(src, out, x, y);
                continue;
            }
            const double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d = std::hypot(dx, dy);
            const double length = (zoom ? reach : spin) * d;
            const int n = std::clamp(int(std::ceil(length * density[quality] * (legacy ? 1 : 2))), 1, most[quality]);
            float *o = out.at(x, y);
            if (n == 1) {
                copyPixel(src, out, x, y);
                continue;
            }
            double sum[4] = {0, 0, 0, 0};
            for (int i = 0; i < n; ++i) {
                double t = (legacy ? double(i)/(n-1) : (i+.5)/n) - .5;
                if (quality == 0) t += (random01(seed, x, y, i) - 0.5) / n;
                double px, py;
                if (zoom) {
                    const double k = 1 + reach * t;
                    px = cx + dx * k;
                    py = cy + dy * k;
                } else {
                    const double a = spin * t, c = std::cos(a), si = std::sin(a);
                    px = cx + dx * c - dy * si;
                    py = cy + dx * si + dy * c;
                }
                float q[4];
                sample(src, px, py, f, kRepeat, kRepeat, q);
                for (int c = 0; c < 4; ++c) sum[c] += q[c];
            }
            for (int c = 0; c < 4; ++c) o[c] = float(sum[c] / n);
        }
    });
}

void smartBlur(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const double radius = s("radius");
    const float threshold = float(s("threshold") / 255);
    const int quality = std::clamp(s.index("quality"), 0, 2), mode = s.index("mode");
    static const double steps[] = {3, 6, 12};
    const double step = std::max(1.0, radius / steps[quality]);
    std::vector<std::pair<int, int>> offsets;
    for (double v = -std::floor(radius / step) * step; v <= radius + 1e-9; v += step)
        for (double u = -std::floor(radius / step) * step; u <= radius + 1e-9; u += step)
            if (u * u + v * v <= radius * radius + 1e-9) offsets.emplace_back(int(std::lround(u)), int(std::lround(v)));
    if (offsets.empty()) offsets.emplace_back(0, 0);
    auto differs = [&](const float *a, const float *b) {
        float ca[3], cb[3];
        straight(a, ca);
        straight(b, cb);
        float d = std::fabs(a[3] - b[3]);
        for (int k = 0; k < 3; ++k) d = std::max(d, std::fabs(ca[k] - cb[k]));
        return d > threshold;
    };
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            if (!inside(f, x, y)) {
                copyPixel(src, out, x, y);
                continue;
            }
            const float *p = src.at(x, y);
            float *o = out.at(x, y);
            bool edge = false;
            if (mode != 0)
                edge = differs(p, src.clamped(x + 1, y)) || differs(p, src.clamped(x - 1, y)) || differs(p, src.clamped(x, y + 1)) ||
                       differs(p, src.clamped(x, y - 1));
            if (mode == 1) {
                // white edges on black
                const float v = edge ? p[3] : 0.f;
                o[0] = o[1] = o[2] = v;
                o[3] = p[3];
                continue;
            }
            double sum[4] = {0, 0, 0, 0};
            int count = 0;
            for (const auto &[u, v] : offsets) {
                const float *q = src.clamped(x + u, y + v);
                if (differs(p, q)) continue;
                for (int c = 0; c < 4; ++c) sum[c] += q[c];
                ++count;
            }
            if (count == 0) {
                copyPixel(src, out, x, y);
            } else {
                for (int c = 0; c < 4; ++c) o[c] = float(sum[c] / count);
            }
            if (mode == 2 && edge) o[0] = o[1] = o[2] = o[3];
        }
    });
}

// Each row of a shape r pixels round: the first and last column it covers.
struct Spans {
    int radius = 0;
    std::vector<std::pair<int, int>> rows;
    double weight = 0;
};

Spans irisSpans(int radius, int sides, double rotation, double curvature) {
    Spans s;
    s.radius = radius;
    const double segment = 2 * kPi / sides, rim = radius + 0.5;
    for (int dy = -radius; dy <= radius; ++dy) {
        int first = 1, last = 0;
        for (int dx = -radius; dx <= radius; ++dx) {
            const double d = std::hypot(dx, dy);
            bool in = d == 0;
            if (!in) {
                double m = std::fmod(std::atan2(dy, dx) - rotation, segment);
                if (m < 0) m += segment;
                const double polygon = std::cos(kPi / sides) / std::cos(m - kPi / sides);
                in = d <= (polygon * (1 - curvature) + curvature) * rim;
            }
            if (in) {
                if (first > last) first = dx;
                last = dx;
            }
        }
        s.rows.emplace_back(first, last);
        if (first <= last) s.weight += last - first + 1;
    }
    return s;
}

bool lensBlur(const Settings &s, const Plane &src, Plane &out, const Rect &f, uint32_t seed, int depth, std::string *why) {
    const int radius = s.index("radius");
    const double brightness = s("brightness") / 100;
    const float threshold = float(s("threshold") / 255);
    const double noise = s("noise") / 100 * 0.25;
    Plane lit = src;
    if (brightness > 0)
        eachRow(lit.r.h, [&](int row) {
            for (int x = 0; x < lit.r.w; ++x) {
                float *p = &lit.p[(std::size_t(row) * lit.r.w + x) * 4];
                float c[3];
                straight(p, c);
                if (p[3] > 0 && luminance(c) >= threshold)
                    for (int k = 0; k < 3; ++k) p[k] *= float(1 + brightness * 3);
            }
        });
    if (radius > 0) {
        const std::size_t width = std::size_t(lit.r.w) + 2 * std::size_t(radius) + 1;
        if (width * std::size_t(lit.r.h) > kMaxSummed) {
            if (why) *why = "Lens Blur's area is too large to draw here.";
            return false;
        }
        const Spans iris = irisSpans(radius, 3 + std::clamp(s.index("shape"), 0, 5), s("rotation") * kPi / 180, s("curvature") / 100);
        // Running sums of each row, its edge repeated radius pixels past each side.
        std::vector<double> sums(width * std::size_t(lit.r.h) * 4);
        eachRow(lit.r.h, [&](int row) {
            double *line = &sums[width * std::size_t(row) * 4];
            double run[4] = {0, 0, 0, 0};
            for (int c = 0; c < 4; ++c) line[c] = 0;
            for (std::size_t i = 1; i < width; ++i) {
                const float *p = lit.clamped(lit.r.x + int(i) - 1 - radius, lit.r.y + row);
                for (int c = 0; c < 4; ++c) line[i * 4 + c] = run[c] += p[c];
            }
        });
        eachRow(out.r.h, [&](int row) {
            const int y = out.r.y + row;
            for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
                if (!inside(f, x, y)) {
                    copyPixel(src, out, x, y);
                    continue;
                }
                double sum[4] = {0, 0, 0, 0};
                for (int dy = -radius; dy <= radius; ++dy) {
                    const auto [first, last] = iris.rows[std::size_t(dy + radius)];
                    if (first > last) continue;
                    const int yy = std::clamp(y + dy, lit.r.y, lit.r.y + lit.r.h - 1) - lit.r.y;
                    const double *line = &sums[width * std::size_t(yy) * 4];
                    const std::size_t a = std::size_t(x - lit.r.x + first + radius), b = std::size_t(x - lit.r.x + last + radius + 1);
                    for (int c = 0; c < 4; ++c) sum[c] += line[b * 4 + c] - line[a * 4 + c];
                }
                float *o = out.at(x, y);
                for (int c = 0; c < 4; ++c) o[c] = float(sum[c] / iris.weight);
            }
        });
    } else {
        eachRow(out.r.h, [&](int row) {
            const int y = out.r.y + row;
            for (int x = out.r.x; x < out.r.x + out.r.w; ++x) std::memcpy(out.at(x, y), (inside(f, x, y) ? lit : src).at(x, y), 4 * sizeof(float));
        });
    }
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            float *o = out.at(x, y);
            if (!inside(f, x, y) || o[3] <= 0) continue;
            o[3] = std::min(o[3], 1.f);
            for (int k = 0; k < 3; ++k) {
                float v = o[k] / o[3];
                if (noise > 0) v += float((random01(seed, x, y, k) * 2 - 1) * noise);
                v = std::max(v, 0.f);
                if (depth != 32) v = std::min(v, 1.f);
                o[k] = v * o[3];
            }
        }
    });
    return true;
}

// ---- noise ---------------------------------------------------------------------------------------

void addNoise(const Settings &s, const Plane &src, Plane &out, const Rect &f, uint32_t seed, int depth, bool legacy) {
    const double amount = s("amount") / 100;
    const bool gaussian = s.index("distribution") == 1, mono = s.index("monochromatic") == 1;
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            const float *p = src.at(x, y);
            float *o = out.at(x, y);
            std::memcpy(o, p, 4 * sizeof(float));
            if (!inside(f, x, y) || p[3] <= 0) continue;
            for (int c = 0; c < 3; ++c) {
                const int k = mono ? 0 : c;
                double n;
                if (gaussian) {
                    const double u = std::max(random01(seed, x, y, 2 * k), 1e-12), v = random01(seed, x, y, 2 * k + 1);
                    n = std::sqrt(-2 * std::log(u)) * std::cos(2 * kPi * v) * amount * 0.4;
                } else {
                    // At 20% the reference editor’s uniform samples span +/-51 byte levels.
                    n = (random01(seed, x, y, k) * 2 - 1) * amount * (legacy ? .5 : 1);
                }
                float value = float(p[c] / p[3] + n);
                if (legacy || depth != 32) value = std::max(value, 0.f);
                if (depth != 32) value = std::min(value, 1.f);
                o[c] = value * p[3];
            }
        }
    });
}

// Crystallize assigns each pixel to a jittered Voronoi site, taking the
// site's colour. Project the pixel square onto the normal of the bisector
// and blend in premultiplied colour. Sites depend only on the lattice address,
// so no random state is shared between rows, previews or later redraws.
void crystallize(const Settings &s, const Plane &src, Plane &out, const Rect &frame) {
    // The Cell Size control is the lattice square's diagonal. Keep a
    // fractional pitch so adjacent settings always give different cells.
    const double pitch = s.index("cell-size") / std::sqrt(2.);
    const int cols = int((frame.w - 1) / pitch) + 1, rows = int((frame.h - 1) / pitch) + 1;
    auto boundary = [&](int i) { return int(std::ceil(i * pitch)); };
    struct Site {
        int x, y;
        const float *pixel;
    };
    auto site = [&](int i, int j) {
        const int left = boundary(i), top = boundary(j);
        const int width = std::min(boundary(i + 1), frame.w) - left;
        const int height = std::min(boundary(j + 1), frame.h) - top;
        const int x = frame.x + left + int(random01(0x43727374u, i, j, 0) * width);
        const int y = frame.y + top + int(random01(0x43727374u, i, j, 1) * height);
        return Site{x, y, src.at(x, y)};
    };
    out.p = src.p;
    eachRow(frame.h, [&](int row) {
        const int y = row + frame.y;
        const int lo = std::max(0, int(row / pitch) - 2), hi = std::min(rows - 1, int(row / pitch) + 2);
        // Reuse up to five neighbouring columns along this scan line.
        Site sites[5][5];
        int last = -1;
        for (int col = 0; col < cols; ++col) {
            const int end = std::min(cols - 1, col + 2);
            while (last < end) {
                ++last;
                for (int j = lo; j <= hi; ++j) sites[last % 5][j - lo] = site(last, j);
            }
            for (int x = boundary(col) + frame.x; x < std::min(frame.x + frame.w, boundary(col + 1) + frame.x); ++x) {
                const Site *a = nullptr, *b = nullptr;
                int first = std::numeric_limits<int>::max(), second = first;
                for (int i = std::max(0, col - 2); i <= end; ++i)
                    for (int j = lo; j <= hi; ++j) {
                        const Site &p = sites[i % 5][j - lo];
                        const int dx = x - p.x, dy = y - p.y, d = dx * dx + dy * dy;
                        if (d < first) {
                            b = a;
                            second = first;
                            a = &p;
                            first = d;
                        } else if (d < second) {
                            b = &p;
                            second = d;
                        }
                    }
                float *dst = out.at(x, y);
                if (!b || second - first >= 6 * pitch) {
                    std::copy_n(a->pixel, 4, dst);
                } else {
                    const float t = std::max(0., .5 - (second - first) / 2. / (std::abs(a->x - b->x) + std::abs(a->y - b->y)));
                    for (int c = 0; c < 4; ++c) dst[c] = a->pixel[c] * (1 - t) + b->pixel[c] * t;
                }
            }
        }
    });
}

// A box mean over a single-channel plane of w x h, its edge repeated (separable running sums).
void boxBlur(std::vector<float> &v, int w, int h, int radius) {
    if (radius <= 0 || w <= 0 || h <= 0) return;
    std::vector<float> tmp(v.size());
    const double n = 2.0 * radius + 1;
    eachRow(h, [&](int y) {
        const float *in = &v[std::size_t(y) * w];
        float *o = &tmp[std::size_t(y) * w];
        double sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += in[std::clamp(i, 0, w - 1)];
        for (int x = 0; x < w; ++x) {
            o[x] = float(sum / n);
            sum += in[std::min(x + radius + 1, w - 1)] - in[std::max(x - radius, 0)];
        }
    });
    eachRow(w, [&](int x) {
        double sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += tmp[std::size_t(std::clamp(i, 0, h - 1)) * w + x];
        for (int y = 0; y < h; ++y) {
            v[std::size_t(y) * w + x] = float(sum / n);
            sum += tmp[std::size_t(std::min(y + radius + 1, h - 1)) * w + x] - tmp[std::size_t(std::max(y - radius, 0)) * w + x];
        }
    });
}

void reduceNoise(const Settings &s, const Plane &src, Plane &out, const Rect &f, const Rect &canvas, int depth) {
    const double strength = s("strength"), preserve = s("preserve") / 100, colour = s("colour") / 100, sharpen = s("sharpen") / 100;
    const int w = src.r.w, h = src.r.h;
    const std::size_t n = std::size_t(w) * h;
    // Y, Cb, Cr of the straight colour, and alpha.
    std::vector<float> Y(n), Cb(n), Cr(n), A(n);
    for (std::size_t i = 0; i < n; ++i) {
        float c[3];
        straight(&src.p[i * 4], c);
        Y[i] = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
        Cb[i] = (c[2] - Y[i]) * 0.564f;
        Cr[i] = (c[0] - Y[i]) * 0.713f;
        A[i] = src.p[i * 4 + 3];
    }
    if (s.index("jpeg") == 1) {
        // Soften each 8 x 8 block's borders.
        for (std::vector<float> *plane : {&Y, &Cb, &Cr}) {
            std::vector<float> &v = *plane;
            for (int y = 0; y < h; ++y)
                for (int x = 1; x < w; ++x)
                    if ((src.r.x + x - canvas.x) % 8 == 0) {
                        float &a = v[std::size_t(y) * w + x - 1], &b = v[std::size_t(y) * w + x];
                        const float m = (a + b) / 2;
                        a = (a + m) / 2;
                        b = (b + m) / 2;
                    }
            for (int y = 1; y < h; ++y)
                if ((src.r.y + y - canvas.y) % 8 == 0)
                    for (int x = 0; x < w; ++x) {
                        float &a = v[std::size_t(y - 1) * w + x], &b = v[std::size_t(y) * w + x];
                        const float m = (a + b) / 2;
                        a = (a + m) / 2;
                        b = (b + m) / 2;
                    }
        }
    }
    if (strength > 0) {
        // Brightness: an edge-keeping (bilateral) average; Preserve Details narrows what counts as alike.
        const int radius = 1 + int(strength / 3);
        const double spatial = radius * 0.7;
        const double range = (0.015 + strength * 0.012) * (1 - 0.85 * preserve);
        std::vector<float> smoothed(n);
        eachRow(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const float centre = Y[std::size_t(y) * w + x];
                double sum = 0, weight = 0;
                for (int v = -radius; v <= radius; ++v)
                    for (int u = -radius; u <= radius; ++u) {
                        const std::size_t i = std::size_t(std::clamp(y + v, 0, h - 1)) * w + std::size_t(std::clamp(x + u, 0, w - 1));
                        const double d = Y[i] - centre;
                        const double k = A[i] * std::exp(-(u * u + v * v) / (2 * spatial * spatial) - d * d / (2 * range * range));
                        sum += k * Y[i];
                        weight += k;
                    }
                smoothed[std::size_t(y) * w + x] = weight > 0 ? float(sum / weight) : centre;
            }
        });
        Y = std::move(smoothed);
    }
    if (colour > 0) {
        const int radius = int(std::lround(colour * 6));
        boxBlur(Cb, w, h, radius);
        boxBlur(Cr, w, h, radius);
    }
    if (sharpen > 0) {
        std::vector<float> soft = Y;
        boxBlur(soft, w, h, 1);
        for (std::size_t i = 0; i < n; ++i) Y[i] += float(sharpen * 1.5 * (Y[i] - soft[i]));
    }
    eachRow(h, [&](int row) {
        const int y = src.r.y + row;
        for (int x = src.r.x; x < src.r.x + w; ++x) {
            if (!inside(f, x, y)) {
                copyPixel(src, out, x, y);
                continue;
            }
            const std::size_t i = std::size_t(row) * w + std::size_t(x - src.r.x);
            float c[3] = {Y[i] + Cr[i] / 0.713f, 0, Y[i] + Cb[i] / 0.564f};
            c[1] = (Y[i] - 0.299f * c[0] - 0.114f * c[2]) / 0.587f;
            float *o = out.at(x, y);
            for (int k = 0; k < 3; ++k) {
                float v = std::max(c[k], 0.f);
                if (depth != 32) v = std::min(v, 1.f);
                o[k] = v * A[i];
            }
            o[3] = A[i];
        }
    });
}

// ---- pixelate, render, stylize, video ---------------------------------------------------------------

void colorHalftone(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const double radius = s("radius"), cell = radius * std::sqrt(2.0);
    const double angles[3] = {s("angle-1"), s("angle-2"), s("angle-3")};
    const int w = src.r.w, h = src.r.h;
    for (int ch = 0; ch < 3; ++ch) {
        // The channel averaged over about a cell, then a dot at each cell of a grid turned to the
        // channel's angle, as large as the average there.
        std::vector<float> mean(std::size_t(w) * h);
        for (std::size_t i = 0; i < mean.size(); ++i) mean[i] = src.p[i * 4 + std::size_t(ch)];
        boxBlur(mean, w, h, std::max(1, int(cell / 2)));
        const double a = angles[ch] * kPi / 180, ca = std::cos(a), sa = std::sin(a);
        auto value = [&](double x, double y) {
            const int ix = std::clamp(int(std::floor(x)) - src.r.x, 0, w - 1), iy = std::clamp(int(std::floor(y)) - src.r.y, 0, h - 1);
            return std::clamp(double(mean[std::size_t(iy) * w + ix]), 0.0, 1.0);
        };
        eachRow(h, [&](int row) {
            const int y = src.r.y + row;
            for (int x = src.r.x; x < src.r.x + w; ++x) {
                if (!inside(f, x, y)) continue;
                const double X = x + 0.5, Y = y + 0.5;
                const double u = X * ca + Y * sa, v = -X * sa + Y * ca;
                const double i = std::floor(u / cell), j = std::floor(v / cell);
                double cover = 0;
                for (int dj = -1; dj <= 1; ++dj)
                    for (int di = -1; di <= 1; ++di) {
                        const double cu = (i + di + 0.5) * cell, cv = (j + dj + 0.5) * cell;
                        const double dot = radius * std::sqrt(value(cu * ca - cv * sa, cu * sa + cv * ca));
                        cover = std::max(cover, std::clamp(dot - std::hypot(u - cu, v - cv) + 0.5, 0.0, 1.0));
                    }
                out.at(x, y)[ch] = float(cover);
            }
        });
    }
    eachRow(h, [&](int row) {
        const int y = src.r.y + row;
        for (int x = src.r.x; x < src.r.x + w; ++x) {
            float *o = out.at(x, y);
            const float *p = src.at(x, y);
            if (!inside(f, x, y)) {
                std::memcpy(o, p, 4 * sizeof(float));
                continue;
            }
            for (int k = 0; k < 3; ++k) o[k] *= p[3];
            o[3] = p[3];
        }
    });
}

double valueNoise(double x, double y, uint32_t seed) {
    const double bx = std::floor(x), by = std::floor(y);
    const int ix = int(bx), iy = int(by);
    double tx = x - bx, ty = y - by;
    tx = tx * tx * (3 - 2 * tx);
    ty = ty * ty * (3 - 2 * ty);
    const double a = random01(seed, ix, iy, 7), b = random01(seed, ix + 1, iy, 7), c = random01(seed, ix, iy + 1, 7),
                 d = random01(seed, ix + 1, iy + 1, 7);
    return lerp(lerp(a, b, tx), lerp(c, d, tx), ty);
}

void clouds(const Plane &src, Plane &out, const Rect &f, const MenuContext &context) {
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            if (!inside(f, x, y)) {
                copyPixel(src, out, x, y);
                continue;
            }
            // Fractal noise, the largest features 128 pixels across, down to a pixel.
            double sum = 0, total = 0, amplitude = 0.5, frequency = 1.0 / 128;
            for (int octave = 0; octave < 8; ++octave) {
                sum += amplitude * valueNoise((x + 0.5) * frequency, (y + 0.5) * frequency, context.seed + uint32_t(octave) * 1013U);
                total += amplitude;
                amplitude *= 0.5;
                frequency *= 2;
            }
            const double v = std::clamp(0.5 + (sum / total - 0.5) * 2.2, 0.0, 1.0);
            float *o = out.at(x, y);
            for (int k = 0; k < 3; ++k) o[k] = float(lerp(context.foreground[k], context.background[k], v));
            o[3] = 1.f;
        }
    });
}

void lensFlare(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const double brightness = s("brightness") / 100;
    const int lens = std::clamp(s.index("lens"), 0, 3);
    static const double sizes[] = {1.0, 0.75, 1.25, 0.9};
    const double px = f.x + f.w * s("center-x") / 100, py = f.y + f.h * s("center-y") / 100;
    const double cx = f.x + f.w / 2.0, cy = f.y + f.h / 2.0;
    const double reach = std::max(1.0, std::hypot(f.w, f.h) / 2 * sizes[lens]);
    struct Ghost { double along, radius, strength, tint[3]; };
    static const Ghost ghosts[] = {{0.35, 0.03, 0.12, {0.6, 0.8, 1.0}}, {0.62, 0.06, 0.07, {0.9, 1.0, 0.6}},
                                   {1.25, 0.025, 0.15, {1.0, 0.6, 0.5}}, {1.6, 0.09, 0.05, {0.6, 0.7, 1.0}},
                                   {2.0, 0.045, 0.1, {0.8, 1.0, 0.8}}};
    eachRow(out.r.h, [&](int row) {
        const int y = out.r.y + row;
        for (int x = out.r.x; x < out.r.x + out.r.w; ++x) {
            const float *p = src.at(x, y);
            float *o = out.at(x, y);
            std::memcpy(o, p, 4 * sizeof(float));
            if (!inside(f, x, y) || p[3] <= 0) continue;
            const double dx = (x + 0.5 - px) / reach, dy = (y + 0.5 - py) / reach, d = std::hypot(dx, dy);
            const double core = std::exp(-(d / 0.035) * (d / 0.035)) + 0.55 * std::exp(-d / 0.12);
            const double halo = 0.18 * std::exp(-((d - 0.22) / 0.018) * ((d - 0.22) / 0.018));
            const double rays = 0.35 * std::pow(std::fabs(std::cos(3 * std::atan2(dy, dx))), 60) * std::exp(-d / 0.25);
            double flare[3] = {core + rays, core * 0.95 + rays * 0.9, core * 0.85 + rays * 0.8};
            const double tint[3] = {1.0, 0.75, 0.55};
            for (int k = 0; k < 3; ++k) flare[k] += halo * tint[k];
            if (lens == 3) {
                const double streak = 0.6 * std::exp(-std::fabs(dy) / 0.004) * std::exp(-std::fabs(dx) / 0.6);
                flare[0] += streak * 0.6;
                flare[1] += streak * 0.8;
                flare[2] += streak;
            }
            for (const Ghost &g : ghosts) {
                const double gx = (px + (cx - px) * g.along - (x + 0.5)) / reach, gy = (py + (cy - py) * g.along - (y + 0.5)) / reach;
                const double disc = std::clamp((g.radius - std::hypot(gx, gy)) / (g.radius * 0.3), 0.0, 1.0);
                for (int k = 0; k < 3; ++k) flare[k] += disc * g.strength * g.tint[k];
            }
            // Screened over the colour.
            for (int k = 0; k < 3; ++k) {
                const double c = p[k] / p[3], light = std::clamp(flare[k] * brightness, 0.0, 1.0);
                o[k] = float((1 - (1 - std::min(c, 1.0)) * (1 - light) + std::max(c - 1, 0.0)) * p[3]);
            }
        }
    });
}

bool oilPaint(const Settings &s, const Plane &src, Plane &out, const Rect &f, uint32_t seed, int depth, std::string *why) {
    const int w = src.r.w, h = src.r.h;
    const std::size_t n = std::size_t(w) * h;
    if (n > kMaxSummed) {
        if (why) *why = "Oil Paint's area is too large to draw here.";
        return false;
    }
    const int radius = std::clamp(int(std::lround(s("stylization") * s("scale") * 1.2 + 0.5)), 1, 40);
    const int passes = 1 + int(s("cleanliness") / 4);
    std::vector<float> cur = src.p;
    // Kuwahara: each pixel takes the mean of whichever of its four corner boxes varies least.
    for (int pass = 0; pass < passes; ++pass) {
        // Box means (r + 1 square, anchored at its top-left) of colour, brightness and its square.
        std::vector<float> mean(n * 6);
        for (std::size_t i = 0; i < n; ++i) {
            const float *p = &cur[i * 4];
            const float l = luminance(p);
            float *m = &mean[i * 6];
            std::copy_n(p, 4, m);
            m[4] = l;
            m[5] = l * l;
        }
        const int size = radius + 1;
        std::vector<float> tmp(n * 6);
        eachRow(h, [&](int y) {
            double sum[6] = {0, 0, 0, 0, 0, 0};
            for (int i = 0; i < size; ++i)
                for (int c = 0; c < 6; ++c) sum[c] += mean[(std::size_t(y) * w + std::size_t(std::min(i, w - 1))) * 6 + c];
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 6; ++c) tmp[(std::size_t(y) * w + x) * 6 + c] = float(sum[c] / size);
                for (int c = 0; c < 6; ++c)
                    sum[c] += mean[(std::size_t(y) * w + std::size_t(std::min(x + size, w - 1))) * 6 + c] - mean[(std::size_t(y) * w + x) * 6 + c];
            }
        });
        eachRow(w, [&](int x) {
            double sum[6] = {0, 0, 0, 0, 0, 0};
            for (int i = 0; i < size; ++i)
                for (int c = 0; c < 6; ++c) sum[c] += tmp[(std::size_t(std::min(i, h - 1)) * w + x) * 6 + c];
            for (int y = 0; y < h; ++y) {
                for (int c = 0; c < 6; ++c) mean[(std::size_t(y) * w + x) * 6 + c] = float(sum[c] / size);
                for (int c = 0; c < 6; ++c)
                    sum[c] += tmp[(std::size_t(std::min(y + size, h - 1)) * w + x) * 6 + c] - tmp[(std::size_t(y) * w + x) * 6 + c];
            }
        });
        std::vector<float> next(n * 4);
        eachRow(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const float *best = nullptr;
                float least = std::numeric_limits<float>::max();
                for (int q = 0; q < 4; ++q) {
                    const int bx = std::clamp(x - (q & 1 ? 0 : radius), 0, w - 1), by = std::clamp(y - (q & 2 ? 0 : radius), 0, h - 1);
                    const float *m = &mean[(std::size_t(by) * w + bx) * 6];
                    const float variance = m[5] - m[4] * m[4];
                    // The first always stands until a steadier one is found: a spread too large to
                    // measure (a 32-bit highlight) compares as neither more nor less.
                    if (!best || variance < least) {
                        least = variance;
                        best = m;
                    }
                }
                std::copy_n(best, 4, &next[(std::size_t(y) * w + x) * 4]);
            }
        });
        cur = std::move(next);
    }
    const bool lighting = s.index("lighting") == 1;
    const double angle = s("angle") * kPi / 180, shine = s("shine") / 10, bristle = s("bristle") / 10;
    // Light from the angle, 45 degrees up: brush ridges (brightness, with bristle grain) catch it.
    const double lx = std::cos(angle) * 0.7071, ly = -std::sin(angle) * 0.7071, lz = 0.7071;
    auto height = [&](int x, int y) {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        const float *p = &cur[(std::size_t(y) * w + x) * 4];
        return double(luminance(p)) + bristle * 0.08 * (random01(seed, x + src.r.x, (y + src.r.y) / 3, 11) - 0.5);
    };
    eachRow(h, [&](int row) {
        const int y = src.r.y + row;
        for (int x = src.r.x; x < src.r.x + w; ++x) {
            if (!inside(f, x, y)) {
                copyPixel(src, out, x, y);
                continue;
            }
            const int ix = x - src.r.x;
            const float *p = &cur[(std::size_t(row) * w + ix) * 4];
            float *o = out.at(x, y);
            std::copy_n(p, 4, o);
            if (!lighting || p[3] <= 0) continue;
            const double gx = (height(ix + 1, row) - height(ix - 1, row)) * 6, gy = (height(ix, row + 1) - height(ix, row - 1)) * 6;
            const double len = std::sqrt(gx * gx + gy * gy + 1);
            const double light = ((-gx * lx - gy * ly + lz) / len - lz) * shine * 0.6;
            for (int k = 0; k < 3; ++k) {
                float v = float(o[k] / o[3] + light);
                v = std::max(v, 0.f);
                if (depth != 32) v = std::min(v, 1.f);
                o[k] = v * o[3];
            }
        }
    });
    return true;
}

void wind(const Settings &s, const Plane &src, Plane &out, const Rect &f, uint32_t seed) {
    const int method = std::clamp(s.index("method"), 0, 2);
    // From the right, the streaks run off to the left.
    const int step = s.index("direction") == 0 ? -1 : 1;
    const int longest = method == 1 ? 60 : 30;
    const float strength = method == 1 ? 0.95f : 0.65f;
    out.p = src.p;
    eachRow(f.h, [&](int row) {
        const int y = f.y + row;
        if (y < out.r.y || y >= out.r.y + out.r.h) return;
        const int start = step < 0 ? f.x + f.w - 1 : f.x, end = step < 0 ? f.x - 1 : f.x + f.w;
        if (method == 2) {
            // Stagger: runs of the row slid downwind.
            int shift = 0, left = 0;
            for (int x = start; x != end; x += step) {
                if (left <= 0) {
                    const bool slide = random01(seed, x, y, 3) < 0.3;
                    shift = slide ? 1 + int(random01(seed, x, y, 4) * 16) : 0;
                    left = 8 + int(random01(seed, x, y, 5) * 32);
                }
                --left;
                const int from = std::clamp(x - step * shift, f.x, f.x + f.w - 1);
                std::memcpy(out.at(x, y), src.at(from, y), 4 * sizeof(float));
            }
            return;
        }
        float trail[4] = {0, 0, 0, 0};
        int remaining = 0, length = 1;
        for (int x = start; x != end; x += step) {
            const float *p = src.at(x, y);
            const int upwind = x - step;
            if (upwind >= f.x && upwind < f.x + f.w) {
                const float *q = src.at(upwind, y);
                if (std::fabs(luminance(p) - luminance(q)) > 0.12f && random01(seed, x, y, 0) < 0.5) {
                    std::copy_n(luminance(p) > luminance(q) ? p : q, 4, trail);
                    length = remaining = std::max(2, int(longest * (0.3 + 0.7 * random01(seed, x, y, 1))));
                }
            }
            if (remaining > 0) {
                const float t = strength * float(remaining) / float(length);
                float *o = out.at(x, y);
                for (int c = 0; c < 4; ++c) o[c] = p[c] * (1 - t) + trail[c] * t;
                --remaining;
            }
        }
    });
}

void deinterlace(const Settings &s, const Plane &src, Plane &out, const Rect &f) {
    const int dropped = s.index("eliminate") == 0 ? 1 : 0;   // odd fields: rows 1, 3, 5 ... of the frame
    const bool interpolate = s.index("create") == 1;
    out.p = src.p;
    eachRow(f.h, [&](int row) {
        if (row % 2 != dropped) return;
        const int y = f.y + row;
        const bool above = row > 0, below = row + 1 < f.h;
        for (int x = f.x; x < f.x + f.w; ++x) {
            float *o = out.at(x, y);
            if (interpolate && above && below) {
                const float *a = src.at(x, y - 1), *b = src.at(x, y + 1);
                for (int c = 0; c < 4; ++c) o[c] = (a[c] + b[c]) / 2;
            } else if (above || below) {
                std::memcpy(o, src.at(x, above ? y - 1 : y + 1), 4 * sizeof(float));
            }
        }
    });
}

const char *const kClasses[] = {"Bokh", "RdlB", "SmrB", "Plr ", "Rple", "Sphr", "Twrl", "Pnch", "Wave", "AdNs", "Crst",
                                "denoise", "ClrH", "Clds", "LnsF", "oilPaint", "Wnd ", "Dntr"};

}  // namespace

bool menuFilter(const std::string &classId) {
    for (const char *c : kClasses)
        if (classId == c) return true;
    return false;
}

bool runMenuFilter(const psd::Descriptor &settings, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth,
                   const MenuContext &context, std::string *why) {
    const std::string &cls = settings.classId;
    if (!menuFilter(cls)) {
        if (why) *why = "This filter cannot be drawn yet.";
        return false;
    }
    const Settings s = readSettings(settings);
    // Clouds draws on empty layers; the rest need pixels.
    if (rect.empty() && cls != "Clds") return true;
    const Rect roi = canvas.empty() ? rect : rect.united(canvas);
    if (roi.empty()) return true;
    if (std::size_t(roi.w) * std::size_t(roi.h) > kMaxPixels) {
        if (why) *why = "This filter's area is too large to draw here.";
        return false;
    }
    // The layer, premultiplied, over the layer and the canvas (clear outside its own pixels).
    Plane src(roi);
    for (int y = rect.y; y < rect.y + rect.h; ++y)
        for (int x = rect.x; x < rect.x + rect.w; ++x) {
            const float *from = &rgba[(std::size_t(y - rect.y) * rect.w + std::size_t(x - rect.x)) * 4];
            float *to = src.at(x, y);
            const float a = std::isfinite(from[3]) ? std::clamp(from[3], 0.f, 1.f) : 0.f;
            for (int c = 0; c < 3; ++c) to[c] = std::isfinite(from[c]) ? from[c] * a : 0.f;
            to[3] = a;
        }
    Rect frame = context.frame.intersected(roi);
    if (frame.empty()) frame = canvas.empty() ? roi : canvas.intersected(roi);
    if (frame.empty()) return true;
    Plane out(roi);
    const uint32_t seed = context.seed;
    bool ok = true;
    if (cls == "Bokh") ok = lensBlur(s, src, out, frame, seed, depth, why);
    else if (cls == "RdlB") radialBlur(s, src, out, frame, seed, context.legacy);
    else if (cls == "Crst") crystallize(s, src, out, frame);
    else if (cls == "SmrB") smartBlur(s, src, out, frame);
    else if (cls == "Plr ") polar(s, src, out, frame);
    else if (cls == "Rple") ripple(s, src, out, frame);
    else if (cls == "Sphr") spherize(s, src, out, frame);
    else if (cls == "Twrl") twirl(s, src, out, frame);
    else if (cls == "Pnch") pinch(s, src, out, frame);
    else if (cls == "Wave") waves(s, src, out, frame, seed);
    else if (cls == "AdNs") addNoise(s, src, out, frame, seed, depth, context.legacy);
    else if (cls == "denoise") reduceNoise(s, src, out, frame, canvas.empty() ? roi : canvas, depth);
    else if (cls == "ClrH") colorHalftone(s, src, out, frame);
    else if (cls == "Clds") clouds(src, out, frame, context);
    else if (cls == "LnsF") lensFlare(s, src, out, frame);
    else if (cls == "oilPaint") ok = oilPaint(s, src, out, frame, seed, depth, why);
    else if (cls == "Wnd ") wind(s, src, out, frame, seed);
    else if (cls == "Dntr") deinterlace(s, src, out, frame);
    if (!ok) return false;
    // Back to straight colour.
    rgba.assign(out.p.size(), 0.f);
    for (std::size_t i = 0; i < out.p.size(); i += 4) {
        const float a = std::clamp(out.p[i + 3], 0.f, 1.f);
        if (!(a > 0.f)) continue;
        for (int c = 0; c < 3; ++c) rgba[i + std::size_t(c)] = out.p[i + std::size_t(c)] / a;
        rgba[i + 3] = a;
    }
    rect = roi;
    return true;
}

}  // namespace oma::core::filters
