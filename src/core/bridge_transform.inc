// Free Transform and its family on the tool stack: Free Transform, Scale, Rotate, Perspective and
// Handle Transform. Included by bridge_core.cpp after bridge_image.inc.
//
// A transform is pending from the first press (or Transform Selection) until Enter applies it or
// Esc drops it. Its grid is the target's bounds; the person drags the grid's corners, sides or
// inside, or turns it from outside, and the result is one projective map from the image before to
// the image after (transform.h). While it is pending the document shows the result, drawn quickly,
// inside an open action. A display that can cache a simple raster draws its preview instead:
// the original is hidden until Apply or Cancel. Esc takes the action back exactly, and Enter draws the result once more
// with the chosen interpolation and makes it one undo step. A selection's outline as the target
// (Transform Selection) previews on the overlay only.
//
// The modifiers are the reference editor’s, as the canvas sends them (Ctrl as Control, Alt as Alt):
//   - a corner scales, proportionally when "Keep proportions" is on (Shift swaps that); a side
//     scales its own direction; Alt scales about the centre;
//   - Ctrl moves a corner alone (distort), Ctrl+Alt moves the opposite corner the other way,
//     Ctrl+Shift slides a corner or a side along its edge (skew), Ctrl+Alt+Shift moves a corner
//     and its neighbour apart (perspective);
//   - inside moves (Shift keeps it straight); outside turns about the centre (Shift: 15° steps);
//   - arrow keys nudge the grid, Enter applies, Esc cancels.
// Scale has only the scaling, Rotate only the turn, Perspective the paired corners; Handle
// Transform places up to four handles (one moves, two scale and turn, three shear, four take
// perspective) and a handle dragged transforms (Shift moves the handle alone).
//
// What follows the map: pixels, linked masks, a Smart Object's shared filter mask when it is the
// paint target, the selected pixels alone when there is a
// selection (the hole stays, and the selection goes with them), a Smart Object's placement (drawn
// again from its source, and its filters after it), type (as type, which takes no distortion or
// perspective), and a group's contents.

#include "transform.h"
#include "transformpreview.h"

