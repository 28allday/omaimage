// Foreground Select on the tool stack: a freehand outline (Enter keeps it), then strokes painted
// into a trimap over the canvas (foreground, background or unknown by draw-mode, stroke-width
// wide), a preview of the matte, and Select: the matte as the selection, one step. The matte is
// GrabCut (sure background outside the outline, the strokes sure foreground, the rest decided by
// colour) with its edge softened by the guided filter. State 0 outline, 1 painting, 2 previewing.
// Included after bridge_selectmask.inc.

namespace bridge {

struct ForegroundSelect {
    Document *document = nullptr;
    int state = 0;
    std::vector<double> outline;        // the outline being drawn or kept (image x, y pairs)
    bool outlineKept = false;
    int width = 0, height = 0;
    std::vector<float> trimap;          // 0 background, 1 foreground, .5 unknown; canvas sized
    std::vector<std::vector<float>> undo, redo;
    std::vector<double> stroke;         // the stroke being painted
    std::vector<float> matte;           // the previewed matte
    std::vector<int> target;            // the layers selected when it began
    bool onMask = false;                // and whether a mask was being edited
};
inline ForegroundSelect &foreground() {
    static ForegroundSelect f;
    return f;
}

inline bool foregroundTool() { return stack().tool == OMA_TOOL_FGSELECT; }

inline void foregroundReset() {
    ForegroundSelect &f = foreground();
    f = ForegroundSelect();
    repaintOverlay();
}

inline bool editingMask(const DocumentState &st) {
    const auto &targets = engine().maskTargets;
    for (int id : st.selected)
        if (std::find(targets.begin(), targets.end(), id) != targets.end()) return true;
    return false;
}
// A session whose target changed (other layers selected, or the mask taken up) is dropped.
inline void foregroundCheckTarget() {
    ForegroundSelect &f = foreground();
    const Document *d = doc();
    if (!f.document || f.document != d || f.state == 0) return;
    if (d->state().selected != f.target || editingMask(d->state()) != f.onMask) foregroundReset();
}

// The trimap and the matte's working planes are canvas sized: the same limit as Select and Mask.
inline bool foregroundFits(int width, int height) {
    if (std::size_t(width) * std::size_t(height) <= std::size_t(64) * 1024 * 1024) return true;
    refuse("Foreground Select works on images of up to 64 megapixels.");
    return false;
}

// The outline kept: outside it sure background, inside unknown.
inline bool foregroundBeginPaint(const std::vector<double> &outline) {
    Document *d = doc();
    if (!d || outline.size() < 6) return false;
    ForegroundSelect &f = foreground();
    const DocumentState &st = d->state();
    if (!foregroundFits(st.width, st.height)) return false;
    const Coverage inside = polygonShape(outline, true, st.width, st.height);
    f.document = d;
    f.width = st.width;
    f.height = st.height;
    f.trimap.assign(std::size_t(st.width) * std::size_t(st.height), 0.f);
    for (int y = inside.rect.y; y < inside.rect.y + inside.rect.h; ++y)
        for (int x = inside.rect.x; x < inside.rect.x + inside.rect.w; ++x)
            if (inside.at(x, y) >= .5f) f.trimap[std::size_t(y) * st.width + x] = .5f;
    f.outline = outline;
    f.outlineKept = true;
    f.state = 1;
    f.target = st.selected;
    f.onMask = editingMask(st);
    f.undo.clear();
    f.redo.clear();
    f.matte.clear();
    repaintOverlay();
    return true;
}

inline void foregroundPaint(const std::vector<double> &points) {
    ForegroundSelect &f = foreground();
    if (points.size() < 2 || f.trimap.empty()) return;
    const int mode = int(option("draw-mode"));
    const float value = mode == 1 ? 0.f : mode == 2 ? .5f : 1.f;
    const double radius = std::max(.5, option("stroke-width") / 2);
    if (f.undo.size() == 20) f.undo.erase(f.undo.begin());
    f.undo.push_back(f.trimap);
    f.redo.clear();
    f.matte.clear();
    for (std::size_t i = 0; i < points.size(); i += 2) {
        const std::size_t from = i >= 2 ? i - 2 : i;
        const double ax = points[from], ay = points[from + 1], bx = points[i], by = points[i + 1];
        const int steps = std::max(1, int(std::ceil(std::hypot(bx - ax, by - ay) / std::max(.5, radius * .4))));
        for (int k = 0; k <= steps; ++k) {
            const double cx = ax + (bx - ax) * k / steps, cy = ay + (by - ay) * k / steps;
            for (int y = std::max(0, int(std::floor(cy - radius))); y < std::min(f.height, int(std::ceil(cy + radius))); ++y)
                for (int x = std::max(0, int(std::floor(cx - radius))); x < std::min(f.width, int(std::ceil(cx + radius))); ++x)
                    if (std::hypot(x + .5 - cx, y + .5 - cy) <= radius) f.trimap[std::size_t(y) * f.width + x] = value;
        }
    }
    repaintOverlay();
}

// The matte from the trimap: GrabCut decides the unknown part by colour, the guided filter softens
// its edge; what is sure stays sure. False with no foreground marked.
inline bool foregroundMatte(std::vector<float> &matte) try {
    ForegroundSelect &f = foreground();
    Document *d = doc();
    if (!d || f.trimap.empty()) return false;
    // The marks were made on one picture at one size: another document in front, or a resized
    // canvas, has nothing to do with them.
    if (f.document != d || f.width != d->state().width || f.height != d->state().height) {
        foregroundReset();
        return false;
    }
    const int w = f.width, h = f.height;
    if (std::none_of(f.trimap.begin(), f.trimap.end(), [](float v) { return v == 1.f; })) return false;
    const DocumentState &st = d->state();
    // The image as shown, a row at a time: encoded bytes for GrabCut and the guided filter.
    const Surface &composite = d->composite();
    std::vector<float> line(std::size_t(w) * 4);
    const auto readRow = [&](int y) {
        composite.read({0, y, w, 1}, line.data());
        st.encoding->toLinear(line.data(), std::size_t(w));
    };
    const double scale = std::min(1.0, 1024.0 / std::max(w, h));
    const int sw = std::max(2, int(std::floor(w * scale))), sh = std::max(2, int(std::floor(h * scale)));
    std::vector<unsigned char> rgb(std::size_t(sw) * sh * 3), labels(std::size_t(sw) * sh), result(std::size_t(sw) * sh);
    for (int y = 0, held = -1; y < sh; ++y) {
        const int sy = std::min(h - 1, int((y + .5) / scale));
        if (sy != held) readRow(held = sy);
        for (int x = 0; x < sw; ++x) {
            const std::size_t sx = std::size_t(std::min(w - 1, int((x + .5) / scale)));
            const std::size_t i = std::size_t(y) * sw + x;
            for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = (unsigned char)std::lround(std::clamp(srgbEncode(std::clamp(line[sx * 4 + c], 0.f, 1.f)), 0.f, 1.f) * 255);
            const float t = f.trimap[std::size_t(sy) * w + sx];
            labels[i] = t == 1.f ? 1 : t == 0.f ? 0 : 2;
        }
    }
    const unsigned progress = oma_core_progress_begin("Selecting foreground", 1);
    const int status = oma_segment_mask(rgb.data(), labels.data(), sw, sh, result.data(), segmentProgress, nullptr);
    oma_core_progress_end(progress);
    if (status) return false;
    // What is sure stays sure, so only the unknown part is filtered: its box and the filter's reach.
    matte.assign(f.trimap.begin(), f.trimap.end());
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float t = f.trimap[std::size_t(y) * w + x];
            if (t != 1.f && t != 0.f) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
    if (x1 < x0) return true;
    const int r = 4;
    const int bx0 = std::max(0, x0 - 2 * r), by0 = std::max(0, y0 - 2 * r), bx1 = std::min(w - 1, x1 + 2 * r), by1 = std::min(h - 1, y1 + 2 * r);
    const int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
    std::vector<double> I[3], p(std::size_t(bw) * bh);
    for (auto &plane : I) plane.resize(p.size());
    for (int y = 0; y < bh; ++y) {
        readRow(by0 + y);
        for (int x = 0; x < bw; ++x) {
            const std::size_t at = std::size_t(by0 + y) * w + (bx0 + x), j = std::size_t(y) * bw + x;
            for (int c = 0; c < 3; ++c) I[c][j] = std::clamp(double(srgbEncode(std::clamp(line[std::size_t(bx0 + x) * 4 + c], 0.f, 1.f))), 0.0, 1.0);
            const float t = f.trimap[at];
            p[j] = t == 1.f ? 1 : t == 0.f ? 0 : result[std::size_t(std::min(sh - 1, int((by0 + y) * scale))) * sw + std::size_t(std::min(sw - 1, int((bx0 + x) * scale)))] ? 1 : 0;
        }
    }
    const std::vector<double> q = guidedFilter(I, p, bw, bh, r, 1e-3);
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const std::size_t at = std::size_t(by0 + y) * w + (bx0 + x), j = std::size_t(y) * bw + x;
            const float t = f.trimap[at];
            if (t != 1.f && t != 0.f) matte[at] = float(std::isfinite(q[j]) ? std::clamp(q[j], 0.0, 1.0) : p[j]);
        }
    return true;
} catch (const std::bad_alloc &) {
    // Nothing leaves through the C interface: the marks stay, and the reason is said.
    matte.clear();
    refuse("There is not enough memory to select the foreground of an image this large.");
    return false;
}

