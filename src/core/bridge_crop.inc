// The Crop tool, as the reference editor’s: a drag draws the crop box, a press inside it moves it, one at an
// edge or corner pulls that side; the box waits until Enter crops (Escape, or another tool, drops
// it). The crop is the canvas cut to the box: what leaves it is deleted from pixel layers, as
// the reference editor’s "Delete Cropped Pixels" does; type, Smart Objects and fills keep theirs and draw
// again. Options: "allow-growing" lets the box pass the canvas (the canvas grows, the Background
// with the background colour), "layer-only" crops the selected pixel layer alone; "delete-pixels"
// off keeps what is cropped away beyond the canvas. Included after bridge_image.inc.

namespace bridge {

struct CropDraft {
    Document *document = nullptr;
    bool active = false;                   // a box is waiting
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0; // image coordinates, x1 <= x2, y1 <= y2
    // The drag: 0 a new box, 1 moving it, else the sides it pulls (bits: 2 left, 4 top, 8 right, 16 bottom).
    int grab = 0;
    double pressX = 0, pressY = 0, from[4] = {0, 0, 0, 0};
    bool dragging = false;
};
inline CropDraft &cropDraft() {
    static CropDraft draft;
    return draft;
}

inline bool cropActive() {
    CropDraft &c = cropDraft();
    if (c.document != doc()) {   // another document came forward: the box was the other's
        c.active = c.dragging = false;
        c.document = doc();
    }
    return c.active;
}

inline void dropCrop() {
    CropDraft &c = cropDraft();
    const bool had = c.active || c.dragging;
    c.active = c.dragging = false;
    if (had) repaintOverlay();
}

// The box kept to the canvas unless growing is allowed, and the right way round.
inline void tidyCrop(CropDraft &c) {
    if (c.x1 > c.x2) std::swap(c.x1, c.x2);
    if (c.y1 > c.y2) std::swap(c.y1, c.y2);
    if (option("allow-growing") != 0) return;
    const DocumentState &st = doc()->state();
    c.x1 = std::clamp(c.x1, 0.0, double(st.width));
    c.x2 = std::clamp(c.x2, 0.0, double(st.width));
    c.y1 = std::clamp(c.y1, 0.0, double(st.height));
    c.y2 = std::clamp(c.y2, 0.0, double(st.height));
}

// Which part of the box a press at (x, y) takes: sides within reach (8 screen pixels), else
// inside it (moving), else none (-1: a new box).
inline int cropGrabAt(const CropDraft &c, double x, double y) {
    const double reach = 8 / stack().scale;
    const bool spanX = x >= c.x1 - reach && x <= c.x2 + reach, spanY = y >= c.y1 - reach && y <= c.y2 + reach;
    int sides = 0;
    if (spanY && std::abs(x - c.x1) <= reach) sides |= 2;
    else if (spanY && std::abs(x - c.x2) <= reach) sides |= 8;
    if (spanX && std::abs(y - c.y1) <= reach) sides |= 4;
    else if (spanX && std::abs(y - c.y2) <= reach) sides |= 16;
    if (sides) return sides;
    if (x > c.x1 && x < c.x2 && y > c.y1 && y < c.y2) return 1;
    return -1;
}

inline int cropPress(double x, double y) {
    ToolStack &s = stack();
    CropDraft &c = cropDraft();
    cropActive();
    c.document = doc();
    const int grab = c.active ? cropGrabAt(c, x, y) : -1;
    if (grab < 0) snapPoint(doc()->state(), x, y, 8 / s.scale, {}, x, y);
    c.grab = grab < 0 ? 0 : grab;
    c.pressX = x;
    c.pressY = y;
    c.from[0] = c.x1, c.from[1] = c.y1, c.from[2] = c.x2, c.from[3] = c.y2;
    c.dragging = true;
    s.down = true;
    s.moved = false;
    s.startX = s.x = x;
    s.startY = s.y = y;
    return 0;
}

inline void cropMotion(double x, double y) {
    ToolStack &s = stack();
    CropDraft &c = cropDraft();
    if (!c.dragging) return;
    if (!s.moved && std::hypot(x - s.startX, y - s.startY) * s.scale >= 3) s.moved = true;
    if (!s.moved) return;
    s.x = x;
    s.y = y;
    const double reach = 8 / s.scale;
    const DocumentState &st = doc()->state();
    if (c.grab == 0) {
        snapPoint(st, x, y, reach, {}, x, y);
        c.x1 = c.pressX, c.y1 = c.pressY, c.x2 = x, c.y2 = y;
        c.active = true;
    } else if (c.grab == 1) {
        double dx = x - c.pressX, dy = y - c.pressY, tx = 0, ty = 0;
        if (snapBox(st, c.from[0] + dx, c.from[1] + dy, c.from[2] + dx, c.from[3] + dy, reach, {}, tx, ty)) {
            dx = tx - c.from[0];
            dy = ty - c.from[1];
        }
        if (option("allow-growing") == 0) {   // a moved box stays whole on the canvas
            // A box larger than the canvas (drawn while growing was allowed) slides while it still covers it.
            const double lowX = -c.from[0], highX = st.width - c.from[2], lowY = -c.from[1], highY = st.height - c.from[3];
            dx = std::clamp(dx, std::min(lowX, highX), std::max(lowX, highX));
            dy = std::clamp(dy, std::min(lowY, highY), std::max(lowY, highY));
        }
        c.x1 = c.from[0] + dx, c.y1 = c.from[1] + dy, c.x2 = c.from[2] + dx, c.y2 = c.from[3] + dy;
    } else {
        snapPoint(st, x, y, reach, {}, x, y);
        c.x1 = c.from[0], c.y1 = c.from[1], c.x2 = c.from[2], c.y2 = c.from[3];
        if (c.grab & 2) c.x1 = x;
        if (c.grab & 8) c.x2 = x;
        if (c.grab & 4) c.y1 = y;
        if (c.grab & 16) c.y2 = y;
    }
    tidyCrop(c);
    repaintOverlay();
}

inline void cropRelease(double x, double y) {
    ToolStack &s = stack();
    CropDraft &c = cropDraft();
    cropMotion(x, y);
    c.dragging = false;
    s.down = false;
    // A box with no area is no box.
    if (c.active && (std::lround(c.x2) - std::lround(c.x1) < 1 || std::lround(c.y2) - std::lround(c.y1) < 1)) c.active = false;
    repaintOverlay();
}

// Pixel layers cut to the canvas: what a crop deletes. Others keep what they hold beyond it.
inline void deleteCropped(std::vector<LayerPtr> &layers, int w, int h) {
    for (auto &l : layers) {
        if (l->isGroup) {
            auto copy = std::make_shared<Layer>(*l);
            deleteCropped(copy->children, w, h);
            l = std::move(copy);
            continue;
        }
        if (l->text || l->smart || l->isAdjustment || l->derived || fillKindOf(l.get()) || l->alphaIsShape) continue;
        const Rect have = l->bounds(), keep = have.intersected({0, 0, w, h});
        if (have == keep) continue;
        auto copy = std::make_shared<Layer>(*l);
        Surface cut(std::max(keep.w, 0), std::max(keep.h, 0));
        if (!keep.empty()) {
            std::vector<float> row(std::size_t(keep.w) * 4);
            for (int y = 0; y < keep.h; ++y) {
                l->pixels.read({keep.x - l->x, keep.y + y - l->y, keep.w, 1}, row.data());
                cut.write({0, y, keep.w, 1}, row.data());
            }
            copy->x = keep.x;
            copy->y = keep.y;
        }
        copy->pixels = std::move(cut);
        l = std::move(copy);
    }
}

inline int commitCrop() {
    CropDraft &c = cropDraft();
    Document *d = doc();
    if (!d || !c.active) return 1;
    // A box drawn past the canvas while growing was allowed is held to it once growing is off.
    tidyCrop(c);
    const int left = int(std::lround(c.x1)), top = int(std::lround(c.y1));
    const int w = int(std::lround(c.x2)) - left, h = int(std::lround(c.y2)) - top;
    if (w < 1 || h < 1) {
        dropCrop();
        return 1;
    }
    if (option("layer-only") != 0) {
        // The selected pixel layer cut (or grown, transparent) to the box; the canvas stays.
        const DocumentState &st = d->state();
        const int id = st.selected.empty() ? -1 : st.selected.front();
        const Layer *l = findLayer(st, id);
        if (!l || l->isGroup || l->text || l->smart || l->isAdjustment || fillKindOf(l) || l->alphaIsShape) {
            refuse("Only a pixel layer can be cropped by itself.");
            return 1;
        }
        if (inheritedLocks(st, id) & kLockPosition) {
            refuse("The layer's position is locked.");
            return 1;
        }
        DocumentState next = st;
        editLayer(next, id, [&](Layer &layer) {
            Surface cut(w, h);
            const Rect keep = layer.bounds().intersected({left, top, w, h});
            std::vector<float> row(std::size_t(std::max(keep.w, 0)) * 4);
            for (int y = 0; y < keep.h; ++y) {
                layer.pixels.read({keep.x - layer.x, keep.y + y - layer.y, keep.w, 1}, row.data());
                cut.write({keep.x - left, keep.y + y - top, keep.w, 1}, row.data());
            }
            layer.pixels = std::move(cut);
            layer.x = left;
            layer.y = top;
        });
        d->commit("Crop Layer", std::move(next));
        c.active = false;
        notify();
        repaintOverlay();
        return 0;
    }
    DocumentState next = d->state();
    const bool grows = left < 0 || top < 0 || left + w > next.width || top + h > next.height;
    // Growing, the Background takes the background colour, as the reference editor’s crop gives it.
    if (!resizeCanvas(next, w, h, -left, -top, grows && backgroundOf(next) ? 1 : 4)) return 1;
    if (option("delete-pixels") != 0) deleteCropped(next.layers, w, h);
    d->commit("Crop", std::move(next));
    d->invalidateAll();
    c.active = false;
    notifyWhole();
    Engine &e = engine();
    if (e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
    repaintOverlay();
    return 0;
}

inline int cropKey(unsigned key) {
    switch (key) {
    case OMA_TS_KEY_RETURN:
        commitCrop();
        return 1;
    case OMA_TS_KEY_ESCAPE:
        dropCrop();
        return 1;
    default:
        return 0;
    }
}

// The box on the overlay: what is cropped away dimmed, the box's sides, and a handle at each
// corner and side.
inline void drawCrop(Canvas &canvas) {
    const CropDraft &c = cropDraft();
    const double x0 = toViewX(c.x1), y0 = toViewY(c.y1), x1 = toViewX(c.x2), y1 = toViewY(c.y2);
    const int ix0 = std::clamp(int(std::lround(x0)), 0, canvas.width), ix1 = std::clamp(int(std::lround(x1)), 0, canvas.width);
    const int iy0 = std::clamp(int(std::lround(y0)), 0, canvas.height), iy1 = std::clamp(int(std::lround(y1)), 0, canvas.height);
    for (int y = 0; y < canvas.height; ++y) {
        uint32_t *row = canvas.data + std::size_t(y) * canvas.stride;
        const bool inside = y >= iy0 && y < iy1;
        for (int x = 0; x < canvas.width; ++x)
            if (!inside || x < ix0 || x >= ix1) row[x] = 0x80000000u;   // half black, premultiplied
    }
    canvas.phase = 0;
    canvas.line(x0, y0, x1, y0);
    canvas.line(x1, y0, x1, y1);
    canvas.line(x1, y1, x0, y1);
    canvas.line(x0, y1, x0, y0);
    const auto handle = [&](double cx, double cy) {
        const double r = 4;
        canvas.line(cx - r, cy - r, cx + r, cy - r);
        canvas.line(cx + r, cy - r, cx + r, cy + r);
        canvas.line(cx + r, cy + r, cx - r, cy + r);
        canvas.line(cx - r, cy + r, cx - r, cy - r);
    };
    for (double hx : {x0, (x0 + x1) / 2, x1})
        for (double hy : {y0, (y0 + y1) / 2, y1})
            if (hx != (x0 + x1) / 2 || hy != (y0 + y1) / 2) handle(hx, hy);
}

}  // namespace

extern "C" {

int oma_ts_crop_get(double *x1, double *y1, double *x2, double *y2);
#if BRIDGE_HERE
int oma_ts_crop_get(double *x1, double *y1, double *x2, double *y2) {
    if (!cropActive()) return 1;
    const CropDraft &c = cropDraft();
    if (x1) *x1 = c.x1;
    if (y1) *y1 = c.y1;
    if (x2) *x2 = c.x2;
    if (y2) *y2 = c.y2;
    return 0;
}
#endif

int oma_ts_crop_restore(double x1, double y1, double x2, double y2);
#if BRIDGE_HERE
int oma_ts_crop_restore(double x1, double y1, double x2, double y2) {
    if (!ready()) return 1;
    ToolStack &s = stack();
    if (s.tool != OMA_TOOL_CROP || s.down || cropActive() || transformActive() || !s.polygon.empty()) return 1;
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2)) return 1;
    CropDraft &c = cropDraft();
    c.document = doc();
    c.x1 = x1, c.y1 = y1, c.x2 = x2, c.y2 = y2;
    tidyCrop(c);
    c.active = std::lround(c.x2) - std::lround(c.x1) >= 1 && std::lround(c.y2) - std::lround(c.y1) >= 1;
    repaintOverlay();
    return c.active ? 0 : 1;
}
#endif

}  // extern "C"