namespace bridge {

namespace xf = oma::core::transform;

inline bool isTransformTool(int tool) {
    return tool == OMA_TOOL_TRANSFORM || tool == OMA_TOOL_SCALE || tool == OMA_TOOL_ROTATE || tool == OMA_TOOL_PERSPECTIVE ||
           tool == OMA_TOOL_HANDLE;
}

inline bool g_keepRatio = true;   // the preference: corners scale proportionally unless Shift is held
inline OmaCoreTransformPreviewFunc g_transformPreview = nullptr;
inline void *g_transformPreviewData = nullptr;

struct TransformSession {
    bool active = false;
    int tool = -1;
    int documentId = -1;
    bool selection = false;          // the selection's outline is the target
    bool floating = false;           // the selected pixels of the layers, with the selection
    bool affineOnly = false;         // type among the targets: no distortion or perspective
    bool displayPreview = false;    // the display draws the unchanged source through the quad
    std::vector<int> ids;            // the layers transformed
    int maskOf = -1;                 // a Smart Object whose shared filter mask is the target
    Rect source;                     // the grid's rect before, image coordinates
    double quad[8] = {};             // the grid now: top left, top right, bottom left, bottom right
    std::vector<double> from, to;    // Handle Transform: handles before and now (x, y pairs)
    std::shared_ptr<const DocumentState> before;
    // The source state never changes during a gesture. Keep its raster sampling
    // inputs within a fraction of the tile budget; larger inputs use the normal
    // temporary source. These buffers disappear on Apply, Cancel or document change.
    mutable std::map<int, std::shared_ptr<const xf::PreparedSource>> sources;
    mutable std::size_t sourceBytes = 0;
    std::string name;                // the undo step
    // A drag on the grid.
    enum Grab { None, Move, Corner, Side, Turn, Handle, HandleAlone } grab = None;
    int index = -1;
    double startQuad[8] = {};
    std::vector<double> startTo;
    double pressX = 0, pressY = 0, x = 0, y = 0;
};

inline TransformSession &transformSession() {
    static TransformSession instance;
    return instance;
}

inline void releaseTransformPreview(TransformSession &t) {
    if (!t.displayPreview) return;
    t.displayPreview = false;
    if (g_transformPreview) g_transformPreview(nullptr, g_transformPreviewData);
}

inline Document *documentWithId(int id) {
    for (auto &d : engine().documents)
        if (d && d->id() == id) return d.get();
    return nullptr;
}

inline bool transformActive() {
    TransformSession &t = transformSession();
    if (!t.active) return false;
    // It belongs to its document: another one coming forward, or this one closing, drops it.
    Document *d = doc();
    if (!d || d->id() != t.documentId) {
        releaseTransformPreview(t);
        if (Document *own = documentWithId(t.documentId); own && !t.selection && own->inAction()) own->endAction(true);
        t = TransformSession{};
        return false;
    }
    return true;
}

inline bool transformPreviewFloating() {
    return transformActive() && transformSession().displayPreview && transformSession().floating;
}

inline bool updateTransformPreview(const TransformSession &t) {
    if (!g_transformPreview || option("clip") != 0) return false;
    OmaCoreTransformPreview p{t.documentId, t.ids.front(), t.source.x, t.source.y, t.source.w, t.source.h, t.floating, {}};
    std::copy(t.quad, t.quad + 8, p.quad);
    return g_transformPreview(&p, g_transformPreviewData) != 0;
}

// A single ordinary raster can be shown independently of the document's
// compositing. Other layers, masks, blend settings and editable effects still
// use transformState, so their preview keeps its relationship to the backdrop.
inline bool canPreviewTransform(const TransformSession &t, const Document &d) {
    const DocumentState &st = d.state();
    if (!g_transformPreview || t.selection || t.maskOf >= 0 || t.ids.size() != 1 ||
        st.layers.size() != 1 || d.hiddenComponents || option("clip") != 0) return false;
    for (const auto &channel : st.channels) if (channel->visible) return false;
    const Layer &l = *st.layers.front();
    return l.id == t.ids.front() && l.visible && !l.isGroup && !l.derived && !l.isAdjustment && !l.adjustment &&
        !l.text && !l.smart && !l.mask && !l.secondMask && !l.maskShown && !l.style && !l.effects &&
        !l.clipped && !l.knockout && !l.restrictedChannels && l.blendRanges.empty() &&
        l.blend == Blend::Normal && l.fill == 1 && l.opacity == 1 &&
        !hasBlock(l, {"SoCo", "GdFl", "PtFl"});
}

inline const char *transformName(int tool, bool selection) {
    if (selection) return "Transform Selection";
    switch (tool) {
    case OMA_TOOL_SCALE: return "Scale";
    case OMA_TOOL_ROTATE: return "Rotate";
    case OMA_TOOL_PERSPECTIVE: return "Perspective";
    case OMA_TOOL_HANDLE: return "Handle Transform";
    default: return "Free Transform";
    }
}

inline bool hasType(const Layer &l) {
    if (l.text) return true;
    for (const auto &child : l.children)
        if (hasType(*child)) return true;
    return false;
}

// The map the grid (or the handles) gives now: from the image before to the image after.
inline bool currentMap(const TransformSession &t, xf::Projective *map) {
    if (t.tool == OMA_TOOL_HANDLE && !t.from.empty()) {
        const int n = int(t.from.size() / 2);
        const double *f = t.from.data(), *g = t.to.data();
        xf::Projective m;
        if (n == 1) {
            m = xf::Projective::translation(g[0] - f[0], g[1] - f[1]);
        } else if (n == 2) {
            // z' = a z + b, in complex numbers: a turn and a scale.
            const double fx = f[2] - f[0], fy = f[3] - f[1], gx = g[2] - g[0], gy = g[3] - g[1];
            const double d = fx * fx + fy * fy;
            if (d < 1e-12) return false;
            const double ar = (gx * fx + gy * fy) / d, ai = (gy * fx - gx * fy) / d;
            m.m[0] = ar, m.m[1] = -ai, m.m[3] = ai, m.m[4] = ar;
            m.m[2] = g[0] - (ar * f[0] - ai * f[1]);
            m.m[5] = g[1] - (ai * f[0] + ar * f[1]);
        } else if (n == 3) {
            // The parallelogram the three points span, onto theirs.
            const double a[8] = {f[0], f[1], f[2], f[3], f[4], f[5], f[2] + f[4] - f[0], f[3] + f[5] - f[1]};
            const double b[8] = {g[0], g[1], g[2], g[3], g[4], g[5], g[2] + g[4] - g[0], g[3] + g[5] - g[1]};
            if (!xf::Projective::fromPoints(a, b, &m)) return false;
        } else if (!xf::Projective::fromPoints(f, g, &m)) {
            return false;
        }
        *map = m;
        return true;
    }
    double s[8];
    xf::rectQuad(t.source, s);
    return xf::Projective::fromPoints(s, t.quad, map);
}

// ---- applying the map to the document ----

struct TransformTiming {
    using Clock = std::chrono::steady_clock;
    bool enabled = std::getenv("OMA_TRACE_TRANSFORM") != nullptr;
    bool preview, complete = false;
    Clock::time_point started = enabled ? Clock::now() : Clock::time_point{};
    double boundsMs = 0, readMs = 0, warpMs = 0, writeMs = 0;
    uint64_t pixels = 0;
    int cacheHits = 0, cacheMisses = 0;
    explicit TransformTiming(bool p) : preview(p) {}
    Clock::time_point now() const { return enabled ? Clock::now() : Clock::time_point{}; }
    void add(double &ms, Clock::time_point from) const {
        if (enabled) ms += std::chrono::duration<double, std::milli>(Clock::now() - from).count();
    }
    ~TransformTiming() {
        if (!enabled) return;
        double total = 0; add(total, started);
        std::fprintf(stderr, "transform-core: preview=%d complete=%d pixels=%llu cache_hits=%d cache_misses=%d bounds_ms=%.3f read_ms=%.3f warp_ms=%.3f write_ms=%.3f total_ms=%.3f\n",
                     int(preview), int(complete), static_cast<unsigned long long>(pixels), cacheHits, cacheMisses, boundsMs, readMs, warpMs, writeMs, total);
    }
};

struct TransformJob {
    xf::Projective map;
    int method = rs::Bicubic;
    int clip = 0;
    const DocumentState *before = nullptr;
    SelectionPtr selection;          // floating: the selected pixels move
    std::string why;                 // a refusal's reason
    TransformTiming *timing = nullptr;
    const TransformSession *session = nullptr;
    std::size_t sourceLimit = 0;
};

inline rs::Plane straightPlane(const std::vector<float> &values, const Rect &r) {
    rs::Plane p(r.x, r.y, r.w, r.h, 4);
    if (values.size() == p.v.size()) p.v = values;
    return p;
}

// A raster mask through the map: its own rect's image, the rest its outside value.
inline MaskPtr transformMask(const MaskPtr &m, const TransformJob &job) {
    if (!m || m->derived || !(m->linked || m->fromVector) || m->pixels.width() <= 0) return m;
    const Rect r{m->x, m->y, m->pixels.width(), m->pixels.height()};
    const Rect target = xf::targetRect(job.map, r, 0);
    rs::Plane out;
    if (target.empty() || !xf::warp(greyOf(m->pixels, m->x, m->y), m->outside, job.map, job.method, target, &out)) return nullptr;
    auto copy = std::make_shared<LayerMask>(*m);
    copy->pixels = greySurface(out, true);
    copy->x = target.x;
    copy->y = target.y;
    return copy;
}

// Straight RGBA over straight RGBA, both over the same rect.
inline void over(const rs::Plane &top, rs::Plane &bottom) {
    for (int row = 0; row < top.h; ++row) {
        const int y = top.y + row - bottom.y;
        if (y < 0 || y >= bottom.h) continue;
        for (int col = 0; col < top.w; ++col) {
            const int x = top.x + col - bottom.x;
            if (x < 0 || x >= bottom.w) continue;
            const float *t = top.row(row) + std::size_t(col) * 4;
            float *b = bottom.row(y) + std::size_t(x) * 4;
            const float ta = t[3], ba = b[3] * (1 - ta), a = ta + ba;
            for (int k = 0; k < 3; ++k) b[k] = a > 1e-7f ? (t[k] * ta + b[k] * ba) / a : 0.f;
            b[3] = a;
        }
    }
}

inline bool drawPlacement(const SmartPlacement &placement, const DocumentState &state, Surface *pixels, int *x, int *y) {
    if (placement.warped && !placement.drawableWarp()) return false;
    std::shared_ptr<const SmartSource> source;
    if (state.smartSources)
        for (const auto &s : *state.smartSources)
            if (s && s->id == placement.sourceId) source = s;
    std::string error;
    const auto decoded = source ? smart::decode(*source, &error) : nullptr;
    return decoded && smart::render(*decoded, placement, *state.encoding, state.compositeLevels, pixels, x, y);
}

bool transformLayer(Layer &l, TransformJob &job);

// A Smart Object: its placement through the map, drawn again from its source; its filters'
// unfiltered render and linked mask with it (they are drawn again afterwards).
inline bool transformSmart(Layer &l, TransformJob &job) {
    auto placement = std::make_shared<SmartPlacement>(smart::projected(*l.smart, job.map.m));
    Surface pixels;
    int x = 0, y = 0;
    const bool drawn = drawPlacement(*placement, *job.before, &pixels, &x, &y);
    if (placement->filters) {
        auto stack = std::make_shared<SmartFilterStack>(*placement->filters);
        if (drawn) {
            std::vector<float> values(std::size_t(pixels.width()) * pixels.height() * 4);
            if (!values.empty()) pixels.read({0, 0, pixels.width(), pixels.height()}, values.data());
            stack->unfiltered = std::make_shared<const std::vector<float>>(std::move(values));
            stack->unfilteredRect = {x, y, pixels.width(), pixels.height()};
        } else if (stack->unfiltered) {
            const Rect r = stack->unfilteredRect, target = xf::targetRect(job.map, r, 0);
            rs::Plane out;
            if (target.empty() || !xf::warp(straightPlane(*stack->unfiltered, r), 0, job.map, job.method, target, &out)) return false;
            stack->unfiltered = std::make_shared<const std::vector<float>>(std::move(out.v));
            stack->unfilteredRect = target;
        }
        if (stack->mask && smartfilters::maskLinked(*stack)) {
            const Rect r = stack->maskRect, target = xf::targetRect(job.map, r, 0);
            rs::Plane grey(r.x, r.y, r.w, r.h, 1), out;
            if (stack->mask->size() == grey.v.size()) grey.v = *stack->mask;
            const float outside = smartfilters::maskExtendsWhite(*stack) ? 1.f : 0.f;
            if (target.empty() || !xf::warp(grey, outside, job.map, job.method, target, &out)) return false;
            stack->mask = std::make_shared<const std::vector<float>>(std::move(out.v));
            stack->maskRect = target;
        }
        stack->cacheEdited = true;
        placement->filters = std::move(stack);
    }
    l.smart = std::move(placement);
    if (drawn) {
        l.pixels = std::move(pixels);
        l.x = x;
        l.y = y;
    } else if (l.pixels.width() > 0) {
        // A source this engine cannot draw keeps its pixels, through the same map.
        const Rect target = xf::targetRect(job.map, l.bounds(), 0);
        rs::Plane out;
        if (target.empty() || !xf::warp(planeOf(l.pixels, l.x, l.y), 0, job.map, job.method, target, &out)) return false;
        l.pixels = surfaceOf(out);
        l.x = out.x;
        l.y = out.y;
    }
    l.effectShape.reset();
    return true;
}

inline bool transformLayer(Layer &l, TransformJob &job) {
    if (l.derived) return true;
    for (auto &child : l.children) {
        if (child->derived) continue;
        auto copy = std::make_shared<Layer>(*child);
        if (!transformLayer(*copy, job)) return false;
        child = std::move(copy);
    }
    // The selected pixels alone: lifted out, moved, laid back over what stays.
    const bool floating = job.selection && !l.isGroup && !l.text && !l.smart && l.pixels.width() > 0;
    if (!floating) {
        for (MaskPtr *slot : {&l.mask, &l.secondMask}) {
            if (!*slot || (*slot)->derived) continue;
            MaskPtr moved = transformMask(*slot, job);
            if (!moved) return false;
            *slot = std::move(moved);
        }
    }
    if (l.text) {
        if (!job.map.affine()) {
            job.why = "Type can't be distorted or put in perspective.";
            return false;
        }
        double a[6];
        job.map.affine6(a);
        if (!transformTextLayer(l, a, job.before->xResolution, job.before->yResolution)) {
            job.why = "The type could not be drawn at its new size.";
            return false;
        }
        return true;
    }
    if (l.smart) return transformSmart(l, job);
    // A fill layer fills wherever it shows: its masks move, its fill does not.
    if (l.isGroup || l.pixels.width() <= 0 || hasBlock(l, {"SoCo", "GdFl", "PtFl"})) return true;
    rs::Plane out;
    if (floating) {
        rs::Plane source = planeOf(l.pixels, l.x, l.y);
        const Coverage cover = readSelection(job.selection, l.bounds());
        rs::Plane stays = source;
        for (int row = 0; row < source.h; ++row)
            for (int col = 0; col < source.w; ++col) {
                const float c = cover.at(source.x + col, source.y + row);
                source.row(row)[std::size_t(col) * 4 + 3] *= c;
                stays.row(row)[std::size_t(col) * 4 + 3] *= 1 - c;
            }
        const Rect target = xf::targetRect(job.map, source.rect(), 0);
        rs::Plane moved;
        if (target.empty() || !xf::warp(source, 0, job.map, job.method, target, &moved)) return false;
        const Rect all = stays.rect().united(target);
        out = rs::Plane(all.x, all.y, all.w, all.h, 4);
        over(stays, out);
        over(moved, out);
    } else {
        // Only the paint moves: a layer's clear surroundings are not part of it.
        auto &sources = job.session->sources;
        const xf::PreparedSource *source = nullptr;
        std::unique_ptr<xf::PreparedSource> temporary;
        if (const auto it = sources.find(l.id); it != sources.end()) {
            source = it->second.get();
            ++job.timing->cacheHits;
        } else {
            ++job.timing->cacheMisses;
            auto tick = job.timing->now();
            const Rect paint = paintBounds(l);
            job.timing->add(job.timing->boundsMs, tick);
            if (paint.empty()) return true;
            tick = job.timing->now();
            rs::Plane painted(paint.x, paint.y, paint.w, paint.h, 4);
            l.pixels.read({paint.x - l.x, paint.y - l.y, paint.w, paint.h}, painted.v.data());
            const std::size_t bytes = painted.v.size() * sizeof(float);
            if (bytes <= job.sourceLimit - job.session->sourceBytes) {
                source = sources.emplace(l.id, std::make_shared<const xf::PreparedSource>(std::move(painted))).first->second.get();
                job.session->sourceBytes += bytes;
            } else {
                temporary = std::make_unique<xf::PreparedSource>(std::move(painted));
                source = temporary.get();
            }
            job.timing->add(job.timing->readMs, tick);
        }
        const auto tick = job.timing->now();
        const Rect target = job.clip == 1 ? l.bounds() : xf::targetRect(job.map, source->rect(), job.clip);
        if (target.empty() || !xf::warpToSurface(*source, job.map, job.method, target, &l.pixels)) return false;
        l.x = target.x;
        l.y = target.y;
        l.effectShape.reset();
        job.timing->add(job.timing->warpMs, tick);
        job.timing->pixels += uint64_t(target.w) * target.h;
        return true;
    }
    const auto written = job.timing->now();
    l.pixels = surfaceOf(out);
    l.x = out.x;
    l.y = out.y;
    l.effectShape.reset();
    job.timing->add(job.timing->writeMs, written);
    return true;
}

// The Smart Objects under id drawn again with their filters, where they now are.
inline bool restackAll(DocumentState &state, int id, std::string *why) {
    std::vector<int> ids;
    std::function<void(const Layer &)> walk = [&](const Layer &l) {
        if (l.smart && l.smart->filters) ids.push_back(l.id);
        for (const auto &child : l.children) walk(*child);
    };
    if (const Layer *l = findLayer(state, id)) walk(*l);
    for (int smartId : ids) {
        const SmartFilterStackPtr stack = findLayer(state, smartId)->smart->filters;
        if (drawable(*stack) && restack(state, smartId, stack, nullptr)) continue;
        *why = "This Smart Object's filters cannot be drawn here, so it cannot be transformed.";
        return false;
    }
    return true;
}

// A Smart Object's shared filter mask through the map (its selected part alone, laid over the
// rest, when floating), and the filters mixed through it again.
inline bool transformFilterMask(DocumentState &next, int id, TransformJob &job) {
    const LayerMask m = filterMaskProxy(next, id);
    const rs::Plane grey = greyOf(m.pixels, m.x, m.y);
    rs::Plane out;
    if (job.selection) {
        // What is lifted (its value times its coverage) and how much of it, moved together; the
        // place it leaves takes the mask's outside value.
        const Coverage cover = readSelection(job.selection, grey.rect());
        rs::Plane lifted(grey.x, grey.y, grey.w, grey.h, 1), amount(grey.x, grey.y, grey.w, grey.h, 1), base = grey;
        for (int row = 0; row < grey.h; ++row)
            for (int col = 0; col < grey.w; ++col) {
                const float c = cover.at(grey.x + col, grey.y + row), v = grey.row(row)[col];
                lifted.row(row)[col] = v * c;
                amount.row(row)[col] = c;
                base.row(row)[col] = v * (1 - c) + m.outside * c;
            }
        const Rect target = xf::targetRect(job.map, grey.rect(), 0);
        rs::Plane movedValue, movedAmount;
        if (target.empty() || !xf::warp(lifted, 0, job.map, job.method, target, &movedValue) ||
            !xf::warp(amount, 0, job.map, job.method, target, &movedAmount))
            return false;
        const Rect all = grey.rect().united(target);
        out = rs::Plane(all.x, all.y, all.w, all.h, 1, m.outside);
        for (int row = 0; row < grey.h; ++row)
            std::copy_n(base.row(row), grey.w, out.row(grey.y - all.y + row) + (grey.x - all.x));
        for (int row = 0; row < target.h; ++row)
            for (int col = 0; col < target.w; ++col) {
                float &v = out.row(target.y - all.y + row)[target.x - all.x + col];
                v = movedValue.row(row)[col] + v * (1 - movedAmount.row(row)[col]);
            }
    } else {
        const Rect target = xf::targetRect(job.map, grey.rect(), 0);
        if (target.empty() || !xf::warp(grey, m.outside, job.map, job.method, target, &out)) return false;
    }
    LayerMask moved = m;
    moved.pixels = greySurface(out, true);
    moved.x = out.x;
    moved.y = out.y;
    return putFilterMask(next, id, moved, &job.why);
}

// The pending transform made on the state it started from. preview: drawn quickly.
inline bool transformState(const TransformSession &t, bool preview, DocumentState *out, std::string *why) {
    TransformTiming timing(preview);
    TransformJob job;
    job.timing = &timing;
    job.session = &t;
    job.sourceLimit = std::min<std::size_t>(128 * 1024 * 1024, tileBudget() / 4);
    if (t.sourceBytes > job.sourceLimit) {
        t.sources.clear();
        t.sourceBytes = 0;
    }
    if (!currentMap(t, &job.map)) return false;
    job.before = t.before.get();
    job.clip = int(std::lround(option("clip")));
    job.method = std::clamp(int(std::lround(option("interpolation"))), 0, 4);
    // A preview of a large target draws the nearest pixel: it follows the pointer.
    if (preview) job.method = uint64_t(t.source.w) * t.source.h > 4000000 ? rs::Nearest : rs::Bilinear;
    DocumentState next = *t.before;
    if (t.floating) job.selection = t.before->selection;
    if (t.maskOf >= 0 && !transformFilterMask(next, t.maskOf, job)) {
        if (why) *why = job.why.empty() ? "The filter mask could not be transformed." : job.why;
        return false;
    }
    for (int id : t.maskOf >= 0 ? std::vector<int>{} : t.ids) {
        bool ok = true;
        editLayer(next, id, [&](Layer &l) { ok = transformLayer(l, job); });
        if (!ok || !restackAll(next, id, &job.why)) {
            if (why) *why = job.why.empty() ? "The layer could not be transformed." : job.why;
            return false;
        }
    }
    // The selection goes with the pixels it selected.
    if (t.floating && next.selection) {
        rs::Plane moved;
        if (!xf::warp(greyOf(*next.selection, 0, 0), 0, job.map, job.method, {0, 0, next.width, next.height}, &moved)) return false;
        next.selection = std::make_shared<Surface>(greySurface(moved, false));
    }
    *out = std::move(next);
    timing.complete = true;
    return true;
}

// The document shows the pending transform (layers; a selection only shows on the overlay).
inline void showTransform() {
    TransformSession &t = transformSession();
    if (t.selection) {
        repaintOverlay();
        return;
    }
    Document *d = doc();
    if (t.displayPreview) {
        if (updateTransformPreview(t)) {
            notify();   // layer geometry/status changes, without invalidating the composite
            repaintOverlay();
            return;
        }
        releaseTransformPreview(t);
        d->restoreQuietly(t.before);
        notify();
    }
    DocumentState next;
    // A preview that cannot be drawn leaves the last one: Enter says why.
    if (transformState(t, true, &next, nullptr)) {
        d->commit(t.name, std::move(next));
        notify();
    }
    repaintOverlay();
}

void endTransform(bool apply);

// Starts a transform of the selected layers, or of the selection's outline.
inline bool beginTransform(int tool, bool selection) {
    Document *d = doc();
    if (!d || strokeActive()) return false;
    const DocumentState &st = d->state();
    TransformSession t;
    t.tool = tool;
    t.documentId = d->id();
    t.selection = selection;
    if (selection) {
        if (!st.selection) return false;
        t.source = selectionBounds(st.selection).intersected({0, 0, st.width, st.height});
    } else {
        for (int id : selectedRoots(st)) {
            const Layer *l = findLayer(st, id);
            if (!l || l->derived) continue;
            if (inheritedLocks(st, id) & (kLockPosition | kLockPixels | kLockAll)) {
                refuse("The layer is locked.");
                return false;
            }
            // The shared filter mask armed as the target: it is what moves.
            if (filterMaskTargeted(st, id)) {
                const LayerMask m = filterMaskProxy(st, id);
                if (m.pixels.width() <= 0) {
                    refuse("The filter mask is white everywhere: there is nothing to transform.");
                    return false;
                }
                t.ids = {id};
                t.maskOf = id;
                t.source = {m.x, m.y, m.pixels.width(), m.pixels.height()};
                break;
            }
            t.ids.push_back(id);
            t.source = t.source.united(paintBounds(*l));
            t.affineOnly = t.affineOnly || hasType(*l);
        }
        if (t.ids.empty()) return false;
        // With a selection, the selected pixels of plain layers (or of the mask) move.
        if (st.selection && t.maskOf >= 0) {
            t.floating = true;
            t.source = t.source.intersected(selectionBounds(st.selection));
        } else if (st.selection) {
            bool plain = true;
            for (int id : t.ids)
                if (const Layer *l = findLayer(st, id); !l || l->isGroup || l->text || l->smart) plain = false;
            if (plain) {
                t.floating = true;
                t.source = t.source.intersected(selectionBounds(st.selection));
            }
        }
    }
    if (t.source.empty()) {
        refuse(selection ? "The selection is empty." : "The layer is empty: there is nothing to transform.");
        return false;
    }
    xf::rectQuad(t.source, t.quad);
    t.name = transformName(tool, selection);
    t.before = d->snapshot();
    if (!selection) d->beginAction(t.name);
    t.active = true;
    transformSession() = std::move(t);
    TransformSession &pending = transformSession();
    if (canPreviewTransform(pending, *d) && updateTransformPreview(pending)) {
        pending.displayPreview = true;
        DocumentState backdrop = *pending.before;
        editLayer(backdrop, pending.ids.front(), [&](Layer &l) {
            if (!pending.floating) { l.visible = false; return; }
            // Cut the selected alpha once. The display moves the lifted pixels;
            // Apply still constructs both halves afresh from the original state.
            const Rect &r = pending.source;
            constexpr int rows = 256;
            std::vector<float> band(std::size_t(r.w) * std::min(rows, r.h) * 4);
            for (int y = 0; y < r.h; y += rows) {
                const Rect area{r.x, r.y + y, r.w, std::min(rows, r.h - y)};
                const Rect local{area.x - l.x, area.y - l.y, area.w, area.h};
                const Coverage selected = readSelection(pending.before->selection, area);
                l.pixels.read(local, band.data());
                for (int row = 0; row < area.h; ++row) for (int col = 0; col < area.w; ++col)
                    band[(std::size_t(row) * area.w + col) * 4 + 3] *= 1 - selected.at(area.x + col, area.y + row);
                l.pixels.write(local, band.data());
            }
        });
        d->replaceQuietly(std::move(backdrop));
        notify(false);
    }
    repaintOverlay();
    return true;
}

inline void endTransform(bool apply) {
    if (!transformActive()) return;
    TransformSession &t = transformSession();
    Document *d = doc();
    if (t.selection) {
        if (apply) {
            xf::Projective map;
            rs::Plane moved;
            const DocumentState &st = d->state();
            if (currentMap(t, &map) && st.selection &&
                xf::warp(greyOf(*st.selection, 0, 0), 0, map, std::clamp(int(std::lround(option("interpolation"))), 0, 4), {0, 0, st.width, st.height}, &moved)) {
                DocumentState next = st;
                next.selection = std::make_shared<Surface>(greySurface(moved, false));
                double s[8];
                xf::rectQuad(t.source, s);
                if (!std::equal(s, s + 8, t.quad)) {
                    d->commit(t.name, std::move(next));
                    notify(false);
                }
            }
        }
    } else if (apply) {
        DocumentState next;
        std::string why;
        double s[8];
        xf::rectQuad(t.source, s);
        // Handle Transform is judged by its handles; a recovered one has only its quad.
        const bool identity = t.tool != OMA_TOOL_HANDLE || t.from.empty() ? std::equal(s, s + 8, t.quad) : t.from == t.to;
        if (identity) {
            d->restoreQuietly(t.before);
            d->endAction(false);
        } else if (transformState(t, false, &next, &why)) {
            d->commit(t.name, std::move(next));
            d->endAction(false);
        } else {
            refuse(why.c_str());
            return;   // still pending: Esc drops it
        }
        releaseTransformPreview(t);
        notify();
    } else {
        d->endAction(true);
        releaseTransformPreview(t);
        notify();
    }
    t = TransformSession{};
    repaintOverlay();
}

// ---- the gestures ----

inline double handleReach() { return 8 / stack().scale; }

// Moves points about (cx, cy) by angle radians.
inline void turnPoints(double *p, int count, double cx, double cy, double angle) {
    const double c = std::cos(angle), s = std::sin(angle);
    for (int i = 0; i < count * 2; i += 2) {
        const double x = p[i] - cx, y = p[i + 1] - cy;
        p[i] = cx + c * x - s * y;
        p[i + 1] = cy + s * x + c * y;
    }
}

// Where the grid's centre is now: the source's centre through the map.
inline void gridCentre(const TransformSession &t, const double *quad, double *cx, double *cy) {
    double s[8];
    xf::rectQuad(t.source, s);
    xf::Projective m;
    if (xf::Projective::fromPoints(s, quad, &m) && m.map(t.source.x + t.source.w / 2.0, t.source.y + t.source.h / 2.0, cx, cy)) return;
    *cx = (quad[0] + quad[2] + quad[4] + quad[6]) / 4;
    *cy = (quad[1] + quad[3] + quad[5] + quad[7]) / 4;
}

inline bool insideQuad(const double *q, double x, double y) {
    const int order[4] = {0, 1, 3, 2};
    double sign = 0;
    for (int i = 0; i < 4; ++i) {
        const int a = order[i], b = order[(i + 1) % 4];
        const double c = (q[b * 2] - q[a * 2]) * (y - q[a * 2 + 1]) - (q[b * 2 + 1] - q[a * 2 + 1]) * (x - q[a * 2]);
        if (c == 0) continue;
        if (sign == 0) sign = c;
        else if ((c > 0) != (sign > 0)) return false;
    }
    return true;
}

// Sides: 0 top (corners 0, 1), 1 right (1, 3), 2 bottom (2, 3), 3 left (0, 2).
const int kSideCorners[4][2] = {{0, 1}, {1, 3}, {2, 3}, {0, 2}};

// What a press at (x, y) takes hold of.
inline void grabAt(TransformSession &t, double x, double y, unsigned state) {
    t.grab = TransformSession::None;
    t.index = -1;
    const double reach = handleReach();
    if (t.tool == OMA_TOOL_HANDLE) {
        for (std::size_t i = 0; i < t.to.size(); i += 2)
            if (std::hypot(x - t.to[i], y - t.to[i + 1]) <= reach) {
                t.grab = (state & kShift) ? TransformSession::HandleAlone : TransformSession::Handle;
                t.index = int(i / 2);
                return;
            }
        if (t.to.size() >= 8) return;
        xf::Projective map, back;
        double fx = x, fy = y;
        if (currentMap(t, &map) && map.inverse(&back)) back.map(x, y, &fx, &fy);
        t.from.push_back(fx), t.from.push_back(fy);
        t.to.push_back(x), t.to.push_back(y);
        t.grab = TransformSession::Handle;
        t.index = int(t.to.size() / 2) - 1;
        return;
    }
    if (t.tool == OMA_TOOL_ROTATE) {
        t.grab = TransformSession::Turn;
        return;
    }
    // The nearest handle in reach: on a small grid more than one is.
    double nearest = reach;
    for (int i = 0; i < 4; ++i)
        if (const double d = std::hypot(x - t.quad[i * 2], y - t.quad[i * 2 + 1]); d <= nearest) {
            nearest = d;
            t.grab = TransformSession::Corner;
            t.index = i;
        }
    for (int i = 0; i < 4; ++i) {
        const int a = kSideCorners[i][0], b = kSideCorners[i][1];
        const double mx = (t.quad[a * 2] + t.quad[b * 2]) / 2, my = (t.quad[a * 2 + 1] + t.quad[b * 2 + 1]) / 2;
        if (const double d = std::hypot(x - mx, y - my); d < nearest) {
            nearest = d;
            t.grab = TransformSession::Side;
            t.index = i;
        }
    }
    if (t.grab != TransformSession::None) return;
    if (insideQuad(t.quad, x, y)) t.grab = TransformSession::Move;
    else if (t.tool == OMA_TOOL_TRANSFORM) t.grab = TransformSession::Turn;
}

// The grid for the drag so far, under the modifiers held now.
inline void dragTo(TransformSession &t, double x, double y, unsigned state) {
    t.x = x, t.y = y;
    const bool shift = state & kShift, control = state & kControl, alt = state & kAlt;
    double q[8];
    std::copy(t.startQuad, t.startQuad + 8, q);
    double dx = x - t.pressX, dy = y - t.pressY;
    if (t.grab == TransformSession::Handle || t.grab == TransformSession::HandleAlone) {
        std::vector<double> to = t.startTo, from = t.from;
        const int i = t.index * 2;
        to[i] = t.startTo[i] + dx, to[i + 1] = t.startTo[i + 1] + dy;
        if (t.grab == TransformSession::HandleAlone) {
            // The handle moves on the image: where it lands now maps to itself.
            TransformSession probe = t;
            xf::Projective map, back;
            if (!currentMap(probe, &map) || !map.inverse(&back) || !back.map(to[i], to[i + 1], &from[i], &from[i + 1])) return;
        }
        TransformSession trial = t;
        trial.to = to, trial.from = from;
        xf::Projective map;
        double s[8], moved[8];
        xf::rectQuad(t.source, s);
        if (!currentMap(trial, &map)) return;
        for (int k = 0; k < 8; k += 2)
            if (!map.map(s[k], s[k + 1], &moved[k], &moved[k + 1])) return;
        if (!xf::convexQuad(moved)) return;
        t.to = std::move(to), t.from = std::move(from);
        std::copy(moved, moved + 8, t.quad);
        return;
    }
    // The perspective and corner modes of Perspective, which has only them.
    const bool perspective = t.tool == OMA_TOOL_PERSPECTIVE || (control && alt && shift);
    const bool scaleOnly = t.tool == OMA_TOOL_SCALE;
    switch (t.grab) {
    case TransformSession::Move:
        if (shift) {
            if (std::fabs(dx) > 2 * std::fabs(dy)) dy = 0;
            else if (std::fabs(dy) > 2 * std::fabs(dx)) dx = 0;
            else {
                const double d = (std::fabs(dx) + std::fabs(dy)) / 2;
                dx = std::copysign(d, dx), dy = std::copysign(d, dy);
            }
        }
        for (int i = 0; i < 8; i += 2) q[i] += dx, q[i + 1] += dy;
        break;
    case TransformSession::Turn: {
        double cx, cy;
        gridCentre(t, t.startQuad, &cx, &cy);
        double angle = std::atan2(y - cy, x - cx) - std::atan2(t.pressY - cy, t.pressX - cx);
        if (shift) {
            // The top edge's direction in whole 15° steps.
            const double now = std::atan2(t.startQuad[3] - t.startQuad[1], t.startQuad[2] - t.startQuad[0]);
            const double step = M_PI / 12;
            angle = std::round((now + angle) / step) * step - now;
        }
        turnPoints(q, 4, cx, cy, angle);
        break;
    }
    case TransformSession::Corner:
    case TransformSession::Side: {
        const bool corner = t.grab == TransformSession::Corner;
        const int c = t.index;
        if (perspective && !t.affineOnly) {
            if (corner) {
                // The corner and its neighbour along the edge the drag runs with move apart.
                const int across = c ^ 1, down = c ^ 2;   // the same row, the same column
                const double ex = q[across * 2] - q[c * 2], ey = q[across * 2 + 1] - q[c * 2 + 1];
                const double fx = q[down * 2] - q[c * 2], fy = q[down * 2 + 1] - q[c * 2 + 1];
                const double el = std::hypot(ex, ey), fl = std::hypot(fx, fy);
                if (el < 1e-9 || fl < 1e-9) return;
                const double pe = (dx * ex + dy * ey) / el, pf = (dx * fx + dy * fy) / fl;
                const bool along = std::fabs(pe) >= std::fabs(pf);
                const int other = along ? across : down;
                const double ux = (along ? ex : fx) / (along ? el : fl), uy = (along ? ey : fy) / (along ? el : fl);
                const double p = along ? pe : pf;
                q[c * 2] += ux * p, q[c * 2 + 1] += uy * p;
                q[other * 2] -= ux * p, q[other * 2 + 1] -= uy * p;
            } else {
                // A side slides along itself (the reference editor’s side handle in perspective is a skew).
                const int a = kSideCorners[c][0], b = kSideCorners[c][1];
                const double ex = q[b * 2] - q[a * 2], ey = q[b * 2 + 1] - q[a * 2 + 1], el = std::hypot(ex, ey);
                if (el < 1e-9) return;
                const double p = (dx * ex + dy * ey) / el;
                for (int k : {a, b}) q[k * 2] += ex / el * p, q[k * 2 + 1] += ey / el * p;
            }
            break;
        }
        if (control && !scaleOnly && !t.affineOnly) {
            if (corner) {
                if (shift) {
                    // Along whichever of its edges the drag runs with.
                    const int across = c ^ 1, down = c ^ 2;
                    const double ex = q[across * 2] - q[c * 2], ey = q[across * 2 + 1] - q[c * 2 + 1];
                    const double fx = q[down * 2] - q[c * 2], fy = q[down * 2 + 1] - q[c * 2 + 1];
                    const double el = std::hypot(ex, ey), fl = std::hypot(fx, fy);
                    if (el < 1e-9 || fl < 1e-9) return;
                    const double pe = (dx * ex + dy * ey) / el, pf = (dx * fx + dy * fy) / fl;
                    if (std::fabs(pe) >= std::fabs(pf)) dx = ex / el * pe, dy = ey / el * pe;
                    else dx = fx / fl * pf, dy = fy / fl * pf;
                }
                q[c * 2] += dx, q[c * 2 + 1] += dy;
                if (alt) q[(3 - c) * 2] -= dx, q[(3 - c) * 2 + 1] -= dy;
            } else {
                const int a = kSideCorners[c][0], b = kSideCorners[c][1];
                if (shift) {
                    // Skew: along the side only.
                    const double ex = q[b * 2] - q[a * 2], ey = q[b * 2 + 1] - q[a * 2 + 1], el = std::hypot(ex, ey);
                    if (el < 1e-9) return;
                    const double p = (dx * ex + dy * ey) / el;
                    dx = ex / el * p, dy = ey / el * p;
                }
                for (int k : {a, b}) q[k * 2] += dx, q[k * 2 + 1] += dy;
                if (alt) {
                    const int o = (c + 2) % 4;
                    for (int k : {kSideCorners[o][0], kSideCorners[o][1]}) q[k * 2] -= dx, q[k * 2 + 1] -= dy;
                }
            }
            break;
        }
        // Scaling, in the grid's own directions: back through the map to the source's plane,
        // scaled there about the opposite corner or side (the centre with Alt), and out again.
        double s[8];
        xf::rectQuad(t.source, s);
        xf::Projective start, back;
        if (!xf::Projective::fromPoints(s, t.startQuad, &start) || !start.inverse(&back)) return;
        double px, py;
        if (!back.map(x, y, &px, &py)) return;
        const double x0 = t.source.x, y0 = t.source.y, x1 = x0 + t.source.w, y1 = y0 + t.source.h;
        const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
        double gx, gy, ax, ay;   // the grabbed point and the anchor, in the source's plane
        if (corner) {
            gx = (c & 1) ? x1 : x0, gy = (c & 2) ? y1 : y0;
            ax = alt ? cx : (c & 1) ? x0 : x1, ay = alt ? cy : (c & 2) ? y0 : y1;
        } else {
            gx = c == 1 ? x1 : c == 3 ? x0 : cx, gy = c == 0 ? y0 : c == 2 ? y1 : cy;
            ax = alt ? cx : c == 1 ? x0 : c == 3 ? x1 : cx, ay = alt ? cy : c == 0 ? y1 : c == 2 ? y0 : cy;
        }
        double sx = std::fabs(gx - ax) > 1e-9 ? (px - ax) / (gx - ax) : 1;
        double sy = std::fabs(gy - ay) > 1e-9 ? (py - ay) / (gy - ay) : 1;
        if (corner) {
            if (g_keepRatio != shift) sx = sy = std::fabs(sx) >= std::fabs(sy) ? sx : sy;
        } else if (shift) {
            // A side with Shift scales both ways alike.
            if (c == 0 || c == 2) sx = sy;
            else sy = sx;
        }
        if (!corner) {
            if (c == 0 || c == 2) sx = shift ? sx : 1;
            else sy = shift ? sy : 1;
        }
        // Too small to draw: hold the last size.
        if (std::fabs(sx) * t.source.w < .5 || std::fabs(sy) * t.source.h < .5) return;
        for (int i = 0; i < 8; i += 2) {
            const double nx = ax + (s[i] - ax) * sx, ny = ay + (s[i + 1] - ay) * sy;
            if (!start.map(nx, ny, &q[i], &q[i + 1])) return;
        }
        break;
    }
    default:
        return;
    }
    if (!xf::convexQuad(q)) return;
    if (t.affineOnly) {
        // Type keeps parallel sides.
        const double tol = 1e-6 * (1 + std::fabs(q[6]) + std::fabs(q[7]));
        if (std::fabs(q[0] + q[6] - q[2] - q[4]) > tol || std::fabs(q[1] + q[7] - q[3] - q[5]) > tol) return;
    }
    std::copy(q, q + 8, t.quad);
}

inline int transformPress(double x, double y, unsigned state) {
    ToolStack &s = stack();
    if (!transformActive()) {
        const bool selection = int(std::lround(option("type"))) == 1;
        if (!beginTransform(s.tool, selection)) return 1;
    }
    TransformSession &t = transformSession();
    grabAt(t, x, y, state);
    std::copy(t.quad, t.quad + 8, t.startQuad);
    t.startTo = t.to;
    t.pressX = t.x = x;
    t.pressY = t.y = y;
    s.down = true;
    s.moved = false;
    s.startX = s.x = x;
    s.startY = s.y = y;
    s.pressState = s.state = state;
    // A handle placed by the press counts as an edit already, though nothing has moved.
    repaintOverlay();
    return 0;
}

inline void transformMotion(double x, double y, unsigned state) {
    ToolStack &s = stack();
    TransformSession &t = transformSession();
    s.x = x, s.y = y, s.state = state;
    if (!s.moved && std::hypot(x - s.startX, y - s.startY) * s.scale >= 1) s.moved = true;
    if (!s.moved || t.grab == TransformSession::None) return;
    double before[8];
    std::copy(t.quad, t.quad + 8, before);
    const std::vector<double> handlesBefore = t.to;
    dragTo(t, x, y, state);
    if (!std::equal(before, before + 8, t.quad) || handlesBefore != t.to) showTransform();
}

inline void transformRelease(double x, double y, unsigned state) {
    ToolStack &s = stack();
    TransformSession &t = transformSession();
    if (!s.down) return;
    if (state & kAbort) {
        // The right button takes this drag back.
        std::copy(t.startQuad, t.startQuad + 8, t.quad);
        if (t.to.size() > t.startTo.size()) t.from.resize(t.startTo.size());
        t.to = t.startTo;
        showTransform();
    } else {
        transformMotion(x, y, state & ~unsigned(OMA_TS_BUTTON1));
    }
    s.down = false;
    t.grab = TransformSession::None;
    repaintOverlay();
}

inline void transformModifiers(unsigned state) {
    ToolStack &s = stack();
    TransformSession &t = transformSession();
    if (!s.down || !s.moved || t.grab == TransformSession::None || !transformActive()) return;
    double before[8];
    std::copy(t.quad, t.quad + 8, before);
    const std::vector<double> handlesBefore = t.to;
    dragTo(t, t.x, t.y, state);
    if (!std::equal(before, before + 8, t.quad) || handlesBefore != t.to) showTransform();
}

inline int transformKey(unsigned key, unsigned state) {
    ToolStack &s = stack();
    TransformSession &t = transformSession();
    switch (key) {
    case OMA_TS_KEY_ESCAPE:
        s.down = false;
        endTransform(false);
        return 1;
    case OMA_TS_KEY_RETURN:
        s.down = false;
        t.grab = TransformSession::None;
        endTransform(true);
        return 1;
    case OMA_TS_KEY_LEFT: case OMA_TS_KEY_RIGHT: case OMA_TS_KEY_UP: case OMA_TS_KEY_DOWN: {
        if (s.down) return 1;
        const double step = (state & kShift) ? 10 : 1;
        const double dx = key == OMA_TS_KEY_LEFT ? -step : key == OMA_TS_KEY_RIGHT ? step : 0;
        const double dy = key == OMA_TS_KEY_UP ? -step : key == OMA_TS_KEY_DOWN ? step : 0;
        for (int i = 0; i < 8; i += 2) t.quad[i] += dx, t.quad[i + 1] += dy;
        for (std::size_t i = 0; i < t.to.size(); i += 2) t.to[i] += dx, t.to[i + 1] += dy;
        showTransform();
        return 1;
    }
    default:
        return 0;
    }
}

// The pending transform's state for a recovery snapshot: the document as it was before it.
inline std::shared_ptr<const DocumentState> pendingTransformStart(const Document &d) {
    const TransformSession &t = transformSession();
    return t.active && !t.selection && t.documentId == d.id() ? t.before : nullptr;
}

// ---- the overlay ----

inline void drawTransform(Canvas &canvas) {
    const TransformSession &t = transformSession();
    const double *q = t.quad;
    auto vx = [](double x) { return toViewX(x); };
    auto vy = [](double y) { return toViewY(y); };
    canvas.phase = 0;
    for (int i = 0; i < 4; ++i) {
        const int a = kSideCorners[i][0], b = kSideCorners[i][1];
        canvas.line(vx(q[a * 2]), vy(q[a * 2 + 1]), vx(q[b * 2]), vy(q[b * 2 + 1]));
    }
    auto box = [&](double x, double y) {
        const double cx = vx(x), cy = vy(y), r = 4;
        canvas.line(cx - r, cy - r, cx + r, cy - r);
        canvas.line(cx + r, cy - r, cx + r, cy + r);
        canvas.line(cx + r, cy + r, cx - r, cy + r);
        canvas.line(cx - r, cy + r, cx - r, cy - r);
    };
    if (t.tool == OMA_TOOL_HANDLE) {
        for (std::size_t i = 0; i < t.to.size(); i += 2) box(t.to[i], t.to[i + 1]);
    } else {
        for (int i = 0; i < 4; ++i) box(q[i * 2], q[i * 2 + 1]);
        if (t.tool != OMA_TOOL_ROTATE)
            for (int i = 0; i < 4; ++i) {
                const int a = kSideCorners[i][0], b = kSideCorners[i][1];
                box((q[a * 2] + q[b * 2]) / 2, (q[a * 2 + 1] + q[b * 2 + 1]) / 2);
            }
    }
    // The selection's outline where it is going.
    if (t.selection || (t.displayPreview && t.floating)) {
        xf::Projective map;
        if (!currentMap(t, &map)) return;
        for (const auto &run : stack().ants) {
            double ax, ay, bx, by;
            if (map.map(run.x0, run.y0, &ax, &ay) && map.map(run.x1, run.y1, &bx, &by)) canvas.line(vx(ax), vy(ay), vx(bx), vy(by));
        }
    }
}

// What the Properties panel measures: a Smart Object's placement (its transform's box, as
// PSD shows it), anything else its paint.
inline Rect panelBounds(const Layer &l) {
    if (!l.smart || l.isGroup) return paintBounds(l);
    const double *q = l.smart->quad;
    double x0 = q[0], x1 = q[0], y0 = q[1], y1 = q[1];
    for (int i = 2; i < 8; i += 2) {
        x0 = std::min(x0, q[i]), x1 = std::max(x1, q[i]);
        y0 = std::min(y0, q[i + 1]), y1 = std::max(y1, q[i + 1]);
    }
    const int left = int(std::lround(x0)), top = int(std::lround(y0));
    return {left, top, int(std::lround(x1)) - left, int(std::lround(y1)) - top};
}

}  // namespace

