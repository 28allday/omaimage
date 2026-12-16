#include "paths.h"

#include "psd/vectormask.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace oma::core::paths {

namespace {

constexpr double kOne = 16777216.0;   // 8.24 fixed point

int32_t readFixed(const uint8_t *p) { return int32_t(uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]); }

void writeFixed(uint8_t *p, double fraction) {
    const double scaled = std::clamp(std::nearbyint(fraction * kOne), double(INT32_MIN), double(INT32_MAX));
    const uint32_t v = uint32_t(int32_t(scaled));
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}

void readPoint(const uint8_t *p, int width, int height, double &x, double &y) {
    y = readFixed(p) / kOne * height;
    x = readFixed(p + 4) / kOne * width;
}

void writePoint(uint8_t *p, double x, double y, int width, int height) {
    writeFixed(p, height > 0 ? y / height : 0);
    writeFixed(p + 4, width > 0 ? x / width : 0);
}

void put16(uint8_t *p, int v) {
    p[0] = uint8_t(uint16_t(v) >> 8);
    p[1] = uint8_t(uint16_t(v));
}

void cubic(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3, std::vector<double> &out) {
    const double span = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x3 - x2, y3 - y2);
    const int steps = std::clamp(int(std::ceil(std::sqrt(span) * 2)), 1, 256);
    for (int i = 1; i <= steps; ++i) {
        const double t = double(i) / steps, u = 1 - t;
        const double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        out.push_back(a * x0 + b * x1 + c * x2 + d * x3);
        out.push_back(a * y0 + b * y1 + c * y2 + d * y3);
    }
}

}  // namespace

double onGrid(double v, int size) {
    if (size <= 0) return v;
    return std::nearbyint(v / size * kOne) / kOne * size;
}

bool decode(const uint8_t *data, std::size_t size, int width, int height, Decoded &out) {
    out = Decoded();
    if (size % 26) return false;
    std::size_t knotsLeft = 0;
    for (std::size_t at = 0; at + 26 <= size; at += 26) {
        const uint8_t *r = data + at;
        const int selector = r[0] << 8 | r[1];
        switch (selector) {
        case 0: case 3: {
            if (knotsLeft) return false;   // the previous subpath came up short
            Stroke s;
            s.closed = selector == 0;
            knotsLeft = std::size_t(r[2]) << 8 | r[3];
            s.operation = int16_t(uint16_t(r[4] << 8 | r[5]));
            if (s.operation < -1 || s.operation > 3) s.operation = 1;
            out.strokes.push_back(std::move(s));
            break;
        }
        case 1: case 2: case 4: case 5: {
            if (out.strokes.empty() || !knotsLeft) return false;
            Knot k;
            readPoint(r + 2, width, height, k.inX, k.inY);
            readPoint(r + 10, width, height, k.x, k.y);
            readPoint(r + 18, width, height, k.outX, k.outY);
            k.linked = selector == 1 || selector == 4;
            out.strokes.back().knots.push_back(k);
            --knotsLeft;
            break;
        }
        case 6: out.hasFillRule = true; break;
        case 7: out.clipboard.assign(r, r + 26); break;
        case 8: out.initialFill = (r[2] << 8 | r[3]) != 0; break;
        default: break;
        }
    }
    return knotsLeft == 0;
}

std::vector<uint8_t> encode(const Decoded &path, int width, int height) {
    std::vector<uint8_t> out;
    const auto record = [&]() -> uint8_t * {
        out.resize(out.size() + 26, 0);
        return out.data() + out.size() - 26;
    };
    put16(record(), 6);   // fill rule
    if (!path.clipboard.empty() && path.clipboard.size() == 26) std::memcpy(record(), path.clipboard.data(), 26);
    if (path.initialFill) {
        uint8_t *r = record();
        put16(r, 8);
        put16(r + 2, 1);
    }
    for (const Stroke &s : path.strokes) {
        if (s.knots.empty()) continue;
        uint8_t *r = record();
        put16(r, s.closed ? 0 : 3);
        put16(r + 2, int(std::min<std::size_t>(s.knots.size(), 65535)));
        put16(r + 4, s.operation);
        for (std::size_t i = 0; i < std::min<std::size_t>(s.knots.size(), 65535); ++i) {
            const Knot &k = s.knots[i];
            uint8_t *n = record();
            put16(n, s.closed ? (k.linked ? 1 : 2) : (k.linked ? 4 : 5));
            writePoint(n + 2, k.inX, k.inY, width, height);
            writePoint(n + 10, k.x, k.y, width, height);
            writePoint(n + 18, k.outX, k.outY, width, height);
        }
    }
    return out;
}