inline bool foregroundCommit() {
    std::vector<float> matte;
    if (!foregroundMatte(matte)) return false;
    ForegroundSelect &f = foreground();
    const DocumentState &st = doc()->state();
    Coverage shape(Rect{0, 0, f.width, f.height});
    shape.values = std::move(matte);
    const SelectOp op = operationFor(0);
    selectionStep("Foreground Select", combine(st.selection, st.width, st.height, shape, op));
    foregroundReset();
    return true;
}

// The tool's input, by state: the outline drawn freehand, then strokes painted.
inline int foregroundPress(double x, double y) {
    ToolStack &s = stack();
    ForegroundSelect &f = foreground();
    if (f.document != doc()) foregroundReset();
    s.down = true;
    s.startX = s.x = x;
    s.startY = s.y = y;
    if (f.state == 0) {
        f.outline = {x, y};
        f.outlineKept = false;
    } else {
        f.stroke = {x, y};
    }
    return 0;
}
inline void foregroundMotion(double x, double y) {
    ToolStack &s = stack();
    ForegroundSelect &f = foreground();
    s.x = x;
    s.y = y;
    std::vector<double> &line = f.state == 0 ? f.outline : f.stroke;
    if (line.size() >= 2 && std::hypot(x - line[line.size() - 2], y - line.back()) * s.scale < 1) return;
    line.push_back(x);
    line.push_back(y);
    repaintOverlay();
}
inline void foregroundRelease(double x, double y) {
    ToolStack &s = stack();
    ForegroundSelect &f = foreground();
    foregroundMotion(x, y);
    s.down = false;
    if (f.state == 0) {
        f.outlineKept = f.outline.size() >= 6;
        f.document = doc();
    } else {
        foregroundPaint(f.stroke);
        f.stroke.clear();
        if (f.state == 2 && !foregroundMatte(f.matte)) f.state = 1;
    }
    repaintOverlay();
}
inline int foregroundKey(unsigned key) {
    ForegroundSelect &f = foreground();
    switch (key) {
    case OMA_TS_KEY_RETURN:
        if (f.state == 0 && f.outlineKept) return foregroundBeginPaint(f.outline) ? 1 : 0;
        if (f.state >= 1) {
            foregroundCommit();
            return 1;
        }
        return 0;
    case OMA_TS_KEY_ESCAPE:
        if (f.state == 0 && !f.outlineKept) return 0;
        foregroundReset();
        return 1;
    default:
        return 0;
    }
}
inline bool foregroundActive() {
    foregroundCheckTarget();
    const ForegroundSelect &f = foreground();
    if (f.document && f.document != doc()) return false;
    return f.state > 0 || f.outlineKept;
}