extern "C" {

#if BRIDGE_HERE
void oma_core_transform_preview_handler(OmaCoreTransformPreviewFunc fn, void *data) {
    // A view may only remove its own handler.
    if (!fn && data != g_transformPreviewData) return;
    if (transformActive() && transformSession().displayPreview) {
        TransformSession &t = transformSession();
        releaseTransformPreview(t);
        doc()->restoreQuietly(t.before);
        showTransform();
    }
    g_transformPreview = fn;
    g_transformPreviewData = data;
}

void oma_core_transform_preview_refresh(void) {
    if (transformActive() && transformSession().displayPreview) showTransform();
}

int oma_core_transform_preview_active(void) {
    return transformActive() && transformSession().displayPreview;
}

int oma_core_transform_preview_read(int x, int y, int width, int height, float *rgba) {
    if (!rgba || width <= 0 || height <= 0 || !transformActive()) return 1;
    const TransformSession &t = transformSession();
    if (t.ids.size() != 1 || !t.before) return 1;
    const Layer *l = findLayer(*t.before, t.ids.front());
    if (!l) return 1;
    l->pixels.read({x - l->x, y - l->y, width, height}, rgba);
    if (t.floating) {
        const Coverage selected = readSelection(t.before->selection, {x, y, width, height});
        for (int row = 0; row < height; ++row) for (int col = 0; col < width; ++col)
            rgba[(std::size_t(row) * width + col) * 4 + 3] *= selected.at(x + col, y + row);
    }
    t.before->encoding->toLinear(rgba, std::size_t(width) * height);
    return 0;
}
#endif

int oma_layer_paint_bounds(int id, int *x, int *y, int *w, int *h);
#if BRIDGE_HERE
int oma_layer_paint_bounds(int id, int *x, int *y, int *w, int *h) {
    const Layer *l = layerById(id);
    Rect r = l ? panelBounds(*l) : Rect{};
    if (transformActive()) {
        const TransformSession &t = transformSession();
        xf::Projective map;
        if (t.displayPreview && t.ids.front() == id && currentMap(t, &map)) {
            const Rect moved = xf::targetRect(map, t.source, 0);
            r = t.floating ? r.united(moved) : moved;
        }
    }
    if (r.empty()) return 1;
    if (x) *x = r.x;
    if (y) *y = r.y;
    if (w) *w = r.w;
    if (h) *h = r.h;
    return 0;
}
#endif

// The Properties panel's X, Y, W and H, of the layer's paint (oma_layer_paint_bounds): the same size
// moves the layer; another scales it from that rect to the new one, in one "Scale" step, as the
// Scale tool does (a Smart Object draws again from its source, type stays type).
int oma_workspace_geometry(int id, int x, int y, int width, int height);
#if BRIDGE_HERE
int oma_workspace_geometry(int id, int x, int y, int width, int height) {
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !l) return 1;
    const Rect r = panelBounds(*l);
    if (r.empty()) return 1;
    if (r.w == width && r.h == height) return oma_layer_set_offset(id, l->x + (x - r.x), l->y + (y - r.y));
    if (width <= 0 || height <= 0 || l->derived || transformActive() || strokeActive()) return 1;
    if (inheritedLocks(doc()->state(), id) & (kLockPosition | kLockPixels | kLockAll)) {
        refuse("The layer is locked.");
        return 1;
    }
    TransformSession t;
    t.tool = OMA_TOOL_SCALE;
    t.documentId = d->id();
    t.ids = {id};
    t.affineOnly = hasType(*l);
    t.source = r;
    xf::rectQuad({x, y, width, height}, t.quad);
    t.name = transformName(t.tool, false);
    t.before = d->snapshot();
    DocumentState next;
    std::string why;
    if (!transformState(t, false, &next, &why)) {
        if (!why.empty()) refuse(why.c_str());
        return 1;
    }
    d->commit(t.name, std::move(next));
    notify();
    return 0;
}
#endif

