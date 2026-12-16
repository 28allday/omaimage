// Keep the integer rounding and intermediate precision of each Smart Filter. Displace and
// Liquify have separate implementations. The old operation ran on the document's encoded
// values at its integer depth and repeated the canvas edge past the canvas; its output
// covered the input's extent and the canvas. Here the whole output is one region: the
// input over that extent (transparent outside its own pixels), the reference editor’s
// empty-pixel colour fill across it, its edge repeated past it as far as the filter
// reaches.
#include "pssmart.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <type_traits>

#include "../psd/descriptor.h"
#include "psblurtables.h"

namespace oma::core::filters {

namespace {

using psd::Descriptor;
using psd::DescriptorValue;

enum Kind { KIND_UNSHARP, KIND_HIGH_PASS, KIND_MEDIAN, KIND_MOTION, KIND_BOX, KIND_MINIMUM, KIND_MAXIMUM, KIND_DUST,
            KIND_MOSAIC, KIND_OFFSET, KIND_SURFACE, KIND_SMART_SHARPEN, KIND_EMBOSS, KIND_FIND_EDGES, KIND_FACET };
enum Mode { MODE_FLOAT, MODE_16, MODE_8 };
enum { SHAPE_SQUARENESS, SHAPE_ROUNDNESS };
enum { SHARPEN_GAUSSIAN, SHARPEN_MOTION, SHARPEN_LENS };
enum { OFFSET_TRANSPARENT, OFFSET_REPEAT, OFFSET_WRAP };

// The largest region one filter allocates (4 floats a pixel): about 2 GB.
constexpr std::size_t kMaxPixels = std::size_t(1) << 27;
// motion_rows' own limit per strip of 128 columns, as the old operation had it.
constexpr std::size_t kMotionStripPixels = std::size_t(1) << 25;
constexpr double kPi = 3.14159265358979323846;

// GLib's CLAMP, MIN and MAX: the ternary's own type promotion (CLAMP(float, 0.0f, 1.0f) is a float).
template <class A, class B, class C> inline auto CLAMP(A x, B lo, C hi) {
    using T = std::common_type_t<A, B, C>;
    return x > hi ? T(hi) : (x < lo ? T(lo) : T(x));
}
template <class A, class B> inline auto MIN(A a, B b) {
    using T = std::common_type_t<A, B>;
    return a < b ? T(a) : T(b);
}
template <class A, class B> inline auto MAX(A a, B b) {
    using T = std::common_type_t<A, B>;
    return a > b ? T(a) : T(b);
}

// ---- settings --------------------------------------------------------------------------------

struct Params {
    Kind kind = KIND_UNSHARP;
    double amount = 50, radius = 1, threshold = 0, angle = 0, distance = 10, cell = 10;
    int horizontal = 0, vertical = 0, undefined = OFFSET_WRAP;
    int remove = SHARPEN_GAUSSIAN;
    bool accurate = false;
    double noise = 0, height = 3;
    int shape = SHAPE_SQUARENESS;
};

int roundAway(double v) {
    const double r = std::floor(std::fabs(v) + 0.5);
    return int(v < 0 ? -r : r);
}

// oma_ps_motion_blur_geometry: true when the box runs down columns.
bool motionGeometry(double angle, double distance, int *length, double *shear) {
    if (!std::isfinite(angle)) angle = 0;
    if (!std::isfinite(distance) || distance < 0) distance = 0;
    distance = MIN(distance, 2000.0);
    angle = CLAMP(angle, -90.0, 90.0);
    const double a = angle * kPi / 180.0;
    const int h = roundAway(distance * std::cos(a));
    int v = roundAway(distance * std::sin(a));
    if (v < 0) v += 1;
    if (std::abs(v) > std::abs(h)) {
        *length = std::abs(v);
        *shear = -(v > 0 ? 1.0 : -1.0) * h / double(std::abs(v));
        return true;
    }
    *length = std::abs(h);
    *shear = h ? -(h > 0 ? 1.0 : -1.0) * v / double(std::abs(h)) : 0.0;
    return false;
}

constexpr int fourcc(const char (&s)[5]) {
    return int((uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint32_t(uint8_t(s[3])));
}

bool parse(const Descriptor &item, Params &p, std::string *why, bool native) {
    auto fail = [&](const char *reason) {
        if (why) *why = reason;
        return false;
    };
    const Descriptor *filter = item.child("Fltr");
    const std::string cls = filter ? filter->classId : std::string();
    auto num = [&](const char *key, double fallback) { return filter->number(key, fallback); };
    if (!filter) {
        const double id = item.number("filterID", 0);
        if (id == fourcc("FndE")) { p.kind = KIND_FIND_EDGES; return true; }
        if (id == fourcc("Fct ")) { p.kind = KIND_FACET; return true; }
        return fail("This Smart Filter cannot be drawn yet.");
    }
    if (cls == "UnsM") {
        p.kind = KIND_UNSHARP;
        p.amount = CLAMP(num("Amnt", 50), 0.0, 500.0);
        p.radius = CLAMP(num("Rds ", 1), 0.1, 1000.0);
        p.threshold = CLAMP(num("Thsh", 0), 0.0, 255.0);
        return true;
    }
    if (cls == "HghP") {
        p.kind = KIND_HIGH_PASS;
        p.radius = CLAMP(num("Rds ", 10), 0.1, 1000.0);
        return true;
    }
    if (cls == "Mdn ") {
        p.kind = KIND_MEDIAN;
        p.radius = CLAMP(num("Rds ", 1), 0.0, 500.0);
        return true;
    }
    if (cls == "MtnB") {
        p.kind = KIND_MOTION;
        p.angle = CLAMP(num("Angl", 0), -360.0, 360.0);
        p.distance = CLAMP(num("Dstn", 10), 0.0, 2000.0);
        return true;
    }
    if (cls == "boxblur") {
        p.kind = KIND_BOX;
        p.radius = CLAMP(num("Rds ", 1), 1, 2000);
        return true;
    }
    if (cls == "Mnm " || cls == "Mxm ") {
        // Preserve: Squareness ("squareness", also what files from before the option had) or Roundness
        const DescriptorValue *shape = filter->find("preserveShape");
        const std::string value = filter->enumValue("preserveShape");
        const bool round = value == "Rndn";
        if (shape && !round && value != "squareness") return fail("This Minimum or Maximum's Preserve setting cannot be drawn.");
        p.kind = cls == "Mnm " ? KIND_MINIMUM : KIND_MAXIMUM;
        p.radius = CLAMP(num("Rds ", 1), 0.2, 500);
        p.shape = round ? SHAPE_ROUNDNESS : SHAPE_SQUARENESS;
        return true;
    }
    if (cls == "Embs") {
        p.kind = KIND_EMBOSS;
        p.angle = CLAMP(num("Angl", 135), -360, 360);
        p.height = CLAMP(num("Hght", 3), 1, 100);
        p.amount = CLAMP(num("Amnt", 100), 1, 500);
        return true;
    }
    if (cls == "Ofst") {
        const std::string fill = filter->enumValue("Fl  ");
        const int undefined = fill == "Wrp " ? OFFSET_WRAP : fill == "Rpt " ? OFFSET_REPEAT : fill == "Bckg" ? OFFSET_TRANSPARENT : -1;
        if (undefined < 0) return fail("This Offset's Undefined Areas setting cannot be drawn.");
        p.kind = KIND_OFFSET;
        p.horizontal = int(CLAMP(num("Hrzn", 0), -30000, 30000));
        p.vertical = int(CLAMP(num("Vrtc", 0), -30000, 30000));
        p.undefined = undefined;
        return true;
    }
    if (cls == "DstS") {
        p.kind = KIND_DUST;
        p.radius = CLAMP(num("Rds ", 1), 1, 500);
        p.threshold = CLAMP(num("Thsh", 0), 0, 255);
        return true;
    }
    if (cls == "Msc ") {
        p.kind = KIND_MOSAIC;
        p.cell = CLAMP(num("ClSz", 10), 1, 2000);
        return true;
    }
    if (cls == "surfaceBlur") {
        p.kind = KIND_SURFACE;
        p.radius = CLAMP(num("Rds ", 5), 1, 100);
        p.threshold = CLAMP(num("Thsh", 15), 0, 255);
        return true;
    }
    if (cls == "smartSharpen") {
        // Keep the reference editor’s saved pixels for approximate modes until a native preview is accepted.
        static const char *known[] = {"Amnt", "Rds ", "noiseReduction", "blur", "Angl", "moreAccurate"};
        for (const auto &[key, value] : filter->items) {
            bool ok = false;
            for (const char *k : known) ok |= key == k;
            if (!ok || !std::isfinite(value.number)) return fail("This Smart Sharpen has settings that cannot be drawn.");
        }
        const DescriptorValue *accurate = filter->find("moreAccurate");
        p.accurate = accurate && (accurate->kind == DescriptorValue::Boolean ? accurate->flag : filter->number("moreAccurate", 0) != 0);
        if (p.accurate && !native) return fail("More Accurate needs a native preview.");
        const std::string blur = filter->enumValue("blur");
        const double radius = CLAMP(num("Rds ", 1), 0.1, 64);
        double angle = CLAMP(num("Angl", 0), -180, 180);
        if (angle > 90) angle -= 180;
        if (angle < -90) angle += 180;
        int remove = SHARPEN_GAUSSIAN;
        if (blur == "MtnB") {
            int length;
            double shear;
            motionGeometry(angle, radius, &length, &shear);
            if (!native && std::fabs(shear * 1024 - std::floor(shear * 1024 + 0.5)) > 1e-9)
                return fail("This Smart Sharpen's motion angle cannot be drawn exactly.");
            remove = SHARPEN_MOTION;
        } else if (blur == "lensBlur" && native) {
            remove = SHARPEN_LENS;
        } else if (blur != "GsnB" || (!native && radius > 12)) {
            return fail("This Smart Sharpen setting needs a native preview.");
        }
        p.kind = KIND_SMART_SHARPEN;
        p.amount = CLAMP(num("Amnt", 100), 1, 500);
        p.radius = radius;
        p.angle = CLAMP(angle, -180, 180);
        p.noise = CLAMP(num("noiseReduction", 0), 0, 100);
        p.remove = remove;
        return true;
    }
    return fail("This Smart Filter cannot be drawn yet.");
}

// Gaussian blur on one plane.

struct GaussPass {
    int radius = 0;          // taps each side; 0 = identity
    double edge = 0, denom = 0;   // box: end-tap weight and divisor; 0 denom = kernel
    double weights[32] = {};      // kernel: centre, then each distance
};

int gaussPasses(double radius, GaussPass pass[7]) {
    for (int i = 0; i < 7; ++i) pass[i] = GaussPass();
    if (!(radius > 0)) radius = 0;
    if (radius <= 2.0) {
        pass[0].radius = measuredBlurKernel(radius, pass[0].weights);
        return 1;
    }
    if (radius <= 5.0) {
        int radii[7];
        const int count = measuredBlurBoxes(radius, radii);
        for (int i = 0; i < count; ++i) {
            pass[i].radius = radii[i];
            pass[i].edge = 1;
            pass[i].denom = 2 * radii[i] + 1;
        }
        return count;
    }
    const double variance = radius * radius / 5;
    const int n = MAX(0, int(std::floor((std::sqrt(12 * variance + 1) - 1) / 2)));
    double edge = (variance * (2 * n + 1) - double(n) * (n + 1) * (2 * n + 1) / 3) / (2 * (double(n + 1) * (n + 1) - variance));
    edge = CLAMP(edge, 0.0, 1.0);
    for (int i = 0; i < 5; ++i) {
        pass[i].radius = n + 1;
        pass[i].edge = edge;
        pass[i].denom = 2 * n + 1 + 2 * edge;
    }
    return 5;
}

int gaussSupport(double radius) {
    GaussPass pass[7];
    const int count = gaussPasses(radius, pass);
    int support = 0;
    for (int i = 0; i < count; ++i) support += pass[i].radius;
    return support;
}

void gaussLine(const float *line, std::size_t step, int length, const GaussPass &p, double *out) {
    const int r = p.radius, last = length - 1;
    auto AT = [&](int i) { return double(line[std::size_t(CLAMP(i, 0, last)) * step]); };
    if (!p.denom) {
        for (int x = 0; x < length; ++x) {
            double value = p.weights[0] * AT(x);
            for (int k = 1; k <= r; ++k) value += p.weights[k] * (AT(x - k) + AT(x + k));
            out[x] = value;
        }
        return;
    }
    // Interior taps -(r-1)..r-1 at full weight, the two end taps at `edge`.
    double sum = 0;
    for (int k = -(r - 1); k <= r - 1; ++k) sum += AT(k);
    for (int x = 0; x < length; ++x) {
        out[x] = (sum + p.edge * (AT(x - r) + AT(x + r))) / p.denom;
        sum += AT(x + r) - AT(x - (r - 1));
    }
}

// Blurs a w x h plane of opaque values 0..1 in place; taps past it repeat its edge. byte: an 8-bit
// document (codes rounded through radius 5).
void gaussPlane(float *plane, int w, int h, double radius, bool byte) {
    if (w <= 0 || h <= 0) return;
    GaussPass pass[7];
    const int count = gaussPasses(radius, pass);
    const bool integer = byte && radius <= 5.0;
    const std::size_t n = std::size_t(w) * h;
    std::vector<double> out(static_cast<std::size_t>(MAX(w, h)));
    if (integer)
        for (std::size_t i = 0; i < n; ++i) plane[i] = float(std::floor(CLAMP(double(plane[i]) * 255.0, 0.0, 255.0) + 0.5));
    for (int i = 0; i < count; ++i) {
        const GaussPass &p = pass[i];
        if (!p.radius) continue;
        const bool kernel = !p.denom;
        for (int y = 0; y < h; ++y) {
            float *row = plane + std::size_t(y) * w;
            gaussLine(row, 1, w, p, out.data());
            for (int x = 0; x < w; ++x) row[x] = float(integer && kernel ? std::floor(CLAMP(out[std::size_t(x)], 0.0, 255.0) + 0.5) : out[std::size_t(x)]);
        }
        for (int x = 0; x < w; ++x) {
            float *column = plane + x;
            gaussLine(column, std::size_t(w), h, p, out.data());
            for (int y = 0; y < h; ++y)
                column[std::size_t(y) * w] = float(integer ? std::floor(CLAMP(out[std::size_t(y)], 0.0, 255.0) + 0.5) : out[std::size_t(y)]);
        }
    }
    if (integer)
        for (std::size_t i = 0; i < n; ++i) plane[i] /= 255.0f;
}

// ---- reach -----------------------------------------------------------------------------------

int medianRadius(double radius) { return int(CLAMP(std::floor(radius + 0.5), 0, 500)); }
// Box Blur: whole pixels, fractions dropped (2.6 -> 2), at least 1.
int boxRadius(double radius) { return int(CLAMP(std::floor(radius), 1, 2000)); }
// Minimum / Maximum and Dust & Scratches: whole pixels, halves up (2.5 -> 3).
int squareRadius(double radius) { return int(CLAMP(std::floor(radius + 0.5), 1, 500)); }
// Minimum / Maximum with Preserve: Roundness: the disc's radius is the radius plus half a pixel,
// unrounded; taps reach one pixel past it.
int roundReach(double radius) { return int(std::ceil(CLAMP(radius, 0.2, 500) + 1.0)); }
// Mosaic's cell: whole pixels, fractions dropped (5.9 -> 5).
int mosaicCell(double cell) { return int(CLAMP(std::floor(cell), 1, 2000)); }

// How far a pixel reads its input: (x, y).
void margins(const Params &self, int *mx, int *my) {
    int reach = 0;
    switch (self.kind) {
    case KIND_UNSHARP:
    case KIND_HIGH_PASS:
        reach = gaussSupport(self.radius);
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_MEDIAN:
        reach = medianRadius(self.radius);
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_BOX:
        reach = boxRadius(self.radius);
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_MINIMUM:
    case KIND_MAXIMUM:
        reach = self.shape == SHAPE_ROUNDNESS ? roundReach(self.radius) : squareRadius(self.radius);
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_DUST:
        reach = squareRadius(self.radius);
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_EMBOSS:
        // the taps lie within a pixel of half the height; no colour fill
        *mx = *my = int(std::ceil(CLAMP(self.height, 1, 100) / 2.0)) + 2;
        return;
    case KIND_FIND_EDGES:
        *mx = *my = 1;
        return;
    case KIND_FACET:
        *mx = *my = 2 + MIN(2 * 2 + 2, 64);
        return;
    case KIND_MOSAIC:
        *mx = *my = mosaicCell(self.cell);
        return;
    case KIND_OFFSET:
        *mx = *my = 0;
        return;
    case KIND_SURFACE:
        reach = squareRadius(self.radius);
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_SMART_SHARPEN:
        if (self.remove == SHARPEN_MOTION) {
            int length;
            double shear;
            const bool columns = motionGeometry(self.angle, self.radius, &length, &shear);
            const int along = length + 1, across = int(std::ceil(std::fabs(shear) * (length + 1))) + 6;
            reach = MAX(along, across);
            *mx = (columns ? across : along) + MIN(2 * reach + 2, 64);
            *my = (columns ? along : across) + MIN(2 * reach + 2, 64);
            return;
        }
        reach = self.remove == SHARPEN_LENS ? int(std::ceil(self.radius)) : gaussSupport(self.radius);
        if (self.accurate) reach *= 2;
        *mx = *my = reach + MIN(2 * reach + 2, 64);
        return;
    case KIND_MOTION: {
        int length;
        double shear;
        const bool columns = motionGeometry(self.angle, self.distance, &length, &shear);
        const int along = length + 1, across = int(std::ceil(std::fabs(shear) * (length + 1))) + 6;
        *mx = columns ? across : along;
        *my = columns ? along : across;
        return;
    }
    }
}

// ---- the working region ----------------------------------------------------------------------

struct Region {
    Rect f;      // the region held
    Rect edge;   // past it, pixels repeat its edge
    int mode = MODE_FLOAT;
    std::vector<float> px;   // f.w x f.h straight R'G'B'A
};

inline std::size_t at(const Region &r, int x, int y) { return std::size_t(y - r.f.y) * std::size_t(r.f.w) + std::size_t(x - r.f.x); }

bool contains(const Rect &outer, const Rect &inner) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}

// Is this alpha "empty" for the reference editor’s colour fill: under one 8-bit level.
inline bool isEmpty(float alpha, int mode) {
    if (mode == MODE_8) return alpha * 255.0f < 0.5f;
    if (mode == MODE_16) return alpha * 32768.0f < 128.5f;
    return alpha < 1.0f / 255.0f - 1e-6f;
}

// the reference editor’s colour fill over the part of the region inside the edge rectangle: breadth-first waves
// from the coloured pixels; each empty pixel copies the first neighbour of the previous wave, below,
// above, right, left.
void fill(Region &r) {
    const Rect in = r.f.intersected(r.edge);
    if (in.empty()) return;
    const std::size_t n = std::size_t(in.w) * in.h;
    std::vector<int32_t> dist(n);
    std::vector<uint32_t> queue(n);
    std::size_t head = 0, tail = 0, empties = 0;
    for (int y = 0; y < in.h; ++y)
        for (int x = 0; x < in.w; ++x) {
            const std::size_t i = std::size_t(y) * in.w + x;
            if (isEmpty(r.px[at(r, in.x + x, in.y + y) * 4 + 3], r.mode)) {
                dist[i] = -1;
                ++empties;
            } else {
                dist[i] = 0;
                queue[tail++] = uint32_t(i);
            }
        }
    if (!empties || !tail) return;
    static const int dx[4] = {0, 0, 1, -1}, dy[4] = {1, -1, 0, 0};   // below, above, right, left
    while (head < tail) {
        const std::size_t i = queue[head++];
        const int x = int(i % std::size_t(in.w)), y = int(i / std::size_t(in.w));
        for (int k = 0; k < 4; ++k) {
            const int nx = x + dx[k], ny = y + dy[k];
            if (nx < 0 || ny < 0 || nx >= in.w || ny >= in.h) continue;
            const std::size_t j = std::size_t(ny) * in.w + nx;
            if (dist[j] >= 0) continue;
            dist[j] = dist[i] + 1;
            queue[tail++] = uint32_t(j);
        }
    }
    // The queue holds pixels in wave order: every source is final first.
    for (std::size_t q = 0; q < tail; ++q) {
        const std::size_t i = queue[q];
        if (!dist[i]) continue;
        const int x = int(i % std::size_t(in.w)), y = int(i / std::size_t(in.w));
        for (int k = 0; k < 4; ++k) {
            const int nx = x + dx[k], ny = y + dy[k];
            if (nx < 0 || ny < 0 || nx >= in.w || ny >= in.h) continue;
            const std::size_t j = std::size_t(ny) * in.w + nx;
            if (dist[j] != dist[i] - 1) continue;
            float *to = &r.px[at(r, in.x + x, in.y + y) * 4];
            const float *from = &r.px[at(r, in.x + nx, in.y + ny) * 4];
            to[0] = from[0];
            to[1] = from[1];
            to[2] = from[2];
            break;
        }
    }
}

// Past the edge rectangle every pixel repeats the nearest edge pixel.
void clampOutside(Region &r) {
    const Rect in = r.f.intersected(r.edge);
    if (in.empty() || contains(r.edge, r.f)) return;
    for (int y = r.f.y; y < r.f.y + r.f.h; ++y) {
        const int sy = CLAMP(y, in.y, in.y + in.h - 1);
        for (int x = r.f.x; x < r.f.x + r.f.w; ++x) {
            const int sx = CLAMP(x, in.x, in.x + in.w - 1);
            if (sx == x && sy == y) continue;
            std::memcpy(&r.px[at(r, x, y) * 4], &r.px[at(r, sx, sy) * 4], 4 * sizeof(float));
        }
    }
}

// Codes the integer depths work in: 8-bit levels, 15-bit codes; float as is.
inline double code(float v, int mode) {
    const double c = CLAMP(v, 0.0f, 1.0f);
    if (mode == MODE_8) return std::floor(c * 255 + 0.5);
    if (mode == MODE_16) return std::floor(c * 32768 + 0.5);
    return c;
}

inline double topOf(int mode) { return mode == MODE_8 ? 255.0 : mode == MODE_16 ? 32768.0 : 1.0; }

// ---- Unsharp Mask and High Pass --------------------------------------------------------------

// Defocus through a circular aperture. Integrate its horizontal chords
// across each pixel. Only the partial taps need individual multiplies,
// the full interval advances as a running sum.
void lensPlane(std::vector<float> &plane, int w, int h, double radius) {
    const int reach = int(std::ceil(radius));
    // Fractional radii interpolate the coverage of adjacent whole-pixel
    // apertures before normalisation.
    const double fraction = radius - std::floor(radius);
    std::vector<float> out(plane.size());
    double area = 0;
    for (int dy = -reach; dy <= reach; ++dy) {
        std::vector<double> taps(reach + 1);
        constexpr int samples = 32;
        for (int part = 0; part < 2; ++part) {
            const double aperture = std::floor(radius) + part + .5;
            const double weight = (part ? fraction : 1 - fraction) / samples;
            if (weight == 0) continue;
            for (int j = 0; j < samples; ++j) {
                const double y = dy + (j + .5) / samples - .5;
                if (std::abs(y) >= aperture) continue;
                const double half = std::sqrt(aperture * aperture - y * y);
                taps[0] += MIN(1., 2 * half) * weight;
                for (int k = 1; k <= reach; ++k) taps[k] += CLAMP(half + .5 - k, 0., 1.) * weight;
            }
        }
        int full = -1, last = reach;
        while (last >= 0 && taps[last] == 0) --last;
        if (last < 0) continue;
        while (full < last && taps[full + 1] >= 1 - 1e-12) ++full;
        area += taps[0];
        for (int k = 1; k <= last; ++k) area += 2 * taps[k];
        for (int y = 0; y < h; ++y) {
            const float *src = plane.data() + std::size_t(CLAMP(y + dy, 0, h - 1)) * w;
            float *dst = out.data() + std::size_t(y) * w;
            double sum = 0;
            for (int k = -full; k <= full; ++k) sum += src[CLAMP(k, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                double value = full < 0 ? taps[0] * src[x] : sum;
                for (int k = MAX(1, full + 1); k <= last; ++k)
                    value += taps[k] * (src[MAX(x - k, 0)] + src[MIN(x + k, w - 1)]);
                dst[x] += float(value);
                if (full >= 0) sum += double(src[MIN(x + full + 1, w - 1)]) - src[MAX(x - full, 0)];
            }
        }
    }
    for (float &v : out) v = float(v / area);
    plane.swap(out);
}

// One damped residual correction for More Accurate. Reduce Noise softens weak detail in
// the new modes. The basic filters ignore it.
double sharpenDetail(const Params &self, double v, double blur, double twice, bool byte) {
    double d = v - blur;
    if (self.accurate) d += .8 * (d - (blur - twice));
    if (self.noise > 0 && (self.accurate || self.remove == SHARPEN_LENS)) {
        const double floor = self.noise * .16 / (byte ? 1 : 255);
        d *= d * d / (d * d + floor * floor);
    }
    return d;
}

void sharpen(const Params &self, Kind kind, const Region &r, const Rect &roi, float *out) {
    const std::size_t n = std::size_t(r.f.w) * r.f.h;
    const bool byte = r.mode == MODE_8;
    const double amount = self.amount / 100.0;
    const double threshold = byte ? std::floor(self.threshold + 0.5) : self.threshold / 255.0;
    // One plane at a time: large radii need a large working region.
    std::vector<float> blur(n);
    for (int c = 0; c < 4; ++c) {
        if (c == 3 && kind == KIND_HIGH_PASS) {
            for (int y = 0; y < roi.h; ++y)
                for (int x = 0; x < roi.w; ++x)
                    out[(std::size_t(y) * roi.w + x) * 4 + 3] = CLAMP(r.px[at(r, roi.x + x, roi.y + y) * 4 + 3], 0.0f, 1.0f);
            continue;
        }
        for (std::size_t i = 0; i < n; ++i) blur[i] = CLAMP(r.px[i * 4 + std::size_t(c)], 0.0f, 1.0f);
        auto smooth = [&](std::vector<float> &values) {
            if (self.remove == SHARPEN_LENS) lensPlane(values, r.f.w, r.f.h, self.radius);
            else gaussPlane(values.data(), r.f.w, r.f.h, self.radius, byte);
        };
        smooth(blur);
        std::vector<float> twice;
        if (self.accurate) {
            twice = blur;
            smooth(twice);
        }
        for (int y = 0; y < roi.h; ++y)
            for (int x = 0; x < roi.w; ++x) {
                const std::size_t i = at(r, roi.x + x, roi.y + y);
                double v = CLAMP(r.px[i * 4 + std::size_t(c)], 0.0f, 1.0f), b = blur[i];
                if (byte) {
                    v = std::floor(v * 255 + 0.5);
                    b = std::floor(b * 255 + 0.5);
                }
                const double d = sharpenDetail(self, v, b, twice.empty() ? 0 : twice[i] * (byte ? 255. : 1.), byte);
                double result;
                if (kind == KIND_HIGH_PASS) {
                    result = d + (byte ? 128.0 : 0.5);
                } else {
                    result = v + (d < 0 ? -1 : 1) * MAX(0.0, amount * std::fabs(d) - threshold);
                    if (byte) result = std::ceil(result - 0.5);   // Round ties down.
                }
                out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(c)] = float(byte ? CLAMP(result, 0.0, 255.0) / 255.0 : CLAMP(result, 0.0, 1.0));
            }
    }
}

// ---- Median ----------------------------------------------------------------------------------

// One channel's median over the roi; codes are r.f-sized, 0..levels-1.
void medianChannel(const Region &r, const uint16_t *codes, int levels, int radius, const Rect &roi, float *out, int channel) {
    const int coarseBins = (levels + 255) / 256, side = 2 * radius + 1;
    const uint32_t rank = uint32_t(side) * side / 2;
    std::vector<uint32_t> fine(static_cast<std::size_t>(levels)), coarse(static_cast<std::size_t>(coarseBins));
    const int fx = roi.x - r.f.x, fy = roi.y - r.f.y, fw = r.f.w;
    for (int y = 0; y < roi.h; ++y) {
        std::fill(fine.begin(), fine.end(), 0u);
        std::fill(coarse.begin(), coarse.end(), 0u);
        for (int wy = -radius; wy <= radius; ++wy)
            for (int wx = -radius; wx <= radius; ++wx) {
                const uint16_t v = codes[std::size_t(fy + y + wy) * fw + std::size_t(fx + wx)];
                fine[v]++;
                coarse[v >> 8]++;
            }
        for (int x = 0; x < roi.w; ++x) {
            if (x)
                for (int wy = -radius; wy <= radius; ++wy) {
                    const std::size_t row = std::size_t(fy + y + wy) * fw;
                    const uint16_t gone = codes[row + std::size_t(fx + x - 1 - radius)], added = codes[row + std::size_t(fx + x + radius)];
                    fine[gone]--;
                    coarse[gone >> 8]--;
                    fine[added]++;
                    coarse[added >> 8]++;
                }
            uint32_t seen = 0;
            int bin = 0;
            while (seen + coarse[std::size_t(bin)] <= rank) seen += coarse[std::size_t(bin++)];
            int v = bin * 256;
            while (seen + fine[std::size_t(v)] <= rank) seen += fine[std::size_t(v++)];
            out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(channel)] = float(v) / float(levels - 1);
        }
    }
}

void median(const Params &self, const Region &r, const Rect &roi, float *out) {
    const int radius = medianRadius(self.radius);
    const int levels = r.mode == MODE_8 ? 256 : 32769;
    const std::size_t n = std::size_t(r.f.w) * r.f.h;
    std::vector<uint16_t> codes(n);
    for (int c = 0; c < 4; ++c) {
        for (std::size_t i = 0; i < n; ++i)
            codes[i] = uint16_t(std::floor(CLAMP(r.px[i * 4 + std::size_t(c)], 0.0f, 1.0f) * (levels - 1) + 0.5));
        medianChannel(r, codes.data(), levels, radius, roi, out, c);
    }
}

// ---- Motion Blur -----------------------------------------------------------------------------

inline double keys(double t) {
    const double a = -0.75;
    t = std::fabs(t);
    if (t <= 1) return (a + 2) * t * t * t - (a + 3) * t * t + 1;
    if (t < 2) return a * t * t * t - 5 * a * t * t + 8 * a * t - 4 * a;
    return 0;
}

struct MotionPlane {
    const float *src;   // one plane, w x h, absolute origin (x0, y0)
    int w, h, x0, y0;
    Rect edge, roi;
    int length;              // taps - 1
    double shear, origin;    // d(x) = shear * (x - origin + 0.5)
    bool byte, columns;
};

// The box along rows of a plane, between the shear and its inverse.
bool motionRows(const MotionPlane &m, float *out /* roi-sized */) {
    const Rect &roi = m.roi;
    const int n = m.length + 1, lo = -(m.length / 2);
    const double top = m.byte ? 255.0 : 1.0;
    const int ex0 = m.edge.x, ex1 = m.edge.x + m.edge.w - 1;
    const int ey0 = m.edge.y, ey1 = m.edge.y + m.edge.h - 1;
    if (!m.length) {
        for (int y = 0; y < roi.h; ++y)
            for (int x = 0; x < roi.w; ++x)
                out[std::size_t(y) * roi.w + x] = m.src[std::size_t(roi.y + y - m.y0) * m.w + std::size_t(roi.x + x - m.x0)];
        return true;
    }
    const int64_t reciprocal = (int64_t(1) << 24) / n;
    std::vector<double> sheared, sum;
    for (int cs = roi.x; cs < roi.x + roi.w; cs += 128) {
        const int ce = MIN(cs + 128, roi.x + roi.w);
        // rows of the sheared domain the inverse shear reads
        const int o0 = int(std::floor(-m.shear * (cs - m.origin + 0.5)));
        const int o1 = int(std::floor(-m.shear * (ce - 1 - m.origin + 0.5)));
        const int kmin = roi.y + MIN(o0, o1) - 1, kmax = roi.y + roi.h - 1 + MAX(o0, o1) + 2;
        const int rows = kmax - kmin + 1;
        const int ca = CLAMP(cs + lo, ex0, ex1), cb = CLAMP(ce - 1 + lo + m.length, ex0, ex1);
        const std::size_t cols = std::size_t(cb - ca + 1);
        if (cols * std::size_t(rows) > kMotionStripPixels) return false;
        sheared.assign(cols * std::size_t(rows), 0.0);
        sum.assign(std::size_t(rows), 0.0);
        // the shear: column c moves by d(c), Keys cubic, source rows repeat the edge, each sample
        // clamped (8-bit: rounded to codes)
        for (int c = ca; c <= cb; ++c) {
            const double z = m.shear * (c - m.origin + 0.5);
            const int zb = int(std::floor(z));
            const double fz = z - zb, w[4] = {keys(fz + 1), keys(fz), keys(fz - 1), keys(fz - 2)};
            const float *column = m.src + (c - m.x0);
            double *dest = sheared.data() + std::size_t(c - ca) * rows;
            for (int k = kmin; k <= kmax; ++k) {
                double v = 0;
                for (int b = -1; b <= 2; ++b) {
                    int y = CLAMP(k + zb + b, ey0, ey1);
                    y = CLAMP(y, m.y0, m.y0 + m.h - 1);
                    v += w[b + 1] * column[std::size_t(y - m.y0) * m.w];
                }
                v = CLAMP(v, 0.0, top);
                // 8-bit: whole codes. Float: a 2^-32 grid, so the sliding box sums below are exact and a
                // strip's starting column cannot change a result.
                dest[k - kmin] = m.byte ? std::floor(v + 0.5) : std::ldexp(std::floor(std::ldexp(v, 32) + 0.5), -32);
            }
        }
        auto SHEARED = [&](int c, int k) { return sheared[std::size_t(CLAMP(c, ex0, ex1) - ca) * rows + std::size_t(k)]; };
        for (int k = 0; k < rows; ++k) {
            double s = 0;
            for (int t = lo; t <= lo + m.length; ++t) s += SHEARED(cs + t, k);
            sum[std::size_t(k)] = s;
        }
        for (int c = cs; c < ce; ++c) {
            if (c > cs)
                for (int k = 0; k < rows; ++k) sum[std::size_t(k)] += SHEARED(c + lo + m.length, k) - SHEARED(c - 1 + lo, k);
            // the inverse shear of the box, Keys cubic, clamped
            const double yv = -m.shear * (c - m.origin + 0.5);
            const int yb = int(std::floor(yv));
            const double fy = yv - yb, w[4] = {keys(fy + 1), keys(fy), keys(fy - 1), keys(fy - 2)};
            for (int y = roi.y; y < roi.y + roi.h; ++y) {
                double v = 0;
                for (int a = -1; a <= 2; ++a) {
                    const int k = y + yb + a - kmin;
                    double box;
                    if (m.byte) {
                        const int64_t total = int64_t(std::floor(sum[std::size_t(k)] + 0.5)) + n / 2;
                        box = double(m.columns ? total / n : (total * reciprocal) >> 24);
                    } else {
                        box = sum[std::size_t(k)] / n;
                    }
                    v += w[a + 1] * box;
                }
                v = CLAMP(v, 0.0, top);
                out[std::size_t(y - roi.y) * roi.w + std::size_t(c - roi.x)] = float(m.byte ? std::floor(v + 0.5) : v);
            }
        }
    }
    return true;
}

// origin: the canvas's corner (x, y), or null for the edge rectangle's.
bool motion(double angle, double distance, const Region &r, const Rect &roi, const Rect *canvas, float *out) {
    int length;
    double shear;
    const bool columns = motionGeometry(angle, distance, &length, &shear);
    const bool byte = r.mode == MODE_8;
    const double top = byte ? 255.0 : 1.0;
    const std::size_t n = std::size_t(r.f.w) * r.f.h, rn = std::size_t(roi.w) * roi.h;
    std::vector<float> plane(n), result(rn * 4), t;
    MotionPlane m{plane.data(), r.f.w, r.f.h, r.f.x, r.f.y, r.edge, roi, length, shear, double(canvas ? canvas->x : r.edge.x), byte, false};
    if (columns) {
        // Transpose: the box runs down columns.
        m.w = r.f.h;
        m.h = r.f.w;
        m.x0 = r.f.y;
        m.y0 = r.f.x;
        m.edge = Rect{r.edge.y, r.edge.x, r.edge.h, r.edge.w};
        m.roi = Rect{roi.y, roi.x, roi.h, roi.w};
        m.origin = canvas ? canvas->y : r.edge.y;
        m.columns = true;
    }
    for (int c = 0; c < 4; ++c) {
        for (int y = 0; y < r.f.h; ++y)
            for (int x = 0; x < r.f.w; ++x) {
                const float *p = &r.px[(std::size_t(y) * r.f.w + x) * 4];
                const double a = CLAMP(p[3], 0.0f, 1.0f);
                double v = c == 3 ? a : CLAMP(p[c], 0.0f, 1.0f) * a;
                if (byte)
                    v = c == 3 ? std::floor(a * 255 + 0.5)
                               : std::floor(std::floor(CLAMP(p[c], 0.0f, 1.0f) * 255 + 0.5) * std::floor(a * 255 + 0.5) / 255 + 0.5);
                plane[columns ? std::size_t(x) * r.f.h + y : std::size_t(y) * r.f.w + x] = float(v);
            }
        float *dest = result.data() + rn * std::size_t(c);
        if (!motionRows(m, dest)) return false;
        if (columns) {
            // back from (x: roi row, y: roi column) to roi order
            t.resize(rn);
            for (int y = 0; y < roi.w; ++y)
                for (int x = 0; x < roi.h; ++x) t[std::size_t(x) * roi.w + y] = dest[std::size_t(y) * roi.h + x];
            std::memcpy(dest, t.data(), rn * sizeof(float));
        }
    }
    for (std::size_t i = 0; i < rn; ++i) {
        const double a = result[rn * 3 + i];
        for (int c = 0; c < 3; ++c) {
            double v = a > 0 ? result[rn * std::size_t(c) + i] * top / a : 0;
            if (byte) v = std::floor(v + 0.5);
            out[i * 4 + std::size_t(c)] = float(CLAMP(v, 0.0, top) / top);
        }
        out[i * 4 + 3] = float(CLAMP(a, 0.0, top) / top);
    }
    return true;
}

// ---- Box Blur --------------------------------------------------------------------------------

// The mean of the (2r+1) x (2r+1) square of each channel, rounded once; colour after the fill,
// alpha its own mean.
void box(const Params &self, const Region &r, const Rect &roi, float *out) {
    const int radius = boxRadius(self.radius), side = 2 * radius + 1;
    const int rows = roi.h + 2 * radius;
    const double top = topOf(r.mode), n = double(side) * side;
    std::vector<double> sums(static_cast<std::size_t>(rows) * roi.w);
    for (int c = 0; c < 4; ++c) {
        // along rows
        for (int k = 0; k < rows; ++k) {
            const int y = roi.y - radius + k;
            double s = 0;
            for (int x = roi.x - radius; x <= roi.x + radius; ++x) s += code(r.px[at(r, x, y) * 4 + std::size_t(c)], r.mode);
            for (int x = 0; x < roi.w; ++x) {
                if (x)
                    s += code(r.px[at(r, roi.x + x + radius, y) * 4 + std::size_t(c)], r.mode) -
                         code(r.px[at(r, roi.x + x - 1 - radius, y) * 4 + std::size_t(c)], r.mode);
                sums[std::size_t(k) * roi.w + x] = s;
            }
        }
        // down columns
        for (int x = 0; x < roi.w; ++x) {
            double s = 0;
            for (int k = 0; k < side; ++k) s += sums[std::size_t(k) * roi.w + x];
            for (int y = 0; y < roi.h; ++y) {
                if (y) s += sums[std::size_t(y + side - 1) * roi.w + x] - sums[std::size_t(y - 1) * roi.w + x];
                const double mean = s / n;
                out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(c)] = r.mode == MODE_FLOAT ? float(mean) : float(std::floor(mean + 0.5) / top);
            }
        }
    }
}

