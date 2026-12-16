// Snapping (View > Snap, View > Snap To) and the grid. Each target pulls x and y on its own, and
// the nearest one within reach wins, as gimp_image_snap_point does (GPL-3, ported): guides at
// their exact place, grid lines (and their subdivisions), the canvas edges, and the edges and
// centres of what the visible layers paint. Grid and canvas only pull on the canvas or within reach of it.
// The grid is a preference, as the reference editor’s is: not image data, not saved, no undo step.

namespace bridge {

bool nearestOnPaths(const DocumentState &st, double x, double y, double &nx, double &ny);   // bridge_paths.inc

// The rect holding a layer's paint: its pixels' alpha, a Smart Object's placement, a group's
// contents. Masks do not count.
inline Rect paintBounds(const Layer &l) {
    if (l.derived) return {};
    if (l.isGroup) {
        Rect r;
        for (const auto &child : l.children) r = r.united(paintBounds(*child));
        return r;
    }
    Rect box = coverageBounds(l.pixels, 3);
    if (!box.empty()) {
        box.x += l.x;
        box.y += l.y;
    }
    return box;
}

// The same, kept per layer record (records do not change once made): snapping asks on every move.
inline Rect paintBoundsKept(const LayerPtr &layer) {
    struct Kept { std::weak_ptr<const Layer> layer; Rect bounds; };
    static std::unordered_map<const Layer *, Kept> kept;
    if (auto it = kept.find(layer.get()); it != kept.end() && it->second.layer.lock() == layer) return it->second.bounds;
    if (kept.size() > 4096) std::erase_if(kept, [](const auto &entry) { return entry.second.layer.expired(); });
    const Rect bounds = paintBounds(*layer);
    kept[layer.get()] = {layer, bounds};
    return bounds;
}

struct SnapSettings {
    bool on = true;
    bool guides = true, grid = false, canvas = true, layers = true, paths = false;
    double gridX = 10, gridY = 10, gridOffsetX = 0, gridOffsetY = 0;
    int subdivisions = 1;
};
inline SnapSettings &snapSettings() {
    static SnapSettings settings;
    return settings;
}

// One candidate on one axis: taken when nearer than the reach and every candidate so far.
inline bool snapAxis(double unsnapped, double nearest, double reach, double &best, double &target) {
    const double distance = std::abs(nearest - unsnapped);
    if (distance < std::min(reach, best)) {
        best = distance;
        target = nearest;
        return true;
    }
    return false;
}

// What visible layers paint, groups opened; skip leaves out the ones being moved.
inline void snapLayers(const std::vector<LayerPtr> &layers, const std::vector<int> &skip, std::vector<Rect> &out) {
    for (const LayerPtr &layer : layers) {
        if (!layer->visible || layer->derived) continue;
        if (std::find(skip.begin(), skip.end(), layer->id) != skip.end()) continue;
        if (layer->isGroup) {
            snapLayers(layer->children, skip, out);
            continue;
        }
        if (layer->isAdjustment) continue;
        if (const Rect r = paintBoundsKept(layer); !r.empty()) out.push_back(r);
    }
}

// What can pull on one axis at a point: lines across it (guides, grid, canvas edges) and the
// edges and centres of layers whose span on the other axis holds the point.
struct SnapAxisQuery {
    bool vertical;          // true: x, pulled by vertical lines
    double at, across;      // the coordinate, and the other one
    double reach;
};
inline bool snapOne(const DocumentState &st, const SnapAxisQuery &q, const std::vector<int> &skip, double &best, double &target) {
    const SnapSettings &s = snapSettings();
    bool hit = false;
    const double size = q.vertical ? st.width : st.height, sizeAcross = q.vertical ? st.height : st.width;
    // Off the canvas the grid is not drawn and the edges are not near: neither pulls there.
    const bool onCanvas = q.at >= -q.reach && q.at < size + q.reach && q.across >= -q.reach && q.across < sizeAcross + q.reach;
    if (s.guides)
        for (const Guide &g : st.guides)
            if (g.vertical == q.vertical) hit |= snapAxis(q.at, g.units / 32.0, q.reach, best, target);
    if (s.grid && onCanvas) {
        const double spacing = (q.vertical ? s.gridX : s.gridY) / std::max(1, s.subdivisions);
        const double offset = q.vertical ? s.gridOffsetX : s.gridOffsetY;
        if (spacing > 0) hit |= snapAxis(q.at, offset + std::nearbyint((q.at - offset) / spacing) * spacing, q.reach, best, target);
    }
    if (s.canvas && onCanvas) {
        hit |= snapAxis(q.at, 0, q.reach, best, target);
        hit |= snapAxis(q.at, size, q.reach, best, target);
    }
    if (s.layers) {
        std::vector<Rect> boxes;
        snapLayers(st.layers, skip, boxes);
        for (const Rect &r : boxes) {
            const double from = q.vertical ? r.x : r.y, length = q.vertical ? r.w : r.h;
            const int spanFrom = q.vertical ? r.y : r.x, spanLength = q.vertical ? r.h : r.w;
            const int across = int(q.across);
            if (across < spanFrom || across > spanFrom + spanLength) continue;
            hit |= snapAxis(q.at, from, q.reach, best, target);
            hit |= snapAxis(q.at, from + length, q.reach, best, target);
            hit |= snapAxis(q.at, from + length / 2.0, q.reach, best, target);
        }
    }
    // Paths: the nearest point on the selected or shown paths pulls each axis.
    if (s.paths) {
        double nx = 0, ny = 0;
        if (nearestOnPaths(st, q.vertical ? q.at : q.across, q.vertical ? q.across : q.at, nx, ny))
            hit |= snapAxis(q.at, q.vertical ? nx : ny, q.reach, best, target);
    }
    return hit;
}

inline bool snapPoint(const DocumentState &st, double x, double y, double reach, const std::vector<int> &skip, double &tx, double &ty) {
    tx = x;
    ty = y;
    if (!snapSettings().on || reach <= 0) return false;
    double bestX = std::numeric_limits<double>::max(), bestY = bestX;
    const bool hx = snapOne(st, {true, x, y, reach}, skip, bestX, tx);
    const bool hy = snapOne(st, {false, y, x, reach}, skip, bestY, ty);
    return hx || hy;
}

// A box: its centre, then each edge, may pull it on each axis; the nearest wins and the box keeps
// its size. The new top left comes back, on a whole pixel where an edge other than it pulled.
inline bool snapBox(const DocumentState &st, double x1, double y1, double x2, double y2, double reach, const std::vector<int> &skip,
             double &tx, double &ty) {
    tx = x1;
    ty = y1;
    if (!snapSettings().on || reach <= 0) return false;
    bool hit = false;
    const auto axis = [&](bool vertical, double a1, double a2, double across, double &out) {
        double best = std::numeric_limits<double>::max(), to = 0;
        const double centre = (a1 + a2) / 2;
        if (snapOne(st, {vertical, centre, across, reach}, skip, best, to)) {
            out = std::nearbyint(a1 + (to - centre));
            hit = true;
        }
        if (snapOne(st, {vertical, a1, across, reach}, skip, best, to)) {
            out = to;
            hit = true;
        }
        if (snapOne(st, {vertical, a2, across, reach}, skip, best, to)) {
            out = std::nearbyint(a1 + (to - a2));
            hit = true;
        }
    };
    axis(true, x1, x2, (y1 + y2) / 2, tx);
    axis(false, y1, y2, (x1 + x2) / 2, ty);
    return hit;
}

}  // namespace

