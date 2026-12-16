#include "../common/parallel.h"
#include "paint.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace oma::core {

double tipDistance(const Tip &tip, double dx, double dy) {
    // the legacy engine’s generated brush: turn into the tip's frame, fold into one spike, stretch across.
    const double angle = std::round(tip.angle * 1000) / 1000 * M_PI / 180;
    const double c = std::cos(angle), s = std::sin(angle);
    double tx = c * dx - s * dy, ty = std::fabs(s * dx + c * dy);
    if (tip.spikes > 2) {
        const double step = 2 * M_PI / tip.spikes, cs = std::cos(-step), ss = std::sin(-step);
        for (double a = std::atan2(ty, tx); a > M_PI / tip.spikes; a -= step) {
            const double sx = tx, sy = ty;
            tx = cs * sx - ss * sy;
            ty = ss * sx + cs * sy;
        }
    }
    ty /= std::clamp(tip.roundness, 0.01, 1.0);
    switch (tip.shape) {
    case 1: return std::max(std::fabs(tx), std::fabs(ty));
    case 2: return std::fabs(tx) + std::fabs(ty);
    default: return std::hypot(tx, ty);
    }
}

namespace {

// the legacy engine’s smooth step for the falloff.
double gauss(double f) {
    if (f < -0.5) {
        f = -1 - f;
        return 2 * f * f;
    }
    if (f < 0.5) return 1 - 2 * f * f;
    f = 1 - f;
    return 2 * f * f;
}

double exponentFor(double hardness) {
    const double soft = 1 - std::clamp(hardness, 0.0, 1.0);
    return soft < 0.0000004 ? 1000000.0 : 0.4 / soft;
}

}  // namespace

double tipFalloff(double hardness, double d, double r) {
    if (!(r > 0) || d >= r) return 0;
    return gauss(std::pow(std::fabs(d) / r, exponentFor(hardness)));
}

double tipValue(const Tip &tip, double dx, double dy) {
    const double r = tip.diameter / 2, d = tipDistance(tip, dx, dy);
    if (tip.aliased) return r > 0 && d <= r ? 1 : 0;
    return tipFalloff(tip.hardness, d, r);
}

namespace {

// Rows on every core, for dabs big enough to be worth it.
void rows(int first, int last, std::size_t work, const std::function<void(int)> &body) {
    const int count = last - first;
    const int threads = work < 65536 ? 1 : std::clamp(int(std::thread::hardware_concurrency()), 1, std::max(1, count / 8));
    if (threads <= 1) {
        for (int y = first; y < last; ++y) body(y);
        return;
    }
    std::atomic<int> next{first};
    oma::runWorkers(threads, [&] {
        for (int y = next++; y < last; y = next++) body(y);
    });
}

// The falloff's running integral over x = d / r, tabulated, so a pixel's value is the falloff
// averaged over a pixel's width of distance: two lookups, and a hard edge becomes an exact ramp.
struct Profile {
    static constexpr int kSize = 4096;
    double hardness = -1;
    std::vector<double> integral;   // of the falloff from 0 to i / kSize
    void build(double h) {
        hardness = h;
        integral.assign(kSize + 2, 0);
        const double e = exponentFor(h);
        auto f = [&](double x) { return x >= 1 ? 0.0 : gauss(std::pow(x, e)); };
        double sum = 0;
        for (int i = 0; i < kSize; ++i) {
            // Simpson over each step: the falloff is smooth inside (0, 1).
            const double a = double(i) / kSize, b = double(i + 1) / kSize;
            sum += (f(a) + 4 * f((a + b) / 2) + f(b == 1 ? std::nextafter(1.0, 0.0) : b)) / (6.0 * kSize);
            integral[std::size_t(i) + 1] = sum;
        }
        integral[kSize + 1] = sum;
    }
    // The falloff's integral from 0 to x (x >= 0), in units of r.
    double upTo(double x) const {
        if (x >= 1) return integral[kSize];
        const double f = x * kSize;
        const int i = int(f);
        return integral[std::size_t(i)] + (f - i) * (integral[std::size_t(i) + 1] - integral[std::size_t(i)]);
    }
    // The falloff averaged over distances d - 1/2 .. d + 1/2 for radius r.
    double at(double d, double r) const {
        const double lo = (d - 0.5) / r, hi = (d + 0.5) / r;
        const double sum = lo >= 0 ? upTo(hi) - upTo(lo) : upTo(hi) + upTo(-lo);
        return std::clamp(sum * r, 0.0, 1.0);
    }
};

const Profile &profileFor(double hardness) {
    thread_local Profile cached;
    if (cached.hardness != hardness) cached.build(hardness);
    return cached;
}

}  // namespace

