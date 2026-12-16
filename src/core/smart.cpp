// Smart Objects drawn from their source. See smart.h.
#include "smart.h"
#include "resize.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <map>
#include <mutex>

#include <glib.h>

#include "psd/psdimport.h"
#include "psd/nativecolour.h"

extern "C" {
#include "psd/omasowarp.h"
}
#include "sha256.h"

namespace oma::core::smart {
bool decodeRaster(const uint8_t *data, std::size_t size, Decoded &out, bool nativePixels) __attribute__((weak));
std::string nativeSourcePath(const uint8_t *data, std::size_t size) {
    if (size < 26 || std::memcmp(data, "8BPS", 4) || data[24] || (data[25] != 4 && data[25] != 9)) return {};
    const char *base = g_getenv("GIMP3_CACHEDIR");
    if (!base || !*base) base = g_getenv("OMAIMAGE_CACHE_DIR");
    const std::string dir = (base && *base ? std::string(base) : std::string(g_get_user_cache_dir()) + "/omaimage") + "/oma-smart-sources";
    if (g_mkdir_with_parents(dir.c_str(), 0700) != 0) return {};
    const std::string path = dir + "/" + sha256Hex(data, size) + ".psd";
    if (GMappedFile *entry = g_mapped_file_new(path.c_str(), FALSE, nullptr)) {
        const bool valid = g_mapped_file_get_length(entry) == size && !std::memcmp(g_mapped_file_get_contents(entry), data, size);
        g_mapped_file_unref(entry);
        if (valid) return path;
    }
    return g_file_set_contents_full(path.c_str(), reinterpret_cast<const char *>(data), size,
                                    G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr) ? path : std::string{};
}

void cacheNativeSources(const DocumentState &state) {
    if (state.smartSources)
        for (const auto &s : *state.smartSources)
            if (s && s->kind == "liFD") nativeSourcePath(s->data(), s->dataSize);
}

namespace {

// A few recently drawn sources, by the hash of their bytes.
std::mutex cacheLock;
std::list<std::pair<std::string, std::shared_ptr<const Decoded>>> cache;

bool readFile(const std::string &path, std::vector<uint8_t> *out) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out->clear();
    uint8_t buffer[65536];
    std::size_t n;
    while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) out->insert(out->end(), buffer, buffer + n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

// An embedded PSD or PSB composited as this engine draws it.
std::shared_ptr<Decoded> decodePsd(const uint8_t *data, std::size_t size, std::string *error, const std::vector<uint8_t> *assumed) {
    std::string path = nativeSourcePath(data, size);
    const bool temporary = path.empty();
    if (temporary) {
        gchar *name = nullptr;
        const int fd = g_file_open_tmp("omaimage-smart-XXXXXX", &name, nullptr);
        if (fd < 0) return nullptr;
        close(fd);
        path = name;
        g_free(name);
        if (!g_file_set_contents(path.c_str(), reinterpret_cast<const char *>(data), size, nullptr)) {
            std::remove(path.c_str());
            return nullptr;
        }
    }
    DocumentState state;
    double resolution = 72;
    int next = 1;
    const bool ok = importPsd(path, state, &resolution, [&] { return next++; }, error, PsdView::Projection, assumed);
    if (ok) cacheNativeSources(state);
    if (temporary) std::remove(path.c_str());
    if (!ok || state.width < 1 || state.height < 1 || double(state.width) * state.height > 268435456.0) return nullptr;
    Surface composite(state.width, state.height);
    compositeInto(state, {0, 0, state.width, state.height}, composite);
    auto out = std::make_shared<Decoded>();
    out->width = state.width;
    out->height = state.height;
    out->resolution = resolution;
    if (size >= 26 && !state.psd && state.layers.size() == 1 && state.layers[0]->psd) {
        out->nativePlanes = state.layers[0]->psd->native;
        out->nativeDepth = data[23];
        out->nativeMode = data[25];
    }
    out->rgba.resize(std::size_t(state.width) * state.height * 4);
    composite.read({0, 0, state.width, state.height}, out->rgba.data());
    state.encoding->toLinear(out->rgba.data(), std::size_t(state.width) * state.height);
    return out;
}

// Catmull-Rom weights for a sample at fraction t past the second tap.
void cubic(double t, double w[4]) {
    const double t2 = t * t, t3 = t2 * t;
    w[0] = -0.5 * t3 + t2 - 0.5 * t;
    w[1] = 1.5 * t3 - 2.5 * t2 + 1;
    w[2] = -1.5 * t3 + 2 * t2 + 0.5 * t;
    w[3] = 0.5 * t3 - 0.5 * t2;
}

// The square-to-quad map (Heckbert): unit square corners (0,0) (1,0) (1,1) (0,1) to q.
struct Projective {
    double a, b, c, d, e, f, g, h;   // x = (a u + b v + c) / (g u + h v + 1), y = (d u + e v + f) / (g u + h v + 1)
    bool set(const double q[8]) {
        const double x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7];
        const double sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3;
        if (std::fabs(sx) < 1e-12 && std::fabs(sy) < 1e-12) {
            a = x1 - x0; b = x3 - x0; c = x0;
            d = y1 - y0; e = y3 - y0; f = y0;
            g = h = 0;
        } else {
            const double dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2;
            const double det = dx1 * dy2 - dx2 * dy1;
            if (std::fabs(det) < 1e-12) return false;
            g = (sx * dy2 - dx2 * sy) / det;
            h = (dx1 * sy - sx * dy1) / det;
            a = x1 - x0 + g * x1; b = x3 - x0 + h * x3; c = x0;
            d = y1 - y0 + g * y1; e = y3 - y0 + h * y3; f = y0;
        }
        return true;
    }
    // Document point back to the unit square.
    bool invert(double x, double y, double *u, double *v) const {
        // Solve [a - g x, b - h x; d - g y, e - h y] [u v] = [x - c, y - f].
        const double m00 = a - g * x, m01 = b - h * x, m10 = d - g * y, m11 = e - h * y;
        const double det = m00 * m11 - m01 * m10;
        if (std::fabs(det) < 1e-15) return false;
        *u = ((x - c) * m11 - m01 * (y - f)) / det;
        *v = (m00 * (y - f) - (x - c) * m10) / det;
        return std::isfinite(*u) && std::isfinite(*v);
    }
};

}  // namespace

