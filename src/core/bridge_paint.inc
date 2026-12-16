// The paint tools' settings and the stroke itself, on the engine's own paint core (paint.h).
// Included at the end of bridge_core.cpp.

#include <random>

#include "brushes.h"
#include "paint.h"
#include "retouch.h"

namespace bridge {

struct BrushSettings {
    double size = 40, opacity = 1, flow = 1, hardness = 1, spacing = 0.1, force = 0.5;
    int blend = 0;
    bool smoothing = false;
    int smoothingQuality = 20;
    double smoothingFactor = 50;
    // Dynamics: tool settings, separate from a tip. pressure: bit 1 size, bit 2 opacity.
    bool dynamics = false;
    int pressure = 3;
    double minSize = 0, scatter = 0, angleJitter = 0;
    std::vector<double> curves[2] = {{0, 0, 1, 1}, {0, 0, 1, 1}};
    // Tools that arrive with the retouch tools keep their settings already.
    int inkBlob = 0;
    double inkAspect = 1, inkAngle = 0, inkTilt = 0;
    int burn = 0, range = 1;
    double exposure = 50;
    int sharpen = 0;
    double rate = 50;
    bool cloneSource = false;
    bool saturate = false;
    double cloneX = 0, cloneY = 0;
    int cloneLayer = -1;         // the source pins to the layer selected when it was set
    bool cloneAligned = false;   // Aligned: the first stroke fixes the offset for the ones after
    int cloneOffsetX = 0, cloneOffsetY = 0;
};
inline BrushSettings g_brush;

// A stroke in progress: the document, what it paints, what that was when the stroke began, and
// the stroke's coverage so far.
struct Stroke {
    enum Target { Pixels, Mask, QuickMask };
    // Paint lays a colour; Retouch lays a colour worked out from the pixel underneath (Clone,
    // Dodge and Burn); Live tools change a copy of the target dab by dab, each dab reading what
    // the last one left (Smudge, Blur and Sharpen, Heal).
    enum Kind { Paint, Retouch, Live };
    Kind kind = Paint;
    bool active = false;
    Document *document = nullptr;
    int tool = 0, layer = -1;
    Target target = Pixels;
    LayerPtr start;              // the layer as the stroke found it (grown to the canvas when painting)
    SavedChannelPtr startMask;   // Quick Mask as the stroke found it
    // Painting the Smart Filters' shared mask: it is painted as a layer mask (start->mask is it as
    // the stroke found it), and each step puts it back into the filter stack.
    bool filterMask = false;
    std::shared_ptr<const LayerMask> proxy;
    // The pixel mask sits in the layer's second slot (a vector mask's render holds the first):
    // start->mask is still the mask painted, and each step puts it back where it came from.
    bool maskSecond = false;
    SelectionPtr selection;
    Colour colour{0, 0, 0, 1};   // in the document's values
    float level = 0;             // the grey a mask or Quick Mask is painted with
    bool erase = false, keepAlpha = false, build = false, grew = false;
    Tip tip;                     // a parametric tip; for a bitmap tip, its size and Pencil edges
    std::shared_ptr<const BrushEntry> brush;   // the library tip
    int pipeIndex[4] = {0, 0, 0, 0};
    bool invertLevel = false;    // Quick Mask that shows selected areas takes inverse greys
    StrokeBuffer buffer;
    DabSpacer spacer;
    std::unique_ptr<Smoother> smoother;
    std::mt19937 random{20261103};
    StrokePoint last;
    Rect pending;
    // A live tool's copy of the target, at (workX, workY) on the canvas.
    Surface work;
    int workX = 0, workY = 0;
    // Clone and Heal: what they copy from, at (sourceX, sourceY), and the offset from a painted
    // pixel to its source. A grey source is a layer's colours read as a mask's grey.
    Surface source;
    int sourceX = 0, sourceY = 0, offsetX = 0, offsetY = 0;
    bool sourceGrey = false;
    PreparedTile pattern;
    Colour backgroundSample{};
    float tolerance = 0;
    bool saturate = false;
    // The Smudge's carried paint, premultiplied, smudgeSize pixels square.
    int smudgeSize = 0;
    std::vector<float> carried;
    // Options read when the stroke starts.
    bool burn = false, sharpen = false;
    int range = 1;
    double exposure = 0.5, rate = 0.5;
};
inline Stroke g_stroke;
inline bool strokeActive() { return g_stroke.active; }

inline const char *strokeName(const Stroke &s) {
    switch (s.tool) {
    case OMA_TOOL_PENCIL: return "Pencil";
    case OMA_TOOL_ERASER: return "Eraser";
    case OMA_TOOL_AIRBRUSH: return "Airbrush";
    case OMA_TOOL_SMUDGE: return "Smudge Tool";
    case OMA_TOOL_CLONE: return "Clone Stamp";
    case OMA_TOOL_HISTORY_BRUSH: return "History Brush";
    case OMA_TOOL_PATTERN_STAMP: return "Pattern Stamp";
    case OMA_TOOL_BACKGROUND_ERASER: return "Background Eraser";
    case OMA_TOOL_SPONGE: return "Sponge";
    case OMA_TOOL_HEAL: return "Healing Brush";
    case OMA_TOOL_DODGEBURN: return s.burn ? "Burn Tool" : "Dodge Tool";
    case OMA_TOOL_CONVOLVE: return s.sharpen ? "Sharpen Tool" : "Blur Tool";
    case OMA_TOOL_INK: return "Ink";
    default: return "Brush Tool";
    }
}

inline double sizeFactor(double pressure) {
    if (!g_brush.dynamics || !(g_brush.pressure & 1)) return 1;
    return g_brush.minSize + (1 - g_brush.minSize) * curveValue(g_brush.curves[0], pressure);
}
inline double opacityFactor(double pressure) {
    if (!g_brush.dynamics || !(g_brush.pressure & 2)) return 1;
    return curveValue(g_brush.curves[1], pressure);
}

// Mixes q into p by m, both straight RGBA: premultiplied, so a transparent pixel brings no colour;
// with alpha kept, colour only.
inline void mixPixel(float *p, const float *q, float m, bool keepAlpha) {
    if (keepAlpha) {
        for (int k = 0; k < 3; ++k) p[k] += (q[k] - p[k]) * m;
        return;
    }
    const float a = p[3] + (q[3] - p[3]) * m;
    for (int k = 0; k < 3; ++k) {
        const float c = p[k] * p[3] + (q[k] * q[3] - p[k] * p[3]) * m;
        p[k] = a > 1e-6f ? std::clamp(c / a, 0.f, 1.f) : q[k];
    }
    p[3] = std::clamp(a, 0.f, 1.f);
}

// Clone and Heal's source under a canvas rect, straight RGBA; a grey source as grey.
inline void readSource(const Stroke &s, const Rect &r, float *out) {
    s.source.read({r.x + s.offsetX - s.sourceX, r.y + s.offsetY - s.sourceY, r.w, r.h}, out);
    if (!s.sourceGrey) return;
    for (std::size_t i = 0; i < std::size_t(r.w) * r.h; ++i) {
        float *q = out + i * 4;
        q[0] = q[1] = q[2] = 0.2126f * q[0] + 0.7152f * q[1] + 0.0722f * q[2];
    }
}

// One dab of a live tool: reads the work copy under the dab, works it, and mixes the result back
// by the dab's coverage, the brush opacity and the selection.
inline void liveDab(Stroke &s, const Coverage &dab, double pressure, double cx, double cy) {
    const DocumentState &state = s.document->state();
    const Rect canvas{0, 0, state.width, state.height};
    Rect box = dab.rect;
    if (s.tool == OMA_TOOL_SMUDGE) {
        const int n = s.smudgeSize;
        box = {int(std::floor(cx)) - n / 2, int(std::floor(cy)) - n / 2, n, n};
    } else if (s.tool == OMA_TOOL_HEAL) {
        box = {box.x - 1, box.y - 1, box.w + 2, box.h + 2};   // a ring the brush leaves alone
    }
    const Rect area = box.intersected(canvas);
    if (area.empty()) return;
    const float strength = float(g_brush.opacity * opacityFactor(pressure));
    const Coverage within = s.selection ? readSelection(s.selection, area) : Coverage();
    auto weight = [&](int x, int y) {
        float m = dab.at(x, y) * strength;
        if (s.selection) m *= within.at(x, y);
        return m;
    };
    const bool keepAlpha = s.keepAlpha || s.target == Stroke::Mask;
    const std::size_t n = std::size_t(box.w) * box.h;
    std::vector<float> now(n * 4), out(n * 4);
    s.work.read({box.x - s.workX, box.y - s.workY, box.w, box.h}, now.data());
    if (s.tool == OMA_TOOL_SMUDGE) {
        // the legacy engine’s smudge: the carried paint takes on part of what is under it, then is laid down.
        if (s.carried.empty()) {
            s.carried.resize(n * 4);
            for (std::size_t i = 0; i < n; ++i) {
                const float a = now[i * 4 + 3];
                for (int k = 0; k < 3; ++k) s.carried[i * 4 + std::size_t(k)] = now[i * 4 + std::size_t(k)] * a;
                s.carried[i * 4 + 3] = a;
            }
            return;
        }
        const float keep = 0.5f;
        for (std::size_t i = 0; i < n; ++i) {
            const float a = now[i * 4 + 3];
            float *c = &s.carried[i * 4];
            for (int k = 0; k < 3; ++k) c[k] = keep * c[k] + (1 - keep) * now[i * 4 + std::size_t(k)] * a;
            c[3] = keep * c[3] + (1 - keep) * a;
            float *o = &out[i * 4];
            for (int k = 0; k < 3; ++k) o[k] = c[3] > 1e-6f ? std::clamp(c[k] / c[3], 0.f, 1.f) : now[i * 4 + std::size_t(k)];
            o[3] = c[3];
        }
    } else if (s.tool == OMA_TOOL_CONVOLVE) {
        std::vector<float> around(std::size_t(box.w + 2) * (box.h + 2) * 4);
        s.work.read({box.x - 1 - s.workX, box.y - 1 - s.workY, box.w + 2, box.h + 2}, around.data());
        // Past the canvas edge the edge pixel carries on, so blurring there keeps the edge opaque.
        const int stride = box.w + 2;
        for (int y = 0; y < box.h + 2; ++y)
            for (int x = 0; x < stride; ++x) {
                const int cx0 = std::clamp(box.x - 1 + x, 0, canvas.w - 1), cy0 = std::clamp(box.y - 1 + y, 0, canvas.h - 1);
                const int sx = cx0 - (box.x - 1), sy = cy0 - (box.y - 1);
                if (sx == x && sy == y) continue;
                if (sx >= 0 && sy >= 0 && sx < stride && sy < box.h + 2) {
                    std::copy_n(&around[(std::size_t(sy) * stride + std::size_t(sx)) * 4], 4, &around[(std::size_t(y) * stride + std::size_t(x)) * 4]);
                } else {
                    const Colour c = s.work.pixel(cx0 - s.workX, cy0 - s.workY);
                    for (int k = 0; k < 4; ++k) around[(std::size_t(y) * stride + std::size_t(x)) * 4 + std::size_t(k)] = c[k];
                }
            }
        convolve3(around.data(), box.w, box.h, convolveKernel(s.sharpen, s.rate), out.data());
    } else {   // Heal
        std::vector<float> source(n * 4), mask(n);
        readSource(s, box, source.data());
        for (int y = 0; y < box.h; ++y)
            for (int x = 0; x < box.w; ++x) mask[std::size_t(y) * box.w + std::size_t(x)] = dab.at(box.x + x, box.y + y);
        healPatch(source.data(), now.data(), mask.data(), box.w, box.h, out.data());
    }
    for (int y = area.y; y < area.y + area.h; ++y)
        for (int x = area.x; x < area.x + area.w; ++x) {
            const float m = weight(x, y);
            if (m <= 0) continue;
            const std::size_t i = (std::size_t(y - box.y) * box.w + std::size_t(x - box.x)) * 4;
            mixPixel(&now[i], &out[i], m, keepAlpha);
        }
    std::vector<float> row(std::size_t(area.w) * 4);
    for (int y = area.y; y < area.y + area.h; ++y) {
        std::copy_n(&now[(std::size_t(y - box.y) * box.w + std::size_t(area.x - box.x)) * 4], row.size(), row.data());
        s.work.write({area.x - s.workX, y - s.workY, area.w, 1}, row.data());
    }
    s.pending = s.pending.united(area);
}

// One dab at a stroke point: its size, angle and place from the dynamics, into the stroke buffer.
inline void placeDab(Stroke &s, const StrokePoint &p) {
    const double size = std::max(s.tip.diameter * sizeFactor(p.pressure), 0.0);
    double x = p.x, y = p.y, jitter = 0;
    if (g_brush.dynamics && g_brush.angleJitter > 0)
        jitter = std::uniform_real_distribution<double>(-g_brush.angleJitter, g_brush.angleJitter)(s.random);
    if (g_brush.dynamics && g_brush.scatter > 0) {
        // Across the stroke's direction, up to scatter tip radii either side.
        double dx = p.x - s.last.x, dy = p.y - s.last.y;
        const double length = std::hypot(dx, dy);
        if (length > 0) { dx /= length; dy /= length; } else { dx = 1; dy = 0; }
        const double offset = std::uniform_real_distribution<double>(-1, 1)(s.random) * g_brush.scatter * size / 2;
        x += -dy * offset;
        y += dx * offset;
    }
    s.last = p;
    if (size <= 0) return;
    const DocumentState &state = s.document->state();
    const Brush &b = s.brush->data;
    Coverage coverage;
    std::vector<float> colour;   // a colour tip's, 4 values a pixel: document values and a mask grey
    if (b.kind == Brush::Generated || s.tool == OMA_TOOL_INK) {
        Tip tip = s.tip;
        tip.diameter = size;
        tip.angle += jitter;
        coverage = dab(tip, x, y);
    } else {
        int frame = 0;
        double frameSize = size;
        if (b.kind == Brush::Pipe) {
            const double *axes = engine().axes;
            frame = pipePick(b.pipe, s.pipeIndex, {p.pressure, axes[0], axes[1], axes[2], axes[3]}, s.random);
            // Frames keep their sizes relative to the first.
            const BrushBitmap &first = b.pipe.frames.front(), &f = b.pipe.frames[std::size_t(frame)];
            frameSize = size * std::max(f.width, f.height) / std::max(first.width, first.height);
        }
        const std::shared_ptr<const TipImage> image = tipImage(*s.brush, frame);
        if (!image) return;
        std::vector<float> linear;
        coverage = image->dab(frameSize, jitter, x, y, s.tip.aliased,
                              image->colour() && !s.erase && s.kind == Stroke::Paint ? &linear : nullptr);
        if (!linear.empty()) {
            const std::size_t n = coverage.values.size();
            colour.resize(n * 4);
            for (std::size_t i = 0; i < n; ++i) {
                for (int k = 0; k < 3; ++k) colour[i * 4 + std::size_t(k)] = linear[i * 3 + std::size_t(k)];
                colour[i * 4 + 3] = 1;
            }
            state.encoding->fromLinear(colour.data(), n);
            for (std::size_t i = 0; i < n; ++i) {
                const double srgb[3] = {srgbEncode(linear[i * 3]), srgbEncode(linear[i * 3 + 1]), srgbEncode(linear[i * 3 + 2])};
                const float level = float(grey(srgb));
                colour[i * 4 + 3] = s.invertLevel ? 1 - level : level;
            }
        }
    }
    if (s.kind == Stroke::Live) {
        liveDab(s, coverage, p.pressure, x, y);
        return;
    }
    s.buffer.deposit(coverage, g_brush.opacity * opacityFactor(p.pressure), g_brush.flow, s.build, state.width, state.height,
                     colour.empty() ? nullptr : colour.data());
    s.pending = s.pending.united(coverage.rect.intersected({0, 0, state.width, state.height}));
}

// Takes the stroke under way back: the target, and the history, as they were before it.
inline void cancelStroke() {
    Stroke &s = g_stroke;
    if (!s.active) return;
    if (documentOpen(s.document) && s.document->inAction()) {
        s.document->endAction(true);
        if (doc() == s.document) notify();
    }
    g_stroke = Stroke();
}

// Ends the stroke under way, keeping what it laid. Its history step closes on its own document
// even when another has come forward since: an open step would stop that document's undo and
// hide its later edits from the unsaved-changes check.
inline void applyStroke(Stroke &s);
inline void finishStroke() {
    Stroke &s = g_stroke;
    if (!s.active) return;
    if (doc() == s.document) {
        applyStroke(s);
        s.document->endAction(false);
        notify();
    } else if (documentOpen(s.document) && s.document->inAction()) {
        s.document->endAction(false);
    }
    g_stroke = Stroke();
}

// The stroke's result over its pending area, from what the target held when it began: the
// stroke's coverage, through the selection, paints the colour, takes pixels away, or sets the mask.
inline void applyStroke(Stroke &s) {
    const Rect area = s.pending;
    s.pending = {};
    if (area.empty()) return;
    Document *d = s.document;
    DocumentState next = d->state();
    if (s.kind == Stroke::Live && s.filterMask) {
        LayerMask mask = *s.proxy;
        mask.pixels = s.work;
        mask.x = s.workX;
        mask.y = s.workY;
        s.proxy = std::make_shared<LayerMask>(std::move(mask));
        if (!putFilterMask(next, s.layer, *s.proxy, nullptr)) return;
        d->commit(strokeName(s), std::move(next));
        notify(false);
        return;
    }
    if (s.kind == Stroke::Live) {
        // The work copy is the result; its untouched tiles are the layer's own.
        editLayer(next, s.layer, [&](Layer &layer) {
            if (s.target == Stroke::Mask) {
                MaskPtr &slot = s.maskSecond ? layer.secondMask : layer.mask;
                if (!slot) return;
                LayerMask mask = *slot;
                mask.pixels = s.work;
                mask.x = s.workX;
                mask.y = s.workY;
                slot = std::make_shared<LayerMask>(std::move(mask));
            } else {
                layer.pixels = s.work;
                layer.x = s.workX;
                layer.y = s.workY;
            }
        });
        d->commit(strokeName(s), std::move(next));
        notify(false);
        return;
    }
    const Coverage within = s.selection ? readSelection(s.selection, area) : Coverage();
    // The stroke's coverage along one row of the area, through the selection.
    std::vector<float> cover(std::size_t(area.w));
    auto coverRow = [&](int y) {
        s.buffer.readRow(area.x, y, area.w, cover.data());
        if (s.selection)
            for (int x = 0; x < area.w; ++x) cover[std::size_t(x)] *= within.at(area.x + x, y);
    };
    std::vector<float> rgba(std::size_t(area.w) * 4);
    // A colour tip's colours and mask greys along the row.
    const bool tinted = s.buffer.hasColour();
    std::vector<float> hue(tinted ? std::size_t(area.w) * 4 : 0);
    auto hueRow = [&](int y) {
        if (tinted) s.buffer.readColourRow(area.x, y, area.w, hue.data());
    };
    auto level = [&](int x) { return tinted ? hue[std::size_t(x) * 4 + 3] : s.level; };
    const bool tonal = s.tool == OMA_TOOL_DODGEBURN || s.tool == OMA_TOOL_SPONGE;
    std::vector<float> dodged(tonal ? std::size_t(area.w) * 4 : 0);
    const bool sampled = s.tool == OMA_TOOL_CLONE || s.tool == OMA_TOOL_HISTORY_BRUSH || s.tool == OMA_TOOL_PATTERN_STAMP;
    std::vector<float> source(sampled ? std::size_t(area.w) * 4 : 0);
    auto sourceRow = [&](int y) {
        if (s.tool == OMA_TOOL_PATTERN_STAMP) {
            const PreparedTile &tile = s.pattern;
            const auto *row = tile.rgba.data() + std::size_t(y % tile.h) * tile.w * 4;
            for (int x = 0; x < area.w; ++x)
                std::copy_n(row + ((area.x + x) % tile.w) * 4, 4, source.data() + x * 4);
        } else if (sampled) readSource(s, {area.x, y, area.w, 1}, source.data());
    };
    // A mask's greys over the area, from the mask as the stroke found it.
    auto paintMask = [&](LayerMask &mask) {
        const LayerMask &before = *s.start->mask;
        for (int y = area.y; y < area.y + area.h; ++y) {
            coverRow(y);
            hueRow(y);
            sourceRow(y);
            before.pixels.read({area.x - before.x, y - before.y, area.w, 1}, rgba.data());
            for (int x = 0; x < area.w; ++x) {
                float &v = rgba[std::size_t(x) * 4];
                const float m = cover[std::size_t(x)];
                if (s.tool == OMA_TOOL_DODGEBURN) v += (dodgeBurn(v, s.burn, s.range, s.exposure) - v) * m;
                else if (s.tool == OMA_TOOL_CLONE) v += (source[std::size_t(x) * 4] - v) * m * source[std::size_t(x) * 4 + 3];
                else v += (level(x) - v) * m;
                rgba[std::size_t(x) * 4 + 1] = rgba[std::size_t(x) * 4 + 2] = v;
                rgba[std::size_t(x) * 4 + 3] = 1;
            }
            mask.pixels.write({area.x - mask.x, y - mask.y, area.w, 1}, rgba.data());
        }
    };
    if (s.target == Stroke::Mask && s.filterMask) {
        LayerMask mask = *s.proxy;
        paintMask(mask);
        s.proxy = std::make_shared<LayerMask>(std::move(mask));
        if (!putFilterMask(next, s.layer, *s.proxy, nullptr)) return;
    } else if (s.target == Stroke::QuickMask) {
        if (!next.quickMask || next.channels.empty()) return;
        // The channel's surface shares every tile the stroke has not reached.
        const SavedChannel &now = *next.channels.front();
        auto surface = now.pixels ? std::make_shared<Surface>(*now.pixels) : std::make_shared<Surface>(next.width, next.height);
        const Surface *before = s.startMask->pixels.get();
        for (int y = area.y; y < area.y + area.h; ++y) {
            coverRow(y);
            hueRow(y);
            if (before) before->read({area.x, y, area.w, 1}, rgba.data());
            else std::fill(rgba.begin(), rgba.end(), 0.f);
            for (int x = 0; x < area.w; ++x) {
                float *p = &rgba[std::size_t(x) * 4];
                p[0] += (level(x) - p[0]) * cover[std::size_t(x)];
                p[1] = p[2] = p[3] = 0;
            }
            surface->write({area.x, y, area.w, 1}, rgba.data());
        }
        auto mask = std::make_shared<SavedChannel>(now);
        mask->pixels = std::move(surface);
        next.channels.front() = std::move(mask);
    } else {
        editLayer(next, s.layer, [&](Layer &layer) {
            if (s.target == Stroke::Mask) {
                MaskPtr &slot = s.maskSecond ? layer.secondMask : layer.mask;
                if (!slot || !s.start->mask) return;
                LayerMask mask = *slot;
                paintMask(mask);
                slot = std::make_shared<LayerMask>(std::move(mask));
                return;
            }
            const Layer &before = *s.start;
            for (int y = area.y; y < area.y + area.h; ++y) {
                coverRow(y);
                hueRow(y);
                sourceRow(y);
                before.pixels.read({area.x - before.x, y - before.y, area.w, 1}, rgba.data());
                if (tonal) {
                    // legacy dodges and burns perceptual values: through sRGB's curve and back.
                    std::copy(rgba.begin(), rgba.end(), dodged.begin());
                    next.encoding->toLinear(dodged.data(), std::size_t(area.w));
                    for (int x = 0; x < area.w; ++x) {
                        if (s.tool == OMA_TOOL_SPONGE) {
                            float *v = dodged.data() + x * 4;
                            const float lum = .2126f * v[0] + .7152f * v[1] + .0722f * v[2];
                            // Limit the gain together across channels to keep hue and HDR highlights.
                            float amount = s.saturate ? 2.f : 0.f;
                            for (int k = 0; k < 3; ++k)
                                if (v[k] < lum && lum > 0) amount = std::min(amount, lum / (lum - v[k]));
                            for (int k = 0; k < 3; ++k) v[k] = lum + (v[k] - lum) * amount;
                            continue;
                        }
                        for (int k = 0; k < 3; ++k) {
                            float &v = dodged[std::size_t(x) * 4 + std::size_t(k)];
                            v = srgbDecode(dodgeBurn(srgbEncode(v), s.burn, s.range, s.exposure));
                        }
                    }
                    next.encoding->fromLinear(dodged.data(), std::size_t(area.w));
                }
                for (int x = 0; x < area.w; ++x) {
                    const float m = cover[std::size_t(x)];
                    if (m <= 0) continue;
                    float *p = &rgba[std::size_t(x) * 4];
                    if (tonal) {
                        for (int k = 0; k < 3; ++k) p[k] += (dodged[std::size_t(x) * 4 + std::size_t(k)] - p[k]) * m;
                        continue;
                    }
                    if (s.tool == OMA_TOOL_BACKGROUND_ERASER) {
                        float distance = 0;
                        for (int k = 0; k < 3; ++k)
                            distance = std::max(distance, std::abs(p[k] - s.backgroundSample[k]));
                        if (distance <= s.tolerance) p[3] *= 1 - m;
                        continue;
                    }
                    if (s.tool == OMA_TOOL_HISTORY_BRUSH) {
                        const float *q = source.data() + x * 4;
                        const float a = p[3] * (1 - m) + q[3] * m;
                        if (a > 0)
                            for (int k = 0; k < 3; ++k) p[k] += (q[k] - p[k]) * q[3] * m / a;
                        if (!s.keepAlpha) p[3] = a;
                        continue;
                    }
                    if (s.tool == OMA_TOOL_CLONE || s.tool == OMA_TOOL_PATTERN_STAMP) {
                        // The source is painted over what is there; where it is clear, nothing is.
                        const float *q = &source[std::size_t(x) * 4];
                        const float mm = m * q[3];
                        if (s.keepAlpha) {
                            for (int k = 0; k < 3; ++k) p[k] += (q[k] - p[k]) * mm;
                        } else {
                            const float a = mm + p[3] * (1 - mm);
                            for (int k = 0; k < 3; ++k) p[k] = a > 0 ? (q[k] * mm + p[k] * p[3] * (1 - mm)) / a : q[k];
                            p[3] = a;
                        }
                        continue;
                    }
                    const float *c = tinted ? &hue[std::size_t(x) * 4] : &s.colour[0];
                    if (s.keepAlpha) {
                        for (int k = 0; k < 3; ++k) p[k] += (c[k] - p[k]) * m;
                    } else if (s.erase) {
                        p[3] *= 1 - m;
                    } else {
                        const float a = m + p[3] * (1 - m);
                        for (int k = 0; k < 3; ++k) p[k] = a > 0 ? (c[k] * m + p[k] * p[3] * (1 - m)) / a : c[k];
                        p[3] = a;
                    }
                }
                layer.pixels.write({area.x - layer.x, y - layer.y, area.w, 1}, rgba.data());
            }
        });
    }
    d->commit(strokeName(s), std::move(next));
    notify(false);
}

}  // namespace