// ---- Minimum and Maximum ---------------------------------------------------------------------

// van Herk / Gil-Werman: dest[i] = extreme of src[i .. i + w - 1].
void extreme(const float *src, int n, int w, bool maximum, float *dest, float *g, float *h) {
    auto EXT = [&](float a, float b) { return maximum ? MAX(a, b) : MIN(a, b); };
    for (int i = 0; i < n; ++i) g[i] = i % w ? EXT(g[i - 1], src[i]) : src[i];
    for (int i = n - 1; i >= 0; --i) h[i] = (i % w == w - 1 || i == n - 1) ? src[i] : EXT(h[i + 1], src[i]);
    for (int i = 0; i + w <= n; ++i) dest[i] = EXT(h[i], g[i + w - 1]);
}

// Minimum: each colour channel's minimum over the square, alpha's maximum (the opaque area grows);
// Maximum the other way round. Colour after the fill.
void morph(const Params &self, const Region &r, const Rect &roi, float *out) {
    const int radius = squareRadius(self.radius), side = 2 * radius + 1;
    const int rows = roi.h + 2 * radius, line = MAX(roi.w, roi.h) + 2 * radius;
    std::vector<float> rowext(static_cast<std::size_t>(rows) * roi.w), src(static_cast<std::size_t>(line)), dest(static_cast<std::size_t>(line)), g(static_cast<std::size_t>(line)),
        h(static_cast<std::size_t>(line));
    for (int c = 0; c < 4; ++c) {
        const bool maximum = (self.kind == KIND_MAXIMUM) != (c == 3);
        for (int k = 0; k < rows; ++k) {
            const int y = roi.y - radius + k;
            for (int i = 0; i < roi.w + 2 * radius; ++i) src[std::size_t(i)] = CLAMP(r.px[at(r, roi.x - radius + i, y) * 4 + std::size_t(c)], 0.0f, 1.0f);
            extreme(src.data(), roi.w + 2 * radius, side, maximum, rowext.data() + std::size_t(k) * roi.w, g.data(), h.data());
        }
        for (int x = 0; x < roi.w; ++x) {
            for (int k = 0; k < rows; ++k) src[std::size_t(k)] = rowext[std::size_t(k) * roi.w + x];
            extreme(src.data(), rows, side, maximum, dest.data(), g.data(), h.data());
            for (int y = 0; y < roi.h; ++y) out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(c)] = dest[std::size_t(y)];
        }
    }
}

