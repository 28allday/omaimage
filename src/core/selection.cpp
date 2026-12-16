#include "../common/parallel.h"
// The selection's shapes and Select > Modify. Grow, shrink and the hard border follow GIMP's
// operations (gimpoperationgrow.c, gimpoperationshrink.c, GPL-3): a disc whose half-height in each
// column is rint(sqrt(r^2 - (|i| - 0.5)^2)), with the canvas edge counting as unselected.
#include "selection.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>
#include <unordered_map>

namespace oma::core {

namespace {

// Runs body(row) for rows [0, count) on every core.
void parallelRows(int count, const std::function<void(int)> &body) {
    const int threads = std::clamp<int>(int(std::thread::hardware_concurrency()), 1, std::max(1, count));
    if (threads <= 1 || count < 64) {
        for (int i = 0; i < count; ++i) body(i);
        return;
    }
    std::atomic<int> next{0};
    oma::runWorkers(threads, [&] {
        for (int i = next++; i < count; i = next++) body(i);
    });
}

Rect canvasRect(int width, int height) { return {0, 0, width, height}; }

Rect grown(const Rect &r, int by, int width, int height) {
    return Rect{r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}.intersected(canvasRect(width, height));
}

// Writes region into a copy of base (or an empty canvas), keeping uniform tiles solid.
SelectionPtr withRegion(const SelectionPtr &base, int width, int height, const Coverage &region) {
    auto out = std::make_shared<Surface>(base ? *base : Surface(width, height));
    const Rect part = region.rect.intersected(canvasRect(width, height));
    if (!part.empty()) {
        for (int row = part.y / kTileSize; row <= (part.y + part.h - 1) / kTileSize; ++row)
            for (int column = part.x / kTileSize; column <= (part.x + part.w - 1) / kTileSize; ++column) {
                const Rect tile = out->tileRect(column, row);
                const Rect piece = tile.intersected(part);
                // A tile the region covers whole, holding one value, stays a single colour.
                if (piece == tile) {
                    const float first = region.at(piece.x, piece.y);
                    bool uniform = true;
                    for (int y = piece.y; y < piece.y + piece.h && uniform; ++y) {
                        const float *line = &region.values[std::size_t(y - region.rect.y) * region.rect.w + (piece.x - region.rect.x)];
                        for (int x = 0; x < piece.w; ++x)
                            if (line[x] != first) { uniform = false; break; }
                    }
                    if (uniform) {
                        out->setSolidTile(column, row, first > 0 ? Colour{first, 0, 0, 0} : Colour{0, 0, 0, 0});
                        continue;
                    }
                }
                const TilePin pin = out->writableTile(column, row);
                float *samples = pin.samples();
                const int tx = piece.x - column * kTileSize, ty = piece.y - row * kTileSize;
                for (int y = 0; y < piece.h; ++y) {
                    float *dest = samples + (std::size_t(ty + y) * kTileSize + tx) * 4;
                    const float *src = &region.values[std::size_t(piece.y + y - region.rect.y) * region.rect.w + (piece.x - region.rect.x)];
                    for (int x = 0; x < piece.w; ++x) {
                        dest[x * 4] = src[x];
                        dest[x * 4 + 1] = dest[x * 4 + 2] = dest[x * 4 + 3] = 0;
                    }
                }
            }
    }
    SelectionPtr result = out;
    return selectionBounds(result).empty() ? nullptr : result;
}

// Accumulates coverage of horizontal spans [x0, x1) on one sub-scanline of weight w.
void addSpan(Coverage &c, int y, double x0, double x1, float weight) {
    const Rect &r = c.rect;
    x0 = std::max(x0, double(r.x));
    x1 = std::min(x1, double(r.x + r.w));
    if (x1 <= x0 || y < r.y || y >= r.y + r.h) return;
    float *line = &c.values[std::size_t(y - r.y) * r.w];
    const int first = int(std::floor(x0)), last = int(std::ceil(x1)) - 1;
    for (int x = first; x <= last; ++x) {
        const double covered = std::min(x1, double(x + 1)) - std::max(x0, double(x));
        if (covered > 0) line[x - r.x] += float(covered) * weight;
    }
}

constexpr int kSubLines = 16;

void clampCoverage(Coverage &c) {
    for (float &v : c.values) v = std::clamp(v, 0.f, 1.f);
}

// Vertical (or horizontal) running extreme over a centred window of 2h+1, outside counting as pad.
void slidingExtreme(const float *in, int n, int h, bool maximum, float *out, std::vector<float> &scratch) {
    if (h <= 0) {
        std::memcpy(out, in, sizeof(float) * n);
        return;
    }
    const int w = 2 * h + 1, total = n + 2 * h;
    scratch.resize(std::size_t(total) * 3);
    float *ext = scratch.data(), *pre = ext + total, *suf = pre + total;
    const float pad = 0.f;
    for (int i = 0; i < total; ++i) ext[i] = (i < h || i >= h + n) ? pad : in[i - h];
    auto pick = [maximum](float a, float b) { return maximum ? std::max(a, b) : std::min(a, b); };
    for (int i = 0; i < total; ++i) pre[i] = (i % w == 0) ? ext[i] : pick(pre[i - 1], ext[i]);
    for (int i = total - 1; i >= 0; --i) suf[i] = (i == total - 1 || (i + 1) % w == 0) ? ext[i] : pick(suf[i + 1], ext[i]);
    for (int i = 0; i < n; ++i) out[i] = pick(suf[i], pre[i + w - 1]);
}

// the legacy engine’s grow and shrink: the extreme over a disc, nothing outside the region.
void morphology(Coverage &c, int radius, bool grow) {
    const int W = c.rect.w, H = c.rect.h;
    if (W <= 0 || H <= 0 || radius < 1) return;
    std::vector<int> circ(2 * radius + 1);
    for (int i = 0; i <= 2 * radius; ++i) {
        const double tmp = i == radius ? 0.0 : std::abs(i - radius) - 0.5;
        circ[i] = int(std::rint(std::sqrt(double(radius) * radius - tmp * tmp)));
    }
    std::vector<float> result(c.values.size(), grow ? 0.f : 1.f);
    std::vector<int> heights(circ);
    std::sort(heights.begin(), heights.end());
    heights.erase(std::unique(heights.begin(), heights.end()), heights.end());
    std::vector<float> vertical(c.values.size());
    for (int h : heights) {
        // The column extreme over [y - h, y + h], for every column.
        const int chunks = std::max(1, std::min(W, 256));
        parallelRows(chunks, [&](int chunk) {
            std::vector<float> column(H), out(H), scratch;
            for (int x = chunk; x < W; x += chunks) {
                for (int y = 0; y < H; ++y) column[y] = c.values[std::size_t(y) * W + x];
                slidingExtreme(column.data(), H, h, grow, out.data(), scratch);
                for (int y = 0; y < H; ++y) vertical[std::size_t(y) * W + x] = out[y];
            }
        });
        parallelRows(H, [&](int y) {
            float *dest = &result[std::size_t(y) * W];
            const float *line = &vertical[std::size_t(y) * W];
            for (int i = 0; i <= 2 * radius; ++i) {
                if (circ[i] != h) continue;
                const int dx = i - radius;
                for (int x = 0; x < W; ++x) {
                    const int sx = x + dx;
                    const float v = sx >= 0 && sx < W ? line[sx] : 0.f;
                    dest[x] = grow ? std::max(dest[x], v) : std::min(dest[x], v);
                }
            }
        });
    }
    c.values.swap(result);
}

}  // namespace

Rect coverageBounds(const Surface &s, int channel) {
    if (!s.width() || !s.height() || channel < 0 || channel >= 4) return {};
    // Opposite painted corners establish all four extrema, including for a layer with holes.
    if (s.pixel(0, 0)[channel] > 0 && s.pixel(s.width() - 1, s.height() - 1)[channel] > 0)
        return {0, 0, s.width(), s.height()};
    Rect box;
    for (int row = 0; row < s.rows(); ++row)
        for (int column = 0; column < s.columns(); ++column) {
            const Tile *tile = s.tile(column, row);
            if (!tile) continue;
            const Rect r = s.tileRect(column, row);
            if (tile->isSolid()) {
                if (tile->solid()[channel] > 0) box = box.united(r);
                continue;
            }
            const TilePin pin(tile);
            const float *samples = pin.samples();
            int x0 = r.w, y0 = r.h, x1 = -1, y1 = -1;
            for (int y = 0; y < r.h; ++y) {
                const float *line = samples + std::size_t(y) * kTileSize * 4 + channel;
                int first = 0;
                while (first < r.w && !(line[first * 4] > 0)) ++first;
                if (first == r.w) continue;
                int last = r.w - 1;
                while (last > first && !(line[last * 4] > 0)) --last;
                x0 = std::min(x0, first);
                x1 = std::max(x1, last);
                y0 = std::min(y0, y);
                y1 = y;
            }
            if (x1 >= 0) box = box.united({r.x + x0, r.y + y0, x1 - x0 + 1, y1 - y0 + 1});
        }
    return box;
}

Rect selectionBounds(const SelectionPtr &selection) {
    return selection ? coverageBounds(*selection, 0) : Rect{};
}

float selectionValue(const SelectionPtr &selection, int x, int y) {
    if (!selection || x < 0 || y < 0 || x >= selection->width() || y >= selection->height()) return 0.f;
    return selection->pixel(x, y)[0];
}

Coverage readSelection(const SelectionPtr &selection, const Rect &rect) {
    Coverage c(rect);
    if (!selection || rect.empty()) return c;
    std::vector<float> rgba(std::size_t(rect.w) * 4);
    for (int y = 0; y < rect.h; ++y) {
        selection->read({rect.x, rect.y + y, rect.w, 1}, rgba.data());
        float *line = &c.values[std::size_t(y) * rect.w];
        for (int x = 0; x < rect.w; ++x) line[x] = rgba[std::size_t(x) * 4];
    }
    return c;
}

SelectionPtr makeSelection(int width, int height, const Coverage &coverage) {
    return withRegion(nullptr, width, height, coverage);
}

Coverage rectangleShape(double x, double y, double w, double h, int width, int height) {
    const Rect box = Rect{int(std::floor(x)), int(std::floor(y)), int(std::ceil(x + w)) - int(std::floor(x)),
                          int(std::ceil(y + h)) - int(std::floor(y))}.intersected(canvasRect(width, height));
    Coverage c(box);
    for (int py = box.y; py < box.y + box.h; ++py) {
        const double cy = std::min(y + h, double(py + 1)) - std::max(y, double(py));
        if (cy <= 0) continue;
        for (int px = box.x; px < box.x + box.w; ++px) {
            const double cx = std::min(x + w, double(px + 1)) - std::max(x, double(px));
            if (cx > 0) c.ref(px, py) = float(std::min(1.0, cx * cy));
        }
    }
    return c;
}

Coverage ellipseShape(double x, double y, double w, double h, bool antialias, int width, int height) {
    const Rect box = Rect{int(std::floor(x)), int(std::floor(y)), int(std::ceil(x + w)) - int(std::floor(x)),
                          int(std::ceil(y + h)) - int(std::floor(y))}.intersected(canvasRect(width, height));
    Coverage c(box);
    if (box.empty() || w <= 0 || h <= 0) return c;
    const double cx = x + w / 2, cy = y + h / 2, a = w / 2, b = h / 2;
    const int lines = antialias ? kSubLines : 1;
    for (int py = box.y; py < box.y + box.h; ++py)
        for (int k = 0; k < lines; ++k) {
            const double sy = py + (k + 0.5) / lines, t = (sy - cy) / b;
            if (t <= -1 || t >= 1) continue;
            const double half = a * std::sqrt(1 - t * t);
            if (antialias) {
                addSpan(c, py, cx - half, cx + half, 1.f / lines);
            } else {
                // Whole pixels whose centres fall inside.
                const double x0 = std::ceil(cx - half - 0.5), x1 = std::floor(cx + half - 0.5) + 1;
                addSpan(c, py, x0, x1, 1.f);
            }
        }
    clampCoverage(c);
    return c;
}

Coverage polygonShape(const std::vector<double> &points, bool antialias, int width, int height) {
    const std::size_t n = points.size() / 2;
    if (n < 3) return Coverage(Rect{});
    double minX = points[0], maxX = points[0], minY = points[1], maxY = points[1];
    for (std::size_t i = 0; i < n; ++i) {
        minX = std::min(minX, points[2 * i]); maxX = std::max(maxX, points[2 * i]);
        minY = std::min(minY, points[2 * i + 1]); maxY = std::max(maxY, points[2 * i + 1]);
    }
    const Rect box = Rect{int(std::floor(minX)), int(std::floor(minY)), int(std::ceil(maxX)) - int(std::floor(minX)) + 1,
                          int(std::ceil(maxY)) - int(std::floor(minY)) + 1}.intersected(canvasRect(width, height));
    Coverage c(box);
    if (box.empty()) return c;
    const int lines = antialias ? kSubLines : 1;
    parallelRows(box.h, [&](int row) {
        const int py = box.y + row;
        std::vector<double> crossings;
        for (int k = 0; k < lines; ++k) {
            const double sy = py + (k + 0.5) / lines;
            crossings.clear();
            for (std::size_t i = 0; i < n; ++i) {
                const double x0 = points[2 * i], y0 = points[2 * i + 1];
                const double x1 = points[2 * ((i + 1) % n)], y1 = points[2 * ((i + 1) % n) + 1];
                if ((y0 <= sy) == (y1 <= sy)) continue;
                crossings.push_back(x0 + (sy - y0) / (y1 - y0) * (x1 - x0));
            }
            std::sort(crossings.begin(), crossings.end());
            for (std::size_t i = 0; i + 1 < crossings.size(); i += 2) {
                if (antialias) {
                    addSpan(c, py, crossings[i], crossings[i + 1], 1.f / lines);
                } else {
                    const double x0 = std::ceil(crossings[i] - 0.5), x1 = std::ceil(crossings[i + 1] - 0.5);
                    addSpan(c, py, x0, x1, 1.f);
                }
            }
        }
    });
    clampCoverage(c);
    return c;
}

SelectionPtr combine(const SelectionPtr &selection, int width, int height, const Coverage &shape, SelectOp op) {
    const Rect part = shape.rect.intersected(canvasRect(width, height));
    switch (op) {
    case SelectOp::Replace:
        return makeSelection(width, height, shape);
    case SelectOp::Add:
    case SelectOp::Subtract: {
        if (part.empty()) return selection;
        Coverage region = readSelection(selection, part);
        for (int y = part.y; y < part.y + part.h; ++y)
            for (int x = part.x; x < part.x + part.w; ++x) {
                float &v = region.ref(x, y);
                const float s = shape.at(x, y);
                v = op == SelectOp::Add ? std::max(v, s) : std::max(0.f, v - s);
            }
        return withRegion(selection, width, height, region);
    }
    case SelectOp::Intersect: {
        Coverage region = readSelection(selection, part);
        for (int y = part.y; y < part.y + part.h; ++y)
            for (int x = part.x; x < part.x + part.w; ++x) region.ref(x, y) = std::min(region.ref(x, y), shape.at(x, y));
        return makeSelection(width, height, region);
    }
    }
    return selection;
}

SelectionPtr selectAll(int width, int height) {
    auto out = std::make_shared<Surface>(width, height);
    for (int row = 0; row < out->rows(); ++row)
        for (int column = 0; column < out->columns(); ++column) out->setSolidTile(column, row, {1, 0, 0, 0});
    return out;
}

SelectionPtr invertSelection(const SelectionPtr &selection, int width, int height) {
    if (!selection) return selectAll(width, height);
    auto out = std::make_shared<Surface>(*selection);
    for (int row = 0; row < out->rows(); ++row)
        for (int column = 0; column < out->columns(); ++column) {
            const Tile *tile = out->tile(column, row);
            if (!tile || tile->isSolid()) {
                const float v = tile ? tile->solid()[0] : 0.f;
                out->setSolidTile(column, row, v < 1 ? Colour{1 - v, 0, 0, 0} : Colour{0, 0, 0, 0});
                continue;
            }
            const TilePin pin = out->writableTile(column, row);
            float *samples = pin.samples();
            for (std::size_t i = 0; i < std::size_t(kTileSize) * kTileSize; ++i) samples[i * 4] = 1 - samples[i * 4];
        }
    SelectionPtr result = out;
    return selectionBounds(result).empty() ? nullptr : result;
}

SelectionPtr growSelection(const SelectionPtr &selection, int width, int height, int radius) {
    const Rect bounds = selectionBounds(selection);
    if (bounds.empty() || radius < 1) return selection;
    // The disc reaches radius from what is selected; outside the canvas is cut off.
    const Rect region = grown(bounds, radius, width, height);
    Coverage c = readSelection(selection, region);
    morphology(c, radius, true);
    return withRegion(selection, width, height, c);
}

SelectionPtr shrinkSelection(const SelectionPtr &selection, int width, int height, int radius) {
    const Rect bounds = selectionBounds(selection);
    if (bounds.empty() || radius < 1) return selection;
    Coverage c = readSelection(selection, bounds);
    morphology(c, radius, false);
    return withRegion(selection, width, height, c);
}

SelectionPtr borderSelection(const SelectionPtr &selection, int width, int height, int radius, int style) {
    const Rect bounds = selectionBounds(selection);
    if (bounds.empty() || radius < 1) return selection;
    const Rect region = grown(bounds, radius + 1, width, height);
    Coverage source = readSelection(selection, region);
    if (style != 1)   // the hard and feathered bands start from a hard-edged selection
        for (float &v : source.values) v = v >= 0.5f ? 1.f : 0.f;
    Coverage outer = source, inner = source;
    morphology(outer, radius, true);
    morphology(inner, radius + 1, false);
    Coverage band(region);
    for (std::size_t i = 0; i < band.values.size(); ++i) band.values[i] = std::max(0.f, outer.values[i] - inner.values[i]);
    if (style == 2) featherCoverage(band, radius);
    // Only the region changed: the rest of the old selection is not part of a border.
    auto empty = std::make_shared<Surface>(width, height);
    return withRegion(empty, width, height, band);
}

void featherCoverage(Coverage &c, double radius) {
    const double sigma = radius / 3.5;
    if (sigma <= 0 || c.rect.empty()) return;
    const int reach = std::max(1, int(std::ceil(sigma * 4)));
    std::vector<float> kernel(2 * reach + 1);
    double sum = 0;
    for (int i = -reach; i <= reach; ++i) sum += kernel[i + reach] = float(std::exp(-0.5 * i * i / (sigma * sigma)));
    for (float &k : kernel) k = float(k / sum);
    const int W = c.rect.w, H = c.rect.h;
    std::vector<float> tmp(c.values.size());
    parallelRows(H, [&](int y) {
        const float *line = &c.values[std::size_t(y) * W];
        float *out = &tmp[std::size_t(y) * W];
        for (int x = 0; x < W; ++x) {
            double acc = 0;
            const int lo = std::max(-reach, -x), hi = std::min(reach, W - 1 - x);
            for (int i = lo; i <= hi; ++i) acc += kernel[i + reach] * line[x + i];
            out[x] = float(acc);
        }
    });
    const int chunks = std::max(1, std::min(W, 256));
    parallelRows(chunks, [&](int chunk) {
        std::vector<float> column(H);
        for (int x = chunk; x < W; x += chunks) {
            for (int y = 0; y < H; ++y) column[y] = tmp[std::size_t(y) * W + x];
            for (int y = 0; y < H; ++y) {
                double acc = 0;
                const int lo = std::max(-reach, -y), hi = std::min(reach, H - 1 - y);
                for (int i = lo; i <= hi; ++i) acc += kernel[i + reach] * column[y + i];
                c.values[std::size_t(y) * W + x] = std::clamp(float(acc), 0.f, 1.f);
            }
        }
    });
}

SelectionPtr featherSelection(const SelectionPtr &selection, int width, int height, double radius) {
    const Rect bounds = selectionBounds(selection);
    if (bounds.empty() || !(radius > 0)) return selection;
    const int reach = int(std::ceil(radius / 3.5 * 4)) + 1;
    const Rect region = grown(bounds, reach, width, height);
    // Outside the canvas counts as unselected, so read a margin of zeros beyond it.
    Coverage c = readSelection(selection, {region.x - reach, region.y - reach, region.w + 2 * reach, region.h + 2 * reach});
    featherCoverage(c, radius);
    Coverage out(region);
    for (int y = region.y; y < region.y + region.h; ++y)
        for (int x = region.x; x < region.x + region.w; ++x) out.ref(x, y) = c.at(x, y);
    return withRegion(selection, width, height, out);
}

SelectionPtr sharpenSelection(const SelectionPtr &selection, int width, int height) {
    const Rect bounds = selectionBounds(selection);
    if (bounds.empty()) return selection;
    Coverage c = readSelection(selection, bounds);
    for (float &v : c.values) v = v >= 0.5f ? 1.f : 0.f;
    return withRegion(selection, width, height, c);
}

bool smoothSelection(const SelectionPtr &selection, int width, int height, int radius, SelectionPtr *out,
                     const Cancelled &cancelled) {
    const Rect bounds = selectionBounds(selection);
    if (bounds.empty() || radius < 1) {
        *out = selection;
        return true;
    }
    const Rect region = grown(bounds, radius, width, height);
    // The neighbourhood reads past the region; beyond the canvas the edge repeats.
    const Rect reachable = grown(region, radius, width, height);
    const Coverage source = readSelection(selection, reachable);
    auto sample = [&](int x, int y) {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return source.at(x, y);
    };
    std::vector<int> half(2 * radius + 1);
    for (int dy = -radius; dy <= radius; ++dy) half[dy + radius] = int(std::floor(std::sqrt(double(radius) * radius - double(dy) * dy)));
    // Coverage in 4096 steps, with exact 0 and 1 kept apart so whole areas stay whole.
    constexpr int kBins = 4098, kCoarse = 65;
    auto binOf = [](float v) { return v <= 0 ? 0 : v >= 1 ? kBins - 1 : 1 + std::min(4095, int(v * 4096)); };
    auto valueOf = [](int bin) { return bin == 0 ? 0.f : bin == kBins - 1 ? 1.f : (float(bin - 1) + 0.5f) / 4096.f; };
    Coverage result(region);
    std::atomic<bool> stop{false};
    parallelRows(region.h, [&](int row) {
        if (stop) return;
        if (cancelled && row % 16 == 0 && cancelled()) { stop = true; return; }
        const int y = region.y + row;
        std::vector<int> bins(kBins, 0), coarse(kCoarse, 0);
        int total = 0;
        auto add = [&](float v, int d) { const int b = binOf(v); bins[b] += d; coarse[b / 64] += d; total += d; };
        const int x0 = region.x;
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -half[dy + radius]; dx <= half[dy + radius]; ++dx) add(sample(x0 + dx, y + dy), 1);
        for (int x = x0; x < region.x + region.w; ++x) {
            if (x > x0)
                for (int dy = -radius; dy <= radius; ++dy) {
                    const int h = half[dy + radius];
                    add(sample(x - 1 - h, y + dy), -1);
                    add(sample(x + h, y + dy), 1);
                }
            int rank = (total - 1) / 2, c = 0;
            while (rank >= coarse[c]) rank -= coarse[c++];
            int b = c * 64;
            while (rank >= bins[b]) rank -= bins[b++];
            const float own = sample(x, y);
            result.ref(x, y) = binOf(own) == b ? own : valueOf(b);
        }
    });
    if (stop) return false;
    *out = withRegion(selection, width, height, result);
    return true;
}