inline void drawForeground(Canvas &canvas) {
    const ForegroundSelect &f = foreground();
    if (f.state == 0 || f.trimap.empty()) {
        for (std::size_t i = 2; i + 1 < f.outline.size(); i += 2)
            canvas.line(toViewX(f.outline[i - 2]), toViewY(f.outline[i - 1]), toViewX(f.outline[i]), toViewY(f.outline[i + 1]));
        return;
    }
    // The trimap tinted (foreground blue, unknown grey); previewing, what the matte leaves out darkened.
    const ToolStack &s = stack();
    for (int vy = 0; vy < canvas.height; ++vy) {
        const int iy = int(std::floor((vy + s.offsetY) / s.scale));
        if (iy < 0 || iy >= f.height) continue;
        uint32_t *row = canvas.data + std::size_t(vy) * canvas.stride;
        for (int vx = 0; vx < canvas.width; ++vx) {
            const int ix = int(std::floor((vx + s.offsetX) / s.scale));
            if (ix < 0 || ix >= f.width) continue;
            const std::size_t at = std::size_t(iy) * f.width + ix;
            if (f.state == 2 && !f.matte.empty()) {
                const auto a = uint32_t(std::lround((1 - f.matte[at]) * 160));
                row[vx] = a << 24;
            } else if (f.trimap[at] == 1.f) {
                row[vx] = 0x80103080u;   // half-strength blue, premultiplied
            } else if (f.trimap[at] == 0.f) {
                row[vx] = 0x60000000u;
            }
        }
    }
}

}  // namespace