// ---- Dust & Scratches ------------------------------------------------------------------------

// Each colour channel's median over the square; a pixel takes the medians when any channel differs
// from its median by more than the threshold (16-bit: threshold + 1/2 levels), else keeps its colour.
// Alpha is kept.
void dust(const Params &self, const Region &r, const Rect &roi, float *out) {
    const int radius = squareRadius(self.radius);
    const int levels = r.mode == MODE_8 ? 256 : 32769;
    const std::size_t n = std::size_t(r.f.w) * r.f.h, rn = std::size_t(roi.w) * roi.h;
    const double t = CLAMP(std::floor(self.threshold + 0.5), 0, 255);
    const double limit = r.mode == MODE_8 ? t : r.mode == MODE_16 ? (t + 0.5) * 32768 / 255 : (t + 0.5) / 255;
    std::vector<uint16_t> codes(n);
    std::vector<float> med(rn * 4);
    for (int c = 0; c < 3; ++c) {
        for (std::size_t i = 0; i < n; ++i)
            codes[i] = uint16_t(std::floor(CLAMP(r.px[i * 4 + std::size_t(c)], 0.0f, 1.0f) * (levels - 1) + 0.5));
        medianChannel(r, codes.data(), levels, radius, roi, med.data(), c);
    }
    for (int y = 0; y < roi.h; ++y)
        for (int x = 0; x < roi.w; ++x) {
            const float *p = &r.px[at(r, roi.x + x, roi.y + y) * 4];
            const std::size_t o = (std::size_t(y) * roi.w + x) * 4;
            double d = 0;
            for (int c = 0; c < 3; ++c) {
                const double v = CLAMP(p[c], 0.0f, 1.0f);
                const double e = r.mode == MODE_FLOAT ? std::fabs(v - med[o + std::size_t(c)])
                                                      : std::fabs(std::floor(v * (levels - 1) + 0.5) - std::floor(med[o + std::size_t(c)] * (levels - 1) + 0.5));
                d = MAX(d, e);
            }
            for (int c = 0; c < 3; ++c) out[o + std::size_t(c)] = d > limit ? med[o + std::size_t(c)] : CLAMP(p[c], 0.0f, 1.0f);
            out[o + 3] = CLAMP(p[3], 0.0f, 1.0f);
        }
}