extern "C" {

// ---- the brush's settings ----
int oma_sponge_saturate(void);
void oma_sponge_set_saturate(int on);
int oma_history_brush_source(int index);
const char *oma_history_brush_source_name(void);
#if BRIDGE_HERE
int oma_sponge_saturate(void) { return g_brush.saturate; }
void oma_sponge_set_saturate(int on) { g_brush.saturate = on != 0; }
int oma_history_brush_source(int index) {
    auto *d = doc();
    if (!d || d->state().selected.size() != 1 || strokeActive()) return 1;
    const auto *past = d->historyAt(index);
    const auto &now = d->state();
    const auto *layer = past ? findLayer(*past, now.selected.front()) : nullptr;
    if (!layer || layer->isGroup || layer->isAdjustment || past->width != now.width || past->height != now.height ||
        past->encoding != now.encoding) {
        refuse("Choose a history state with the same layer, canvas size and colour profile.");
        return 1;
    }
    const auto name = index == 0 ? std::string("Original") : d->undoName(d->undoCount() - index);
    d->brushSource = {layer->pixels, layer->id, layer->x, layer->y, past->width, past->height, past->encoding, name};
    return 0;
}
const char *oma_history_brush_source_name(void) {
    const auto *d = doc();
    return d && d->brushSource.matches(d->state()) ? d->brushSource.name.c_str() : "";
}
#endif
void oma_brush_set_size(double size);
#if BRIDGE_HERE
void oma_brush_set_size(double size) { if (std::isfinite(size)) g_brush.size = std::clamp(size, 1.0, 1000.0); }
#endif
double oma_brush_get_size(void);
#if BRIDGE_HERE
double oma_brush_get_size(void) { return g_brush.size; }
#endif
void oma_brush_set_opacity(double opacity);
#if BRIDGE_HERE
void oma_brush_set_opacity(double opacity) { if (std::isfinite(opacity)) g_brush.opacity = std::clamp(opacity, 0.0, 1.0); }
#endif
double oma_brush_get_opacity(void);
#if BRIDGE_HERE
double oma_brush_get_opacity(void) { return g_brush.opacity; }
#endif
void oma_brush_set_flow(double flow);
#if BRIDGE_HERE
void oma_brush_set_flow(double flow) { if (std::isfinite(flow)) g_brush.flow = std::clamp(flow, 0.0, 1.0); }
#endif
double oma_brush_get_flow(void);
#if BRIDGE_HERE
double oma_brush_get_flow(void) { return g_brush.flow; }
#endif
void oma_brush_set_hardness(double hardness);
#if BRIDGE_HERE
void oma_brush_set_hardness(double hardness) { if (std::isfinite(hardness)) g_brush.hardness = std::clamp(hardness, 0.0, 1.0); }
#endif
double oma_brush_get_hardness(void);
#if BRIDGE_HERE
double oma_brush_get_hardness(void) { return g_brush.hardness; }
#endif
void oma_brush_set_force(double force);
#if BRIDGE_HERE
void oma_brush_set_force(double force) { if (std::isfinite(force)) g_brush.force = std::clamp(force, 0.0, 1.0); }
#endif
double oma_brush_get_force(void);
#if BRIDGE_HERE
double oma_brush_get_force(void) { return g_brush.force; }
#endif
void oma_brush_set_spacing(double spacing);
#if BRIDGE_HERE
void oma_brush_set_spacing(double spacing) { if (std::isfinite(spacing)) g_brush.spacing = std::clamp(spacing, 0.01, 5.0); }
#endif
double oma_brush_get_spacing(void);
#if BRIDGE_HERE
double oma_brush_get_spacing(void) { return g_brush.spacing; }
#endif
int oma_brush_set_blend_index(int i);
#if BRIDGE_HERE
int oma_brush_set_blend_index(int i) {
    if (i < 0 || i >= oma_blend_mode_count()) return 1;
    g_brush.blend = i;
    return 0;
}
#endif
int oma_brush_get_blend_index(void);
#if BRIDGE_HERE
int oma_brush_get_blend_index(void) { return g_brush.blend; }
#endif
void oma_brush_set_smoothing(int on, int quality, double factor);
#if BRIDGE_HERE
void oma_brush_set_smoothing(int on, int quality, double factor) {
    g_brush.smoothing = on != 0;
    g_brush.smoothingQuality = std::clamp(quality, 1, 100);
    g_brush.smoothingFactor = std::isfinite(factor) ? std::clamp(factor, 3.0, 1000.0) : 50.0;
}
#endif
void oma_brush_get_smoothing(int *on, int *quality, double *factor);
#if BRIDGE_HERE
void oma_brush_get_smoothing(int *on, int *quality, double *factor) {
    if (on) *on = g_brush.smoothing;
    if (quality) *quality = g_brush.smoothingQuality;
    if (factor) *factor = g_brush.smoothingFactor;
}
#endif
void oma_colors_swap(void);
#if BRIDGE_HERE
void oma_colors_swap(void) {
    double *f = engine().foreground, *b = engine().background;
    for (int k = 0; k < 3; ++k) std::swap(f[k], b[k]);
}
#endif
void oma_colors_default(void);
#if BRIDGE_HERE
void oma_colors_default(void) {
    for (int k = 0; k < 3; ++k) {
        engine().foreground[k] = 0;
        engine().background[k] = 1;
    }
}
#endif

int oma_dynamics_get_enabled(void);
#if BRIDGE_HERE
int oma_dynamics_get_enabled(void) { return g_brush.dynamics; }
#endif
void oma_dynamics_set_enabled(int on);
#if BRIDGE_HERE
void oma_dynamics_set_enabled(int on) { g_brush.dynamics = on != 0; }
#endif
int oma_dynamics_get_pressure(void);
#if BRIDGE_HERE
int oma_dynamics_get_pressure(void) { return g_brush.pressure; }
#endif
void oma_dynamics_set_pressure(int mode);
#if BRIDGE_HERE
void oma_dynamics_set_pressure(int mode) { g_brush.pressure = std::clamp(mode, 0, 3); }
#endif
double oma_dynamics_get_min_size(void);
#if BRIDGE_HERE
double oma_dynamics_get_min_size(void) { return g_brush.minSize; }
#endif
void oma_dynamics_set_min_size(double v);
#if BRIDGE_HERE
void oma_dynamics_set_min_size(double v) { if (std::isfinite(v)) g_brush.minSize = std::clamp(v, 0.0, 1.0); }
#endif
double oma_dynamics_get_scatter(void);
#if BRIDGE_HERE
double oma_dynamics_get_scatter(void) { return g_brush.scatter; }
#endif
void oma_dynamics_set_scatter(double v);
#if BRIDGE_HERE
void oma_dynamics_set_scatter(double v) { if (std::isfinite(v)) g_brush.scatter = std::clamp(v, 0.0, 5.0); }
#endif
double oma_dynamics_get_angle(void);
#if BRIDGE_HERE
double oma_dynamics_get_angle(void) { return g_brush.angleJitter; }
#endif
void oma_dynamics_set_angle(double v);
#if BRIDGE_HERE
void oma_dynamics_set_angle(double v) { if (std::isfinite(v)) g_brush.angleJitter = std::clamp(v, 0.0, 180.0); }
#endif
int oma_dynamics_get_curve(int output, double *xy);
#if BRIDGE_HERE
int oma_dynamics_get_curve(int output, double *xy) {
    if (output < 0 || output > 1 || !xy) return 0;
    const auto &c = g_brush.curves[output];
    std::copy(c.begin(), c.end(), xy);
    return int(c.size() / 2);
}
#endif
// 2..17 points, x from 0 to 1 rising by at least 0.001, everything within 0..1; else nothing changes.
int oma_dynamics_set_curve(int output, const double *xy, int count);
#if BRIDGE_HERE
int oma_dynamics_set_curve(int output, const double *xy, int count) {
    if (output < 0 || output > 1 || !xy || count < 2 || count > 17 || xy[0] != 0 || xy[2 * (count - 1)] != 1) return 1;
    for (int i = 0; i < count; ++i)
        if (!std::isfinite(xy[2 * i]) || !std::isfinite(xy[2 * i + 1]) || xy[2 * i] < 0 || xy[2 * i] > 1 || xy[2 * i + 1] < 0 ||
            xy[2 * i + 1] > 1 || (i > 0 && xy[2 * i] - xy[2 * i - 2] < 0.001))
            return 1;
    g_brush.curves[output].assign(xy, xy + 2 * count);
    return 0;
}
#endif
double oma_dynamics_curve_value(int output, double pressure);
#if BRIDGE_HERE
double oma_dynamics_curve_value(int output, double pressure) {
    return output < 0 || output > 1 ? 0 : curveValue(g_brush.curves[output], pressure);
}
#endif
// Dynamics reach the engine's own strokes directly; there is no separate options object.
void oma_brush_apply_dynamics(void *);
#if BRIDGE_HERE
void oma_brush_apply_dynamics(void *) {}
#endif

void oma_ink_set(int blob, double aspect, double angle, double tilt);
#if BRIDGE_HERE
void oma_ink_set(int blob, double aspect, double angle, double tilt) {
    g_brush.inkBlob = std::clamp(blob, 0, 2);
    if (std::isfinite(aspect)) g_brush.inkAspect = std::clamp(aspect, 1.0, 10.0);
    if (std::isfinite(angle)) g_brush.inkAngle = std::clamp(angle, -90.0, 90.0);
    if (std::isfinite(tilt)) g_brush.inkTilt = std::clamp(tilt, -90.0, 90.0);
}
#endif
void oma_ink_get(int *blob, double *aspect, double *angle, double *tilt);
#if BRIDGE_HERE
void oma_ink_get(int *blob, double *aspect, double *angle, double *tilt) {
    if (blob) *blob = g_brush.inkBlob;
    if (aspect) *aspect = g_brush.inkAspect;
    if (angle) *angle = g_brush.inkAngle;
    if (tilt) *tilt = g_brush.inkTilt;
}
#endif
void oma_dodge_set(int burn, int range, double exposure);
#if BRIDGE_HERE
void oma_dodge_set(int burn, int range, double exposure) {
    g_brush.burn = burn != 0;
    g_brush.range = std::clamp(range, 0, 2);
    if (std::isfinite(exposure)) g_brush.exposure = std::clamp(exposure, 0.0, 100.0);
}
#endif
void oma_dodge_get(int *burn, int *range, double *exposure);
#if BRIDGE_HERE
void oma_dodge_get(int *burn, int *range, double *exposure) {
    if (burn) *burn = g_brush.burn;
    if (range) *range = g_brush.range;
    if (exposure) *exposure = g_brush.exposure;
}
#endif
void oma_convolve_set(int sharpen, double rate);
#if BRIDGE_HERE
void oma_convolve_set(int sharpen, double rate) {
    g_brush.sharpen = sharpen != 0;
    if (std::isfinite(rate)) g_brush.rate = std::clamp(rate, 0.0, 100.0);
}
#endif
void oma_convolve_get(int *sharpen, double *rate);
#if BRIDGE_HERE
void oma_convolve_get(int *sharpen, double *rate) {
    if (sharpen) *sharpen = g_brush.sharpen;
    if (rate) *rate = g_brush.rate;
}
#endif
// The source pins to the layer selected now; the next stroke fixes the offset.
int oma_clone_set_source(double x, double y);
#if BRIDGE_HERE
int oma_clone_set_source(double x, double y) {
    Document *d = doc();
    if (!d || !std::isfinite(x) || !std::isfinite(y)) return 1;
    const DocumentState &state = d->state();
    if (state.selected.size() != 1) {
        refuse("Select one layer to clone from.");
        return 1;
    }
    g_brush.cloneSource = true;
    g_brush.cloneLayer = state.selected.front();
    g_brush.cloneX = x;
    g_brush.cloneY = y;
    g_brush.cloneAligned = false;
    return 0;
}
#endif
int oma_clone_has_source(void);
#if BRIDGE_HERE
int oma_clone_has_source(void) { return g_brush.cloneSource; }
#endif

// ---- the stroke ----
// Brush, Pencil, Eraser and Airbrush paint the selected layer, its mask when that is the paint
// target, or Quick Mask; the whole stroke is one undo step.
int oma_stroke_begin(double x, double y, double pressure);
#if BRIDGE_HERE
int oma_stroke_begin(double x, double y, double pressure) {
    Document *d = doc();
    if (!d || g_stroke.active || !std::isfinite(x) || !std::isfinite(y)) return 1;
    const int tool = oma_tool_get();
    if (!oma_tool_is_paint(tool)) return 1;
    Stroke s;
    s.document = d;
    s.tool = tool;
    s.erase = tool == OMA_TOOL_ERASER;
    s.build = tool == OMA_TOOL_AIRBRUSH;
    const bool pixelBrush = tool >= OMA_TOOL_HISTORY_BRUSH && tool <= OMA_TOOL_BACKGROUND_ERASER;
    s.kind = pixelBrush || tool == OMA_TOOL_CLONE || tool == OMA_TOOL_DODGEBURN                ? Stroke::Retouch
             : tool == OMA_TOOL_SMUDGE || tool == OMA_TOOL_CONVOLVE || tool == OMA_TOOL_HEAL ? Stroke::Live
                                                                                             : Stroke::Paint;
    s.burn = g_brush.burn;
    s.range = g_brush.range;
    s.exposure = g_brush.exposure / 100;
    s.sharpen = g_brush.sharpen;
    s.rate = g_brush.rate / 100;
    const DocumentState &state = d->state();
    s.selection = state.selection;
    const Engine &e = engine();
    const double *paint = s.erase ? e.background : e.foreground;
    const bool sourced = tool == OMA_TOOL_CLONE || tool == OMA_TOOL_HEAL;
    const Layer *sourceLayer = nullptr;
    if (sourced) {
        if (!g_brush.cloneSource) {
            refuse("Alt-click to set the source first.");
            return 1;
        }
        sourceLayer = findLayer(state, g_brush.cloneLayer);
        if (!sourceLayer || sourceLayer->isGroup || sourceLayer->isAdjustment) {
            refuse("The source layer is gone. Alt-click to set the source again.");
            return 1;
        }
    }
    if (state.quickMask && !state.channels.empty() && s.kind != Stroke::Paint) {
        refuse("Retouch tools work on layers and masks. Leave Quick Mask to use them.");
        return 1;
    }
    if (state.quickMask && !state.channels.empty()) {
        s.target = Stroke::QuickMask;
        s.startMask = state.channels.front();
        const float level = float(grey(paint));
        s.invertLevel = s.startMask->kind == SavedChannel::SelectedAreas;
        s.level = s.invertLevel ? 1 - level : level;
    } else {
        if (state.selected.size() != 1) {
            refuse("Select one layer to paint on.");
            return 1;
        }
        const Layer *layer = findLayer(state, state.selected.front());
        // An adjustment layer paints its mask, as the reference editor’s does: it has nothing else to paint.
        if (!layer || layer->isGroup || (layer->isAdjustment && !pixelMask(*layer))) {
            refuse(layer && layer->isAdjustment ? "This adjustment layer has no mask to paint on." : "Select a pixel layer to paint on.");
            return 1;
        }
        s.layer = layer->id;
        s.filterMask = filterMaskTargeted(state, layer->id);
        const MaskPtr *painted = pixelMask(*layer);
        const bool maskTarget = s.filterMask || (painted && (layer->isAdjustment ||
                                                 std::count(e.maskTargets.begin(), e.maskTargets.end(), layer->id)));
        if (pixelBrush && maskTarget) {
            refuse("Choose the layer thumbnail to use this tool.");
            return 1;
        }
        if (!layer->visible) {
            refuse("The layer is hidden.");
            return 1;
        }
        if (maskTarget) {
            s.target = Stroke::Mask;
            s.level = float(grey(paint));
        } else {
            if (layer->locks & (kLockPixels | kLockAll)) {
                refuse("The layer is locked.");
                return 1;
            }
            if (needsRasterize(*layer)) {
                refuse("Rasterize the layer before painting on it.");
                return 1;
            }
            s.keepAlpha = (layer->locks & kLockAlpha) != 0;
            if (tool == OMA_TOOL_BACKGROUND_ERASER) {
                if (s.keepAlpha) { refuse("Unlock transparency to erase the background."); return 1; }
                if (x < 0 || y < 0 || x >= state.width || y >= state.height) return 1;
                s.backgroundSample = layer->pixels.pixel(int(x) - layer->x, int(y) - layer->y);
                if (s.backgroundSample[3] <= 0) { refuse("Start on the colour to erase."); return 1; }
                s.tolerance = float(g_wand.tolerance / 255.);
            } else if (tool == OMA_TOOL_HISTORY_BRUSH) {
                const auto &src = d->brushSource;
                if (!src.matches(state) && oma_history_brush_source(d->undoCount() - 1)) return 1;
                s.source = src.pixels;
                s.sourceX = src.x;
                s.sourceY = src.y;
            } else if (tool == OMA_TOOL_PATTERN_STAMP) {
                const auto pattern = currentPattern();
                if (!pattern || !pattern->data.valid()) { refuse("Select a tile in Patterns first."); return 1; }
                s.pattern = prepareTile(state, pattern->data);
            } else if (tool == OMA_TOOL_SPONGE) s.saturate = g_brush.saturate;
            // The Eraser on locked transparency paints the background colour, as on the reference editor’s Background.
            s.colour = documentColour(state, s.keepAlpha && s.erase ? e.background : e.foreground);
        }
        // The target grows to the canvas first, so the stroke reaches wherever it goes.
        auto grown = std::make_shared<Layer>(*layer);
        const Rect canvas{0, 0, state.width, state.height};
        if (s.target == Stroke::Mask && s.filterMask) {
            LayerMask mask = filterMaskProxy(state, layer->id);
            const float outside = mask.outside;
            extendSurface(mask.pixels, mask.x, mask.y, canvas, {outside, outside, outside, 1.f});
            grown->mask = std::make_shared<LayerMask>(std::move(mask));
            s.proxy = grown->mask;   // the layer itself is not grown: the stack holds this mask
        } else if (s.target == Stroke::Mask) {
            s.maskSecond = painted == &layer->secondMask;
            LayerMask mask = **painted;
            const float outside = mask.outside;
            grown->mask = *painted;
            if (extendSurface(mask.pixels, mask.x, mask.y, canvas, {outside, outside, outside, 1.f})) {
                grown->mask = std::make_shared<LayerMask>(std::move(mask));
                s.grew = true;
            }
        } else if (!s.erase || s.keepAlpha) {
            s.grew = extendSurface(grown->pixels, grown->x, grown->y, canvas, {0, 0, 0, 0});
        }
        s.start = grown;
        if (s.kind == Stroke::Live) {
            const bool mask = s.target == Stroke::Mask;
            s.work = mask ? grown->mask->pixels : grown->pixels;
            s.workX = mask ? grown->mask->x : grown->x;
            s.workY = mask ? grown->mask->y : grown->y;
        }
        if (sourced) {
            // The target's own source is the stroke's start; a mask copies from a mask where the
            // source has one, else from its colours read as grey.
            const Layer &from = sourceLayer->id == s.layer ? *s.start : *sourceLayer;
            const bool mask = s.target == Stroke::Mask && from.mask;
            s.source = mask ? from.mask->pixels : from.pixels;
            s.sourceX = mask ? from.mask->x : from.x;
            s.sourceY = mask ? from.mask->y : from.y;
            s.sourceGrey = s.target == Stroke::Mask && !mask;
            // Aligned, as PSD: the first stroke after the source is set fixes the offset.
            if (!g_brush.cloneAligned) {
                g_brush.cloneOffsetX = int(std::lround(g_brush.cloneX - x));
                g_brush.cloneOffsetY = int(std::lround(g_brush.cloneY - y));
                g_brush.cloneAligned = true;
            }
            s.offsetX = g_brush.cloneOffsetX;
            s.offsetY = g_brush.cloneOffsetY;
        }
    }
    s.brush = paintingBrush();
    if (s.brush->data.kind == Brush::Generated) s.tip = generatedTip(s.brush->data.generated);
    s.tip.diameter = g_brush.size;
    s.tip.hardness = tool == OMA_TOOL_PENCIL ? 1 : g_brush.hardness;
    s.tip.aliased = tool == OMA_TOOL_PENCIL || (tool != OMA_TOOL_INK && option("hard") != 0);   // the Brush's Hard edges option
    if (tool == OMA_TOOL_INK) {
        // A calligraphic nib: its shape, its width across its length, its angle.
        Tip nib;
        nib.shape = g_brush.inkBlob;
        nib.roundness = 1 / g_brush.inkAspect;
        nib.angle = g_brush.inkAngle;
        nib.diameter = g_brush.size;
        nib.hardness = 1;
        s.tip = nib;
    }
    // The carried paint covers any turn of the largest dab.
    if (tool == OMA_TOOL_SMUDGE) s.smudgeSize = int(std::ceil(g_brush.size * 1.42)) + 4;
    if (g_brush.smoothing) s.smoother = std::make_unique<Smoother>(g_brush.smoothingQuality, g_brush.smoothingFactor);
    const StrokePoint first{x, y, std::isfinite(pressure) ? std::clamp(pressure, 0.0, 1.0) : 1.0};
    s.last = first;
    s.active = true;
    g_stroke = std::move(s);
    d->beginAction(strokeName(g_stroke));
    if (g_stroke.grew) {
        // Put the grown target in place before the first dab lands.
        DocumentState next = d->state();
        editLayer(next, g_stroke.layer, [&](Layer &layer) {
            layer.pixels = g_stroke.start->pixels;
            layer.x = g_stroke.start->x;
            layer.y = g_stroke.start->y;
            if (g_stroke.target == Stroke::Mask && !g_stroke.filterMask)
                (g_stroke.maskSecond ? layer.secondMask : layer.mask) = g_stroke.start->mask;
        });
        d->commit(strokeName(g_stroke), std::move(next));
    }
    g_stroke.spacer.begin(g_stroke.smoother ? g_stroke.smoother->add(first) : first,
                          [](const StrokePoint &p) { placeDab(g_stroke, p); });
    applyStroke(g_stroke);
    return 0;
}
#endif

void oma_stroke_motion(double x, double y, double pressure);
#if BRIDGE_HERE
void oma_stroke_motion(double x, double y, double pressure) {
    Stroke &s = g_stroke;
    if (!s.active || doc() != s.document || !std::isfinite(x) || !std::isfinite(y)) return;
    StrokePoint p{x, y, std::isfinite(pressure) ? std::clamp(pressure, 0.0, 1.0) : 1.0};
    if (s.smoother) p = s.smoother->add(p);
    const double base = s.tip.diameter;
    // Ink lays its nib close together, so the stroke is one smooth shape.
    const double spacing = s.tool == OMA_TOOL_INK ? 0.05 : g_brush.spacing;
    s.spacer.moveTo(
        p, [&](double pr) { return std::max(spacing * base * sizeFactor(pr), 0.5); },
        [](const StrokePoint &q) { placeDab(g_stroke, q); });
    applyStroke(s);
}
#endif

void oma_stroke_end(void);
#if BRIDGE_HERE
void oma_stroke_end(void) { finishStroke(); }
#endif
void oma_stroke_cancel(void);
#if BRIDGE_HERE
void oma_stroke_cancel(void) { cancelStroke(); }
#endif

}  // extern "C"
