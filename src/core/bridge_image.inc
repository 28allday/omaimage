// Image Size, Canvas Size, Rotate and Flip, and Straighten: the whole image's geometry, every
// layer, mask, the selection and the saved channels together, as one undo step. The resampling
// is the original (resize.cpp). Included at the end of bridge_core.cpp.

#include "resize.h"

namespace bridge {

namespace rs = oma::core::resize;

inline rs::Plane planeOf(const Surface &s, int x, int y) {
    rs::Plane p(x, y, s.width(), s.height(), 4);
    if (!p.v.empty()) s.read({0, 0, p.w, p.h}, p.v.data());
    return p;
}
inline Surface surfaceOf(const rs::Plane &p) {
    Surface s(p.w, p.h);
    if (!p.v.empty()) s.write({0, 0, p.w, p.h}, p.v.data());
    return s;
}
// A mask or channel: its grey from the red samples.
inline rs::Plane greyOf(const Surface &s, int x, int y) {
    const rs::Plane rgba = planeOf(s, x, y);
    rs::Plane p(x, y, rgba.w, rgba.h, 1);
    for (std::size_t i = 0; i < p.v.size(); ++i) p.v[i] = rgba.v[i * 4];
    return p;
}
// A mask's grey back, as masks hold it; a channel's in red alone.
inline Surface greySurface(const rs::Plane &p, bool mask) {
    rs::Plane rgba(p.x, p.y, p.w, p.h, 4);
    for (std::size_t i = 0; i < p.v.size(); ++i) {
        float *q = &rgba.v[i * 4];
        q[0] = p.v[i];
        q[1] = q[2] = mask ? p.v[i] : 0.f;
        q[3] = mask ? 1.f : 0.f;
    }
    return surfaceOf(rgba);
}

// Where a raster mask is sampled: its non-white content (a white-outside mask's white padding
// does not count) joined to its paint when linked, or the image when not. A mask with no
// content at all reveals everything.
inline bool maskDomain(const LayerMask &m, const Layer &owner, int width, int height, Rect *domain, Rect *content, bool *revealAll) {
    *revealAll = false;
    int left = 0, top = 0, right = m.pixels.width(), bottom = m.pixels.height();
    if (m.outside == 1.f) {
        const rs::Plane grey = greyOf(m.pixels, 0, 0);
        int x1 = right, y1 = bottom, x2 = 0, y2 = 0;
        for (int y = 0; y < grey.h; ++y)
            for (int x = 0; x < grey.w; ++x)
                if (grey.row(y)[x] != 1.f) {
                    x1 = std::min(x1, x);
                    y1 = std::min(y1, y);
                    x2 = std::max(x2, x + 1);
                    y2 = std::max(y2, y + 1);
                }
        if (x2 > x1 && y2 > y1) {
            left = x1;
            top = y1;
            right = x2;
            bottom = y2;
        } else {
            *revealAll = true;
            *domain = {0, 0, width, height};
            return true;
        }
    }
    const bool linked = m.linked && !owner.isGroup;
    const Rect paint = linked ? owner.bounds() : Rect{0, 0, width, height};
    *content = {m.x + left, m.y + top, right - left, bottom - top};
    const int x = std::min(content->x, paint.x), y = std::min(content->y, paint.y);
    const int r = std::max(content->x + content->w, paint.x + paint.w), b = std::max(content->y + content->h, paint.y + paint.h);
    *domain = {x, y, r - x, b - y};
    return domain->w > 0 && domain->h > 0;
}

struct ScaleJob {
    rs::Grid grid;
    bool unbounded = false;
    double xres = 72, yres = 72;   // the document's resolution afterwards
    const DocumentState *state = nullptr;   // the document, for Smart Objects' sources
};

// A mask resized on the grid; a group's white mask stays white outside its scaled content.
inline bool scaleMask(ScaleJob &job, const LayerMask &m, const Rect *domain, const Rect *content, bool group, MaskPtr *out) {
    const rs::Grid &g = job.grid;
    rs::Plane result;
    if (m.pixels.width() <= 0 || m.pixels.height() <= 0) {
        auto copy = std::make_shared<LayerMask>(m);
        copy->x = int(rs::edge(g, m.x, true, false));
        copy->y = int(rs::edge(g, m.y, false, false));
        *out = std::move(copy);
        return true;
    }
    if (!rs::mask(g, greyOf(m.pixels, m.x, m.y), m.outside, domain, &result, &job.unbounded)) return false;
    if (group && content && m.outside == 1.f && g.method != rs::NoHalo && g.method != rs::LoHalo) {
        Rect scaled;
        if (!rs::scaleRect(g, *content, &scaled)) return false;
        for (int y = 0; y < result.h; ++y)
            for (int x = 0; x < result.w; ++x) {
                const int ix = result.x + x, iy = result.y + y;
                if (ix < scaled.x || iy < scaled.y || ix >= scaled.x + scaled.w || iy >= scaled.y + scaled.h) result.row(y)[x] = 1.f;
            }
    }
    auto copy = std::make_shared<LayerMask>(m);
    copy->pixels = greySurface(result, true);
    copy->x = result.x;
    copy->y = result.y;
    *out = std::move(copy);
    return true;
}

inline bool scaleLayer(ScaleJob &job, const Layer &layer, LayerPtr *out) {
    const rs::Grid &g = job.grid;
    auto copy = std::make_shared<Layer>(layer);
    for (auto &child : copy->children) {
        LayerPtr scaled;
        if (!scaleLayer(job, *child, &scaled)) return false;
        child = std::move(scaled);
    }
    copy->fxRefX = layer.fxRefX * g.sx;
    copy->fxRefY = layer.fxRefY * g.sy;
    const bool hasPaint = !layer.isGroup && layer.pixels.width() > 0 && layer.pixels.height() > 0;
    Rect domain, content;
    bool revealAll = false, joint = false;
    if (layer.mask && !layer.mask->fromVector && !layer.mask->derived) {
        const LayerMask &m = *layer.mask;
        const bool own = g.method == rs::NoHalo || g.method == rs::LoHalo;
        if (m.pixels.width() > 0 && m.pixels.height() > 0) {
            if (!maskDomain(m, layer, g.sourceW, g.sourceH, &domain, &content, &revealAll)) return false;
        } else {
            revealAll = m.outside == 1.f;   // no samples at all, white everywhere
        }
        if (revealAll) {
            // PSD stores a mask that hides nothing as a canvas-sized white one.
            auto white = std::make_shared<LayerMask>(m);
            white->pixels = Surface(g.targetW, g.targetH);
            white->pixels.fill({0, 0, g.targetW, g.targetH}, {1, 1, 1, 1});
            white->x = white->y = 0;
            copy->mask = std::move(white);
        } else if (!scaleMask(job, m, own || m.pixels.width() <= 0 ? nullptr : &domain, &content, layer.isGroup, &copy->mask)) {
            return false;
        }
        joint = !layer.isGroup && m.linked && !revealAll && !own && m.pixels.width() > 0;
    }
    // A vector mask's render, or an artboard's bounds: drawn again at the new size from its own rect.
    if (layer.secondMask && !scaleMask(job, *layer.secondMask, nullptr, nullptr, false, &copy->secondMask)) return false;
    if (layer.mask && (layer.mask->fromVector || layer.mask->derived) && !scaleMask(job, *layer.mask, nullptr, nullptr, false, &copy->mask))
        return false;
    // An artboard's bounds scale with the image; its background and clip are drawn again from them.
    if (layer.artboard) {
        auto board = std::make_shared<Artboard>(*layer.artboard);
        const Rect r = board->rect;
        const int left = int(std::lround(rs::edge(g, r.x, true, false))), top = int(std::lround(rs::edge(g, r.y, false, false)));
        const int right = int(std::lround(rs::edge(g, r.x + r.w, true, true))), bottom = int(std::lround(rs::edge(g, r.y + r.h, false, true)));
        board->rect = {left, top, std::max(1, right - left), std::max(1, bottom - top)};
        copy->artboard = std::move(board);
        rebuildArtboard(*copy, [] { return engine().nextItemId++; });
    }
    if (hasPaint) {
        rs::Plane result;
        if (!rs::paint(g, planeOf(layer.pixels, layer.x, layer.y), joint ? &domain : nullptr, &result, &job.unbounded)) return false;
        copy->pixels = surfaceOf(result);
        copy->x = result.x;
        copy->y = result.y;
        copy->effectShape.reset();   // a gradient or pattern shape's path, at the old size
    } else if (!layer.isGroup) {
        copy->x = int(rs::edge(g, layer.x, true, false));
        copy->y = int(rs::edge(g, layer.y, false, false));
    }
    // A Smart Object draws again from its source at the new size.
    if (layer.smart && job.state) {
        const double a[6] = {g.sx, 0, 0, 0, g.sy, 0};
        DocumentState after = *job.state;
        after.xResolution = job.xres;
        after.yResolution = job.yres;
        transformSmartLayer(*copy, a, after, true);
    }
    // Type stays type: its transform takes the scale and it draws again; else it is pixels now.
    if (layer.text) {
        const double a[6] = {g.sx, 0, 0, 0, g.sy, 0};
        Layer typed = layer;
        if (transformTextLayer(typed, a, job.xres, job.yres)) {
            copy->text = typed.text;
            copy->pixels = std::move(typed.pixels);
            copy->x = typed.x;
            copy->y = typed.y;
            copy->textGamma = typed.textGamma;
        } else {
            rasterizeText(*copy);
        }
    }
    *out = std::move(copy);
    return true;
}

// The selection or a saved channel at the new size.
inline std::shared_ptr<const Surface> scaleCanvas(const rs::Grid &g, const std::shared_ptr<const Surface> &s) {
    if (!s) return s;
    rs::Plane result;
    if (!rs::canvas(g, greyOf(*s, 0, 0), &result)) return nullptr;
    return std::make_shared<Surface>(greySurface(result, false));
}

// the legacy engine’s fill types, as Canvas Size takes them: the colour a grown Background is filled with.
inline bool canvasFill(int fill, Colour *colour, const DocumentState &state) {
    const Engine &e = engine();
    double rgb[3] = {1, 1, 1};
    switch (fill) {
    case 0: std::copy_n(e.foreground, 3, rgb); break;
    case 1: std::copy_n(e.background, 3, rgb); break;
    case 2: rgb[0] = rgb[1] = rgb[2] = 0.4663; break;   // CIELAB middle grey, L* 50
    case 3: break;
    case 4: return false;                               // transparent
    default: std::copy_n(e.background, 3, rgb); break;
    }
    float c[4] = {srgbDecode(float(rgb[0])), srgbDecode(float(rgb[1])), srgbDecode(float(rgb[2])), 1.f};
    state.encoding->fromLinear(c, 1);
    *colour = {c[0], c[1], c[2], 1.f};
    return true;
}

// A canvas-sized surface moved by (dx, dy) onto a canvas of the new size.
inline std::shared_ptr<const Surface> shiftCanvas(const std::shared_ptr<const Surface> &s, int w, int h, int dx, int dy) {
    if (!s) return s;
    auto out = std::make_shared<Surface>(w, h);
    std::vector<float> row(std::size_t(s->width()) * 4);
    for (int y = 0; y < s->height(); ++y) {
        s->read({0, y, s->width(), 1}, row.data());
        out->write({dx, y + dy, s->width(), 1}, row.data());
    }
    return out;
}

// Quarter turns clockwise (1, 2, 3) and flips (4 horizontal, 5 vertical) of a whole image: where
// a rect goes and where each of its pixels lands.
struct Turn {
    int kind = 0, width = 0, height = 0;   // the old canvas
    double xres = 72, yres = 72;           // the resolution afterwards
    const DocumentState *state = nullptr;  // the document, for Smart Objects' sources
    Rect rect(const Rect &r) const {
        switch (kind) {
        case 1: return {height - (r.y + r.h), r.x, r.h, r.w};
        case 2: return {width - (r.x + r.w), height - (r.y + r.h), r.w, r.h};
        case 3: return {r.y, width - (r.x + r.w), r.h, r.w};
        case 4: return {width - (r.x + r.w), r.y, r.w, r.h};
        default: return {r.x, height - (r.y + r.h), r.w, r.h};
        }
    }
    // A w x h surface's pixels turned into a new surface.
    Surface surface(const Surface &s) const {
        const int w = s.width(), h = s.height();
        const bool swap = kind == 1 || kind == 3;
        Surface out(swap ? h : w, swap ? w : h);
        if (w <= 0 || h <= 0) return out;
        std::vector<float> in(std::size_t(w) * h * 4), turned(in.size());
        s.read({0, 0, w, h}, in.data());
        const int ow = out.width();
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int nx = x, ny = y;
                switch (kind) {
                case 1: nx = h - 1 - y; ny = x; break;
                case 2: nx = w - 1 - x; ny = h - 1 - y; break;
                case 3: nx = y; ny = w - 1 - x; break;
                case 4: nx = w - 1 - x; break;
                default: ny = h - 1 - y; break;
                }
                std::copy_n(&in[(std::size_t(y) * w + x) * 4], 4, &turned[(std::size_t(ny) * ow + nx) * 4]);
            }
        out.write({0, 0, ow, out.height()}, turned.data());
        return out;
    }
    MaskPtr mask(const MaskPtr &m) const {
        if (!m) return m;
        auto copy = std::make_shared<LayerMask>(*m);
        const Rect r = rect({m->x, m->y, m->pixels.width(), m->pixels.height()});
        copy->pixels = surface(m->pixels);
        copy->x = r.x;
        copy->y = r.y;
        return copy;
    }
    LayerPtr layer(const Layer &l) const {
        auto copy = std::make_shared<Layer>(l);
        for (auto &child : copy->children) child = layer(*child);
        const Rect r = rect(l.bounds());
        copy->pixels = surface(l.pixels);
        copy->x = r.x;
        copy->y = r.y;
        copy->mask = mask(l.mask);
        copy->secondMask = mask(l.secondMask);
        copy->effectShape.reset();
        if (l.artboard) {
            auto board = std::make_shared<Artboard>(*l.artboard);
            board->rect = rect(board->rect);
            copy->artboard = std::move(board);
        }
        // The turn as a map of the old canvas onto the new one.
        const double W = width, H = height;
        double a[6] = {1, 0, 0, 0, 1, 0};
        switch (kind) {
        case 1: a[0] = 0; a[1] = -1; a[2] = H; a[3] = 1; a[4] = 0; a[5] = 0; break;
        case 2: a[0] = -1; a[2] = W; a[4] = -1; a[5] = H; break;
        case 3: a[0] = 0; a[1] = 1; a[2] = 0; a[3] = -1; a[4] = 0; a[5] = W; break;
        case 4: a[0] = -1; a[2] = W; break;
        default: a[4] = -1; a[5] = H; break;
        }
        // A Smart Object's placement turns; it draws again from its source.
        if (l.smart && state) transformSmartLayer(*copy, a, *state, false);
        if (l.text) {
            Layer typed = l;
            if (transformTextLayer(typed, a, xres, yres)) {
                copy->text = typed.text;
                copy->pixels = std::move(typed.pixels);
                copy->x = typed.x;
                copy->y = typed.y;
                copy->textGamma = typed.textGamma;
            } else {
                rasterizeText(*copy);
            }
        }
        return copy;
    }
};