Coverage dab(const Tip &tip, double x, double y) {
    const double r = tip.diameter / 2;
    if (!(r > 0)) return {};
    if (tip.diameter < 1) {
        // Too small to sample: one pixel carrying the dab's area.
        Coverage one(Rect{int(std::floor(x)), int(std::floor(y)), 1, 1});
        one.values[0] = float(M_PI / 4 * tip.diameter * tip.diameter * std::clamp(tip.roundness, 0.01, 1.0));
        return one;
    }
    // A square's corners reach sqrt(2) further than its edge; the edge's ramp half a pixel more.
    const double reach = (r + 1) * (tip.shape == 1 ? M_SQRT2 : 1);
    const int x0 = int(std::floor(x - reach)), y0 = int(std::floor(y - reach));
    const int x1 = int(std::ceil(x + reach)), y1 = int(std::ceil(y + reach));
    Coverage out(Rect{x0, y0, x1 - x0, y1 - y0});
    const Profile &profile = profileFor(tip.hardness);
    std::atomic<bool> marked{false};
    rows(y0, y1, std::size_t(out.rect.w) * out.rect.h, [&](int py) {
        float *line = &out.values[std::size_t(py - y0) * out.rect.w];
        bool any = false;
        for (int px = x0; px < x1; ++px) {
            const double d = tipDistance(tip, px + 0.5 - x, py + 0.5 - y);
            const float value = tip.aliased ? (d <= r ? 1.f : 0.f) : d >= r + 0.5 ? 0.f : float(profile.at(d, r));
            line[px - x0] = value;
            any = any || value > 0;
        }
        if (any) marked = true;
    });
    const bool any = marked;
    // An aliased tip always marks the pixel under its centre.
    if (!any && tip.aliased) out.ref(int(std::floor(x)), int(std::floor(y))) = 1;
    return out;
}

TipImage::TipImage(int width, int height, const uint8_t *mask, const uint8_t *rgb) {
    static const std::vector<float> linear = [] {
        std::vector<float> table(256);
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            table[std::size_t(i)] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        return table;
    }();
    m_colour = rgb != nullptr;
    Level base;
    base.w = std::max(width, 0);
    base.h = std::max(height, 0);
    const std::size_t count = std::size_t(base.w) * base.h;
    base.a.resize(count);
    if (m_colour) base.c.resize(count * 3);
    for (std::size_t i = 0; i < count; ++i) {
        const float a = mask[i] / 255.f;
        base.a[i] = a;
        if (m_colour)
            for (int k = 0; k < 3; ++k) base.c[i * 3 + std::size_t(k)] = linear[rgb[i * 3 + std::size_t(k)]] * a;
    }
    m_levels.push_back(std::move(base));
    // Halve until a pixel or so: each texel the mean of the two by two below (outside counts empty).
    while (m_levels.size() < 16 && std::max(m_levels.back().w, m_levels.back().h) > 1) {
        const Level &from = m_levels.back();
        Level next;
        next.w = (from.w + 1) / 2;
        next.h = (from.h + 1) / 2;
        next.a.assign(std::size_t(next.w) * next.h, 0.f);
        if (m_colour) next.c.assign(next.a.size() * 3, 0.f);
        for (int y = 0; y < from.h; ++y)
            for (int x = 0; x < from.w; ++x) {
                const std::size_t s = std::size_t(y) * from.w + x, t = std::size_t(y / 2) * next.w + x / 2;
                next.a[t] += from.a[s] / 4;
                if (m_colour)
                    for (int k = 0; k < 3; ++k) next.c[t * 3 + std::size_t(k)] += from.c[s * 3 + std::size_t(k)] / 4;
            }
        m_levels.push_back(std::move(next));
    }
}