extern "C" {

void oma_snap_set(int on);
#if BRIDGE_HERE
void oma_snap_set(int on) { snapSettings().on = on != 0; }
#endif
int oma_snap_get(void);
#if BRIDGE_HERE
int oma_snap_get(void) { return snapSettings().on ? 1 : 0; }
#endif
void oma_snap_set_targets(int guides, int grid, int canvas, int layers, int paths);
#if BRIDGE_HERE
void oma_snap_set_targets(int guides, int grid, int canvas, int layers, int paths) {
    SnapSettings &s = snapSettings();
    s.guides = guides != 0;
    s.grid = grid != 0;
    s.canvas = canvas != 0;
    s.layers = layers != 0;
    s.paths = paths != 0;
}
#endif
void oma_grid_set_subdiv(int n);
#if BRIDGE_HERE
void oma_grid_set_subdiv(int n) { snapSettings().subdivisions = std::clamp(n, 1, 64); }
#endif
int oma_grid_get_subdiv(void);
#if BRIDGE_HERE
int oma_grid_get_subdiv(void) { return snapSettings().subdivisions; }
#endif

int oma_grid_get(double *xspacing, double *yspacing, double *xoffset, double *yoffset);
#if BRIDGE_HERE
int oma_grid_get(double *xspacing, double *yspacing, double *xoffset, double *yoffset) {
    const SnapSettings &s = snapSettings();
    if (xspacing) *xspacing = s.gridX;
    if (yspacing) *yspacing = s.gridY;
    if (xoffset) *xoffset = s.gridOffsetX;
    if (yoffset) *yoffset = s.gridOffsetY;
    return 0;
}
#endif
int oma_grid_set(double xspacing, double yspacing, double xoffset, double yoffset);
#if BRIDGE_HERE
int oma_grid_set(double xspacing, double yspacing, double xoffset, double yoffset) {
    if (!std::isfinite(xspacing) || !std::isfinite(yspacing) || !std::isfinite(xoffset) || !std::isfinite(yoffset)) return 1;
    SnapSettings &s = snapSettings();
    s.gridX = std::max(xspacing, 1.0);
    s.gridY = std::max(yspacing, 1.0);
    s.gridOffsetX = xoffset;
    s.gridOffsetY = yoffset;
    return 0;
}
#endif

int oma_snap_point(double x, double y, double eps, double *tx, double *ty);
#if BRIDGE_HERE
int oma_snap_point(double x, double y, double eps, double *tx, double *ty) {
    const Document *d = doc();
    double sx = x, sy = y;
    const bool hit = d && snapPoint(d->state(), x, y, eps, {}, sx, sy);
    if (tx) *tx = sx;
    if (ty) *ty = sy;
    return hit ? 1 : 0;
}
#endif
int oma_snap_rect(double x1, double y1, double x2, double y2, double eps, double *tx, double *ty);
#if BRIDGE_HERE
int oma_snap_rect(double x1, double y1, double x2, double y2, double eps, double *tx, double *ty) {
    const Document *d = doc();
    double sx = x1, sy = y1;
    const bool hit = d && snapBox(d->state(), std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2), eps, {}, sx, sy);
    if (tx) *tx = sx;
    if (ty) *ty = sy;
    return hit ? 1 : 0;
}
#endif

}  // extern "C"