// A Smart Object whose filters cannot be drawn here: turning or resizing the image would need them
// drawn again, so the image keeps its geometry (a refusal says why).
inline bool geometryNeedsUndrawable(const DocumentState &state) {
    std::function<bool(const std::vector<LayerPtr> &)> any = [&](const std::vector<LayerPtr> &list) {
        for (const auto &l : list)
            if ((l->smart && l->smart->filters && !drawable(*l->smart->filters)) || any(l->children)) return true;
        return false;
    };
    if (!any(state.layers)) return false;
    refuse("A Smart Object's filters cannot be drawn here, so the image cannot be turned or resized.");
    return true;
}

inline bool transformActive();

// Whether the picture's geometry may change now. A stroke under way, a pending transform and the
// Layer Style dialog each hold a history step open: a turn or resize made inside it would be
// folded into that step and lost when it is redrawn or cancelled. A warp shown is applied first.
inline bool geometryFree() {
    if (strokeActive()) return false;
    if (transformActive()) {
        refuse("Apply or cancel the transform first.");
        return false;
    }
    if (sessionLive()) {
        refuse("Apply or cancel the open effect editor first.");
        return false;
    }
    settleWarp();
    return true;
}

inline int turnImage(int kind, const char *name) {
    Document *d = doc();
    if (!d || !geometryFree() || geometryNeedsUndrawable(d->state())) return 1;
    DocumentState next = d->state();
    const bool swap = kind == 1 || kind == 3;
    const DocumentState before = next;
    const Turn turn{kind, next.width, next.height, swap ? next.yResolution : next.xResolution, swap ? next.xResolution : next.yResolution, &before};
    for (auto &l : next.layers) l = turn.layer(*l);
    if (next.selection) next.selection = std::make_shared<Surface>(turn.surface(*next.selection));
    for (auto &c : next.channels) {
        auto copy = std::make_shared<SavedChannel>(*c);
        if (c->pixels) copy->pixels = std::make_shared<Surface>(turn.surface(*c->pixels));
        c = std::move(copy);
    }
    turnGuides(next, kind);
    {
        const double W = before.width, H = before.height;
        const int toW = swap ? before.height : before.width, toH = swap ? before.width : before.height;
        for (auto &p : next.paths) {
            auto turned = std::make_shared<DocPath>(*p);
            turned->records = paths::mapped(p->records.data(), p->records.size(), [&](double &x, double &y) {
                const double ox = x, oy = y;
                switch (kind) {
                case 1: x = H - oy; y = ox; break;
                case 2: x = W - ox; y = H - oy; break;
                case 3: x = oy; y = W - ox; break;
                case 4: x = W - ox; break;
                case 5: y = H - oy; break;
                default: break;
                }
            }, before.width, before.height, toW, toH);
            p = std::move(turned);
        }
    }
    if (kind == 1 || kind == 3) {
        std::swap(next.width, next.height);
        std::swap(next.xResolution, next.yResolution);
    }
    d->commit(name, std::move(next));
    d->invalidateAll();
    notifyWhole();
    if (kind == 1 || kind == 3) {
        Engine &e = engine();
        if (e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
    }
    return 0;
}

// Prepare a single atomic change for Image Size or AI Upscale. A full-canvas
// pixel layer supplied by the upscaler needs no intermediate bicubic copy.
inline bool scaledState(const DocumentState &state, DocumentState &next, int w, int h, rs::Method method,
                        double resolution, bool resizeLayers = true) {
    const double resolution2 = resolution > 0 ? std::clamp(resolution, 1.0, 9600.0) : 0;
    ScaleJob job{rs::Grid(state.width, state.height, w, h, method, state.compositeLevels == 255 || state.compositeLevels == 32768 ? state.compositeLevels : 0)};
    job.xres = resolution2 > 0 ? resolution2 : state.xResolution;
    job.yres = resolution2 > 0 ? resolution2 : state.yResolution;
    job.state = &state;
    next = state;
    if (w != state.width || h != state.height) {
        bool ok = true;
        if (resizeLayers) {
            for (auto &l : next.layers) {
                LayerPtr scaled;
                ok = ok && scaleLayer(job, *l, &scaled);
                if (ok) l = std::move(scaled);
            }
        }
        if (!ok && job.unbounded) {
            // Values an integer document cannot hold: resample them as floats, never clipped.
            job = ScaleJob{rs::Grid(state.width, state.height, w, h, method, 0), false, job.xres, job.yres, &state};
            next = state;
            ok = true;
            for (auto &l : next.layers) {
                LayerPtr scaled;
                ok = ok && scaleLayer(job, *l, &scaled);
                if (ok) l = std::move(scaled);
            }
        }
        if (ok && next.selection) ok = bool(next.selection = scaleCanvas(job.grid, next.selection));
        for (auto &c : next.channels) {
            if (!ok || !c->pixels) continue;
            auto copy = std::make_shared<SavedChannel>(*c);
            copy->pixels = scaleCanvas(job.grid, c->pixels);
            ok = bool(copy->pixels);
            c = std::move(copy);
        }
        if (!ok) {
            refuse("Could not resize the image. It and its history were not changed.");
            return false;
        }
        scaleGuides(next, w, h);
        next.width = w;
        next.height = h;
    }
    if (resolution > 0) next.xResolution = next.yResolution = std::clamp(resolution, 1.0, 9600.0);
    return true;
}

}  // namespace

