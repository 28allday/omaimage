#include "vectormask.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <system_error>
#include <thread>
#include <utility>

namespace oma::psd {

namespace {

struct Point { double x, y; };
struct Knot { Point in, anchor, out; };
struct Subpath {
    std::vector<Knot> knots;
    bool closed = true;
    int operation = 1;       // 0 exclude, 1 add, 2 subtract, 3 intersect
    bool continues = false;  // part of the previous subpath's shape: a compound outline
};
struct Edge { double x0, y0, x1, y1; };

int32_t readFixed(const uint8_t *p) {
    return int32_t(uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]);
}

Point readPoint(const uint8_t *p, int width, int height) {
    // 8.24 fixed point, y before x, as a fraction of the document.
    const double y = double(readFixed(p)) / 16777216.0, x = double(readFixed(p + 4)) / 16777216.0;
    return {x * width, y * height};
}

bool readPaths(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight,
               std::vector<Subpath> &paths, bool &initialFull, bool requireComplete = false) {
    if (requireComplete) {
        // Some writers pad the path records to a four-byte block boundary.
        const std::size_t tail = (size - 8) % 26;
        if (tail && !(tail == 2 && size % 4 == 0 && !data[size - 1] && !data[size - 2])) return false;
    }
    constexpr std::size_t maximumKnots = std::size_t(1) << 18;
    std::size_t knotsLeft = 0, knotsRead = 0;
    for (std::size_t at = 8; at + 26 <= size; at += 26) {
        const uint8_t *record = data + at;
        const int selector = record[0] << 8 | record[1];
        switch (selector) {
        case 0: case 3: {
            if (requireComplete && knotsLeft) return false;
            Subpath path;
            path.closed = selector == 0;
            knotsLeft = std::size_t(record[2]) << 8 | record[3];
            const int operation = int16_t(uint16_t(record[4] << 8 | record[5]));
            path.continues = operation < 0 && !paths.empty();
            path.operation = operation >= 0 && operation <= 3 ? operation : path.continues ? paths.back().operation : 1;
            paths.push_back(std::move(path));
            break;
        }
        case 1: case 2: case 4: case 5:
            if (paths.empty() || !knotsLeft) return false;
            // No real outline is this long; a damaged block must not be flattened into gigabytes of edges.
            if (++knotsRead > maximumKnots) return false;
            paths.back().knots.push_back({readPoint(record + 2, documentWidth, documentHeight),
                                          readPoint(record + 10, documentWidth, documentHeight),
                                          readPoint(record + 18, documentWidth, documentHeight)});
            --knotsLeft;
            break;
        case 8:
            initialFull = (record[2] << 8 | record[3]) != 0;
            break;
        default:
            break;
        }
    }
    return !requireComplete || knotsLeft == 0;
}

template<class Visit>
void cubicExtrema(double a, double b, double c, double d, Visit include) {
    const double u = -a + 3 * b - 3 * c + d;
    const double v = 2 * (a - 2 * b + c);
    const double w = b - a;
    if (u == 0) {
        if (v != 0) include(-w / v);
    } else {
        const double discriminant = v*v - 4*u*w;
        if (discriminant < 0) return;
        const double root = std::sqrt(discriminant);
        const double q = -0.5 * (v + std::copysign(root, v));
        if (q == 0) include(-v / (2*u));
        else { include(q / u); include(w / q); }
    }
}

// A cubic can turn before either handle. Include only stationary points on the curve.
void extendBounds(double a, double b, double c, double d, double &low, double &high) {
    low = std::min({low, a, d});
    high = std::max({high, a, d});
    cubicExtrema(a, b, c, d, [&](double t) {
        if (!(t > 0 && t < 1)) return;
        const double s = 1 - t;
        const double point = s*s*s*a + 3*s*s*t*b + 3*s*t*t*c + t*t*t*d;
        low = std::min(low, point);
        high = std::max(high, point);
    });
}

// PSD reports a shape's pathBounds on a 1/32-pixel grid. At an interior
// extremum the intermediate Bezier points are snapped as the curve is split.
void extendAlignedBounds(double a, double b, double c, double d, double &low, double &high) {
    const auto snap = [](double x) { return std::floor(x * 32 + .5) / 32; };
    a = snap(a); b = snap(b); c = snap(c); d = snap(d);
    low = std::min({low, a, d});
    high = std::max({high, a, d});
    cubicExtrema(a, b, c, d, [&](double t) {
        if (!(t > 0 && t < 1)) return;
        const auto mix = [&](double p, double q) { return snap(p + (q - p) * t); };
        const double ab = mix(a, b), bc = mix(b, c), cd = mix(c, d);
        const double extreme = mix(mix(ab, bc), mix(bc, cd));
        low = std::min(low, extreme);
        high = std::max(high, extreme);
    });
}

void flattenCurve(const Point &p0, const Point &p1, const Point &p2, const Point &p3, std::vector<Point> &out) {
    const double span = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y) + std::hypot(p3.x - p2.x, p3.y - p2.y);
    const int steps = std::clamp(int(std::ceil(std::sqrt(span) * 2)), 1, 256);
    for (int i = 1; i <= steps; ++i) {
        const double t = double(i) / steps, u = 1 - t;
        const double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        out.push_back({a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y});
    }
}

