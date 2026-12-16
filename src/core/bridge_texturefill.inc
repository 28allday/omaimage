// AI Fill and Remove: the region around the selection (or a Remove stroke) cut from the
// image as shown, its holes marked, for the interface's fill worker; the worker's result comes
// back, is previewed over what was there, and Apply adds it as one new layer at the top, one step.
// Nothing reaches the image before Apply; a changed image refuses it. Included after bridge_tools.inc.

#include "api/fillprotocol.h"

struct OmaFill {
    const char *title = "AI Fill";
    int document = -1;
    uint64_t changes = 0;
    int x = 0, y = 0, width = 0, height = 0;
    std::vector<float> before, coverage, input, result;   // linear RGBA (coverage one per pixel)
    Rect context;                    // LaMa only, in native document coordinates
    Coverage target;
    std::vector<float> remainder;    // premultiplied detail retained in the preview
    bool afterClear = false;
    std::shared_ptr<const DocumentState> original;
};

namespace bridge {

// Follow only consecutive pixel Clears of this exact selection. A later
// edit, or a change of selection, must never bring old image detail back.
inline void fillSource(OmaFill &fill, Document &document, bool afterClear) {
    if (!afterClear) return;
    const auto &current = document.state();
    const DocumentState *state = &current;
    for (int n = document.undoCount(); n > 0; --n) {
        auto previous = state->beforeClear.lock();
        if (!previous || previous.get() != document.historyAt(n - 1) || previous->selection != current.selection) break;
        fill.original = std::move(previous);
        state = fill.original.get();
    }
    fill.afterClear = fill.original || document.undoCount() == 0;
}

// The RGB along an erased edge normally survives unchanged, and the
// missing alpha tells us how much was cleared. A visible lower layer,
// locked alpha or a repeated Delete can hide that colour. Recover those
// exceptions from history in bounded strips, without copying the photo.
struct FillEdge {
    const OmaFill &fill;
    bool simple = true;
    Rect strip;
    Surface pixels;
    explicit FillEdge(const OmaFill &source) : fill(source) {
        // Only a flat, unlocked image can use its remaining alpha as a
        // shortcut. An exposed layer can have that same alpha by chance.
        if (const auto &state = fill.original)
            simple = state->layers.size() == 1 && !(state->layers.front()->locks & kLockAlpha) &&
                     !state->layers.front()->isGroup && !state->layers.front()->style;
    }

    Colour original(const float *p, float mask, int x, int y) {
        Colour colour{p[0], p[1], p[2], std::clamp(p[3], 0.f, 1.f)};
        if (!fill.afterClear || mask <= 0 || mask >= 1) return colour;
        if (simple && std::abs(colour[3] - (1 - mask)) <= 1e-6f) {
            colour[3] = 1;
        } else if (const auto &state = fill.original) {
            if (strip.empty() || y < strip.y || y >= strip.y + strip.h) {
                const Rect area = fill.target.rect.empty() ? Rect{fill.x, fill.y, fill.width, fill.height} : fill.target.rect;
                strip = {area.x, y, area.w, std::min(64, area.y + area.h - y)};
                pixels = Surface(strip.w, strip.h);
                compositeRegion(*state, strip.x, strip.y, pixels);
            }
            colour = pixels.pixel(x - strip.x, y - strip.y);
            state->encoding->toLinear(colour.data(), 1);
            colour[3] = std::clamp(colour[3], 0.f, 1.f);
        } else {
            colour[3] = std::min(1.f, colour[3] / (1 - mask));
        }
        return colour;
    }