// ---- Mosaic ----------------------------------------------------------------------------------

// Cells of the given size from the canvas origin, each the premultiplied mean of its pixels inside the
// edge rectangle. 8-bit: premultiplied codes rounded, means as ((sum + n/2) floor(2^24/n)) >> 24,
// colour divided back and rounded; 16-bit the same on 15-bit codes with rounded means.
void mosaic(const Params &self, const Region &r, const Rect &roi, const Rect *canvas, float *out) {
    const int cell = mosaicCell(self.cell);
    std::fill(out, out + std::size_t(4) * roi.w * roi.h, 0.f);
    const int ox = canvas ? canvas->x : r.edge.x, oy = canvas ? canvas->y : r.edge.y;
    const double top = topOf(r.mode);
    const int64_t half = int64_t(top) / 2;
    const int cy0 = oy + int(std::floor(double(roi.y - oy) / cell)) * cell;
    const int cx0 = ox + int(std::floor(double(roi.x - ox) / cell)) * cell;
    for (int cy = cy0; cy < roi.y + roi.h; cy += cell)
        for (int cx = cx0; cx < roi.x + roi.w; cx += cell) {
            Rect bx = Rect{cx, cy, cell, cell}.intersected(r.edge);
            if (bx.empty()) continue;
            bx = bx.intersected(r.f);
            double sum[4] = {0, 0, 0, 0};
            for (int y = bx.y; y < bx.y + bx.h; ++y)
                for (int x = bx.x; x < bx.x + bx.w; ++x) {
                    const float *p = &r.px[at(r, x, y) * 4];
                    const double a = code(p[3], r.mode);
                    for (int c = 0; c < 3; ++c) {
                        const double v = code(p[c], r.mode) * a;
                        sum[c] += r.mode == MODE_8 ? double((int64_t(v) + half) / int64_t(top)) : r.mode == MODE_16 ? std::floor(v / top + 0.5) : v;
                    }
                    sum[3] += a;
                }
            const int64_t count = int64_t(bx.w) * bx.h;
            if (count <= 0) continue;
            double mean[4];
            for (int c = 0; c < 4; ++c)
                mean[c] = r.mode == MODE_8 ? double(((int64_t(sum[c]) + count / 2) * ((int64_t(1) << 24) / count)) >> 24)
                        : r.mode == MODE_16 ? std::floor(sum[c] / count + 0.5)
                                            : sum[c] / count;
            float value[4];
            for (int c = 0; c < 3; ++c) {
                double v = mean[3] > 0 ? mean[c] * (r.mode == MODE_FLOAT ? 1.0 : top) / mean[3] : 0;
                if (r.mode != MODE_FLOAT) v = std::floor(v + 0.5) / top;
                value[c] = float(CLAMP(v, 0.0, 1.0));
            }
            value[3] = float(CLAMP(mean[3] / top, 0.0, 1.0));
            const Rect part = Rect{cx, cy, cell, cell}.intersected(roi);
            if (part.empty()) continue;
            for (int y = part.y; y < part.y + part.h; ++y)
                for (int x = part.x; x < part.x + part.w; ++x)
                    std::memcpy(out + (std::size_t(y - roi.y) * roi.w + std::size_t(x - roi.x)) * 4, value, sizeof value);
        }
}