Coverage TipImage::dab(double size, double angle, double x, double y, bool aliased, std::vector<float> *colour) const {
    const Level &base = m_levels.front();
    const int largest = std::max(base.w, base.h);
    if (!(size > 0) || largest < 1) return {};
    const double scale = size / largest;
    // The level whose texels are at most two dab pixels wide; 2x2 samples when shrinking.
    std::size_t level = 0;
    while (level + 1 < m_levels.size() && scale * double(1 << (level + 1)) <= 1) ++level;
    const Level &l = m_levels[level];
    const double texel = double(1 << level);
    const bool shrink = scale < 1;
    const double reach = 0.5 * std::hypot(base.w, base.h) * scale + 1;
    const int x0 = int(std::floor(x - reach)), y0 = int(std::floor(y - reach));
    const int x1 = int(std::ceil(x + reach)), y1 = int(std::ceil(y + reach));
    Coverage out(Rect{x0, y0, x1 - x0, y1 - y0});
    const bool wantColour = m_colour && colour;
    if (wantColour) colour->assign(out.values.size() * 3, 0.f);
    const double turn = std::round(angle * 1000) / 1000 * M_PI / 180, c = std::cos(turn), s = std::sin(turn);
    // Bilinear coverage and premultiplied colour at a point in level texels (outside is empty).
    auto sample = [&](double u, double v, float *rgb) {
        u -= 0.5;
        v -= 0.5;
        const int i = int(std::floor(u)), j = int(std::floor(v));
        const float fu = float(u - i), fv = float(v - j);
        float a = 0;
        for (int dj = 0; dj < 2; ++dj)
            for (int di = 0; di < 2; ++di) {
                const int ti = i + di, tj = j + dj;
                if (ti < 0 || tj < 0 || ti >= l.w || tj >= l.h) continue;
                const float w = (di ? fu : 1 - fu) * (dj ? fv : 1 - fv);
                if (w == 0) continue;
                const std::size_t at = std::size_t(tj) * l.w + ti;
                a += w * l.a[at];
                if (rgb)
                    for (int k = 0; k < 3; ++k) rgb[k] += w * l.c[at * 3 + std::size_t(k)];
            }
        return a;
    };
    rows(y0, y1, std::size_t(out.rect.w) * out.rect.h * (shrink ? 4 : 1), [&](int py) {
        for (int px = x0; px < x1; ++px) {
            float a = 0, rgb[3] = {0, 0, 0};
            const int n = shrink ? 2 : 1;
            for (int sy = 0; sy < n; ++sy)
                for (int sx = 0; sx < n; ++sx) {
                    const double dx = px + (sx + 0.5) / n - x, dy = py + (sy + 0.5) / n - y;
                    // Into the tip's frame, then its texels.
                    const double u = (c * dx - s * dy) / scale + base.w / 2.0, v = (s * dx + c * dy) / scale + base.h / 2.0;
                    a += sample(u / texel, v / texel, wantColour ? rgb : nullptr);
                }
            a /= float(n * n);
            const std::size_t at = std::size_t(py - y0) * out.rect.w + std::size_t(px - x0);
            if (wantColour && a > 0)
                for (int k = 0; k < 3; ++k) (*colour)[at * 3 + std::size_t(k)] = rgb[k] / float(n * n) / a;
            out.values[at] = aliased ? (a >= 0.5f ? 1.f : 0.f) : std::min(a, 1.f);
        }
    });
    return out;
}

float StrokeBuffer::at(int x, int y) const {
    const auto found = m_tiles.find(int64_t(y >= 0 ? y / kTile : -1) << 32 | uint32_t(x >= 0 ? x / kTile : -1));
    if (x < 0 || y < 0 || found == m_tiles.end()) return 0;
    return found->second[std::size_t(y % kTile) * kTile + x % kTile];
}

float &StrokeBuffer::ref(int x, int y) {
    auto &tile = m_tiles[int64_t(y / kTile) << 32 | uint32_t(x / kTile)];
    if (tile.empty()) tile.assign(std::size_t(kTile) * kTile, 0.f);
    return tile[std::size_t(y % kTile) * kTile + x % kTile];
}

void StrokeBuffer::deposit(const Coverage &d, double ceiling, double flow, bool build, int width, int height,
                           const float *colour) {
    const Rect area = d.rect.intersected({0, 0, width, height});
    if (area.empty()) return;
    const float cap = float(ceiling), rate = float(flow);
    // Tile by tile, so each pixel costs no lookup.
    for (int ty = area.y / kTile; ty <= (area.y + area.h - 1) / kTile; ++ty)
        for (int tx = area.x / kTile; tx <= (area.x + area.w - 1) / kTile; ++tx) {
            const Rect piece = Rect{tx * kTile, ty * kTile, kTile, kTile}.intersected(area);
            const int64_t key = int64_t(ty) << 32 | uint32_t(tx);
            auto &tile = m_tiles[key];
            if (tile.empty()) tile.assign(std::size_t(kTile) * kTile, 0.f);
            float *hue = nullptr;
            if (colour) {
                auto &plane = m_colour[key];
                if (plane.empty()) plane.assign(std::size_t(kTile) * kTile * 4, 0.f);
                hue = plane.data();
            }
            for (int y = piece.y; y < piece.y + piece.h; ++y) {
                const std::size_t from = std::size_t(y - d.rect.y) * d.rect.w + std::size_t(piece.x - d.rect.x);
                const float *v = &d.values[from];
                const std::size_t into = std::size_t(y - ty * kTile) * kTile + std::size_t(piece.x - tx * kTile);
                float *m = &tile[into];
                for (int i = 0; i < piece.w; ++i) {
                    if (v[i] <= 0) continue;
                    const float was = m[i];
                    if (build) {
                        m[i] += (1 - m[i]) * v[i] * cap * rate;
                    } else {
                        const float target = cap * v[i];
                        if (target > m[i]) m[i] += (target - m[i]) * rate;
                    }
                    if (hue && m[i] > was) {
                        // What this dab adds takes its colour; what was there keeps its own.
                        const float share = (m[i] - was) / m[i];
                        float *h = hue + (into + std::size_t(i)) * 4;
                        const float *c = colour + (from + std::size_t(i)) * 4;
                        for (int k = 0; k < 4; ++k) h[k] += (c[k] - h[k]) * share;
                    }
                }
            }
        }
    m_touched = m_touched.united(area);
}