// the reference editor’s byte-depth shape coverage has 17 horizontal by 15 vertical samples.
// Resolve turns before flattening so moving a handle across an extremum keeps the edge stable.
constexpr int fillColumns = 17, fillRows = 15;
struct Cubic { Point a, b, c, d; };

std::pair<Cubic, Cubic> splitCubic(const Cubic &curve, double t) {
    const auto lerp = [t](Point p, Point q) {
        return Point{p.x + t * (q.x - p.x), p.y + t * (q.y - p.y)};
    };
    const Point ab = lerp(curve.a, curve.b), bc = lerp(curve.b, curve.c), cd = lerp(curve.c, curve.d);
    const Point left = lerp(ab, bc), right = lerp(bc, cd), middle = lerp(left, right);
    return {{curve.a, ab, left, middle}, {middle, right, cd, curve.d}};
}

bool flatOnFillGrid(const Cubic &curve, double tolerance) {
    const auto snap = [](Point p) {
        return Point{std::floor(p.x * fillColumns) / fillColumns, std::floor(p.y * fillRows) / fillRows};
    };
    const Point a = snap(curve.a), b = snap(curve.b), c = snap(curve.c), d = snap(curve.d);
    const double dx = d.x - a.x, dy = d.y - a.y, length = std::hypot(dx, dy);
    const auto distance = [&](Point p, Point end) {
        const double x = p.x - end.x, y = p.y - end.y;
        return length ? std::abs(x * dy - y * dx) / length : std::max(std::abs(x), std::abs(y));
    };
    return std::max(distance(b, a), distance(c, d)) <= tolerance;
}

void flattenFillSegment(const Cubic &curve, double tolerance, std::vector<Point> &out, int depth = 0) {
    if (depth == 12 || flatOnFillGrid(curve, tolerance)) {
        out.push_back(curve.d);
        return;
    }
    const auto [left, right] = splitCubic(curve, .5);
    flattenFillSegment(left, tolerance, out, depth + 1);
    flattenFillSegment(right, tolerance, out, depth + 1);
}