// ---- Surface Blur ----------------------------------------------------------------------------

// Counts, sums and sums of squares of codes, by code (Fenwick trees).
struct Fenwick {
    int n;
    std::vector<double> count, sum, squares;
    void add(int code, double sign) {
        const double v = code;
        for (int i = code + 1; i <= n; i += i & -i) {
            count[std::size_t(i)] += sign;
            sum[std::size_t(i)] += sign * v;
            squares[std::size_t(i)] += sign * v * v;
        }
    }
    // totals over codes 0 .. code
    void total(int code, double t[3]) const {
        t[0] = t[1] = t[2] = 0;
        if (code < 0) return;
        for (int i = MIN(code, n - 1) + 1; i > 0; i -= i & -i) {
            t[0] += count[std::size_t(i)];
            t[1] += sum[std::size_t(i)];
            t[2] += squares[std::size_t(i)];
        }
    }
};

// Each channel's mean over the (2r+1) x (2r+1) square weighted by 1 - |v - centre| / (2.5 threshold),
// nothing past that, rounded once; colour after the fill, alpha the same way as a channel of its own.
void surface(const Params &self, const Region &r, const Rect &roi, float *out) {
    const int radius = squareRadius(self.radius);
    const int levels = r.mode == MODE_8 ? 256 : 32769;
    const double reach = 2.5 * CLAMP(std::floor(self.threshold + 0.5), 0, 255) * (levels - 1) / 255.0;
    const std::size_t n = std::size_t(r.f.w) * r.f.h;
    std::vector<uint16_t> codes(n);
    Fenwick f{levels, std::vector<double>(std::size_t(levels) + 1), std::vector<double>(std::size_t(levels) + 1),
              std::vector<double>(std::size_t(levels) + 1)};
    const int fw = r.f.w, fx = roi.x - r.f.x, fy = roi.y - r.f.y;
    for (int c = 0; c < 4; ++c) {
        for (std::size_t i = 0; i < n; ++i)
            codes[i] = uint16_t(std::floor(CLAMP(r.px[i * 4 + std::size_t(c)], 0.0f, 1.0f) * (levels - 1) + 0.5));
        for (int y = 0; y < roi.h; ++y) {
            std::fill(f.count.begin(), f.count.end(), 0.0);
            std::fill(f.sum.begin(), f.sum.end(), 0.0);
            std::fill(f.squares.begin(), f.squares.end(), 0.0);
            for (int wy = -radius; wy <= radius; ++wy)
                for (int wx = -radius; wx <= radius; ++wx) f.add(codes[std::size_t(fy + y + wy) * fw + std::size_t(fx + wx)], 1);
            for (int x = 0; x < roi.w; ++x) {
                if (x)
                    for (int wy = -radius; wy <= radius; ++wy) {
                        const std::size_t row = std::size_t(fy + y + wy) * fw;
                        f.add(codes[row + std::size_t(fx + x - 1 - radius)], -1);
                        f.add(codes[row + std::size_t(fx + x + radius)], 1);
                    }
                const int centre = codes[std::size_t(fy + y) * fw + std::size_t(fx + x)];
                double value = centre;
                if (reach > 0) {
                    const int lo = int(MAX(0, std::ceil(centre - reach))), hi = int(MIN(levels - 1, std::floor(centre + reach)));
                    double a[3], b[3], below[3], above[3];
                    f.total(lo - 1, a);
                    f.total(centre, b);
                    for (int k = 0; k < 3; ++k) below[k] = b[k] - a[k];
                    f.total(hi, a);
                    for (int k = 0; k < 3; ++k) above[k] = a[k] - b[k];
                    const double den = below[0] - (centre * below[0] - below[1]) / reach + above[0] - (above[1] - centre * above[0]) / reach;
                    const double num = below[1] - (centre * below[1] - below[2]) / reach + above[1] - (above[2] - centre * above[1]) / reach;
                    if (den > 0) value = num / den;
                }
                if (r.mode != MODE_FLOAT) value = std::floor(value + 0.5);
                out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(c)] = float(CLAMP(value / (levels - 1), 0.0, 1.0));
            }
        }
    }
}