void StrokeBuffer::readRow(int x, int y, int w, float *out) const {
    std::fill(out, out + w, 0.f);
    if (y < 0) return;
    for (int i = std::max(0, -x); i < w;) {
        const int px = x + i, tx = px / kTile;
        const int span = std::min(w - i, (tx + 1) * kTile - px);
        const auto found = m_tiles.find(int64_t(y / kTile) << 32 | uint32_t(tx));
        if (found != m_tiles.end())
            std::copy_n(&found->second[std::size_t(y % kTile) * kTile + (px - tx * kTile)], span, out + i);
        i += span;
    }
}

void StrokeBuffer::readColourRow(int x, int y, int w, float *out) const {
    std::fill(out, out + std::size_t(w) * 4, 0.f);
    if (y < 0) return;
    for (int i = std::max(0, -x); i < w;) {
        const int px = x + i, tx = px / kTile;
        const int span = std::min(w - i, (tx + 1) * kTile - px);
        const auto found = m_colour.find(int64_t(y / kTile) << 32 | uint32_t(tx));
        if (found != m_colour.end())
            std::copy_n(&found->second[(std::size_t(y % kTile) * kTile + std::size_t(px - tx * kTile)) * 4], std::size_t(span) * 4,
                        out + std::size_t(i) * 4);
        i += span;
    }
}

void DabSpacer::begin(const StrokePoint &at, const std::function<void(const StrokePoint &)> &place) {
    m_last = at;
    m_carried = 0;
    place(at);
}

void DabSpacer::moveTo(const StrokePoint &to, const std::function<double(double)> &spacing,
                       const std::function<void(const StrokePoint &)> &place) {
    const double distance = std::hypot(to.x - m_last.x, to.y - m_last.y);
    if (distance > 0) {
        double travelled = 0;
        for (int guard = 0; guard < 1000000; ++guard) {
            const double t = travelled / distance;
            const double step = std::max(spacing(m_last.pressure + (to.pressure - m_last.pressure) * t), 0.1);
            const double need = step - m_carried;
            if (travelled + need > distance) {
                m_carried += distance - travelled;
                break;
            }
            travelled += need;
            m_carried = 0;
            const double u = travelled / distance;
            place({m_last.x + (to.x - m_last.x) * u, m_last.y + (to.y - m_last.y) * u,
                   m_last.pressure + (to.pressure - m_last.pressure) * u});
        }
    }
    m_last = to;
}

StrokePoint Smoother::add(const StrokePoint &p) {
    m_recent.push_back(p);
    if (int(m_recent.size()) > m_quality) m_recent.erase(m_recent.begin());
    double x = 0, y = 0, total = 0;
    const int n = int(m_recent.size());
    for (int i = 0; i < n; ++i) {
        const int age = n - 1 - i;
        const double w = std::exp(-double(age) * age / (2 * m_factor));
        x += m_recent[std::size_t(i)].x * w;
        y += m_recent[std::size_t(i)].y * w;
        total += w;
    }
    return {x / total, y / total, p.pressure};
}

double curveValue(const std::vector<double> &xy, double p) {
    const int count = int(xy.size() / 2);
    if (count < 2 || !std::isfinite(p)) return 0;
    p = std::clamp(p, 0.0, 1.0);
    int i = 1;
    while (i < count - 1 && xy[std::size_t(2 * i)] < p) ++i;
    const double x0 = xy[std::size_t(2 * i - 2)], x1 = xy[std::size_t(2 * i)];
    const double t = x1 > x0 ? (p - x0) / (x1 - x0) : 0;
    return xy[std::size_t(2 * i - 1)] + t * (xy[std::size_t(2 * i + 1)] - xy[std::size_t(2 * i - 1)]);
}

}  // namespace oma::core