void flattenFillCurve(const Point &a, const Point &b, const Point &c, const Point &d, double tolerance, std::vector<Point> &out) {
    if (a.x == b.x && a.y == b.y && c.x == d.x && c.y == d.y) {
        out.push_back(d);
        return;
    }
    const auto draw = [&](const Cubic &segment) {
        // Authored curve controls resolve to 32 subdivisions of each coverage sample.
        const auto snap = [](Point p) {
            constexpr double xScale = 32 * fillColumns, yScale = 32 * fillRows;
            return Point{std::floor(p.x * xScale + .5) / xScale, std::floor(p.y * yScale + .5) / yScale};
        };
        flattenFillSegment({snap(segment.a), snap(segment.b), snap(segment.c), snap(segment.d)}, tolerance, out);
    };
    std::array<double, 4> cuts{1., 1., 1., 1.};
    auto end = cuts.begin();
    const auto add = [&](double t) { if (t > 1e-8 && t < 1 - 1e-8) *end++ = t; };
    cubicExtrema(a.x, b.x, c.x, d.x, add);
    cubicExtrema(a.y, b.y, c.y, d.y, add);
    std::sort(cuts.begin(), cuts.end());
    Cubic remaining{a, b, c, d};
    double previous = 0;
    for (double t : cuts) {
        if (t == 1.) break;
        if (t - previous < 1e-7) continue;
        const auto [left, right] = splitCubic(remaining, (t - previous) / (1 - previous));
        draw(left);
        remaining = right;
        previous = t;
    }
    draw(remaining);
}

// PSD paths use even-odd fill, including self-overlapping contours.
void fillOutline(const std::vector<Edge> &edges, int x0, int y0, int width, int height, bool byteFill, std::vector<float> &out) {
    const int scans = byteFill ? fillRows : 16;
    constexpr double phase = 1. / 64;
    out.assign(std::size_t(width) * height, 0.f);
    std::vector<double> crossings;
    std::vector<float> row(static_cast<std::size_t>(width));
    // Only the edges that reach a row are tested on its scans: ordered by their top, each joins
    // as the rows arrive at it and leaves once the rows have passed its bottom.
    std::vector<const Edge *> waiting(edges.size()), active;
    for (std::size_t i = 0; i < edges.size(); ++i) waiting[i] = &edges[i];
    const auto upper = [](const Edge *e) { return std::min(e->y0, e->y1); };
    std::sort(waiting.begin(), waiting.end(), [&](const Edge *a, const Edge *b) { return upper(a) < upper(b); });
    std::size_t arrived = 0;
    for (int y = 0; y < height; ++y) {
        std::fill(row.begin(), row.end(), 0.f);
        const double rowTop = y0 + y, rowBottom = rowTop + 1;
        while (arrived < waiting.size() && upper(waiting[arrived]) < rowBottom) active.push_back(waiting[arrived++]);
        active.erase(std::remove_if(active.begin(), active.end(), [&](const Edge *e) { return std::max(e->y0, e->y1) < rowTop; }), active.end());
        for (int s = 0; s < scans; ++s) {
            const double scan = y0 + y + (s + .5 - (byteFill ? phase : 0.)) / scans;
            crossings.clear();
            for (const Edge *edge : active) {
                const Edge &e = *edge;
                if (byteFill ? (e.y0 < scan) == (e.y1 < scan) : (e.y0 <= scan) == (e.y1 <= scan)) continue;
                const double x = e.x0 + (scan - e.y0) * (e.x1 - e.x0) / (e.y1 - e.y0);
                crossings.push_back(byteFill ? std::floor(x * fillColumns + .5 + phase) / fillColumns : x);
            }
            std::sort(crossings.begin(), crossings.end());
            for (std::size_t c = 0; c + 1 < crossings.size(); c += 2) {
                const double left = std::max(crossings[c] - x0, 0.0), right = std::min(crossings[c + 1] - x0, double(width));
                if (right <= left) continue;
                const int first = int(left), last = std::min(int(right), width - 1);
                if (first == last) {
                    row[std::size_t(first)] += float(right - left);
                } else {
                    row[std::size_t(first)] += float(first + 1 - left);
                    for (int x = first + 1; x < last; ++x) row[std::size_t(x)] += 1.f;
                    row[std::size_t(last)] += float(right - last);
                }
            }
        }
        for (int x = 0; x < width; ++x) out[std::size_t(y) * width + x] = std::min(row[std::size_t(x)] / scans, 1.f);
    }
}