// ---- Smart Sharpen ---------------------------------------------------------------------------

// Smart Sharpen (not More Accurate) is Unsharp Mask with no threshold around the blur
// Remove names: Remove Gaussian Blur is the reference editor’s Gaussian Blur; Remove
// Motion Blur is Motion Blur's box at the angle, the radius as its distance, applied to
// the colour after the fill and to alpha as straight planes (8-bit: blurred codes, the
// result rounded half down).
bool smartSharpen(const Params &self, const Region &r, const Rect &roi, const Rect *canvas, float *out) {
    if (self.remove != SHARPEN_MOTION) {
        Params unsharp = self;
        unsharp.threshold = 0;
        sharpen(unsharp, KIND_UNSHARP, r, roi, out);
        return true;
    }
    const std::size_t n = std::size_t(r.f.w) * r.f.h, rn = std::size_t(roi.w) * roi.h;
    const bool byte = r.mode == MODE_8;
    const double amount = self.amount / 100.0;
    Region plane;
    plane.f = r.f;
    plane.edge = r.edge;
    plane.mode = r.mode;
    plane.px.resize(n * 4);
    std::vector<float> blur(rn * 4), ablur(rn * 4), twice, atwice;
    // colour, then alpha, each as an opaque plane
    for (int pass = 0; pass < 2; ++pass) {
        for (std::size_t i = 0; i < n; ++i) {
            for (int c = 0; c < 3; ++c) plane.px[i * 4 + std::size_t(c)] = r.px[i * 4 + std::size_t(pass ? 3 : c)];
            plane.px[i * 4 + 3] = 1;
        }
        auto &first = pass ? ablur : blur;
        if (!motion(self.angle, self.radius, plane, roi, canvas, first.data())) return false;
        if (self.accurate) {
            auto &second = pass ? atwice : twice;
            second.resize(rn * 4);
            for (int y = 0; y < roi.h; ++y)
                std::copy_n(first.data() + std::size_t(y) * roi.w * 4, roi.w * 4, &plane.px[at(plane, roi.x, roi.y+y) * 4]);
            clampOutside(plane);
            if (!motion(self.angle, self.radius, plane, roi, canvas, second.data())) return false;
        }
    }
    for (int y = 0; y < roi.h; ++y)
        for (int x = 0; x < roi.w; ++x) {
            const std::size_t i = at(r, roi.x + x, roi.y + y), o = (std::size_t(y) * roi.w + x) * 4;
            for (int c = 0; c < 4; ++c) {
                double v = CLAMP(r.px[i * 4 + std::size_t(c)], 0.0f, 1.0f), b = c < 3 ? blur[o + std::size_t(c)] : ablur[o];
                if (byte) {
                    v = std::floor(v * 255 + 0.5);
                    b = std::floor(b * 255 + 0.5);
                }
                const double bb = self.accurate ? (c < 3 ? twice[o + std::size_t(c)] : atwice[o]) * (byte ? 255. : 1.) : 0;
                double result = v + amount * sharpenDetail(self, v, b, bb, byte);
                if (byte) result = std::ceil(result - 0.5);
                out[o + std::size_t(c)] = float(byte ? CLAMP(result, 0.0, 255.0) / 255.0 : CLAMP(result, 0.0, 1.0));
            }
        }
    return true;
}

// ---- Emboss ----------------------------------------------------------------------------------

struct EmbossTap {
    int dx, dy;
    int64_t k;
};

// Emboss samples half the height along the angle with y increasing upwards. Compute the
// weight in double precision as floor(amount * (1 - distance)) within one pixel.
int embossTaps(double angle, double height, double amount, EmbossTap *t, int max) {
    const double a = angle * kPi / 180.0, d = CLAMP(height, 1, 100) / 2.0;
    const double dx = d * std::cos(a), dy = -d * std::sin(a);
    int n = 0;
    for (int j = int(std::floor(dy)) - 1; j <= int(std::ceil(dy)) + 1; ++j)
        for (int i = int(std::floor(dx)) - 1; i <= int(std::ceil(dx)) + 1; ++i) {
            const double k = std::floor(CLAMP(amount, 1, 500) * MAX(0.0, 1.0 - std::hypot(i - dx, j - dy)));
            if (k > 0 && n < max) t[n++] = EmbossTap{i, j, int64_t(k)};
        }
    return n;
}

// 8-bit Emboss divides the weighted difference by 100 using (sum * 655 + 32768) >> 16.
double embossScale8(int64_t acc) { return std::floor((double(acc) * 655.0 + 32768.0) / 65536.0); }

// out = mid + sum k (f(p + t) - f(p - t)) / 100 / alpha(p), on f = (colour - mid) alpha: the layer
// over mid grey, embossed, taken back off the grey. mid 128 levels (16-bit: code 16384); alpha is
// kept. With no tap weighing anything every pixel is 128 levels (16-bit 16448).
void emboss(const Params &self, const Region &r, const Rect &roi, float *out) {
    EmbossTap t[32];
    const int taps = embossTaps(self.angle, self.height, self.amount, t, 32);
    const double top = topOf(r.mode);
    const bool integer = r.mode != MODE_FLOAT;
    const double mid = r.mode == MODE_8 ? 128 : r.mode == MODE_16 ? 16384 : 0.5;
    const std::size_t n = std::size_t(r.f.w) * r.f.h;
    std::vector<double> f(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        const double a = code(r.px[i * 4 + 3], r.mode);
        for (int c = 0; c < 3; ++c) {
            const double v = (code(r.px[i * 4 + std::size_t(c)], r.mode) - mid) * a / top;
            f[i * 3 + std::size_t(c)] = integer ? std::floor(v + 0.5) : v;
        }
    }
    for (int y = 0; y < roi.h; ++y)
        for (int x = 0; x < roi.w; ++x) {
            const int px = roi.x + x, py = roi.y + y;
            const std::size_t o = (std::size_t(y) * roi.w + x) * 4;
            const double a = code(r.px[at(r, px, py) * 4 + 3], r.mode);
            out[o + 3] = float(a / top);
            for (int c = 0; c < 3; ++c) {
                double value;
                if (!taps) {
                    value = r.mode == MODE_16 ? 16448 : r.mode == MODE_8 ? 128 : 128.0 / 255.0;
                } else if (a <= 0) {
                    value = mid;
                } else {
                    double acc = 0;
                    for (int k = 0; k < taps; ++k)
                        acc += double(t[k].k) * (f[at(r, px + t[k].dx, py + t[k].dy) * 3 + std::size_t(c)] -
                                                 f[at(r, px - t[k].dx, py - t[k].dy) * 3 + std::size_t(c)]);
                    const double s = r.mode == MODE_8 ? embossScale8(int64_t(acc)) : acc / 100.0;
                    value = mid + s * top / a;
                    if (integer) value = std::floor(value + 0.5);
                }
                out[o + std::size_t(c)] = float(CLAMP(value, 0.0, top) / top);
            }
        }
}

// ---- Find Edges ------------------------------------------------------------------------------

// top - |Sobel| / alpha per channel, on (top - colour) alpha: the layer over white. 16-bit squares
// the gradient in 32 bits (it wraps past 65535 codes) and floors at code 8; the result is floored to
// codes. Alpha is kept.
void findEdges(const Region &r, const Rect &roi, float *out) {
    const double top = topOf(r.mode);
    const bool integer = r.mode != MODE_FLOAT;
    const std::size_t n = std::size_t(r.f.w) * r.f.h;
    std::vector<double> f(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        const double a = code(r.px[i * 4 + 3], r.mode);
        for (int c = 0; c < 3; ++c) {
            const double v = (top - code(r.px[i * 4 + std::size_t(c)], r.mode)) * a / top;
            f[i * 3 + std::size_t(c)] = integer ? std::floor(v + 0.5) : v;
        }
    }
    for (int y = 0; y < roi.h; ++y)
        for (int x = 0; x < roi.w; ++x) {
            const int px = roi.x + x, py = roi.y + y;
            const std::size_t o = (std::size_t(y) * roi.w + x) * 4;
            const double a = code(r.px[at(r, px, py) * 4 + 3], r.mode);
            out[o + 3] = float(a / top);
            for (int c = 0; c < 3; ++c) {
                auto F = [&](int dx, int dy) { return f[at(r, px + dx, py + dy) * 3 + std::size_t(c)]; };
                const double gx = F(1, -1) + 2 * F(1, 0) + F(1, 1) - F(-1, -1) - 2 * F(-1, 0) - F(-1, 1);
                const double gy = F(-1, 1) + 2 * F(0, 1) + F(1, 1) - F(-1, -1) - 2 * F(0, -1) - F(1, -1);
                double g;
                if (r.mode == MODE_16) {
                    const uint64_t sx = uint64_t(std::llabs((long long)gx)), sy = uint64_t(std::llabs((long long)gy));
                    g = std::sqrt(double(uint32_t(sx * sx + sy * sy)));
                } else {
                    g = std::hypot(gx, gy);
                }
                double value = top;
                if (a > 0) value = top - (integer ? std::floor(g * top / a) : g * top / a);
                out[o + std::size_t(c)] = float(CLAMP(value, r.mode == MODE_16 ? 8.0 : 0.0, top) / top);
            }
        }
}

// ---- Minimum and Maximum, Preserve: Roundness ------------------------------------------------

double discIntegral(double x, double R) {
    x = CLAMP(x, -R, R);
    return 0.5 * (x * std::sqrt(MAX(0.0, R * R - x * x)) + R * R * std::asin(x / R));
}

// Area of [x0, x1] x [y0, y1] (non-negative) inside the disc of radius R.
double discQuadrant(double x0, double x1, double y0, double y1, double R) {
    if (x0 >= x1 || y0 >= y1 || x0 * x0 + y0 * y0 >= R * R) return 0;
    const double xa = y1 < R ? std::sqrt(R * R - y1 * y1) : 0, xb = std::sqrt(MAX(0.0, R * R - y0 * y0));
    double area = 0, s, e = MIN(x1, xa);
    if (e > x0) area += (e - x0) * (y1 - y0);
    s = MAX(x0, xa);
    e = MIN(x1, xb);
    if (e > s) area += discIntegral(e, R) - discIntegral(s, R) - y0 * (e - s);
    return area;
}