int oma_ts_transform_get(double *info, int count, int *tool);
#if BRIDGE_HERE
int oma_ts_transform_get(double *info, int count, int *tool) {
    if (tool) *tool = -1;
    if (!transformActive() || !info || count < OMA_TS_TRANS_INFO) return 0;
    const TransformSession &t = transformSession();
    std::fill(info, info + OMA_TS_TRANS_INFO, 0.0);
    std::copy(t.quad, t.quad + 8, info);
    info[8] = t.source.x, info[9] = t.source.y, info[10] = t.source.w, info[11] = t.source.h;
    info[12] = t.selection ? 1 : 0;
    info[13] = t.floating ? 1 : 0;
    if (tool) *tool = t.tool;
    return OMA_TS_TRANS_INFO;
}
#endif
int oma_ts_transform_selection(void);
#if BRIDGE_HERE
int oma_ts_transform_selection(void) {
    return transformActive() && transformSession().selection ? 1 : 0;
}
#endif
int oma_ts_transform_selection_begin(void);
#if BRIDGE_HERE
int oma_ts_transform_selection_begin(void) {
    ToolStack &s = stack();
    if (!ready() || !isTransformTool(s.tool) || s.down || transformActive()) return 1;
    return beginTransform(s.tool, true) ? 0 : 1;
}
#endif
int oma_ts_transform_hidden_count(void);
#if BRIDGE_HERE
int oma_ts_transform_hidden_count(void) {
    return transformActive() && transformSession().displayPreview && !transformSession().floating ? 1 : 0;
}
#endif
int oma_ts_transform_hidden_item(int);
#if BRIDGE_HERE
int oma_ts_transform_hidden_item(int index) {
    return index == 0 && oma_ts_transform_hidden_count() ? transformSession().ids.front() : -1;
}
#endif
int oma_ts_transform_restore_target(int tool, const double *info, int count, int selection, char *reason, int size);
#if BRIDGE_HERE
int oma_ts_transform_restore_target(int tool, const double *info, int count, int selection, char *reason, int size) {
    auto say = [&](const char *text, int code) {
        if (reason && size > 0) std::snprintf(reason, std::size_t(size), "%s", text);
        return code;
    };
    ToolStack &s = stack();
    if (!info || count < OMA_TS_TRANS_INFO) return say("the transform's numbers are incomplete", 1);
    if (!ready() || s.tool != tool || !isTransformTool(tool)) return say("the transform tool is not the current tool", 2);
    if (s.down || transformActive()) return say("another edit is pending", 3);
    if (!beginTransform(tool, selection != 0)) return say("the transform could not start on this document", 4);
    TransformSession &t = transformSession();
    const Rect was{int(info[8]), int(info[9]), int(info[10]), int(info[11])};
    if (!(was == t.source) || bool(info[13]) != t.floating) {
        endTransform(false);
        return say("the layer's bounds are not what the transform started from", 5);
    }
    std::copy(info, info + 8, t.quad);
    if (!xf::convexQuad(t.quad)) {
        endTransform(false);
        return say("the transform's grid is folded", 6);
    }
    showTransform();
    return 0;
}
#endif
int oma_ts_transform_restore(int tool, const double *info, int count, char *reason, int size);
#if BRIDGE_HERE
int oma_ts_transform_restore(int tool, const double *info, int count, char *reason, int size) {
    return oma_ts_transform_restore_target(tool, info, count, 0, reason, size);
}
#endif
void oma_ts_transform_keep_ratio(int on);
#if BRIDGE_HERE
void oma_ts_transform_keep_ratio(int on) { g_keepRatio = on != 0; }
#endif
int oma_ts_transform_quad(double *xy8);
#if BRIDGE_HERE
int oma_ts_transform_quad(double *xy8) {
    if (!xy8 || !transformActive()) return 0;
    std::copy(transformSession().quad, transformSession().quad + 8, xy8);
    return 8;
}
#endif

}  // extern "C"