bool coverage(const Decoded &path, int width, int height, std::vector<float> &out) {
    Decoded closed = path;
    for (Stroke &s : closed.strokes) s.closed = true;
    std::vector<uint8_t> block{0, 0, 0, 3, 0, 0, 0, 0};   // a vector mask's header: version 3, no flags
    const std::vector<uint8_t> records = encode(closed, width, height);
    block.insert(block.end(), records.begin(), records.end());
    psd::VectorMask drawn;
    if (!psd::rasterizeVectorMask(block.data(), block.size(), width, height, drawn)) return false;
    out.assign(std::size_t(width) * height, drawn.outside);
    for (int y = 0; y < drawn.height; ++y)
        for (int x = 0; x < drawn.width; ++x) {
            const int cx = drawn.x + x, cy = drawn.y + y;
            if (cx >= 0 && cy >= 0 && cx < width && cy < height) out[std::size_t(cy) * width + cx] = drawn.coverage[std::size_t(y) * drawn.width + x];
        }
    return std::any_of(out.begin(), out.end(), [](float v) { return v > 0; });
}

std::vector<uint8_t> mapped(const uint8_t *data, std::size_t size, const std::function<void(double &x, double &y)> &map,
                            int fromWidth, int fromHeight, int toWidth, int toHeight) {
    std::vector<uint8_t> out(data, data + size);
    for (std::size_t at = 0; at + 26 <= size; at += 26) {
        uint8_t *r = out.data() + at;
        const int selector = r[0] << 8 | r[1];
        if (selector != 1 && selector != 2 && selector != 4 && selector != 5) continue;
        for (int p = 0; p < 3; ++p) {
            double x = 0, y = 0;
            readPoint(r + 2 + p * 8, fromWidth, fromHeight, x, y);
            map(x, y);
            writePoint(r + 2 + p * 8, x, y, toWidth, toHeight);
        }
    }
    return out;
}

std::vector<double> polyline(const Stroke &s) {
    std::vector<double> out;
    if (s.knots.empty()) return out;
    out = {s.knots[0].x, s.knots[0].y};
    for (std::size_t i = 0; i + 1 < s.knots.size(); ++i) {
        const Knot &a = s.knots[i], &b = s.knots[i + 1];
        cubic(a.x, a.y, a.outX, a.outY, b.inX, b.inY, b.x, b.y, out);
    }
    if (s.closed && s.knots.size() > 1) {
        const Knot &a = s.knots.back(), &b = s.knots.front();
        cubic(a.x, a.y, a.outX, a.outY, b.inX, b.inY, b.x, b.y, out);
    }
    return out;
}

bool nearest(const Decoded &path, double x, double y, double &nx, double &ny) {
    double best = std::numeric_limits<double>::max();
    bool any = false;
    for (const Stroke &s : path.strokes) {
        const std::vector<double> line = polyline(s);
        if (line.size() == 2) {
            const double d = std::hypot(line[0] - x, line[1] - y);
            if (d < best) best = d, nx = line[0], ny = line[1], any = true;
        }
        for (std::size_t i = 2; i + 1 < line.size(); i += 2) {
            const double ax = line[i - 2], ay = line[i - 1], bx = line[i], by = line[i + 1];
            const double vx = bx - ax, vy = by - ay, len = vx * vx + vy * vy;
            const double t = len > 0 ? std::clamp(((x - ax) * vx + (y - ay) * vy) / len, 0.0, 1.0) : 0;
            const double px = ax + t * vx, py = ay + t * vy, d = std::hypot(px - x, py - y);
            if (d < best) best = d, nx = px, ny = py, any = true;
        }
    }
    return any;
}

}  // namespace oma::core::paths