// The area of pixel (i, j) inside the disc of radius R about pixel (0, 0).
double discPixel(int i, int j, double R) {
    const double x0 = i - 0.5, x1 = i + 0.5, y0 = j - 0.5, y1 = j + 0.5;
    return discQuadrant(MAX(x0, 0), MAX(x1, 0), MAX(y0, 0), MAX(y1, 0), R) + discQuadrant(MAX(-x1, 0), MAX(-x0, 0), MAX(y0, 0), MAX(y1, 0), R) +
           discQuadrant(MAX(x0, 0), MAX(x1, 0), MAX(-y1, 0), MAX(-y0, 0), R) + discQuadrant(MAX(-x1, 0), MAX(-x0, 0), MAX(-y1, 0), MAX(-y0, 0), R);
}

struct RoundTap {
    int dx, dy, k;
};
struct RoundCandidate {
    double v;
    int k;
};

// the reference editor’s lookup tables, as steps off floor (127 area + 1/4): its Maximum
// of one bright 16-bit impulse at each radius. Per radius: uint32 radius x 10000, uint32
// n, then n steps (int16 dy, int16 dx, int8 step) in row order, little-endian. Tap (dx,
// dy) is the pixel at (x + dx, y + dy).
const unsigned char kRoundFixes[] = {
#embed "pssmart_roundfix.bin"
};

struct RoundFixes {
    const unsigned char *p = nullptr;
    uint32_t n = 0;
};

uint32_t u32le(const unsigned char *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

// the tabulated steps of this radius (n = 0: none)
RoundFixes roundFixesOf(double radius) {
    const uint32_t want = uint32_t(std::floor(radius * 10000 + 0.5));
    for (std::size_t at = 0; at + 8 <= sizeof kRoundFixes;) {
        const uint32_t r = u32le(kRoundFixes + at), n = u32le(kRoundFixes + at + 4);
        if (r == want) return RoundFixes{kRoundFixes + at + 8, n};
        at += 8 + std::size_t(n) * 5;
    }
    return RoundFixes{};
}

// Roundness's weights out of 127: floor (127 area + 1/4) of each pixel inside the disc of
// radius r + 1/2 (r 0.2..499.5), the centre 127, with the reference editor’s tabulated
// steps off it where known. The full-weight pixels of row dy run -inner[dy + reach] ..
// inner[dy + reach] (-1: none); the rest are rim taps.
std::vector<RoundTap> roundTaps(double radius, int reach, int *inner) {
    const double R = CLAMP(radius, 0.2, 499.5) + 0.5;   // 500 draws as 499.5
    const RoundFixes fix = roundFixesOf(R - 0.5);        // 0.1 reads 0.2's, 500 499.5's
    uint32_t next = 0;                                   // the steps are in row order
    std::vector<RoundTap> rim;
    std::vector<int> k(static_cast<std::size_t>(2 * reach + 1));
    for (int dy = -reach; dy <= reach; ++dy) {
        for (int dx = -reach; dx <= reach; ++dx)
            k[std::size_t(dx + reach)] = (dx || dy) ? int(MIN(127.0, std::floor(127.0 * discPixel(dx, dy, R) + 0.25))) : 127;
        for (; next < fix.n; ++next) {
            const unsigned char *f = fix.p + std::size_t(next) * 5;
            const int fdy = int16_t(uint16_t(f[0] | f[1] << 8)), fdx = int16_t(uint16_t(f[2] | f[3] << 8)), step = int8_t(f[4]);
            if (fdy > dy) break;
            if (fdy == dy && std::abs(fdx) <= reach) k[std::size_t(fdx + reach)] = CLAMP(k[std::size_t(fdx + reach)] + step, 0, 127);
        }
        int w = -1;
        while (w < reach && k[std::size_t(reach + w + 1)] == 127 && k[std::size_t(reach - w - 1)] == 127) ++w;
        inner[dy + reach] = w;
        for (int dx = -reach; dx <= reach; ++dx)
            if (k[std::size_t(dx + reach)] > 0 && std::abs(dx) > w) rim.push_back(RoundTap{dx, dy, k[std::size_t(dx + reach)]});
    }
    return rim;
}

// Sliding maximum of half-width w over src[0 .. n + 2w), into dest[0 .. n), with how many pixels of
// each window hold it: a deque of indices in non-increasing value, grouped in runs of equal value.
void roundRowMax(const double *src, int n, int w, double *dest, int *count, int *idx, int *runCount) {
    const int side = 2 * w + 1, len = n + 2 * w;
    int head = 0, tail = 0;     // idx[head .. tail)
    int rhead = 0, rtail = 0;   // runCount[rhead .. rtail), one per run
    for (int i = 0; i < len; ++i) {
        while (tail > head && src[idx[tail - 1]] < src[i]) {
            tail--;
            if (--runCount[rtail - 1] == 0) rtail--;
        }
        if (tail > head && src[idx[tail - 1]] == src[i]) runCount[rtail - 1]++;
        else runCount[rtail++] = 1;
        idx[tail++] = i;
        if (idx[head] <= i - side) {
            head++;
            if (--runCount[rhead] == 0) rhead++;
        }
        if (i >= side - 1) {
            dest[i - side + 1] = src[idx[head]];
            count[i - side + 1] = runCount[rhead];
        }
    }
}

// Maximum (Minimum on negated values), Preserve: Roundness. Brighter neighbours in decreasing value,
// whole groups of equal value at a time, until their weights reach 127: out = c + floor (sum k (v - c)
// / max (127, sum k)), every full-weight pixel at the maximum counting; the floor is toward darker
// both ways (Minimum: c - ceil (...)). Where the walk stops short of 127 (an isolated peak), the codes'
// mean sum k v + (127 - sum k) c is divided by 127 in fixed point. 16-bit toward darker (Minimum's
// colour, Maximum's alpha) counts only the neighbours in a lower 128-code step than the centre
// (code >> 7). Colour after the fill; alpha takes the opposite extreme.
void roundMorph(const Params &self, const Region &r, const Rect &roi, float *out) {
    const int reach = roundReach(self.radius);
    std::vector<int> inner(static_cast<std::size_t>(2 * reach + 1));
    const std::vector<RoundTap> rim = roundTaps(self.radius, reach, inner.data());
    const int rims = int(rim.size());
    const double top = topOf(r.mode);
    const bool integer = r.mode != MODE_FLOAT;
    const std::size_t n = std::size_t(r.f.w) * r.f.h;
    const int line = roi.w + 2 * reach;
    std::vector<double> plane(n), row(static_cast<std::size_t>(roi.w)), full(static_cast<std::size_t>(roi.w));
    std::vector<int> idx(static_cast<std::size_t>(line)), runs(static_cast<std::size_t>(line)), rowc(static_cast<std::size_t>(roi.w)), fullc(static_cast<std::size_t>(roi.w));
    std::vector<RoundCandidate> cand(std::size_t(rims) + 1);
    for (int c = 0; c < 4; ++c) {
        const double sign = ((self.kind == KIND_MAXIMUM) != (c == 3)) ? 1.0 : -1.0;
        const bool binned = sign < 0 && r.mode == MODE_16;
        for (std::size_t i = 0; i < n; ++i) plane[i] = sign * code(r.px[i * 4 + std::size_t(c)], r.mode);
        for (int y = 0; y < roi.h; ++y) {
            const int py = roi.y + y;
            for (int x = 0; x < roi.w; ++x) {
                full[std::size_t(x)] = -std::numeric_limits<double>::max();
                fullc[std::size_t(x)] = 0;
            }
            for (int dy = -reach; dy <= reach; ++dy) {
                const int w = inner[std::size_t(dy + reach)];
                if (w < 0) continue;
                roundRowMax(plane.data() + at(r, roi.x - w, py + dy), roi.w, w, row.data(), rowc.data(), idx.data(), runs.data());
                for (int x = 0; x < roi.w; ++x)
                    if (row[std::size_t(x)] > full[std::size_t(x)]) {
                        full[std::size_t(x)] = row[std::size_t(x)];
                        fullc[std::size_t(x)] = rowc[std::size_t(x)];
                    } else if (row[std::size_t(x)] == full[std::size_t(x)]) {
                        fullc[std::size_t(x)] += rowc[std::size_t(x)];
                    }
            }
            for (int x = 0; x < roi.w; ++x) {
                const int px = roi.x + x;
                const double centre = plane[at(r, px, py)], m = full[std::size_t(x)];
                // 16-bit, toward darker: only neighbours in a lower 128-code step than the centre's
                // count (code >> 7)
                const int cstep = binned ? int(-centre) >> 7 : 0;
                auto counts = [&](double v) { return v > centre && (!binned || (int(-v) >> 7) < cstep); };
                // the full-weight pixels end the walk at their maximum
                const bool mCounts = counts(m);
                const double floorValue = mCounts ? m : centre;
                int count = 0;
                for (int k = 0; k < rims; ++k) {
                    const double v = plane[at(r, px + rim[std::size_t(k)].dx, py + rim[std::size_t(k)].dy)];
                    if (counts(v) && v >= floorValue) cand[std::size_t(count++)] = RoundCandidate{v, rim[std::size_t(k)].k};
                }
                if (mCounts) cand[std::size_t(count++)] = RoundCandidate{m, 127 * fullc[std::size_t(x)]};
                std::sort(cand.begin(), cand.begin() + count, [](const RoundCandidate &a, const RoundCandidate &b) { return a.v > b.v; });
                double sum = 0, weighted = 0;
                for (int k = 0; k < count && sum < 127;) {
                    const double v = cand[std::size_t(k)].v;
                    for (; k < count && cand[std::size_t(k)].v == v; ++k) {
                        sum += cand[std::size_t(k)].k;
                        weighted += cand[std::size_t(k)].k * (v - centre);
                    }
                }
                double value = centre;
                if (sum > 0 && sum < 127 && integer) {
                    // the walk stopped short: the centre's group takes the rest of the 127, and the
                    // mean of the actual codes divides by 127 as a multiply by floor (2^s / 127) and a
                    // shift (16-bit 516 >> 16, 8-bit 132104 >> 24): a hair low
                    const int64_t total = int64_t(sign * (weighted + 127 * centre));
                    value = sign * double(r.mode == MODE_16 ? (total * 516) >> 16 : (total * 132104) >> 24);
                } else if (sum > 0) {
                    // rounded toward darker both ways (negated: up)
                    const double d = weighted / MAX(127.0, sum);
                    value = centre + (integer ? (sign > 0 ? std::floor(d) : std::ceil(d)) : d);
                }
                out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(c)] = float(CLAMP(sign * value, 0.0, top) / top);
            }
        }
    }
}

