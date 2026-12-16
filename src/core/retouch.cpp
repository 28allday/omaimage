#include "retouch.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <future>
#include <vector>

namespace oma::core {

float dodgeBurn(float value, bool burn, int range, double exposure) {
    const double e = std::clamp(exposure, 0.0, 1.0) * (burn ? -1 : 1);
    const double v = std::clamp(double(value), 0.0, 1.0);
    double out = v;
    switch (range) {
    case 0: {   // shadows: dodge lifts toward white, burn pulls toward black, most where it is dark
        const double f = std::abs(e) / 3;
        if (e >= 0) out = f + v - f * v;
        else out = v < f ? 0 : (v - f) / (1 - f);
        break;
    }
    case 2:     // highlights: a gain
        out = (1 + e / 3) * v;
        break;
    default: {  // midtones: a gamma
        const double f = e < 0 ? 1 - e / 3 : 1 / (1 + e);
        out = std::pow(v, f);
        break;
    }
    }
    return float(std::clamp(out, 0.0, 1.0));
}

Kernel3 convolveKernel(bool sharpen, double rate) {
    const double r = std::clamp(rate, 0.0, 1.0);
    Kernel3 k;
    if (sharpen) {
        // The divisor falls from 512 (a whisper) to 64 (strong).
        const double divisor = 512 - r * 448;
        k.centre = float(divisor + 8);
        k.side = -1;
        k.divisor = float(divisor);
    } else {
        // The centre keeps 8/9 of the pixel at rate 0 and 1/33 of it at rate 1.
        const double centre = 64 + r * (0.25 - 64);
        k.centre = float(centre);
        k.side = 1;
        k.divisor = float(centre + 8);
    }
    return k;
}

void convolve3(const float *source, int w, int h, const Kernel3 &kernel, float *out) {
    const int stride = w + 2;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double alpha = 0, colour[3] = {0, 0, 0};
            for (int dy = 0; dy < 3; ++dy)
                for (int dx = 0; dx < 3; ++dx) {
                    const float *p = source + (std::size_t(y + dy) * stride + std::size_t(x + dx)) * 4;
                    const double weight = (dx == 1 && dy == 1 ? kernel.centre : kernel.side) * double(p[3]);
                    alpha += weight;
                    for (int c = 0; c < 3; ++c) colour[c] += weight * p[c];
                }
            const float *centre = source + (std::size_t(y + 1) * stride + std::size_t(x + 1)) * 4;
            float *o = out + (std::size_t(y) * w + std::size_t(x)) * 4;
            for (int c = 0; c < 3; ++c)
                o[c] = std::abs(alpha) > 1e-9 ? float(std::clamp(colour[c] / alpha, 0.0, 1.0)) : centre[c];
            o[3] = float(std::clamp(alpha / kernel.divisor, 0.0, 1.0));
        }
}