// How far a feather reaches, in whole pixels; none for a value no mask can have (the number
// comes straight from the file, and the original limit is 1000).
int featherReach(double sigma) {
    if (!(sigma > 0) || !(sigma <= 1e4) || !(2 * sigma * sigma > 0)) return 0;
    return int(std::min(std::ceil(sigma * 3), 3000.0));
}

// Runs line(index, worker) for every index, on several threads when the work is large. The lines
// of one pass do not touch each other, so the result does not depend on how they are shared out.
template<class Line>
void eachLine(int count, uint64_t work, unsigned workers, Line line) {
    std::atomic<int> next{0};
    const auto run = [&](unsigned worker) {
        for (int i; (i = next.fetch_add(1)) < count;) line(i, worker);
    };
    std::vector<std::thread> pool;
    if (work >= (uint64_t(1) << 27))
        for (unsigned w = 1; w < workers && int(w) < count; ++w) {
            try {
                pool.emplace_back(run, w);
            } catch (const std::system_error &) {
                break;   // no more threads to be had: those running share the rest
            }
        }
    run(0);
    for (auto &thread : pool) thread.join();
}

// Rows outside [contentTop, contentBottom) hold the outside value throughout (a feathered mask's
// own margin); pass 0 and height when that is not known.
void gaussian(std::vector<float> &plane, int width, int height, double sigma, float outside, int contentTop, int contentBottom) {
    const int radius = featherReach(sigma);
    if (radius < 1) return;
    std::vector<float> kernel(std::size_t(radius) * 2 + 1);
    double total = 0;
    for (int i = -radius; i <= radius; ++i) {
        kernel[std::size_t(i + radius)] = float(std::exp(-double(i) * i / (2 * sigma * sigma)));
        total += kernel[std::size_t(i + radius)];
    }
    for (float &k : kernel) k = float(k / total);
    // One line through the kernel. The taps are summed in the same order whether they fall
    // on the line or beyond it, so splitting the walk at the line's ends changes no value.
    const float *taps = kernel.data() + radius;
    const auto blurLine = [&](const float *line, int length, int at) {
        const int first = std::max(-radius, -at), last = std::min(radius, length - 1 - at);
        double sum = 0;
        for (int i = -radius; i < first; ++i) sum += taps[i] * outside;
        const float *samples = line + at;
        for (int i = first; i <= last; ++i) sum += taps[i] * samples[i];
        for (int i = last + 1; i <= radius; ++i) sum += taps[i] * outside;
        return float(sum);
    };
    const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    const uint64_t work = uint64_t(width) * height * kernel.size();
    std::vector<std::vector<float>> lines(workers, std::vector<float>(static_cast<std::size_t>(std::max(width, height))));
    // A row of nothing but the outside value comes out as one number, the same sum every pixel
    // of it would make: worked out once.
    double flatSum = 0;
    for (int i = -radius; i <= radius; ++i) flatSum += taps[i] * outside;
    const float flat = float(flatSum);
    eachLine(height, work, workers, [&](int y, unsigned worker) {
        float *row = plane.data() + std::size_t(y) * width;
        if (y < contentTop || y >= contentBottom) {
            std::fill(row, row + width, flat);
            return;
        }
        float *line = lines[worker].data();
        std::copy(row, row + width, line);
        for (int x = 0; x < width; ++x) row[x] = blurLine(line, width, x);
    });
    eachLine(width, work, workers, [&](int x, unsigned worker) {
        float *line = lines[worker].data();
        for (int y = 0; y < height; ++y) line[y] = plane[std::size_t(y) * width + x];
        for (int y = 0; y < height; ++y) plane[std::size_t(y) * width + x] = blurLine(line, height, y);
    });
}