    // Reproduce a single application to the original image using a new,
    // normal layer over the hole. Applying a half-strength patch over a
    // half-cleared pixel directly would leave 25% transparency.
    void restore(float *patch, const float *p, int x, int y) {
        const double m = patch[3];
        const auto before = original(p, patch[3], x, y);
        const double a = std::clamp(p[3], 0.f, 1.f);
        const double keep = (1. - m) * before[3];
        const double opacity = before[3] >= 1 || a >= 1 ? 1 : std::clamp((m + keep - a) / (1. - a), m, 1.);
        for (int c = 0; c < 3; ++c)
            patch[c] = float((patch[c] * m + before[c] * keep - p[c] * a * (1 - opacity)) / opacity);
        patch[3] = float(opacity);
    }
};

#include "bridge_aifill.inc"

constexpr std::size_t kFillMaxPixels = 1024u * 1024u, kFillMaxHoles = 256u * 1024u;

// The region x..x+w, y..y+h and a margin around it, with the coverage to fill there.
inline OmaFill *fillFrom(const std::vector<float> &coverage, int x, int y, int w, int h, int margin, bool afterClear = false) {
    Document *d = doc();
    const DocumentState &st = d->state();
    const int x1 = std::max(0, x - margin), y1 = std::max(0, y - margin);
    const int x2 = std::min(st.width, x + w + margin), y2 = std::min(st.height, y + h + margin);
    const std::size_t count = std::size_t(std::max(0, x2 - x1)) * std::size_t(std::max(0, y2 - y1));
    if (x2 - x1 > 2048 || y2 - y1 > 2048 || count > kFillMaxPixels) {
        refuse("Select a smaller area or reduce the surrounding context. The fill region supports up to one million pixels.");
        return nullptr;
    }
    auto fill = std::make_unique<OmaFill>();
    fillSource(*fill, *d, afterClear);
    fill->document = d->id();
    fill->changes = d->changes();
    fill->x = x1, fill->y = y1, fill->width = x2 - x1, fill->height = y2 - y1;
    fill->before.resize(count * 4);
    fill->coverage.assign(count, 0.f);
    fill->input.resize(count * 4);
    const Surface &composite = d->composite();
    for (int row = 0; row < fill->height; ++row) {
        float *at = fill->before.data() + std::size_t(row) * fill->width * 4;
        composite.read({x1, y1 + row, fill->width, 1}, at);
        st.encoding->toLinear(at, std::size_t(fill->width));
    }
    for (int row = y; row < y + h; ++row)
        for (int col = x; col < x + w; ++col)
            if (row >= y1 && row < y2 && col >= x1 && col < x2)
                fill->coverage[std::size_t(row - y1) * fill->width + (col - x1)] = coverage[std::size_t(row - y) * w + (col - x)];
    std::size_t holes = 0, targets = 0;
    for (std::size_t i = 0; i < count; ++i) {
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(fill->before[i * 4 + c])) return nullptr;
        targets += fill->coverage[i] > 0;
        const bool missing = fill->coverage[i] > 0 || fill->before[i * 4 + 3] <= 0;
        for (int c = 0; c < 3; ++c) fill->input[i * 4 + c] = missing ? 0 : fill->before[i * 4 + c];
        fill->input[i * 4 + 3] = missing ? 0 : 1;
        holes += missing;
    }
    if (!targets || !holes || holes > kFillMaxHoles || count - holes < 16) {
        refuse("Include more surrounding image pixels, or select a smaller area to fill.");
        return nullptr;
    }
    return fill.release();
}

}  // namespace