namespace {

// Laplace's equation by multigrid, one channel at a time. A level holds u and b, the right-hand
// side of L u = b, where L sums a point's four neighbours less four times the point. Fixed points
// (free = 0) hold their values. Past the grid's edge counts as zero, which is what the corrections
// on the coarser levels need; the finest level's free points never reach its edge.
struct Level {
    int w = 0, h = 0;
    std::vector<uint8_t> free;
    std::vector<float> u, b;
};

// Gauss-Seidel, red points then black.
void smooth(Level &l, int sweeps) {
    const int w = l.w, h = l.h;
    for (int sweep = 0; sweep < sweeps; ++sweep)
        for (int parity = 0; parity < 2; ++parity)
            for (int y = 0; y < h; ++y) {
                const std::size_t row = std::size_t(y) * w;
                for (int x = (y + parity) & 1; x < w; x += 2) {
                    const std::size_t i = row + std::size_t(x);
                    if (!l.free[i]) continue;
                    float sum = 0;
                    if (x > 0) sum += l.u[i - 1];
                    if (x < w - 1) sum += l.u[i + 1];
                    if (y > 0) sum += l.u[i - std::size_t(w)];
                    if (y < h - 1) sum += l.u[i + std::size_t(w)];
                    l.u[i] = (sum - l.b[i]) * 0.25f;
                }
            }
}

// b - L u on the free points.
void residual(const Level &l, std::vector<float> &r) {
    const int w = l.w, h = l.h;
    r.assign(l.u.size(), 0.f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + std::size_t(x);
            if (!l.free[i]) continue;
            float sum = -4 * l.u[i];
            if (x > 0) sum += l.u[i - 1];
            if (x < w - 1) sum += l.u[i + 1];
            if (y > 0) sum += l.u[i - std::size_t(w)];
            if (y < h - 1) sum += l.u[i + std::size_t(w)];
            r[i] = l.b[i] - sum;
        }
}

// A coarse grid's point at (x, y) sits on the fine grid's (2x, 2y).
Level coarser(const Level &f) {
    Level c;
    c.w = (f.w - 1) / 2 + 1;
    c.h = (f.h - 1) / 2 + 1;
    c.free.assign(std::size_t(c.w) * c.h, 0);
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x) c.free[std::size_t(y) * c.w + std::size_t(x)] = f.free[std::size_t(2 * y) * f.w + std::size_t(2 * x)];
    c.u.assign(c.free.size(), 0.f);
    c.b = c.u;
    return c;
}

// Bilinear from the coarse grid at a fine point: on a coarse point, its value; between two, their
// mean; between four, theirs.
float between(const Level &c, int x, int y) {
    const int x0 = x / 2, y0 = y / 2, x1 = x & 1 ? x0 + 1 : x0, y1 = y & 1 ? y0 + 1 : y0;
    auto at = [&](int xx, int yy) {
        return xx < 0 || yy < 0 || xx >= c.w || yy >= c.h ? 0.f : c.u[std::size_t(yy) * c.w + std::size_t(xx)];
    };
    return 0.25f * (at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1));
}

void vcycle(std::vector<Level> &levels, std::size_t k) {
    Level &fine = levels[k];
    if (k + 1 == levels.size()) {
        smooth(fine, 4 * (fine.w + fine.h));
        return;
    }
    smooth(fine, 3);
    std::vector<float> r;
    residual(fine, r);
    // Each coarse point takes the residuals around it weighted 4 2 1 by nearness: four times their
    // average, as the coarse grid's spacing is twice the fine one's.
    Level &coarse = levels[k + 1];
    std::fill(coarse.u.begin(), coarse.u.end(), 0.f);
    std::fill(coarse.b.begin(), coarse.b.end(), 0.f);
    for (int y = 0; y < coarse.h; ++y)
        for (int x = 0; x < coarse.w; ++x) {
            const std::size_t j = std::size_t(y) * coarse.w + std::size_t(x);
            if (!coarse.free[j]) continue;
            float b = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int fx = 2 * x + dx, fy = 2 * y + dy;
                    if (fx < 0 || fy < 0 || fx >= fine.w || fy >= fine.h) continue;
                    b += float((2 - std::abs(dx)) * (2 - std::abs(dy))) * 0.25f * r[std::size_t(fy) * fine.w + std::size_t(fx)];
                }
            coarse.b[j] = b;
        }
    vcycle(levels, k + 1);
    for (int y = 0; y < fine.h; ++y)
        for (int x = 0; x < fine.w; ++x) {
            const std::size_t i = std::size_t(y) * fine.w + std::size_t(x);
            if (fine.free[i]) fine.u[i] += between(coarse, x, y);
        }
    smooth(fine, 3);
}

