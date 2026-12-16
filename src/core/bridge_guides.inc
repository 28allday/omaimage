// Ruler guides: the document's own, undoable, saved as the reference editor’s resource 1032. A guide read
// from a file keeps its 1/32 pixel fraction until something moves it; one placed, dragged or
// carried by a canvas change sits on a whole pixel.

namespace bridge {

inline void notifyGuides() {
    Engine &e = engine();
    if (e.handlers.guides) e.handlers.guides(e.handlers.guidesData);
}

// The drag in progress: its guide, in its document, and the key that folds its moves into one step.
struct GuideDrag {
    int document = -1, guide = -1;
    std::string key;
    bool stepped = false;   // its "Move Guide" step is made
};
inline GuideDrag &guideDrag() {
    static GuideDrag drag;
    return drag;
}
inline bool dragging(const Document &d, int id) { return guideDrag().document == d.id() && guideDrag().guide == id; }

inline Guide *guideIn(DocumentState &state, int id) {
    for (Guide &g : state.guides)
        if (g.id == id) return &g;
    return nullptr;
}

inline int32_t onPixel(int pixel) { return int32_t(std::clamp<int64_t>(int64_t(pixel) * 32, INT32_MIN, INT32_MAX)); }

// Canvas Size: the axes that move put their guides on whole pixels, shifted; guides then off the
// canvas go. An axis that does not move keeps its fractions.
inline void shiftGuides(DocumentState &state, int w, int h, int dx, int dy) {
    std::vector<Guide> kept;
    for (Guide g : state.guides) {
        const int shift = g.vertical ? dx : dy, size = g.vertical ? w : h;
        if (shift) g.units = onPixel(g.pixel() + shift);
        if (g.pixel() >= 0 && g.pixel() <= size) kept.push_back(g);
    }
    state.guides = std::move(kept);
}

// Image Size: an axis whose size changes scales its guides' whole pixels.
inline void scaleGuides(DocumentState &state, int w, int h) {
    for (Guide &g : state.guides) {
        const int from = g.vertical ? state.width : state.height, to = g.vertical ? w : h;
        if (from != to && from > 0) g.units = onPixel(int(int64_t(g.pixel()) * to / from));
    }
}

// Rotate or flip the canvas (turnImage's kinds: 1 a quarter turn clockwise, 2 a half turn, 3 a
// quarter anticlockwise, 4 flipped left to right, 5 top to bottom), on whole pixels.
inline void turnGuides(DocumentState &state, int kind) {
    const int W = state.width, H = state.height;
    for (Guide &g : state.guides) {
        const int p = g.pixel();
        switch (kind) {
        case 1: g.units = onPixel(g.vertical ? p : H - p); g.vertical = !g.vertical; break;
        case 2: g.units = onPixel(g.vertical ? W - p : H - p); break;
        case 3: g.units = onPixel(g.vertical ? W - p : p); g.vertical = !g.vertical; break;
        case 4: if (g.vertical) g.units = onPixel(W - p); break;
        case 5: if (!g.vertical) g.units = onPixel(H - p); break;
        default: break;
        }
    }
}

}  // namespace

extern "C" {

int oma_guides(int *ids, int *vertical, int *pos, int max);
#if BRIDGE_HERE
int oma_guides(int *ids, int *vertical, int *pos, int max) {
    Document *d = doc();
    if (!d) return 0;
    const auto &guides = d->state().guides;
    for (int i = 0; i < std::min<int>(max, int(guides.size())); ++i) {
        if (ids) ids[i] = guides[std::size_t(i)].id;
        if (vertical) vertical[i] = guides[std::size_t(i)].vertical ? 1 : 0;
        if (pos) pos[i] = guides[std::size_t(i)].pixel();
    }
    return int(guides.size());
}
#endif

int oma_guide_add(int vertical, int pos);
#if BRIDGE_HERE
int oma_guide_add(int vertical, int pos) {
    Document *d = doc();
    if (!d) return -1;
    DocumentState next = d->state();
    if (pos < 0 || pos > (vertical ? next.width : next.height)) return -1;
    const int id = engine().nextItemId++;
    next.guides.push_back({id, vertical != 0, onPixel(pos)});
    d->commit("New Guide", std::move(next));
    notifyGuides();
    return id;
}
#endif

// A drag's moves are one "Move Guide" step; the next other change ends it.
int oma_guide_drag_begin(int id);
#if BRIDGE_HERE
int oma_guide_drag_begin(int id) {
    Document *d = doc();
    if (!d) return 1;
    const auto &guides = d->state().guides;
    if (std::none_of(guides.begin(), guides.end(), [&](const Guide &g) { return g.id == id; })) return 1;
    static unsigned serial = 0;
    guideDrag() = {d->id(), id, "guide-drag-" + std::to_string(++serial)};
    return 0;
}
#endif

int oma_guide_move(int id, int pos);
#if BRIDGE_HERE
int oma_guide_move(int id, int pos) {
    Document *d = doc();
    if (!d) return 1;
    DocumentState next = d->state();
    Guide *g = guideIn(next, id);
    if (!g) return 1;
    pos = std::clamp(pos, 0, g->vertical ? next.width : next.height);   // a guide stays on the canvas
    if (g->units == onPixel(pos)) return 0;
    g->units = onPixel(pos);
    // A drag's moves are its one step: the first makes it, later ones fold into it, and once
    // something else came after it (an undo, a redo) they change the guide without a step.
    GuideDrag &drag = guideDrag();
    if (!dragging(*d, id)) d->commit("Move Guide", std::move(next));
    else if (!drag.stepped || d->mergesInto(drag.key)) {
        d->commitMerged("Move Guide", std::move(next), drag.key);
        drag.stepped = true;
    } else {
        d->replaceQuietly(std::move(next));
    }
    notifyGuides();
    return 0;
}
#endif

// Dragged off the canvas: the drag and the removal are one step.
int oma_guide_remove(int id);
#if BRIDGE_HERE
int oma_guide_remove(int id) {
    Document *d = doc();
    if (!d) return 1;
    DocumentState next = d->state();
    const auto before = next.guides.size();
    std::erase_if(next.guides, [&](const Guide &g) { return g.id == id; });
    if (next.guides.size() == before) return 1;
    if (dragging(*d, id)) d->commitMerged("Delete Guide", std::move(next), guideDrag().key);
    else d->commit("Delete Guide", std::move(next));
    guideDrag() = {};
    notifyGuides();
    return 0;
}
#endif

int oma_guides_clear(void);
#if BRIDGE_HERE
int oma_guides_clear(void) {
    Document *d = doc();
    if (!d) return 1;
    if (d->state().guides.empty()) return 0;
    DocumentState next = d->state();
    next.guides.clear();
    d->commit("Clear Guides", std::move(next));
    guideDrag() = {};
    notifyGuides();
    return 0;
}
#endif

}  // extern "C"