// ---- selecting by colour ----
// As in GIMP's region by seed and by colour (gimppickable-contiguous-region.cc, GPL-3),
// use the largest channel difference. Keep edge coverage separate from connectivity.

namespace {

// A full match is 1. The selection limits the falloff to its edge after the flood.
float wandMatch(const float *seed, const float *colour, const WandSettings &s) {
    if (!s.painting && (seed[3] == 0 || colour[3] == 0))
        return s.transparent && seed[3] == 0 && colour[3] == 0 ? 1.f : 0.f;
    if (!s.transparent && colour[3] == 0) return 0;
    if (!std::isfinite(seed[3]) || !std::isfinite(colour[3])) return 0;
    float largest = 0;
    if (s.transparent && seed[3] == 0) {
        largest = std::fabs(colour[3]);
    } else {
        for (int c = 0; c < 3; ++c) {
            const float delta = std::fabs(seed[c] - colour[c]);
            if (!std::isfinite(delta)) return 0;
            largest = std::max(largest, delta);
        }
    }
    const float threshold = float(s.tolerance);
    if (largest <= threshold) return 1.f;
    if (!s.antialias || threshold <= 0) return 0.f;
    return std::max(0.f, 1.5f - largest / threshold) * 2.f;
}

// Marks with 2 every pixel joined to (x, y) through pixels marked 1, along rows and columns, and
// across corners with diagonal. Runs are marked as they are queued, so none is queued twice.
void floodFrom(std::vector<uint8_t> &state, int width, int height, int x, int y, bool diagonal) {
    struct Span { int left, right, y; };
    std::vector<Span> stack;
    auto queue = [&](int sx, int sy) {
        uint8_t *row = state.data() + std::size_t(sy) * width;
        int left = sx, right = sx;
        while (left > 0 && row[left - 1] == 1) --left;
        while (right + 1 < width && row[right + 1] == 1) ++right;
        std::memset(row + left, 2, std::size_t(right - left + 1));
        stack.push_back({left, right, sy});
        return right;
    };
    if (state[std::size_t(y) * width + x] != 1) return;
    queue(x, y);
    const int reach = diagonal ? 1 : 0;
    while (!stack.empty()) {
        const Span span = stack.back();
        stack.pop_back();
        for (int dy = -1; dy <= 1; dy += 2) {
            const int yy = span.y + dy;
            if (yy < 0 || yy >= height) continue;
            const uint8_t *row = state.data() + std::size_t(yy) * width;
            for (int xx = std::max(0, span.left - reach); xx <= std::min(width - 1, span.right + reach); ++xx)
                if (row[xx] == 1) xx = queue(xx, yy);
        }
    }
}

// Seed colours, found exactly: a grid of cells as wide as the tolerance, so any match lies in a
// cell next to the query's.
class ColourIndex {
public:
    explicit ColourIndex(double tolerance) : m_tolerance(float(tolerance)), m_cell(tolerance > 0 ? tolerance : 1.0 / 1024) {}
    void add(const float *rgb) {
        const Key key = keyOf(rgb);
        auto &cell = m_cells[key];
        const Colour3 c{plain(rgb[0]), plain(rgb[1]), plain(rgb[2])};
        for (const Colour3 &have : cell)
            if (have == c) return;
        cell.push_back(c);
    }
    bool match(const float *rgb) const {
        const Key key = keyOf(rgb);
        const int reach = m_tolerance > 0 ? 1 : 0;
        for (int dr = -reach; dr <= reach; ++dr)
            for (int dg = -reach; dg <= reach; ++dg)
                for (int db = -reach; db <= reach; ++db) {
                    const auto found = m_cells.find({key[0] + dr, key[1] + dg, key[2] + db});
                    if (found == m_cells.end()) continue;
                    for (const Colour3 &c : found->second)
                        if (std::fabs(c[0] - rgb[0]) <= m_tolerance && std::fabs(c[1] - rgb[1]) <= m_tolerance &&
                            std::fabs(c[2] - rgb[2]) <= m_tolerance)
                            return true;
                }
        return false;
    }
private:
    using Key = std::array<int64_t, 3>;
    using Colour3 = std::array<float, 3>;
    struct Hash {
        std::size_t operator()(const Key &k) const {
            uint64_t h = 1469598103934665603ull;
            for (int64_t v : k) h = (h ^ uint64_t(v)) * 1099511628211ull;
            return std::size_t(h);
        }
    };
    static float plain(float v) { return v == 0 ? 0.f : v; }   // -0 is 0
    Key keyOf(const float *rgb) const {
        Key k;
        for (int c = 0; c < 3; ++c) k[c] = int64_t(std::clamp(std::floor(double(rgb[c]) / m_cell), -1e15, 1e15));
        return k;
    }
    float m_tolerance;
    double m_cell;
    std::unordered_map<Key, std::vector<Colour3>, Hash> m_cells;
};

bool visible(const float *p) {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && std::isfinite(p[3]) && p[3] > 0;
}

}  // namespace