template<class Extend>
std::optional<VectorBounds> contourBounds(const std::vector<Subpath> &paths, bool initialFull, Extend extend) {
    constexpr double infinity = std::numeric_limits<double>::infinity();
    VectorBounds box{infinity, infinity, -infinity, -infinity};
    for (const Subpath &path : paths) {
        if (path.knots.size() < 2) continue;
        // Boolean masks can trim or remove an entire extremum. Use the composited
        // mask bounds for those rather than the union of the input contours.
        if (!path.continues && (path.operation == 2 || path.operation == 3 || (path.operation == 0 && initialFull)))
            return std::nullopt;
        const std::size_t segments = path.closed ? path.knots.size() : path.knots.size() - 1;
        for (std::size_t i = 0; i < segments; ++i) {
            const Knot &a = path.knots[i], &b = path.knots[(i+1) % path.knots.size()];
            extend(a.anchor.x, a.out.x, b.in.x, b.anchor.x, box.left, box.right);
            extend(a.anchor.y, a.out.y, b.in.y, b.anchor.y, box.top, box.bottom);
        }
    }
    if (box.left >= box.right || box.top >= box.bottom) return std::nullopt;
    return box;
}

template<class Extend>
std::optional<VectorBounds> readPathBounds(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight, Extend extend) {
    // Inverted or disabled masks have no finite visible outline to align to.
    if (!data || size < 8 || (data[7] & 5) || documentWidth <= 0 || documentHeight <= 0) return std::nullopt;
    std::vector<Subpath> paths;
    bool initialFull = false;
    if (!readPaths(data, size, documentWidth, documentHeight, paths, initialFull)) return std::nullopt;
    return contourBounds(paths, initialFull, extend);
}

}  // namespace

std::optional<VectorBounds> vectorPathBounds(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight) {
    return readPathBounds(data, size, documentWidth, documentHeight, extendBounds);
}

std::optional<VectorBounds> quantizedVectorPathBounds(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight) {
    return readPathBounds(data, size, documentWidth, documentHeight, extendAlignedBounds);
}

std::vector<uint8_t> translatedVectorMask(const uint8_t *data, std::size_t size, double dx, double dy, int documentWidth, int documentHeight) {
    std::vector<uint8_t> out(data, data + size);
    if (documentWidth <= 0 || documentHeight <= 0) return out;
    // 8.24 fractions of the document: y first, then x.
    const int32_t ry = int32_t(std::lround(dy / documentHeight * 16777216.0)), rx = int32_t(std::lround(dx / documentWidth * 16777216.0));
    auto shift = [&](uint8_t *p, int32_t by) {
        const uint32_t v = uint32_t(readFixed(p) + by);
        p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
    };
    for (std::size_t at = 8; at + 26 <= out.size(); at += 26) {
        uint8_t *record = out.data() + at;
        const int selector = record[0] << 8 | record[1];
        if (selector == 1 || selector == 2 || selector == 4 || selector == 5) {
            for (int point = 0; point < 3; ++point) {
                shift(record + 2 + point * 8, ry);
                shift(record + 6 + point * 8, rx);
            }
        } else if (selector == 7) {
            // The clipboard record: top, left, bottom, right.
            shift(record + 2, ry), shift(record + 6, rx), shift(record + 10, ry), shift(record + 14, rx);
        }
    }
    return out;
}