// Solves L u = 0 on a level's free points, its fixed points holding the boundary. Returns the
// cycles the finest level took.
int solve(Level &top) {
    if (top.w > 24 && top.h > 24) {
        // Start from the answer on every other point, so the cycles below only refine it.
        Level c = coarser(top);
        for (int y = 0; y < c.h; ++y)
            for (int x = 0; x < c.w; ++x) {
                const std::size_t j = std::size_t(y) * c.w + std::size_t(x);
                c.u[j] = top.u[std::size_t(2 * y) * top.w + std::size_t(2 * x)];
                // A coarse point on the grid's edge stays fixed, as the fine edge is.
                if (x == 0 || y == 0 || x == c.w - 1 || y == c.h - 1) c.free[j] = 0;
            }
        (void)solve(c);
        for (int y = 0; y < top.h; ++y)
            for (int x = 0; x < top.w; ++x) {
                const std::size_t i = std::size_t(y) * top.w + std::size_t(x);
                if (top.free[i]) top.u[i] = between(c, std::min(x, 2 * (c.w - 1)), std::min(y, 2 * (c.h - 1)));
            }
    }
    std::vector<Level> levels;
    levels.push_back(std::move(top));
    while (levels.back().w > 5 && levels.back().h > 5) levels.push_back(coarser(levels.back()));
    // Until a whole cycle moves nothing by more than two thirds of a 16-bit step.
    std::vector<float> before;
    int cycles = 0;
    while (cycles < 40) {
        before = levels[0].u;
        vcycle(levels, 0);
        ++cycles;
        float change = 0;
        for (std::size_t i = 0; i < before.size(); ++i) change = std::max(change, std::abs(levels[0].u[i] - before[i]));
        if (change < 1e-5f) break;
    }
    top = std::move(levels[0]);
    return cycles;
}

}  // namespace

int healPatch(const float *source, const float *dest, const float *mask, int w, int h, float *out, bool clip) {
    const std::size_t n = std::size_t(std::max(w, 0)) * std::max(h, 0);
    std::vector<uint8_t> free(n, 0);
    std::size_t freePoints = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + std::size_t(x);
            free[i] = mask[i] > 0 && x > 0 && y > 0 && x < w - 1 && y < h - 1;
            freePoints += free[i];
        }
    // Each channel is its own problem: the difference between destination and source, made as
    // smooth as can be inside while meeting the boundary. A channel whose boundary is one value
    // throughout is that value inside (alpha, usually); the others run side by side.
    std::vector<float> correction[4];
    int cycles[4] = {0, 0, 0, 0};
    std::vector<std::future<void>> running;
    for (int c = 0; c < 4; ++c) {
        std::vector<float> &u = correction[c];
        u.resize(n);
        double sum = 0;
        float lo = INFINITY, hi = -INFINITY;
        std::size_t fixed = 0;
        for (std::size_t i = 0; i < n; ++i) {
            u[i] = dest[i * 4 + std::size_t(c)] - source[i * 4 + std::size_t(c)];
            if (free[i]) continue;
            sum += u[i];
            lo = std::min(lo, u[i]);
            hi = std::max(hi, u[i]);
            ++fixed;
        }
        const float mean = fixed ? float(sum / double(fixed)) : 0.f;
        for (std::size_t i = 0; i < n; ++i)
            if (free[i]) u[i] = mean;
        if (!freePoints || !fixed || lo == hi) continue;
        auto work = [&u, &free, w, h, &cycles, c] {
            Level l;
            l.w = w;
            l.h = h;
            l.free = free;
            l.u = std::move(u);
            l.b.assign(l.u.size(), 0.f);
            cycles[c] = solve(l);
            u = std::move(l.u);
        };
        if (freePoints < 4096) work();
        else running.push_back(std::async(std::launch::async, work));
    }
    for (auto &r : running) r.get();
    for (std::size_t i = 0; i < n; ++i)
        for (int c = 0; c < 4; ++c) {
            const std::size_t k = i * 4 + std::size_t(c);
            const float healed = source[k] + correction[c][i];
            out[k] = free[i] ? (clip ? std::clamp(healed, 0.f, 1.f) : healed) : dest[k];
        }
    return *std::max_element(cycles, cycles + 4);
}

}  // namespace oma::core