extern "C" {

// Image Size: every layer, mask, the selection and the channels resampled on one grid, as
// the reference editor does. interpolation: 0 nearest, 1 bilinear, 2 bicubic, 3 NoHalo, 4 LoHalo (others
// bicubic); resolution <= 0 leaves it.
int oma_image_scale(int w, int h, int interpolation, double resolution);
#if BRIDGE_HERE
int oma_image_scale(int w, int h, int interpolation, double resolution) {
    Document *d = doc();
    if (!d || !geometryFree() || w < 1 || h < 1 || w > 100000 || h > 100000 || uint64_t(w) * h > 268435456 || !std::isfinite(resolution))
        return 1;
    const DocumentState &state = d->state();
    const bool sameSize = w == state.width && h == state.height;
    if (sameSize && (resolution <= 0 || (resolution == state.xResolution && resolution == state.yResolution))) return 0;
    // Its progress, which cannot be stopped (as the reference editor’s Image Size).
    struct Progress {
        unsigned token = oma_core_progress_begin("Image Size", 0);
        ~Progress() { oma_core_progress_end(token); }
    } progress;
    if (!sameSize && geometryNeedsUndrawable(state)) return 1;
    const rs::Method method = interpolation >= 0 && interpolation <= 4 ? rs::Method(interpolation) : rs::Bicubic;
    DocumentState next;
    if (!scaledState(state, next, w, h, method, resolution)) return 1;
    d->commit("Image Size", std::move(next));
    d->invalidateAll();
    notifyWhole();
    Engine &e = engine();
    if (!sameSize && e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
    return 0;
}
#endif

// Canvas Size: the old canvas lands at (offsetX, offsetY) in the new one. fill < 0 leaves the new
// area clear; otherwise the reference editor’s Background (or, with none, each canvas-sized layer) grows
// over it in the legacy engine’s fill colour (0 foreground, 1 background, 2 middle grey, 3 white, 4 clear).
namespace bridge {
// The canvas made w x h with the old one landing at the offsets (Canvas Size, Crop): layers,
// masks, the selection, channels and guides moved; fill < 0 (or 4) leaves the new area
// transparent, otherwise the Background, or a layer that covered the canvas, is grown with it.
// Fill layers are drawn again over the new canvas. False when a fill cannot be.
inline bool resizeCanvas(DocumentState &next, int w, int h, int offsetX, int offsetY, int fill) {
    const DocumentState state = next;
    Colour colour{0, 0, 0, 0};
    const bool filled = fill >= 0 && canvasFill(fill, &colour, state);
    const bool hasBackground = backgroundOf(next) != nullptr;
    const Rect oldCanvas{0, 0, state.width, state.height};
    for (auto &l : next.layers) {
        auto copy = std::make_shared<Layer>(*l);
        translateLayer(*copy, offsetX, offsetY);
        // An unlinked raster mask keeps its place on the canvas, which moves with the image.
        if (copy->mask && !copy->mask->linked && !copy->mask->fromVector && !copy->mask->derived) {
            auto m = std::make_shared<LayerMask>(*copy->mask);
            m->x += offsetX;
            m->y += offsetY;
            copy->mask = std::move(m);
        }
        const bool grow = filled && (hasBackground ? l == next.layers.back() : (!l->isGroup && l->bounds() == oldCanvas));
        if (grow) {
            Surface grown(w, h);
            grown.fill({0, 0, w, h}, colour);
            std::vector<float> row(std::size_t(copy->pixels.width()) * 4);
            for (int y = 0; y < copy->pixels.height(); ++y) {
                copy->pixels.read({0, y, copy->pixels.width(), 1}, row.data());
                grown.write({copy->x, copy->y + y, copy->pixels.width(), 1}, row.data());
            }
            copy->pixels = std::move(grown);
            copy->x = copy->y = 0;
        }
        l = std::move(copy);
    }
    next.selection = shiftCanvas(next.selection, w, h, offsetX, offsetY);
    for (auto &c : next.channels) {
        auto copy = std::make_shared<SavedChannel>(*c);
        copy->pixels = shiftCanvas(c->pixels, w, h, offsetX, offsetY);
        c = std::move(copy);
    }
    shiftGuides(next, w, h, offsetX, offsetY);
    for (auto &p : next.paths) {
        auto moved = std::make_shared<DocPath>(*p);
        moved->records = paths::mapped(p->records.data(), p->records.size(), [&](double &x, double &y) { x += offsetX; y += offsetY; },
                                       state.width, state.height, w, h);
        p = std::move(moved);
    }
    next.width = w;
    next.height = h;
    std::vector<int> fills;
    std::function<void(const std::vector<LayerPtr> &)> walk = [&](const std::vector<LayerPtr> &layers) {
        for (const auto &l : layers) {
            if (fillKindOf(l.get()) && !l->alphaIsShape) fills.push_back(l->id);
            walk(l->children);
        }
    };
    walk(next.layers);
    const DocumentState drawnIn = next;
    for (int id : fills) {
        bool drawn = true;
        editLayer(next, id, [&](Layer &l) { drawn = redrawFill(drawnIn, l); });
        if (!drawn) return false;
    }
    return true;
}
}  // namespace

int oma_image_resize(int w, int h, int offsetX, int offsetY, int fill);
#if BRIDGE_HERE
int oma_image_resize(int w, int h, int offsetX, int offsetY, int fill) {
    Document *d = doc();
    if (!d || !geometryFree() || w < 1 || h < 1 || w > 100000 || h > 100000 || uint64_t(w) * h > 268435456) return 1;
    const DocumentState &state = d->state();
    if (w == state.width && h == state.height && offsetX == 0 && offsetY == 0) return 0;
    DocumentState next = state;
    if (!resizeCanvas(next, w, h, offsetX, offsetY, fill)) return 1;
    d->commit("Canvas Size", std::move(next));
    d->invalidateAll();
    notifyWhole();
    Engine &e = engine();
    if (e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
    return 0;
}
#endif

int oma_image_rotate(int quarterTurns);
#if BRIDGE_HERE
int oma_image_rotate(int quarterTurns) {
    if (quarterTurns < 1 || quarterTurns > 3) return 1;
    return turnImage(quarterTurns, "Rotate Canvas");
}
#endif

int oma_image_flip(int vertical);
#if BRIDGE_HERE
int oma_image_flip(int vertical) { return turnImage(vertical ? 5 : 4, "Flip Canvas"); }
#endif

// Straighten: one layer turned about its centre (positive clockwise on screen), grown to keep
// every pixel, sampled bilinearly in premultiplied light.
int oma_layer_rotate(int id, double degrees);
#if BRIDGE_HERE
int oma_layer_rotate(int id, double degrees) {
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !geometryFree() || !l || l->isGroup || l->isAdjustment || !std::isfinite(degrees)) return 1;
    if (l->locks & (kLockPixels | kLockPosition | kLockAll)) {
        refuse("The layer is locked.");
        return 1;
    }
    const int w = l->pixels.width(), h = l->pixels.height();
    if (w <= 0 || h <= 0) return 1;
    const double a = degrees * M_PI / 180, c = std::cos(a), s = std::sin(a);
    const double cx = l->x + w / 2.0, cy = l->y + h / 2.0;
    const double hw = (std::fabs(c) * w + std::fabs(s) * h) / 2, hh = (std::fabs(s) * w + std::fabs(c) * h) / 2;
    const int x0 = int(std::floor(cx - hw + 1e-9)), y0 = int(std::floor(cy - hh + 1e-9));
    const int nw = int(std::ceil(cx + hw - 1e-9)) - x0, nh = int(std::ceil(cy + hh - 1e-9)) - y0;
    if (nw < 1 || nh < 1 || uint64_t(nw) * nh > 268435456) return 1;
    rs::Plane src = planeOf(l->pixels, l->x, l->y);
    for (std::size_t i = 0; i < src.v.size(); i += 4)
        for (int k = 0; k < 3; ++k) src.v[i + k] *= src.v[i + 3];
    auto sample = [&](int x, int y, int k) { return x < 0 || y < 0 || x >= w || y >= h ? 0.f : src.row(y)[std::size_t(x) * 4 + k]; };
    rs::Plane out(x0, y0, nw, nh, 4);
    for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x) {
            // Back from the new pixel's centre to the old layer's pixels.
            const double px = x0 + x + .5 - cx, py = y0 + y + .5 - cy;
            const double sx = c * px + s * py + w / 2.0 - .5, sy = -s * px + c * py + h / 2.0 - .5;
            const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
            const float fx = float(sx - ix), fy = float(sy - iy);
            float *o = out.row(y) + std::size_t(x) * 4;
            for (int k = 0; k < 4; ++k)
                o[k] = (sample(ix, iy, k) * (1 - fx) + sample(ix + 1, iy, k) * fx) * (1 - fy) +
                       (sample(ix, iy + 1, k) * (1 - fx) + sample(ix + 1, iy + 1, k) * fx) * fy;
            if (o[3] > 1e-6f)
                for (int k = 0; k < 3; ++k) o[k] = std::clamp(o[k] / o[3], 0.f, 1.f);
            o[3] = std::clamp(o[3], 0.f, 1.f);
        }
    DocumentState next = d->state();
    // Type turns as type: about the same centre, drawn again.
    const double turn[6] = {c, -s, cx - c * cx + s * cy, s, c, cy - s * cx - c * cy};
    const DocumentState before = next;
    editLayer(next, id, [&](Layer &layer) {
        if (layer.text && transformTextLayer(layer, turn, next.xResolution, next.yResolution)) return;
        rasterizeText(layer);
        layer.pixels = surfaceOf(out);
        layer.x = x0;
        layer.y = y0;
        layer.effectShape.reset();
        // A Smart Object turns its placement and draws again from its source.
        if (layer.smart) transformSmartLayer(layer, turn, before, false);
    });
    d->commit("Straighten", std::move(next));
    notify();
    return 0;
}
#endif

}  // extern "C"