// ---- Facet -----------------------------------------------------------------------------------

// Each channel (alpha too, colour after the fill) takes the mean of the 3 x 3 window,
// among the nine that hold the pixel, whose spread 9 sum x^2 - (sum x)^2 is least: the
// centre window first, then the four beside it, then the corners (the order on ties).
// 16-bit computes the spread in 32 unsigned bits, which wraps on bright windows.
void facet(const Region &r, const Rect &roi, float *out) {
    static const int order[9][2] = {{0, 0}, {0, -1}, {-1, 0}, {1, 0}, {0, 1}, {1, -1}, {-1, 1}, {-1, -1}, {1, 1}};   // (dx, dy)
    const double top = topOf(r.mode);
    const bool integer = r.mode != MODE_FLOAT;
    const int w = roi.w + 2, h = roi.h + 2;
    std::vector<double> sum(static_cast<std::size_t>(w) * h), spread(static_cast<std::size_t>(w) * h);
    for (int c = 0; c < 4; ++c) {
        // window sums for every pixel of the roi and its one-pixel ring
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int px = roi.x - 1 + x, py = roi.y - 1 + y;
                double s = 0, s2 = 0;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) {
                        const double v = code(r.px[at(r, px + i, py + j) * 4 + std::size_t(c)], r.mode);
                        s += v;
                        s2 += v * v;
                    }
                double d = 9 * s2 - s * s;
                if (r.mode == MODE_16) d = double(uint32_t((uint64_t(9 * s2) - uint64_t(s * s)) & 0xffffffffu));
                sum[std::size_t(y) * w + x] = s;
                spread[std::size_t(y) * w + x] = d;
            }
        for (int y = 0; y < roi.h; ++y)
            for (int x = 0; x < roi.w; ++x) {
                std::size_t best = 0;
                double least = std::numeric_limits<double>::max();
                for (int k = 0; k < 9; ++k) {
                    const std::size_t q = std::size_t(y + 1 + order[k][1]) * w + std::size_t(x + 1 + order[k][0]);
                    if (spread[q] < least) {
                        least = spread[q];
                        best = q;
                    }
                }
                double value = sum[best] / 9.0;
                if (integer) value = std::floor(value + 0.5);
                out[(std::size_t(y) * roi.w + x) * 4 + std::size_t(c)] = float(CLAMP(value, 0.0, top) / top);
            }
    }
}

// ---- Offset ----------------------------------------------------------------------------------

// Where output coordinate v reads along one axis; false past the frame (transparent).
bool offsetSource(int v, int shift, int start, int size, int mode, int *source) {
    const int64_t s = int64_t(v) - shift;
    if (mode == OFFSET_WRAP) {
        int64_t m = (s - start) % size;
        if (m < 0) m += size;
        *source = int(start + m);
        return true;
    }
    if (mode == OFFSET_REPEAT) {
        *source = int(CLAMP(s, int64_t(start), int64_t(start) + size - 1));
        return true;
    }
    *source = int(CLAMP(s, int64_t(std::numeric_limits<int>::min() / 2), int64_t(std::numeric_limits<int>::max() / 2)));
    return s >= start && s < int64_t(start) + size;
}

// A copy: each output pixel is the input pixel it moved from (transparent outside the input).
void offset(const Params &self, const std::vector<float> &rgba, const Rect &rect, const Rect &frame, const Rect &roi, float *out) {
    std::vector<int> xs(static_cast<std::size_t>(roi.w)), ys(static_cast<std::size_t>(roi.h));
    std::vector<char> xv(static_cast<std::size_t>(roi.w)), yv(static_cast<std::size_t>(roi.h));
    for (int i = 0; i < roi.w; ++i) xv[std::size_t(i)] = offsetSource(roi.x + i, self.horizontal, frame.x, frame.w, self.undefined, &xs[std::size_t(i)]);
    for (int i = 0; i < roi.h; ++i) yv[std::size_t(i)] = offsetSource(roi.y + i, self.vertical, frame.y, frame.h, self.undefined, &ys[std::size_t(i)]);
    for (int y = 0; y < roi.h; ++y)
        for (int x = 0; x < roi.w; ++x) {
            float *o = out + (std::size_t(y) * roi.w + x) * 4;
            const int sx = xs[std::size_t(x)], sy = ys[std::size_t(y)];
            if (!xv[std::size_t(x)] || !yv[std::size_t(y)] || sx < rect.x || sy < rect.y || sx >= rect.x + rect.w || sy >= rect.y + rect.h) {
                std::fill_n(o, 4, 0.f);
                continue;
            }
            std::memcpy(o, &rgba[(std::size_t(sy - rect.y) * rect.w + std::size_t(sx - rect.x)) * 4], 4 * sizeof(float));
        }
}

}  // namespace

namespace {
thread_local std::string t_mapFolder;

// Displace and Liquify have files of their own: their class, or empty.
std::string ownClass(const Descriptor &item) {
    const Descriptor *filter = item.child("Fltr");
    const std::string cls = filter ? filter->classId : std::string();
    return cls == "Dspl" || cls == "LqFy" ? cls : std::string();
}
}  // namespace

MapFolder::MapFolder(std::string folder) : m_previous(std::move(t_mapFolder)) { t_mapFolder = std::move(folder); }
MapFolder::~MapFolder() { t_mapFolder = std::move(m_previous); }

// A caller's MapFolder on this thread overrides the document's folder.
std::string smart2::mapFolder(const std::string &folder) { return t_mapFolder.empty() ? folder : t_mapFolder; }

bool smart2Supports(const psd::Descriptor &item, const std::string &folder, bool native) {
    const std::string own = ownClass(item);
    if (own == "Dspl") {
        const auto *settings = item.child("Fltr");
        if (!native && settings && (settings->find("DspD") || settings->boolean("EmbF", false))) return false;
        return smart2::displaceSupports(item, folder, nullptr);
    }
    if (own == "LqFy") return smart2::liquifySupports(item, nullptr);
    Params p;
    return parse(item, p, nullptr, native);
}

bool runSmart2(const psd::Descriptor &item, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth, std::string *why,
               const std::string &folder) {
    const std::string own = ownClass(item);
    if (own == "Dspl") return smart2::runDisplace(item, rgba, rect, canvas, depth, why, folder);
    if (own == "LqFy") return smart2::runLiquify(item, rgba, rect, canvas, depth, why);
    Params self;
    if (!parse(item, self, why, true)) return false;
    // Nothing to filter: the old operation's bounds were empty too.
    if (rect.empty()) return true;
    const bool known = !canvas.empty();
    // The output: the input's extent and the canvas.
    const Rect roi = known ? rect.united(canvas) : rect;
    const std::size_t rn = std::size_t(roi.w) * roi.h;
    if (rn > kMaxPixels) {
        if (why) *why = "This Smart Filter's area is too large to draw here.";
        return false;
    }
    std::vector<float> out(rn * 4);
    if (self.kind == KIND_OFFSET) {
        // wraps around, or repeats the edge of, the canvas (else the input's extent)
        offset(self, rgba, rect, known ? canvas : rect, roi, out.data());
        rgba = std::move(out);
        rect = roi;
        return true;
    }
    Region r;
    r.mode = depth == 8 ? MODE_8 : depth == 16 ? MODE_16 : MODE_FLOAT;
    r.edge = roi;
    int mx = 0, my = 0;
    margins(self, &mx, &my);
    r.f = Rect{roi.x - mx, roi.y - my, roi.w + 2 * mx, roi.h + 2 * my};
    const double held = double(r.f.w) * double(r.f.h);
    if (r.f.w <= 0 || r.f.h <= 0 || held > double(kMaxPixels)) {
        if (why) *why = "This Smart Filter's settings are too large to draw here.";
        return false;
    }
    // The input over the region: transparent outside its own pixels, nothing that is not a number.
    r.px.assign(std::size_t(held) * 4, 0.f);
    const Rect common = rect.intersected(r.f);
    for (int y = common.y; y < common.y + common.h; ++y) {
        const float *from = &rgba[(std::size_t(y - rect.y) * rect.w + std::size_t(common.x - rect.x)) * 4];
        float *to = &r.px[at(r, common.x, y) * 4];
        for (int i = 0; i < common.w * 4; ++i) to[i] = std::isfinite(from[i]) ? from[i] : 0.f;
    }
    // Straight-colour filters first give empty pixels a colour; Motion Blur and Mosaic work
    // premultiplied, Emboss and Find Edges on colour times alpha.
    const Kind kind = self.kind;
    if (kind != KIND_MOTION && kind != KIND_MOSAIC && kind != KIND_EMBOSS && kind != KIND_FIND_EDGES) fill(r);
    clampOutside(r);
    const Rect *origin = known ? &canvas : nullptr;
    bool ok = true;
    switch (kind) {
    case KIND_UNSHARP:
    case KIND_HIGH_PASS: sharpen(self, kind, r, roi, out.data()); break;
    case KIND_MEDIAN: median(self, r, roi, out.data()); break;
    case KIND_BOX: box(self, r, roi, out.data()); break;
    case KIND_MINIMUM:
    case KIND_MAXIMUM:
        if (self.shape == SHAPE_ROUNDNESS) roundMorph(self, r, roi, out.data());
        else morph(self, r, roi, out.data());
        break;
    case KIND_EMBOSS: emboss(self, r, roi, out.data()); break;
    case KIND_FIND_EDGES: findEdges(r, roi, out.data()); break;
    case KIND_FACET: facet(r, roi, out.data()); break;
    case KIND_DUST: dust(self, r, roi, out.data()); break;
    case KIND_MOSAIC: mosaic(self, r, roi, origin, out.data()); break;
    case KIND_SURFACE: surface(self, r, roi, out.data()); break;
    case KIND_SMART_SHARPEN: ok = smartSharpen(self, r, roi, origin, out.data()); break;
    case KIND_MOTION: ok = motion(self.angle, self.distance, r, roi, origin, out.data()); break;
    case KIND_OFFSET: break;
    }
    if (!ok) {
        if (why) *why = "This Smart Filter's settings are too large to draw here.";
        return false;
    }
    rgba = std::move(out);
    rect = roi;
    return true;
}

}  // namespace oma::core::filters