Coverage wandRegion(const RowSource &source, int width, int height, int x, int y, const WandSettings &settings) {
    if (width < 1 || height < 1 || x < 0 || y < 0 || x >= width || y >= height) return {};
    Coverage out(canvasRect(width, height));
    float seed[4];
    {
        std::vector<float> row(std::size_t(width) * 4);
        source(y, row.data());
        std::memcpy(seed, &row[std::size_t(x) * 4], sizeof seed);
    }
    parallelRows(height, [&](int line) {
        std::vector<float> row(std::size_t(width) * 4);
        source(line, row.data());
        float *values = &out.values[std::size_t(line) * width];
        for (int i = 0; i < width; ++i) values[i] = wandMatch(seed, &row[std::size_t(i) * 4], settings);
    });
    const bool softEdge = !settings.painting && settings.antialias && settings.tolerance > 0;
    if (!settings.contiguous && !softEdge) return out;
    // Only full matches connect a wand selection. Paint can flow through
    // fractional matches. For a global selection all matches are already reached.
    std::vector<uint8_t> state(out.values.size());
    const uint8_t match = settings.contiguous ? 1 : 2;
    for (std::size_t i = 0; i < state.size(); ++i)
        if (softEdge ? out.values[i] == 1.f : out.values[i] > 0.f) state[i] = match;
    if (settings.contiguous) floodFrom(state, width, height, x, y, settings.diagonal);
    parallelRows(height, [&](int line) {
        for (int col = 0; col < width; ++col) {
            const std::size_t i = std::size_t(line) * width + col;
            float &v = out.values[i];
            if (state[i] == 2 || v == 0.f) continue;
            if (state[i] == 1) { v = 0.f; continue; }
            // Only a direct neighbour keeps partial coverage. Keep it below
            // the 50% outline so toggling smoothing leaves membership unchanged.
            const bool onEdge = (col > 0 && state[i - 1] == 2) || (col + 1 < width && state[i + 1] == 2) ||
                                (line > 0 && state[i - width] == 2) || (line + 1 < height && state[i + width] == 2);
            v = onEdge ? v * 0.5f : 0.f;
        }
    });
    return out;
}