extern "C" {

void oma_fill_free(OmaFill *fill);
#if BRIDGE_HERE
void oma_fill_free(OmaFill *fill) { delete fill; }
#endif

OmaFill *oma_fill_begin(int margin);
#if BRIDGE_HERE
OmaFill *oma_fill_begin(int margin) {
    Document *d = doc();
    if (!d || d->state().quickMask || margin < 8 || margin > 512 || !d->state().selection) return nullptr;
    const DocumentState &st = d->state();
    const auto *extra = objectMargin(st);
    const Rect box = removalBounds(st, extra);
    if (box.empty() || box.w > 2048 || box.h > 2048 || std::size_t(box.w) * box.h > kFillMaxPixels) return nullptr;
    return fillFrom(removalCoverage(st, box, extra).values, box.x, box.y, box.w, box.h, margin,
                    st.clearedSelection.lock() == st.selection);
}
#endif

OmaFill *oma_ai_fill_begin(int margin);
#if BRIDGE_HERE
OmaFill *oma_ai_fill_begin(int margin) try {
    Document *d = doc();
    if (!d || d->state().quickMask || !d->state().selection || (margin && (margin < 8 || margin > 512))) return nullptr;
    const auto &st = d->state();
    const auto *extra = objectMargin(st);
    const Rect box = removalBounds(st, extra);
    if (!aiFillSize(box.w, box.h)) return nullptr;
    return aiFillFrom(removalCoverage(st, box, extra), margin, st.clearedSelection.lock() == st.selection);
} catch (const std::bad_alloc &) {
    return nullptr;
}
#endif

OmaFill *oma_remove_begin(const double *xy, int points, double diameter, int margin);
OmaFill *oma_ai_remove_begin(const double *xy, int points, double diameter);
#if BRIDGE_HERE
static OmaFill *removeStroke(const double *xy, int points, double diameter, int margin, bool ai) {
    Document *d = doc();
    if (!d || d->state().quickMask || !xy || points < 1 || points > 10000 || !std::isfinite(diameter) || diameter < 1 || diameter > 1000 || margin < 8 ||
        margin > 512)
        return nullptr;
    const DocumentState &st = d->state();
    const int iw = st.width, ih = st.height;
    const double radius = diameter / 2;
    double loX = iw, loY = ih, hiX = 0, hiY = 0;
    std::vector<double> c(std::size_t(points) * 2);
    for (int i = 0; i < points; ++i) {
        if (!std::isfinite(xy[i * 2]) || !std::isfinite(xy[i * 2 + 1])) return nullptr;
        c[i * 2] = std::clamp(xy[i * 2], -diameter, iw + diameter);
        c[i * 2 + 1] = std::clamp(xy[i * 2 + 1], -diameter, ih + diameter);
        loX = std::min(loX, c[i * 2]), hiX = std::max(hiX, c[i * 2]);
        loY = std::min(loY, c[i * 2 + 1]), hiY = std::max(hiY, c[i * 2 + 1]);
    }
    int x0 = std::max(0, int(std::floor(loX - radius - .5))), y0 = std::max(0, int(std::floor(loY - radius - .5)));
    int x1 = std::min(iw, int(std::ceil(hiX + radius + .5))), y1 = std::min(ih, int(std::ceil(hiY + radius + .5)));
    if (st.selection) {
        const Rect box = selectionBounds(st.selection);
        x0 = std::max(x0, box.x), y0 = std::max(y0, box.y), x1 = std::min(x1, box.x + box.w), y1 = std::min(y1, box.y + box.h);
    }
    const int w = x1 - x0, h = y1 - y0;
    if (!aiFillSize(w, h) || (!ai && (w > 2048 || h > 2048 || std::size_t(w) * h > kFillMaxPixels))) return nullptr;
    std::vector<float> coverage(std::size_t(w) * h, 0.f);
    int previous = 0;
    for (int point = 0; point < points; ++point) {
        const double ax = c[previous * 2], ay = c[previous * 2 + 1], bx = c[point * 2], by = c[point * 2 + 1];
        const double dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
        if (point > 0 && point + 1 < points && length2 < std::pow(std::max(1.0, radius * .25), 2)) continue;
        for (int y = std::max(y0, int(std::floor(std::min(ay, by) - radius - .5))); y < std::min(y1, int(std::ceil(std::max(ay, by) + radius + .5))); ++y)
            for (int x = std::max(x0, int(std::floor(std::min(ax, bx) - radius - .5))); x < std::min(x1, int(std::ceil(std::max(ax, bx) + radius + .5))); ++x) {
                const double t = length2 ? std::clamp(((x + .5 - ax) * dx + (y + .5 - ay) * dy) / length2, 0.0, 1.0) : 0;
                const double value = std::clamp(radius + .5 - std::hypot(x + .5 - ax - t * dx, y + .5 - ay - t * dy), 0.0, 1.0);
                float &v = coverage[std::size_t(y - y0) * w + (x - x0)];
                v = std::max(v, float(value));
            }
        previous = point;
    }
    if (st.selection) {
        const Coverage sel = readSelection(st.selection, {x0, y0, w, h});
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) coverage[std::size_t(y) * w + x] *= sel.at(x0 + x, y0 + y);
    }
    if (ai) {
        Coverage target;
        target.rect = {x0, y0, w, h};
        target.values = std::move(coverage);
        return aiFillFrom(std::move(target), 0);
    }
    OmaFill *fill = fillFrom(coverage, x0, y0, w, h, margin);
    if (fill) fill->title = "Remove";
    return fill;
}
OmaFill *oma_remove_begin(const double *xy, int points, double diameter, int margin) {
    return removeStroke(xy, points, diameter, margin, false);
}
OmaFill *oma_ai_remove_begin(const double *xy, int points, double diameter) try {
    return removeStroke(xy, points, diameter, 64, true);
} catch (const std::bad_alloc &) {
    return nullptr;
}
#endif

const float *oma_fill_input(const OmaFill *fill, int *width, int *height);
#if BRIDGE_HERE
const float *oma_fill_input(const OmaFill *fill, int *width, int *height) {
    if (!fill || !width || !height) return nullptr;
    *width = fill->width;
    *height = fill->height;
    return fill->input.data();
}
#endif

int oma_fill_receive(OmaFill *fill, const float *pixels, size_t count);
#if BRIDGE_HERE
int oma_fill_receive(OmaFill *fill, const float *pixels, size_t count) {
    if (!fill || !pixels || count != std::size_t(fill->width) * fill->height * 4) return 1;
    for (std::size_t i = 0; i < count; ++i)
        if (!std::isfinite(pixels[i])) return 1;
    for (std::size_t i = 0; i < count / 4; ++i)
        if (pixels[i * 4 + 3] < .999f || pixels[i * 4 + 3] > 1.001f) return 1;
    fill->result.assign(pixels, pixels + count);
    return 0;
}
#endif