// sn2P aligns the origin and size of the whole path. Its input bounds are
// measured in 1/32 pixels. Individual Bezier handles keep their relative positions.
static bool alignFillPaths(std::vector<Subpath> &paths, bool initialFull, VectorBounds &bounds) {
    const auto measured = contourBounds(paths, initialFull, extendAlignedBounds);
    if (!measured) return false;
    const Point origin{measured->left, measured->top};
    const Point span{measured->right - origin.x, measured->bottom - origin.y};
    const Point target{std::floor(origin.x + .5), std::floor(origin.y + .5)};
    const Point scale{std::floor(span.x + .5) / span.x, std::floor(span.y + .5) / span.y};
    if (scale.x == 0 || scale.y == 0) return false;
    const auto place = [&](Point p) {
        return Point{(p.x - origin.x) * scale.x + target.x, (p.y - origin.y) * scale.y + target.y};
    };
    for (Subpath &path : paths)
        for (Knot &k : path.knots) k = {place(k.in), place(k.anchor), place(k.out)};
    const Point a = place({bounds.left, bounds.top}), b = place({bounds.right, bounds.bottom});
    bounds = {a.x, a.y, b.x, b.y};
    return true;
}

static bool rasterize(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight,
                      const VectorBounds *fillBounds, bool pixelAligned, VectorMask &out) {
    if (!data || size < 8 || documentWidth <= 0 || documentHeight <= 0) return false;
    const uint32_t flags = uint32_t(data[4]) << 24 | uint32_t(data[5]) << 16 | uint32_t(data[6]) << 8 | data[7];
    const bool inverted = flags & 1;
    out.disabled = flags & 4;
    std::vector<Subpath> paths;
    bool initialFull = false;
    if (!readPaths(data, size, documentWidth, documentHeight, paths, initialFull, fillBounds != nullptr)) return false;
    VectorBounds alignedBounds;
    if (pixelAligned) {
        alignedBounds = *fillBounds;
        if (!alignFillPaths(paths, initialFull, alignedBounds)) return false;
        fillBounds = &alignedBounds;
    }
    const auto clip = [](double coord, int low, int high) { return int(std::clamp(coord, double(low), double(high))); };
    out.x = fillBounds ? clip(std::floor(fillBounds->left), 0, documentWidth) : 0;
    out.y = fillBounds ? clip(std::floor(fillBounds->top), 0, documentHeight) : 0;
    const int rightLimit = fillBounds ? clip(std::ceil(fillBounds->right), out.x, documentWidth) : documentWidth;
    const int bottomLimit = fillBounds ? clip(std::ceil(fillBounds->bottom), out.y, documentHeight) : documentHeight;
    out.width = rightLimit - out.x;
    out.height = bottomLimit - out.y;
    bool any = false;
    for (const Subpath &path : paths) any = any || path.knots.size() >= 2;
    if (!any) {
        if (!initialFull) return false;
        out.width = out.height = 0;
        out.coverage.clear();
        out.outside = inverted ? 0.f : 1.f;
        return true;
    }
    // Start empty for a first Add, full for a first Subtract or Intersect; a first
    // Exclude follows the initial-fill record.
    int first = 1;
    for (const Subpath &path : paths) if (path.knots.size() >= 2) { first = path.operation; break; }
    const bool startFull = first == 2 || first == 3 || (first == 0 && initialFull);
    out.coverage.assign(std::size_t(out.width) * out.height, startFull ? 1.f : 0.f);
    const auto flatten = [&](const Knot &a, const Knot &b, std::vector<Point> &outline) {
        if (fillBounds)
            flattenFillCurve(a.anchor, a.out, b.in, b.anchor, pixelAligned ? 9. / 128 : 1. / 16, outline);
        else
            flattenCurve(a.anchor, a.out, b.in, b.anchor, outline);
    };
    std::vector<float> shape;
    for (std::size_t index = 0; index < paths.size(); ++index) {
        const Subpath &path = paths[index];
        if (path.knots.size() < 2 || path.continues) continue;
        // This subpath and any that continue it make one shape.
        std::vector<Edge> edges;
        double top = path.knots[0].anchor.y, bottom = top, left = path.knots[0].anchor.x, right = left;
        for (std::size_t member = index; member < paths.size() && (member == index || paths[member].continues); ++member) {
            const Subpath &part = paths[member];
            if (part.knots.size() < 2) continue;
            std::vector<Point> outline{part.knots[0].anchor};
            for (std::size_t k = 0; k + 1 < part.knots.size(); ++k)
                flatten(part.knots[k], part.knots[k + 1], outline);
            if (part.closed)
                flatten(part.knots.back(), part.knots.front(), outline);
            for (std::size_t i = 0; i < outline.size(); ++i) {
                const Point &a = outline[i], &b = outline[(i + 1) % outline.size()];
                if (a.y != b.y) edges.push_back({a.x, a.y, b.x, b.y});
                top = std::min(top, a.y); bottom = std::max(bottom, a.y);
                left = std::min(left, a.x); right = std::max(right, a.x);
            }
            // A damaged path can flatten into more edges than any outline has.
            if (edges.size() > (std::size_t(1) << 24)) return false;
        }
        const int x0 = clip(std::floor(left), out.x, rightLimit), x1 = clip(std::ceil(right), out.x, rightLimit);
        const int y0 = clip(std::floor(top), out.y, bottomLimit), y1 = clip(std::ceil(bottom), out.y, bottomLimit);
        const int w = x1 - x0, h = y1 - y0;
        shape.clear();
        if (w > 0 && h > 0) fillOutline(edges, x0, y0, w, h, fillBounds != nullptr, shape);
        const auto covered = [&](int x, int y) -> float {
            return x >= x0 && x < x1 && y >= y0 && y < y1 ? shape[std::size_t(y - y0) * w + (x - x0)] : 0.f;
        };
        // Outside the shape's box only Intersect changes anything.
        const int ax0 = path.operation == 3 ? out.x : x0, ax1 = path.operation == 3 ? rightLimit : x1;
        const int ay0 = path.operation == 3 ? out.y : y0, ay1 = path.operation == 3 ? bottomLimit : y1;
        for (int y = ay0; y < ay1; ++y)
            for (int x = ax0; x < ax1; ++x) {
                float &m = out.coverage[std::size_t(y - out.y) * out.width + (x - out.x)];
                const float s = covered(x, y);
                switch (path.operation) {
                case 0: m = m + s - 2 * m * s; break;
                case 2: m = m * (1 - s); break;
                case 3: m = m * s; break;
                default: m = m + s - m * s; break;
                }
            }
    }
    if (inverted) for (float &v : out.coverage) v = 1.f - v;
    out.outside = inverted ? 1.f : 0.f;
    return true;
}