std::shared_ptr<const Decoded> decode(const SmartSource &source, std::string *error, bool nativePixels, const std::vector<uint8_t> *assumedCmyk) {
    std::vector<uint8_t> file;
    const uint8_t *data = nullptr;
    std::size_t size = 0;
    if (source.dataSize) {
        data = source.data();
        size = source.dataSize;
    } else if (!source.path.empty() && readFile(source.path, &file)) {
        data = file.data();
        size = file.size();
    } else {
        if (error) *error = "The Smart Object's linked file cannot be found.";
        return nullptr;
    }
    std::string key = (nativePixels ? "edit:" : "") + sha256Hex(data, size);
    std::vector<uint8_t> fallback;
    if (size >= 26 && !std::memcmp(data, "8BPS", 4) && !data[24] && data[25] == 4) {
        if (!assumedCmyk) { fallback = nativecolour::defaultProfile(); assumedCmyk = &fallback; }
        if (!assumedCmyk->empty()) key += ":" + sha256Hex(assumedCmyk->data(), assumedCmyk->size());
    }
    {
        std::lock_guard<std::mutex> lock(cacheLock);
        for (auto it = cache.begin(); it != cache.end(); ++it)
            if (it->first == key) {
                cache.splice(cache.begin(), cache, it);
                return cache.front().second;
            }
    }
    std::shared_ptr<Decoded> out;
    if (size >= 4 && !std::memcmp(data, "8BPS", 4)) {
        out = decodePsd(data, size, error, assumedCmyk);
    } else if (decodeRaster) {
        out = std::make_shared<Decoded>();
        if (!decodeRaster(data, size, *out, nativePixels)) out.reset();
    }
    if (!out) {
        if (error && error->empty()) *error = "The Smart Object's source cannot be read.";
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(cacheLock);
    cache.emplace_front(key, out);
    while (cache.size() > 4) cache.pop_back();
    return out;
}

namespace {
// A warped placement, drawn by the reference editor’s warp renderer (psd/omasowarp.c) on
// the document's encoded values, as PSD draws on its own codes.
bool renderWarped(const Decoded &source, const SmartPlacement &placement, const ColourEncoding &encoding, Surface *pixels, int *x, int *y) {
    OmaSoWarp net{};
    OmaSoQuilt *quilt = nullptr;
    if (!placement.quilt.empty()) {
        quilt = oma_so_quilt_deserialize(placement.quilt.data(), placement.quilt.size());
        if (!quilt) return false;
    } else {
        net.nu = placement.warpU;
        net.nv = placement.warpV;
        if (net.nu * net.nv * 2 != int(placement.warpNet.size()) || net.nu * net.nv > 16) return false;
        for (int i = 0; i < net.nu * net.nv; ++i) {
            net.net[i][0] = placement.warpNet[std::size_t(2 * i)];
            net.net[i][1] = placement.warpNet[std::size_t(2 * i + 1)];
        }
    }
    int box[4];
    const bool bounded = quilt ? oma_so_quilt_bounds(quilt, placement.nonAffine, box) : oma_so_warp_bounds(&net, placement.nonAffine, box);
    const int w = box[2] - box[0], h = box[3] - box[1];
    if (!bounded || w < 1 || h < 1 || w > 100000 || h > 100000 || double(w) * h > 268435456.0) {
        if (quilt) oma_so_quilt_free(quilt);
        return false;
    }
    const std::size_t n = std::size_t(source.width) * source.height;
    std::vector<float> src(source.rgba);
    encoding.fromLinear(src.data(), n);
    for (std::size_t i = 0; i < n; ++i)
        for (int c = 0; c < 3; ++c) src[i * 4 + c] *= src[i * 4 + 3];
    std::vector<float> dst(std::size_t(w) * h * 4, 0.f);
    const bool drawn = quilt ? oma_so_quilt_render(quilt, placement.nonAffine, src.data(), source.width, source.height, dst.data(), box[0], box[1], w, h)
                             : oma_so_warp_render(&net, placement.nonAffine, src.data(), source.width, source.height, dst.data(), box[0], box[1], w, h);
    if (quilt) oma_so_quilt_free(quilt);
    if (!drawn) return false;
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i) {
        float *p = dst.data() + i * 4;
        const float a = std::clamp(p[3], 0.f, 1.f);
        for (int c = 0; c < 3; ++c) p[c] = a > 1e-7f ? p[c] / a : 0.f;
        p[3] = a;
    }
    Surface out(w, h);
    out.write({0, 0, w, h}, dst.data());
    *pixels = std::move(out);
    *x = box[0];
    *y = box[1];
    return true;
}
}  // namespace