float *oma_fill_preview(const OmaFill *fill, int after, int maxSize, int *width, int *height);
#if BRIDGE_HERE
float *oma_fill_preview(const OmaFill *fill, int after, int maxSize, int *width, int *height) {
    if (!fill || !width || !height || maxSize < 1 || maxSize > 2048 || (after && fill->result.empty())) return nullptr;
    const std::size_t count = std::size_t(fill->width) * fill->height;
    std::vector<float> pixels = fill->before;
    FillEdge edge(*fill);
    if (after)
        for (std::size_t i = 0; i < count; ++i) {
            const float mask = std::clamp(fill->coverage[i], 0.f, 1.f);
            if (mask <= 0) continue;
            const bool ai = !fill->remainder.empty();
            const auto before = ai ? Colour{} : edge.original(&fill->before[i * 4], mask,
                fill->x + int(i % fill->width), fill->y + int(i / fill->width));
            const double m = mask;
            const double remaining = ai ? fill->remainder[i * 4 + 3] : (1 - m) * before[3];
            const double a = m + remaining;
            for (int c = 0; c < 3; ++c) {
                const double left = ai ? fill->remainder[i * 4 + c] : before[c] * remaining;
                pixels[i * 4 + c] = float(a > 0 ? (fill->result[i * 4 + c] * m + left) / a : 0);
            }
            pixels[i * 4 + 3] = float(a);
        }
    const double scale = std::min(1.0, double(maxSize) / std::max(fill->width, fill->height));
    *width = std::max(1, int(std::floor(fill->width * scale)));
    *height = std::max(1, int(std::floor(fill->height * scale)));
    auto *out = static_cast<float *>(std::malloc(sizeof(float) * std::size_t(*width) * std::size_t(*height) * 4));
    if (!out) return nullptr;
    for (int y = 0; y < *height; ++y)
        for (int x = 0; x < *width; ++x) {
            const std::size_t at = std::size_t(std::min(fill->height - 1, int(y / scale))) * fill->width + std::size_t(std::min(fill->width - 1, int(x / scale)));
            std::copy_n(&pixels[at * 4], 4, out + (std::size_t(y) * std::size_t(*width) + std::size_t(x)) * 4);
        }
    return out;
}
#endif

int oma_fill_apply(OmaFill *fill);
#if BRIDGE_HERE
int oma_fill_apply(OmaFill *fill) {
    Document *d = doc();
    if (!fill || fill->result.empty() || !d || d->id() != fill->document || d->changes() != fill->changes) return 1;
    const DocumentState &st = d->state();
    auto layer = std::make_shared<Layer>();
    layer->id = engine().nextItemId++;
    layer->name = fill->title;
    const bool ai = !fill->target.rect.empty();
    const Rect box = ai ? fill->target.rect : Rect{fill->x, fill->y, fill->width, fill->height};
    layer->x = box.x;
    layer->y = box.y;
    layer->pixels = Surface(box.w, box.h);
    std::vector<float> row(std::size_t(box.w) * 4);
    FillEdge edge(*fill);
    std::vector<float> surviving;
    if (ai && fill->afterClear) surviving.resize(row.size());
    for (int y = 0; y < box.h; ++y) {
        if (ai) aiFillRow(*fill, y, row.data());
        else for (int x = 0; x < fill->width; ++x) {
            const std::size_t i = std::size_t(y) * fill->width + x;
            float *p = &row[std::size_t(x) * 4];
            const bool on = fill->coverage[i] > 0;
            for (int c = 0; c < 3; ++c) p[c] = on ? fill->result[i * 4 + c] : 0.f;
            p[3] = on ? std::clamp(fill->coverage[i], 0.f, 1.f) : 0.f;
        }
        if (fill->afterClear) {
            // The revision check above guarantees the preview's source.
            // Keep the native edge even for a downsampled LaMa crop.
            const float *source = nullptr;
            for (int x = 0; x < box.w; ++x) {
                auto *p = row.data() + 4 * x;
                if (p[3] <= 0 || p[3] >= 1) continue;
                if (!source) {
                    if (ai) {
                        d->composite().read({box.x, box.y + y, box.w, 1}, surviving.data());
                        st.encoding->toLinear(surviving.data(), std::size_t(box.w));
                        source = surviving.data();
                    } else source = fill->before.data() + std::size_t(y) * box.w * 4;
                }
                edge.restore(p, source + 4 * x, box.x + x, box.y + y);
            }
        }
        st.encoding->fromLinear(row.data(), std::size_t(box.w));
        layer->pixels.write({0, y, box.w, 1}, row.data());
    }
    DocumentState next = st;
    next.clearedSelection.reset();
    next.beforeClear.reset();
    const int id = layer->id;
    insertLayer(next, std::move(layer), -1, 0);
    next.selected = {id};
    d->commit(fill->title, std::move(next));
    notify();
    return 0;
}
#endif

}  // extern "C"
