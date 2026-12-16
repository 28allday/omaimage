#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "style_internal.h"

namespace oma::core::style {

namespace {

constexpr double kPi = 3.14159265358979323846;

double cubic(double distance) {
    const double x = std::fabs(distance);
    if (x < 1) return (1.25 * x - 2.25) * x * x + 1;
    if (x < 2) return ((-.75 * x + 3.75) * x - 6) * x + 3;
    return 0;
}

uint8_t roundByte(double value) { return uint8_t(std::floor(std::clamp(value, 0.0, 255.0) + .5)); }

struct Rotation {
    std::vector<uint8_t> pixels;
    int width = 0, height = 0;
    double sourceWidth = 0, sourceHeight = 0, scale = 1;
    double cosine = 1, sine = 0, centreX = 0, centreY = 0, anchorX = 0, anchorY = 0;
};

bool rotationInit(Rotation &cache, const uint8_t *source, int width, int height, double angle) {
    if (!std::isfinite(angle)) return false;
    angle = std::remainder(angle, 360);
    if (angle == 0) return false;
    const double radians = angle * kPi / 180, ca = std::cos(radians), sa = std::sin(radians);
    // The raster stamp is built at hundredths of a degree, truncated toward zero; repeats are
    // placed with the full descriptor angle.
    const double stampAngle = std::trunc(angle * 100) / 100;
    const double stampRadians = stampAngle * kPi / 180;
    const double stampC = std::cos(stampRadians), stampS = std::sin(stampRadians);
    const double extentX = width * std::fabs(stampC) + height * std::fabs(stampS);
    const double extentY = width * std::fabs(stampS) + height * std::fabs(stampC);
    const int cw = int(std::ceil(extentX)), ch = int(std::ceil(extentY));
    if (cw < 1 || ch < 1 || double(cw) * ch > 16777216.0) return false;
    // Whole quarter turns first, so neither pass divides by a near-zero cosine. At a 45-degree
    // tie the quarter toward zero, keeping the residual's sign on both sides of zero.
    const int quarterCount = int(std::ceil((std::fabs(stampAngle) - 45) / 90));
    const int quarters = stampAngle < 0 ? -quarterCount : quarterCount;
    const int turn = (quarters % 4 + 4) % 4;
    const int rw = turn % 2 ? height : width, rh = turn % 2 ? width : height;
    const double residual = (stampAngle - 90 * quarters) * kPi / 180;
    const double c = std::cos(residual), s = std::sin(residual), left = std::min(0.0, rh * s);
    std::vector<uint8_t> horizontal(std::size_t(cw) * rh * 4), rotated(std::size_t(cw) * ch * 4);
    for (int y = 0; y < rh; ++y)
        for (int x = 0; x < cw; ++x) {
            // Start and span length each carry 8 fractional bits, rounded independently.
            const double start = s * (y + .5) - left, end = start + rw * c;
            const double first = std::floor(start * 256 + .5) / 256, last = first + std::floor((end - start) * 256 + .5) / 256;
            const double u = (x - first) * rw / (last - first), base = std::floor(u);
            // A 128-entry phase table, selected by truncation.
            const double fraction = std::floor((u - base) * 128 + 1e-9) / 128;
            double colour[4] = {0, 0, 0, 0};
            for (int dx = -1; dx <= 2; ++dx) {
                const int column = int(std::clamp(base + dx, 0.0, double(rw - 1)));
                int sx = column, sy = y;
                if (turn == 1) { sx = width - 1 - y; sy = column; }
                else if (turn == 2) { sx = width - 1 - column; sy = height - 1 - y; }
                else if (turn == 3) { sx = y; sy = height - 1 - column; }
                const uint8_t *pixel = source + (std::size_t(sy) * width + sx) * 4;
                const double weight = cubic(fraction - dx);
                for (int k = 0; k < 4; ++k) colour[k] += pixel[k] * weight;
            }
            for (int k = 0; k < 4; ++k) horizontal[(std::size_t(y) * cw + x) * 4 + k] = roundByte(colour[k]);
        }
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const double start = -s / c * (x + left + .5 - (s < 0 ? cw - extentX : 0)) - std::min(0.0, -rw * s);
            const double end = start + rh / c;
            const double first = std::floor(start * 256 + .5) / 256, last = first + std::floor((end - start) * 256 + .5) / 256;
            const double v = (y - first) * rh / (last - first);
            const double base = std::floor(v), fraction = std::floor((v - base) * 128 + 1e-9) / 128;
            double colour[4] = {0, 0, 0, 0};
            for (int dy = -1; dy <= 2; ++dy) {
                // The intermediate row is clamped itself, before the horizontal lookup.
                const int row = int(std::clamp(base + dy, 0.0, double(rh - 1)));
                const uint8_t *pixel = horizontal.data() + (std::size_t(row) * cw + x) * 4;
                const double weight = cubic(fraction - dy);
                for (int k = 0; k < 4; ++k) colour[k] += pixel[k] * weight;
            }
            uint8_t *pixel = rotated.data() + (std::size_t(y) * cw + x) * 4;
            for (int k = 0; k < 4; ++k) pixel[k] = roundByte(colour[k]);
        }
    cache.pixels = std::move(rotated);
    cache.width = cw;
    cache.height = ch;
    cache.sourceWidth = width;
    cache.sourceHeight = height;
    cache.scale = 1;
    cache.cosine = ca;
    cache.sine = sa;
    cache.centreX = (width / 2) * ca + (height / 2) * sa;
    cache.centreY = -(width / 2) * sa + (height / 2) * ca;
    cache.anchorX = std::floor((extentX - width % 2) / 2 + .5);
    cache.anchorY = std::floor((extentY - height % 2) / 2 + .5);
    // A quarter turn swaps the pixel-centred odd and even axes: the stamp pivot moves one pixel.
    if (std::fabs(stampAngle) == 90 && width % 2 != height % 2) {
        cache.anchorX--;
        cache.anchorY--;
    }
    return true;
}

// Automatic resize before rotating: both axes share the less reduced axis's footprint, keep
// their own sample positions, and store straight rounded bytes after each pass.
bool resize(const uint8_t *source, int width, int height, int nw, int nh, std::vector<uint8_t> &out) {
    const double ratio = width == 1 ? double(nh) / height : height == 1 ? double(nw) / width : std::max(double(nw) / width, double(nh) / height);
    const double blur = ratio < 1 ? 1.05 / ratio : 1.15;
    const double a = ratio < 1 ? -1 - 1.6 * (1 - ratio) : -.625;
    std::vector<uint8_t> horizontal(std::size_t(nw) * height * 4);
    out.assign(std::size_t(nw) * nh * 4, 0);
    for (int axis = 0; axis < 2; ++axis) {
        const int before = axis ? height : width, after = axis ? nh : nw;
        const int lines = axis ? nw : height;
        for (int j = 0; j < after; ++j) {
            const double u = std::floor(std::clamp((j + .5) * before / after - .5, 0.0, double(before - 1)) * 128 + .5) / 128;
            const int first = int(std::ceil(u - 2 * blur)), last = int(std::floor(u + 2 * blur));
            // Mip reduction keeps the remaining scale above one half.
            if (last - first + 1 > 32) return false;
            double weights[32], sum = 0;
            for (int i = first; i <= last; ++i) {
                const double x = std::fabs((u - i) / blur);
                const double weight = x < 1 ? ((a + 2) * x - (a + 3)) * x * x + 1 : x < 2 ? ((a * x - 5 * a) * x + 8 * a) * x - 4 * a : 0;
                weights[i - first] = weight;
                sum += weight;
            }
            // Signed Q14 coefficients truncated toward zero; the remainder goes to the largest,
            // so a constant colour keeps unit gain.
            int fixed[32], total = 0, largest = 0;
            for (int i = first; i <= last; ++i) {
                const int k = i - first;
                fixed[k] = int(weights[k] / sum * 16384);
                total += fixed[k];
                if (weights[k] > weights[largest]) largest = k;
            }
            fixed[largest] += 16384 - total;
            for (int line = 0; line < lines; ++line)
                for (int k = 0; k < 4; ++k) {
                    int64_t value = 0;
                    for (int i = first; i <= last; ++i) {
                        const int sample = std::clamp(i, 0, before - 1);
                        const uint8_t *pixel = axis ? horizontal.data() + (std::size_t(sample) * nw + line) * 4
                                                    : source + (std::size_t(line) * width + sample) * 4;
                        value += int64_t(pixel[k]) * fixed[i - first];
                    }
                    uint8_t *pixel = axis ? out.data() + (std::size_t(j) * nw + line) * 4 : horizontal.data() + (std::size_t(line) * nw + j) * 4;
                    pixel[k] = uint8_t(std::clamp<int64_t>(value + 8192, 0, 255 * 16384) / 16384);
                }
        }
    }
    return true;
}

bool rotationScaled(Rotation &cache, const uint8_t *source, int width, int height, double angle, double scale) {
    if (scale == 1) return rotationInit(cache, source, width, height, angle);
    if (!std::isfinite(scale) || scale <= 0 || !std::isfinite(angle) || std::remainder(angle, 360) == 0) return false;
    const double dw = std::floor(width * scale);
    const double dh = std::ceil((height / 2) * scale) + std::ceil((height - height / 2) * scale);
    if (dw < 1 || dh < 1 || dw + dh > 8192 || dw * height > 16777216) return false;
    const int nw = int(dw), nh = int(dh);
    std::vector<uint8_t> small;
    if (!resize(source, width, height, nw, nh, small)) return false;
    if (!rotationInit(cache, small.data(), nw, nh, angle)) return false;
    cache.sourceWidth = width;
    cache.sourceHeight = height;
    cache.scale = scale;
    // The centre translation, scale and rotation, composed in that order.
    cache.centreX = std::fma(cache.cosine, (width / 2) * scale, cache.sine * ((height / 2) * scale));
    cache.centreY = std::fma(-cache.sine, (width / 2) * scale, cache.cosine * ((height / 2) * scale));
    cache.anchorX += std::ceil((width / 2) * scale) - nw / 2;
    cache.anchorY += std::ceil((height / 2) * scale) - nh / 2;
    return true;
}

// Negative coordinates wrap into the positive interval before the stamp is located: sub-ulp
// negative residues of quarter and diagonal turns otherwise select the neighbouring tile.
double tileOrigin(double coordinate, double period) {
    if (coordinate < 0) return (std::floor((coordinate + period) / period) - 1) * period;
    return std::floor(coordinate / period) * period;
}

const uint8_t *rotationPixel(const Rotation &cache, double x, double y, double phaseX, double phaseY) {
    const double ca = cache.cosine, sa = cache.sine, scale = cache.scale;
    // The complete scaled matrix is inverted by cofactors before the repeat is selected.
    const double a = ca * scale, b = sa * scale, det = a * a + b * b;
    const double c = a / det, s = b / det;
    const double px = std::fma(-b, phaseY, a * phaseX) / det;
    const double py = std::fma(b, phaseX, a * phaseY) / det;
    const double u = std::fma(c, x, -s * y) - px, v = std::fma(s, x, c * y) - py;
    const double tx = tileOrigin(u, cache.sourceWidth), ty = tileOrigin(v, cache.sourceHeight);
    const double du = u - tx, dv = v - ty;
    // About the source's own centre, the whole affine translation kept before rounding.
    const double hx = std::floor(cache.sourceWidth / 2), hy = std::floor(cache.sourceHeight / 2);
    const double localX = std::fma(ca * scale, du, sa * scale * dv) + (hx - cache.centreX);
    const double localY = std::fma(-sa * scale, du, ca * scale * dv) + (hy - cache.centreY);
    const int ix = int(std::clamp(std::floor(localX + .5) + cache.anchorX - hx, 0.0, double(cache.width - 1)));
    const int iy = int(std::clamp(std::floor(localY + .5) + cache.anchorY - hy, 0.0, double(cache.height - 1)));
    return cache.pixels.data() + (std::size_t(iy) * cache.width + ix) * 4;
}

}  // namespace