int extendByColour(const SelectionPtr &selection, const RowSource &source, int width, int height, bool contiguous,
                   double tolerance, bool diagonal, SelectionPtr *out, const Cancelled &cancelled) {
    if (!out || width < 1 || height < 1) return 3;
    try {
        const Rect canvas = canvasRect(width, height);
        const Coverage original = readSelection(selection, canvas);
        std::vector<float> row(std::size_t(width) * 4);
        ColourIndex index(tolerance);
        bool seeded = false;
        for (int y = 0; y < height; ++y) {
            const float *have = &original.values[std::size_t(y) * width];
            bool any = false;
            for (int x = 0; x < width && !any; ++x) any = have[x] >= 0.5f;
            if (!any) continue;
            source(y, row.data());
            for (int x = 0; x < width; ++x)
                if (have[x] >= 0.5f && visible(&row[std::size_t(x) * 4])) {
                    index.add(&row[std::size_t(x) * 4]);
                    seeded = true;
                }
            if (cancelled && cancelled()) return 2;
        }
        if (!seeded) return 1;
        Coverage result(canvas);
        std::atomic<bool> stop{false};
        parallelRows(height, [&](int y) {
            if (stop) return;
            std::vector<float> line(std::size_t(width) * 4);
            source(y, line.data());
            const float *have = &original.values[std::size_t(y) * width];
            float *values = &result.values[std::size_t(y) * width];
            for (int x = 0; x < width; ++x) {
                const float *p = &line[std::size_t(x) * 4];
                values[x] = have[x] > 0 ? have[x] : visible(p) && index.match(p) ? std::clamp(p[3], 0.f, 1.f) : 0.f;
            }
            if (cancelled && cancelled()) stop = true;
        });
        if (stop) return 2;
        if (contiguous) {
            // Matching uses the seeds' colours only, so what joins never widens the match.
            std::vector<uint8_t> state(result.values.size());
            for (std::size_t i = 0; i < state.size(); ++i) state[i] = result.values[i] > 0;
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x)
                    if (original.values[std::size_t(y) * width + x] > 0) floodFrom(state, width, height, x, y, diagonal);
                if (cancelled && (y & 63) == 63 && cancelled()) return 2;
            }
            for (std::size_t i = 0; i < state.size(); ++i)
                if (state[i] != 2) result.values[i] = 0;
        }
        *out = makeSelection(width, height, result);
        return 0;
    } catch (const std::bad_alloc &) {
        return 3;
    }
}

}  // namespace oma::core
