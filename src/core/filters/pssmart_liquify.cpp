#include "pssmart.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "../psd/descriptor.h"

namespace oma::core::filters {

namespace {

using psd::Descriptor;
using psd::DescriptorValue;

enum { MODE_FLOAT, MODE_16, MODE_8 };

constexpr std::size_t kMaxPixels = std::size_t(1) << 27;
constexpr double kSqrt2 = 1.4142135623730950488;

template <class A, class B, class C> inline auto CLAMP(A x, B lo, C hi) {
    using T = std::common_type_t<A, B, C>;
    return x > hi ? T(hi) : (x < lo ? T(lo) : T(x));
}

inline double code(float v, int mode) {
    const double c = CLAMP(v, 0.0f, 1.0f);
    if (mode == MODE_8) return std::floor(c * 255 + 0.5);
    if (mode == MODE_16) return std::floor(c * 32768 + 0.5);
    return c;
}
inline double topOf(int mode) { return mode == MODE_8 ? 255.0 : mode == MODE_16 ? 32768.0 : 1.0; }

inline uint32_t le32(const uint8_t *p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

struct Mesh {
    int nx = 0, ny = 0;
    std::vector<float> v;   // ny x nx x 2, in node spacings
};

// The mesh of an LqMe block; false when it is not one this reads.
bool decodeMesh(const uint8_t *d, std::size_t n, Mesh &mesh) {
    if (n < 64 || std::memcmp(d, "\0\0\0\4yfqLhseM", 12) || le32(d + 12) != 2) return false;
    const uint32_t nx = le32(d + 16), ny = le32(d + 20);
    const int64_t top = int32_t(le32(d + 48)), left = int32_t(le32(d + 52));
    const int64_t bottom = int32_t(le32(d + 56)), right = int32_t(le32(d + 60));
    const int64_t w = right - left, h = bottom - top;
    if (nx < 2 || ny < 2 || nx > 65536 || ny > 65536 || uint64_t(nx) * ny > (uint64_t(1) << 26) || w < nx || h < ny || w > 300000 ||
        h > 300000)
        return false;
    mesh.v.assign(std::size_t(nx) * ny * 2, 0.f);
    std::size_t at = 64;
    for (uint32_t j = 0; j < ny; ++j) {
        uint32_t i = 0;
        bool run = false;
        while (i < nx) {
            if (n - at < 4) return false;
            const uint32_t c = le32(d + at);
            at += 4;
            if (c > nx - i) return false;
            if (run) {
                if (uint64_t(c) * 8 > n - at) return false;
                for (uint32_t k = 0; k < c; ++k, at += 8) {
                    const uint32_t bx = le32(d + at), by = le32(d + at + 4);
                    float fx, fy;
                    std::memcpy(&fx, &bx, 4);
                    std::memcpy(&fy, &by, 4);
                    if (!std::isfinite(fx) || !std::isfinite(fy) || std::fabs(fx) > 1e6f || std::fabs(fy) > 1e6f) return false;
                    float *v = &mesh.v[(std::size_t(j) * nx + i + k) * 2];
                    v[0] = fx;
                    v[1] = fy;
                }
            }
            i += c;
            run = !run;
        }
    }
    if (at != n) return false;
    mesh.nx = int(nx);
    mesh.ny = int(ny);
    return true;
}

bool parse(const Descriptor &item, Mesh &mesh, std::string *why) {
    auto fail = [&](const char *reason) {
        if (why) *why = reason;
        return false;
    };
    const Descriptor *filter = item.child("Fltr");
    if (!filter || filter->classId != "LqFy") return fail("This Smart Filter cannot be drawn yet.");
    const DescriptorValue *block = filter->find("LqMe");
    if (!block || block->kind != DescriptorValue::Raw || block->type != "tdta" || !decodeMesh(block->raw.data(), block->raw.size(), mesh))
        return fail("The Liquify mesh is unreadable. The saved pixels are preserved.");
    return true;
}

struct Field {
    const float *mesh;
    int nx, ny, fw, fh;
    double sx, sy;   // the node spacing, frame px: also the unit of the values
};

// Where frame pixel (x, y) reads (frame coordinates) and the map's Jacobian.
inline void fieldAt(const Field &f, int x, int y, double *px, double *py, double j[4]) {
    const double gx = (x + 0.5) / f.sx - 0.5, gy = (y + 0.5) / f.sy - 0.5;
    const int ix = CLAMP(int(std::floor(gx)), 0, f.nx - 2), iy = CLAMP(int(std::floor(gy)), 0, f.ny - 2);
    const double fx = CLAMP(gx - ix, 0.0, 1.0), fy = CLAMP(gy - iy, 0.0, 1.0);
    const double qx = std::floor(fx * 256 + 0.5) / 256, qy = std::floor(fy * 256 + 0.5) / 256;
    const double inx = gx >= 0 && gx <= f.nx - 1, iny = gy >= 0 && gy <= f.ny - 1;
    const float *a = f.mesh + (std::size_t(iy) * f.nx + ix) * 2, *b = a + 2;
    const float *c = a + std::size_t(f.nx) * 2, *d = c + 2;
    for (int k = 0; k < 2; ++k) {
        const double scale = k ? f.sy : f.sx;
        const double v = ((a[k] * (1 - qx) + b[k] * qx) * (1 - qy) + (c[k] * (1 - qx) + d[k] * qx) * qy) * scale;
        const double dX = ((b[k] - a[k]) * (1 - fy) + (d[k] - c[k]) * fy) / f.sx * scale * inx;
        const double dY = ((c[k] - a[k]) * (1 - fx) + (d[k] - b[k]) * fx) / f.sy * scale * iny;
        if (k) {
            *py = y + v;
            j[2] = dX;
            j[3] = 1 + dY;
        } else {
            *px = x + v;
            j[0] = 1 + dX;
            j[1] = dY;
        }
    }
}

inline double spread(const double j[4]) {
    const double wx = std::fabs(j[0]) + std::fabs(j[1]), wy = std::fabs(j[2]) + std::fabs(j[3]);
    return 0.25 * CLAMP(std::sqrt(wx * wx + wy * wy) - kSqrt2, 0.0, 1.0);
}

}  // namespace

bool smart2::liquifySupports(const Descriptor &item, std::string *why) {
    Mesh mesh;
    return parse(item, mesh, why);
}

bool smart2::runLiquify(const Descriptor &item, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth, std::string *why) {
    Mesh mesh;
    if (!parse(item, mesh, why)) return false;
    if (rect.empty()) return true;
    // The output: the input's extent and the canvas; the mesh covers the input's extent (the frame),
    // outside it the input passes through, which is transparent there.
    const Rect roi = canvas.empty() ? rect : rect.united(canvas);
    const Rect frame = rect;
    const std::size_t rn = std::size_t(roi.w) * roi.h, nf = std::size_t(frame.w) * frame.h;
    if (rn > kMaxPixels || nf > kMaxPixels) {
        if (why) *why = "This Smart Filter's area is too large to draw here.";
        return false;
    }
    const int mode = depth == 8 ? MODE_8 : depth == 16 ? MODE_16 : MODE_FLOAT;
    const double top = topOf(mode);
    const Field f{mesh.v.data(), mesh.nx, mesh.ny, frame.w, frame.h, double(frame.w) / mesh.nx, double(frame.h) / mesh.ny};
    // The source: the layer's pixels in codes (every tap the trace reaches lies in the frame).
    std::vector<float> px(nf * 4);
    for (std::size_t i = 0; i < nf * 4; ++i) px[i] = float(std::isfinite(rgba[i]) ? code(rgba[i], mode) : 0.0);
    auto PX = [&](int xx, int yy) {
        return &px[(std::size_t(CLAMP(yy, 0, frame.h - 1)) * frame.w + std::size_t(CLAMP(xx, 0, frame.w - 1))) * 4];
    };
    static const double norm = 16.0 - 4.0 * kSqrt2;
    const double wc = 4.0 / norm, we = 1.0 / norm, wk = (2.0 - kSqrt2) / norm;
    const double tol = 1.0 / 1024.0;
    std::vector<float> out(rn * 4, 0.f);
    for (int y = 0; y < frame.h; ++y)
        for (int x = 0; x < frame.w; ++x) {
            double sx, sy, j[4];
            fieldAt(f, x, y, &sx, &sy, j);
            const double a = spread(j);
            double acc[4] = {0, 0, 0, 0}, cover = 0;
            for (int tj = -1; tj <= 1; ++tj)
                for (int ti = -1; ti <= 1; ++ti) {
                    if (a == 0 && (ti || tj)) continue;
                    const double w = a == 0 ? 1.0 : !ti && !tj ? wc : !ti || !tj ? we : wk;
                    const double tx = sx + a * (j[0] * ti + j[1] * tj), ty = sy + a * (j[2] * ti + j[3] * tj);
                    if (!(tx >= -tol && tx <= f.fw - 1 + tol && ty >= -tol && ty <= f.fh - 1 + tol)) continue;
                    const double fx0 = std::floor(tx), fy0 = std::floor(ty);
                    const double qx = std::floor((tx - fx0) * 256 + 0.5) / 256, qy = std::floor((ty - fy0) * 256 + 0.5) / 256;
                    const int ix = int(fx0), iy = int(fy0);
                    const float *p00 = PX(ix, iy), *p10 = PX(ix + 1, iy), *p01 = PX(ix, iy + 1), *p11 = PX(ix + 1, iy + 1);
                    for (int k = 0; k < 4; ++k)
                        acc[k] += w * ((p00[k] * (1 - qx) + p10[k] * qx) * (1 - qy) + (p01[k] * (1 - qx) + p11[k] * qx) * qy);
                    cover += w;
                }
            float *q = &out[(std::size_t(frame.y + y - roi.y) * roi.w + std::size_t(frame.x + x - roi.x)) * 4];
            const double alpha = acc[3];
            for (int k = 0; k < 3; ++k) {
                double v = cover > 0 ? acc[k] / cover : 0;
                if (mode != MODE_FLOAT) v = std::floor(v + 0.5);
                q[k] = float(CLAMP(v, 0.0, top) / top);
            }
            const double av = mode == MODE_FLOAT ? alpha : std::floor(alpha + 0.5);
            q[3] = float(CLAMP(av, 0.0, top) / top);
        }
    rgba = std::move(out);
    rect = roi;
    return true;
}

}  // namespace oma::core::filters