bool render(const Decoded &source, const SmartPlacement &placement, const ColourEncoding &encoding, int levels, Surface *pixels, int *x, int *y) {
    if (placement.drawableWarp()) return renderWarped(source, placement, encoding, pixels, x, y);
    if (placement.warped) return false;
    const double *q = placement.nonAffine;
    Projective map;
    if (source.width < 1 || source.height < 1 || !map.set(q)) return false;
    double left = q[0], top = q[1], right = q[0], bottom = q[1];
    for (int i = 2; i < 8; i += 2) {
        left = std::min(left, q[i]);
        right = std::max(right, q[i]);
        top = std::min(top, q[i + 1]);
        bottom = std::max(bottom, q[i + 1]);
    }
    const int x0 = int(std::floor(left + 1e-9)), y0 = int(std::floor(top + 1e-9));
    const int w = int(std::ceil(right - 1e-9)) - x0, h = int(std::ceil(bottom - 1e-9)) - y0;
    if (w < 1 || h < 1 || w > 100000 || h > 100000 || double(w) * h > 268435456.0) return false;
    if (levels && !placement.perspective()) {
        resize::Plane src;
        src.w = source.width;
        src.h = source.height;
        src.v = source.rgba;
        encoding.fromLinear(src.v.data(), std::size_t(src.w) * src.h);
        resize::Plane placed;
        const std::array<double, 6> affine = {(q[2] - q[0]) / src.w, (q[6] - q[0]) / src.h, q[0],
                                             (q[3] - q[1]) / src.w, (q[7] - q[1]) / src.h, q[1]};
        if (resize::placement(src, affine, levels, &placed)) {
            *pixels = Surface(placed.w, placed.h);
            pixels->write({0, 0, placed.w, placed.h}, placed.v.data());
            *x = placed.x;
            *y = placed.y;
            return true;
        }
    }
    // A strong reduction first averages whole blocks of the source, so the cubic sees no aliasing.
    const double scaleX = std::hypot(q[2] - q[0], q[3] - q[1]) / source.width, scaleY = std::hypot(q[6] - q[0], q[7] - q[1]) / source.height;
    const int fx = scaleX < .5 ? std::max(1, int(1 / scaleX)) : 1, fy = scaleY < .5 ? std::max(1, int(1 / scaleY)) : 1;
    const int sw = (source.width + fx - 1) / fx, sh = (source.height + fy - 1) / fy;
    // Premultiplied, as transforms sample.
    std::vector<float> src(std::size_t(sw) * sh * 4, 0.f);
    for (int sy = 0; sy < sh; ++sy)
        for (int sx = 0; sx < sw; ++sx) {
            float acc[4] = {0, 0, 0, 0};
            int n = 0;
            for (int by = sy * fy; by < std::min(source.height, (sy + 1) * fy); ++by)
                for (int bx = sx * fx; bx < std::min(source.width, (sx + 1) * fx); ++bx) {
                    const float *p = source.rgba.data() + (std::size_t(by) * source.width + bx) * 4;
                    for (int c = 0; c < 3; ++c) acc[c] += p[c] * p[3];
                    acc[3] += p[3];
                    ++n;
                }
            float *o = src.data() + (std::size_t(sy) * sw + sx) * 4;
            for (int c = 0; c < 4; ++c) o[c] = n ? acc[c] / float(n) : 0.f;
        }
    // The source's edge pixels extend outwards; the placement's own edge is cut by coverage below.
    const auto at = [&](int sx, int sy, int c) -> float {
        sx = std::clamp(sx, 0, sw - 1);
        sy = std::clamp(sy, 0, sh - 1);
        return src[(std::size_t(sy) * sw + sx) * 4 + c];
    };
    const auto inside = [&](double px, double py) {
        double u, v;
        return map.invert(px, py, &u, &v) && u >= 0 && v >= 0 && u <= 1 && v <= 1;
    };
    // How much of the pixel the placement covers: whole when its corners are inside, else sampled.
    const auto coverage = [&](int px, int py) -> double {
        const double cx = x0 + px, cy = y0 + py;
        if (inside(cx, cy) && inside(cx + 1, cy) && inside(cx, cy + 1) && inside(cx + 1, cy + 1)) return 1;
        int n = 0;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) n += inside(cx + (i + .5) / 4, cy + (j + .5) / 4);
        return n / 16.0;
    };
    Surface out(w, h);
    std::vector<float> row(std::size_t(w) * 4);
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            float *o = row.data() + std::size_t(px) * 4;
            double u, v;
            const double covered = coverage(px, py);
            if (covered <= 0 || !map.invert(x0 + px + .5, y0 + py + .5, &u, &v)) {
                o[0] = o[1] = o[2] = o[3] = 0;
                continue;
            }
            const double sx = u * source.width / fx - .5, sy = v * source.height / fy - .5;
            const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
            double wx[4], wy[4];
            cubic(sx - ix, wx);
            cubic(sy - iy, wy);
            double acc[4] = {0, 0, 0, 0};
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) {
                    const double weight = wx[i] * wy[j];
                    if (weight == 0) continue;
                    for (int c = 0; c < 4; ++c) acc[c] += weight * at(ix - 1 + i, iy - 1 + j, c);
                }
            const float a = float(std::clamp(acc[3], 0.0, 1.0) * covered);
            o[3] = a;
            for (int c = 0; c < 3; ++c) o[c] = acc[3] > 1e-7 ? float(acc[c] / acc[3]) : 0.f;
        }
        encoding.fromLinear(row.data(), std::size_t(w));
        out.write({0, py, w, 1}, row.data());
    }
    *pixels = std::move(out);
    *x = x0;
    *y = y0;
    return true;
}