bool paintPatternFill(const PatternTile &tile, double scalePercent, double angle, double phaseX, double phaseY,
                      bool documentLinear, int width, int height, float *rgba) {
    if (tile.w <= 0 || tile.h <= 0 || width <= 0 || height <= 0) return false;
    double scale = scalePercent / 100;
    if (!std::isfinite(scale) || scale <= 0.001) scale = 1;
    int pw = tile.w, ph = tile.h;
    // The tile as the reference editor’s bytes (tile values are encoded, not linear: see readPatternTile).
    std::vector<uint8_t> source(std::size_t(pw) * ph * 4);
    for (std::size_t i = 0; i < source.size(); ++i) source[i] = roundByte(tile.rgba[i] * 255.0);
    // Phases land on whole document pixels, half ties upward.
    const double shiftX = std::floor(phaseX + .5), shiftY = std::floor(phaseY + .5);
    // Up to three half-size levels below 100%, rounded at each; an odd extent repeats, stays odd.
    for (int level = 0; level < 3 && scale <= .5; ++level, scale *= 2) {
        const int nw = pw % 2 ? pw : pw / 2, nh = ph % 2 ? ph : ph / 2;
        std::vector<uint8_t> small(std::size_t(nw) * nh * 4);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                const int x0 = (2 * x) % pw, x1 = (x0 + 1) % pw, y0 = (2 * y) % ph, y1 = (y0 + 1) % ph;
                const uint8_t *a = &source[(std::size_t(y0) * pw + x0) * 4], *b = &source[(std::size_t(y0) * pw + x1) * 4];
                const uint8_t *c = &source[(std::size_t(y1) * pw + x0) * 4], *d = &source[(std::size_t(y1) * pw + x1) * 4];
                for (int k = 0; k < 4; ++k) small[(std::size_t(y) * nw + x) * 4 + k] = uint8_t((a[k] + b[k] + c[k] + d[k] + 2) / 4);
            }
        source = std::move(small);
        pw = nw;
        ph = nh;
    }
    // The reduced tile is what is rotated.
    Rotation rotation;
    if (std::isfinite(shiftX) && std::isfinite(shiftY)) rotationScaled(rotation, source.data(), pw, ph, angle, scale);
    const double radians = angle * kPi / 180, ca = std::cos(radians), sa = std::sin(radians);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint8_t byte[4];
            if (!rotation.pixels.empty()) {
                const uint8_t *p = rotationPixel(rotation, x, y, shiftX, shiftY);
                std::copy(p, p + 4, byte);
            } else {
                const double X = x - shiftX, Y = y - shiftY;
                const double u = (ca * X - sa * Y) / scale, v = (sa * X + ca * Y) / scale;
                const double fu = std::floor(u), fv = std::floor(v), tu = u - fu, tv = v - fv;
                const int u0 = int((long(fu) % pw + pw) % pw), v0 = int((long(fv) % ph + ph) % ph), u1 = (u0 + 1) % pw, v1 = (v0 + 1) % ph;
                const uint8_t *p00 = &source[(std::size_t(v0) * pw + u0) * 4], *p10 = &source[(std::size_t(v0) * pw + u1) * 4];
                const uint8_t *p01 = &source[(std::size_t(v1) * pw + u0) * 4], *p11 = &source[(std::size_t(v1) * pw + u1) * 4];
                for (int c = 0; c < 4; ++c)
                    byte[c] = uint8_t(std::clamp(p00[c] * (1 - tu) * (1 - tv) + p10[c] * tu * (1 - tv) + p01[c] * (1 - tu) * tv + p11[c] * tu * tv + .5, 0.0, 255.0));
            }
            float *o = rgba + (std::size_t(y) * width + x) * 4;
            for (int c = 0; c < 3; ++c) o[c] = toDocument(byte[c] / 255.f, documentLinear);
            o[3] = byte[3] / 255.f;
        }
    return true;
}

}  // namespace oma::core::style