extern "C" {

int oma_ts_fg_state(void);
#if BRIDGE_HERE
int oma_ts_fg_state(void) {
    foregroundCheckTarget();
    return foregroundTool() ? foreground().state : -1;
}
#endif
int oma_ts_fg_preview_get(void);
#if BRIDGE_HERE
int oma_ts_fg_preview_get(void) { return foregroundTool() && foreground().state == 2 ? 1 : 0; }
#endif
int oma_ts_fg_preview_set(int on);
#if BRIDGE_HERE
int oma_ts_fg_preview_set(int on) {
    foregroundCheckTarget();
    ForegroundSelect &f = foreground();
    if (!foregroundTool() || f.state == 0) return 1;
    if (on) {
        if (!foregroundMatte(f.matte)) {
            refuse("Paint over some of the foreground first.");
            return 1;
        }
        f.state = 2;
    } else {
        f.state = 1;
    }
    repaintOverlay();
    return 0;
}
#endif
int oma_ts_gui_apply_ok(void);
#if BRIDGE_HERE
int oma_ts_gui_apply_ok(void) { return foregroundTool() && foreground().state >= 1 ? 1 : 0; }
#endif
int oma_ts_gui_response(int response);
#if BRIDGE_HERE
int oma_ts_gui_response(int response) {
    if (!foregroundTool()) return 1;
    if (response == -10) {
        if (foreground().state == 0) return 1;
        return foregroundCommit() ? 0 : 1;
    }
    if (response == -6) {
        foregroundReset();
        return 0;
    }
    return 1;
}
#endif

int oma_ts_fg_get(int *state, int *x, int *y, int *w, int *h, int *bpp, const char **format, int *undo, int *redo);
#if BRIDGE_HERE
int oma_ts_fg_get(int *state, int *x, int *y, int *w, int *h, int *bpp, const char **format, int *undo, int *redo) {
    const ForegroundSelect &f = foreground();
    if (!foregroundTool() || f.state == 0 || f.trimap.empty() || f.document != doc()) return 1;
    if (state) *state = f.state;
    if (x) *x = 0;
    if (y) *y = 0;
    if (w) *w = f.width;
    if (h) *h = f.height;
    if (bpp) *bpp = 4;
    if (format) *format = "Y float";
    if (undo) *undo = int(f.undo.size());
    if (redo) *redo = int(f.redo.size());
    return 0;
}
#endif
int oma_ts_fg_read(void *dest, unsigned long size);
#if BRIDGE_HERE
int oma_ts_fg_read(void *dest, unsigned long size) {
    const ForegroundSelect &f = foreground();
    if (!dest || f.trimap.empty() || size != f.trimap.size() * sizeof(float)) return 1;
    std::memcpy(dest, f.trimap.data(), size);
    return 0;
}
#endif
int oma_ts_fg_restore(int state, int x, int y, int w, int h, const char *format, const void *data, unsigned long size, char *reason, int reasonSize);
#if BRIDGE_HERE
int oma_ts_fg_restore(int state, int x, int y, int w, int h, const char *format, const void *data, unsigned long size, char *reason, int reasonSize) {
    const auto fail = [&](const char *why) {
        if (reason && reasonSize > 0) std::snprintf(reason, std::size_t(reasonSize), "%s", why);
        return 1;
    };
    Document *d = doc();
    if (!d || !foregroundTool()) return fail("Foreground Select is not the current tool.");
    if (state < 1 || state > 2 || x != 0 || y != 0 || w != d->state().width || h != d->state().height) return fail("The trimap does not fit this image.");
    if (!foregroundFits(w, h)) return fail("Foreground Select works on images of up to 64 megapixels.");
    if (!format || std::strcmp(format, "Y float") || !data || size != std::size_t(w) * std::size_t(h) * sizeof(float)) return fail("The trimap's format is not one this reads.");
    ForegroundSelect &f = foreground();
    foregroundReset();
    f.document = d;
    f.width = w;
    f.height = h;
    f.trimap.assign(static_cast<const float *>(data), static_cast<const float *>(data) + std::size_t(w) * std::size_t(h));
    for (float &v : f.trimap) v = !std::isfinite(v) ? .5f : v >= .75f ? 1.f : v <= .25f ? 0.f : .5f;
    f.outlineKept = true;
    f.state = 1;
    f.target = d->state().selected;
    f.onMask = editingMask(d->state());
    if (state == 2 && foregroundMatte(f.matte)) f.state = 2;
    repaintOverlay();
    return 0;
}
#endif

// Select > Refine with the matting brush: the selection's sure inside and outside (by radius) and
// the band between as the trimap of a Foreground Select that is painting.
int oma_sel_refine_brush(int radius);
#if BRIDGE_HERE
int oma_sel_refine_brush(int radius) {
    Document *d = doc();
    if (!d || !oma_ts_enabled() || d->state().quickMask || !d->state().selection || radius < 1 || radius > 100) return 1;
    if (!foregroundFits(d->state().width, d->state().height)) return 1;
    const DocumentState &st = d->state();
    oma_tool_set(OMA_TOOL_FGSELECT);
    if (oma_ts_select_tool(OMA_TOOL_FGSELECT) != 0) return 1;
    const std::vector<float> inside = selectionPlane(shrinkSelection(sharpenSelection(st.selection, st.width, st.height), st.width, st.height, radius), st.width, st.height);
    const std::vector<float> outside = selectionPlane(growSelection(sharpenSelection(st.selection, st.width, st.height), st.width, st.height, radius), st.width, st.height);
    ForegroundSelect &f = foreground();
    foregroundReset();
    f.document = d;
    f.width = st.width;
    f.height = st.height;
    f.trimap.resize(inside.size());
    for (std::size_t i = 0; i < inside.size(); ++i) f.trimap[i] = inside[i] >= .5f ? 1.f : outside[i] < .5f ? 0.f : .5f;
    f.outlineKept = true;
    f.state = 1;
    f.target = d->state().selected;
    f.onMask = editingMask(d->state());
    repaintOverlay();
    return 0;
}
#endif

}  // extern "C"