SmartPlacement transformed(const SmartPlacement &placement, const double a[6]) {
    SmartPlacement p = placement;
    for (double *quad : {p.quad, p.nonAffine})
        for (int i = 0; i < 8; i += 2) {
            const double x = quad[i], y = quad[i + 1];
            quad[i] = a[0] * x + a[1] * y + a[2];
            quad[i + 1] = a[3] * x + a[4] * y + a[5];
        }
    return p;
}

SmartPlacement projected(const SmartPlacement &placement, const double m[9]) {
    SmartPlacement p = placement;
    for (double *quad : {p.quad, p.nonAffine})
        for (int i = 0; i < 8; i += 2) {
            const double x = quad[i], y = quad[i + 1], w = m[6] * x + m[7] * y + m[8];
            quad[i] = (m[0] * x + m[1] * y + m[2]) / w;
            quad[i + 1] = (m[3] * x + m[4] * y + m[5]) / w;
        }
    return p;
}

bool resizeContents(SmartPlacement &placement, int width, int height) {
    if (!(placement.width > 0 && placement.height > 0) || width <= 0 || height <= 0) return false;
    const double halfW = .5 * width / placement.width, halfH = .5 * height / placement.height;
    const double u[] = {.5 - halfW, .5 + halfW, .5 + halfW, .5 - halfW};
    const double v[] = {.5 - halfH, .5 - halfH, .5 + halfH, .5 + halfH};
    const double *original[] = {placement.quad, placement.nonAffine};
    double corners[2][8];
    for (int q = 0; q < 2; ++q) {
        Projective map;
        if (!map.set(original[q])) return false;
        for (int i = 0; i < 4; ++i) {
            const double z = 1 + map.g * u[i] + map.h * v[i];
            if (!(z > 1e-12)) return false;
            corners[q][i * 2] = (map.a * u[i] + map.b * v[i] + map.c) / z;
            corners[q][i * 2 + 1] = (map.d * u[i] + map.e * v[i] + map.f) / z;
            if (!std::isfinite(corners[q][i * 2]) || !std::isfinite(corners[q][i * 2 + 1])) return false;
        }
    }
    std::copy_n(corners[0], 8, placement.quad);
    std::copy_n(corners[1], 8, placement.nonAffine);
    placement.width = width;
    placement.height = height;
    return true;
}

SmartPlacement snapped(const SmartPlacement &placement) {
    const double *q = placement.quad;
    const bool upright = q[1] == q[3] && q[5] == q[7] && q[0] == q[6] && q[2] == q[4];
    if (!upright || placement.perspective()) return placement;
    SmartPlacement p = placement;
    const double left = std::floor(std::min(q[0], q[2]) + .5), top = std::floor(std::min(q[1], q[5]) + .5);
    const double width = std::floor(std::fabs(q[2] - q[0]) + .5), height = std::floor(std::fabs(q[5] - q[1]) + .5);
    // The corners keep their order: a flipped placement stays flipped.
    const double x0 = q[0] <= q[2] ? left : left + width, x1 = q[0] <= q[2] ? left + width : left;
    const double y0 = q[1] <= q[5] ? top : top + height, y1 = q[1] <= q[5] ? top + height : top;
    const double corners[8] = {x0, y0, x1, y0, x1, y1, x0, y1};
    std::copy(corners, corners + 8, p.quad);
    std::copy(corners, corners + 8, p.nonAffine);
    return p;
}

}  // namespace oma::core::smart