bool rasterizeVectorMask(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight, VectorMask &out) {
    return rasterize(data, size, documentWidth, documentHeight, nullptr, false, out);
}

bool rasterizeByteSolidFill(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight,
                            const VectorBounds &bounds, VectorMask &out, bool pixelAligned) {
    return rasterize(data, size, documentWidth, documentHeight, &bounds, pixelAligned, out);
}

void applyMaskParameters(std::vector<float> &plane, int &x, int &y, int &width, int &height, float outside, double density, double feather) {
    if (const int grow = featherReach(feather); grow > 0 && width > 0 && height > 0) {
        const int grownWidth = width + grow * 2, grownHeight = height + grow * 2;
        if (uint64_t(grownWidth) * grownHeight <= (uint64_t(1) << 31)) {
            std::vector<float> grown(std::size_t(grownWidth) * grownHeight, outside);
            for (int row = 0; row < height; ++row)
                std::memcpy(grown.data() + (std::size_t(row + grow) * grownWidth + grow), plane.data() + std::size_t(row) * width, std::size_t(width) * sizeof(float));
            gaussian(grown, grownWidth, grownHeight, feather, outside, grow, grow + height);
            plane = std::move(grown);
            x -= grow;
            y -= grow;
            width = grownWidth;
            height = grownHeight;
        }
    }
    if (density < 1.0) {
        const float d = float(std::clamp(density, 0.0, 1.0));
        for (float &v : plane) v = 1.f - d * (1.f - v);
    }
}

}  // namespace oma::psd
