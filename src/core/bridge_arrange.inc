// Layer > Align and Distribute, as the reference editor’s: by what each selected layer paints (its paint
// bounds), to the selection's bounds when there is one, else to the selected layers' own box;
// distribute spaces the chosen edges evenly between the outermost two. Position-locked layers
// stay. One undo step. Included after bridge_snap.inc (paintBounds).

namespace bridge {

// edge: 0 left, 1 horizontal centre, 2 right, 3 top, 4 vertical centre, 5 bottom.
inline double edgeOf(const Rect &r, int edge) {
    switch (edge) {
    case 0: return r.x;
    case 1: return r.x + r.w / 2.0;
    case 2: return r.x + r.w;
    case 3: return r.y;
    case 4: return r.y + r.h / 2.0;
    default: return r.y + r.h;
    }
}

struct Arranged { int id; Rect box; };

// The selected layers to arrange, with what they paint; locked and empty ones left out.
inline std::vector<Arranged> arranged(const DocumentState &st) {
    std::vector<Arranged> out;
    for (int id : selectedRoots(st)) {
        const Layer *l = findLayer(st, id);
        if (!l || l->derived || (inheritedLocks(st, id) & kLockPosition)) continue;
        if (containsPositionedGradient(st, *l)) return {};  // no finite edge to align
        const Rect box = paintBounds(*l);
        if (!box.empty()) out.push_back({id, box});
    }
    return out;
}

// The moves as one step; how many layers moved, or -1.
inline int moveArranged(const char *step, const std::vector<std::pair<int, std::pair<int, int>>> &moves) {
    Document *d = doc();
    DocumentState next = d->state();
    int moved = 0;
    for (const auto &[id, delta] : moves) {
        if (!delta.first && !delta.second) continue;
        editLayer(next, id, [&](Layer &l) { translateLayer(l, delta.first, delta.second); });
        if (!redrawFilters(next, id)) return -1;
        ++moved;
    }
    if (!moved) return 0;
    d->commit(step, std::move(next));
    notify();
    return moved;
}

}  // namespace

extern "C" {

int oma_layers_align(int edge);
#if BRIDGE_HERE
int oma_layers_align(int edge) {
    Document *d = doc();
    if (!d || edge < 0 || edge > 5) return -1;
    const DocumentState &st = d->state();
    const std::vector<Arranged> layers = arranged(st);
    if (layers.empty()) return -1;
    Rect to = st.selection ? selectionBounds(st.selection) : Rect{};
    if (to.empty())
        for (const auto &a : layers) to = to.united(a.box);
    if (!st.selection && layers.size() < 2) return 0;   // one layer aligns to itself
    const double target = edgeOf(to, edge);
    std::vector<std::pair<int, std::pair<int, int>>> moves;
    for (const auto &a : layers) {
        const int by = int(std::lround(target - edgeOf(a.box, edge)));
        moves.push_back({a.id, edge < 3 ? std::pair{by, 0} : std::pair{0, by}});
    }
    return moveArranged("Align", moves);
}
#endif

int oma_layers_distribute(int edge);
#if BRIDGE_HERE
int oma_layers_distribute(int edge) {
    Document *d = doc();
    if (!d || edge < 0 || edge > 5) return -1;
    std::vector<Arranged> layers = arranged(d->state());
    if (layers.size() < 3) return -1;
    std::sort(layers.begin(), layers.end(), [&](const Arranged &a, const Arranged &b) { return edgeOf(a.box, edge) < edgeOf(b.box, edge); });
    const double first = edgeOf(layers.front().box, edge), last = edgeOf(layers.back().box, edge);
    const double step = (last - first) / double(layers.size() - 1);
    std::vector<std::pair<int, std::pair<int, int>>> moves;
    for (std::size_t i = 1; i + 1 < layers.size(); ++i) {
        const int by = int(std::lround(first + step * double(i) - edgeOf(layers[i].box, edge)));
        moves.push_back({layers[i].id, edge < 3 ? std::pair{by, 0} : std::pair{0, by}});
    }
    return moveArranged("Distribute", moves);
}
#endif

}  // extern "C"
