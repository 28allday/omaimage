// The Pen, as the reference editor’s: a click places a corner, a drag pulls a smooth anchor's handles; the
// anchors go into the pen's path (the selected one, or the Work Path, which a new drawing
// replaces as the reference editor’s does), each press one undo step. With no stroke open it edits: drag an
// anchor or a handle, click a segment to add an anchor, Alt converts, Ctrl-click deletes. Undo or
// redo ends the open stroke. Included after bridge_paths.inc.

namespace bridge {

struct PenState {
    int document = -1;           // Document::id() the pen works on
    int path = -1;               // its path's id
    int open = -1;               // the open stroke's index; -1 none
    int kept = 0;                // anchors the open stroke had when it was taken up again; 0 a new stroke
    bool dragging = false;       // a press's handles are being pulled
    int selStroke = -1, selAnchor = -1;
    uint64_t revision = 0;       // the document's revision after the pen's last step
    std::string key;             // the step the current press or edit folds into
    unsigned presses = 0;
    // An edit of existing anchors.
    Document *editDocument = nullptr;
    int editKind = 0, editStroke = -1, editAnchor = -1;
    double editX = 0, editY = 0;
    paths::Knot editFrom;
};
inline PenState &pen() {
    static PenState state;
    return state;
}

// Keep a live anchor edit reversible until the pointer is released. A click
// that only selects an anchor never opens a history step.
inline void finishPenEdit(PenState &p, bool cancel) {
    Document *d = p.editDocument;
    p.editDocument = nullptr;
    p.editKind = 0;
    p.key.clear();
    if (!d || !documentOpen(d) || d->id() != p.document) return;
    d->endAction(cancel);
    p.revision = d->revision();
    if (cancel) p.selStroke = p.selAnchor = -1;
    if (d == doc()) notifyPaths();
}

// The pen's state for the current document. Another document, an undo or a redo (any change the
// pen did not make) ends the open stroke; a path that went is let go.
inline PenState &penNow() {
    PenState &p = pen();
    Document *d = doc();
    if (p.editDocument && (p.editDocument != d || p.revision != d->revision())) finishPenEdit(p, false);
    if (!d || p.document != d->id()) {
        p = PenState();
        if (d) p.document = d->id(), p.revision = d->revision();
        return p;
    }
    if (p.revision != d->revision()) {
        // What the pen held may be gone: no open stroke, no selected anchor.
        p.open = -1;
        p.selStroke = p.selAnchor = -1;
        p.dragging = false;
        p.editKind = 0;
        p.key.clear();
        p.revision = d->revision();
    }
    if (p.path >= 0 && !pathById(d->state(), p.path)) {
        p = PenState();
        p.document = d->id();
        p.revision = d->revision();
    }
    return p;
}

inline bool penDecoded(paths::Decoded &out) {
    const PenState &p = pen();
    Document *d = doc();
    const DocPath *path = d ? pathById(d->state(), p.path) : nullptr;
    return path && decodedPath(d->state(), *path, out);
}

// The pen's path written back as one step (folding into the step of key when it is the last).
inline void penStore(const char *name, const paths::Decoded &decoded, DocumentState *base = nullptr) {
    PenState &p = pen();
    Document *d = doc();
    DocumentState next = base ? std::move(*base) : d->state();
    if (!putPathRecords(next, p.path, paths::encode(decoded, next.width, next.height))) return;
    next.selectedPath = p.path;
    if (p.editKind && !p.editDocument) {
        d->beginAction(name);
        p.editDocument = d;
    }
    if (p.key.empty()) d->commit(name, std::move(next));
    else d->commitMerged(name, std::move(next), p.key);
    p.revision = d->revision();
    notifyPaths();
}

inline void beginPenStep() {
    PenState &p = pen();
    p.key = "pen-" + std::to_string(p.document) + "-" + std::to_string(++p.presses);
}

// Where (x, y) is on the pen's path: 1 an anchor, 2 / 3 the selected anchor's in / out handle, 4
// a segment (t along it), 0 nothing within tol.
inline int penHitAt(const paths::Decoded &d, double x, double y, double tol, int &stroke, int &anchor, double &t) {
    const PenState &p = pen();
    if (p.selStroke >= 0 && p.selStroke < int(d.strokes.size()) && p.selAnchor >= 0 &&
        p.selAnchor < int(d.strokes[std::size_t(p.selStroke)].knots.size())) {
        const paths::Knot &k = d.strokes[std::size_t(p.selStroke)].knots[std::size_t(p.selAnchor)];
        stroke = p.selStroke, anchor = p.selAnchor;
        if (std::hypot(k.inX - x, k.inY - y) <= tol && (k.inX != k.x || k.inY != k.y)) return 2;
        if (std::hypot(k.outX - x, k.outY - y) <= tol && (k.outX != k.x || k.outY != k.y)) return 3;
    }
    for (std::size_t s = 0; s < d.strokes.size(); ++s)
        for (std::size_t a = 0; a < d.strokes[s].knots.size(); ++a)
            if (std::hypot(d.strokes[s].knots[a].x - x, d.strokes[s].knots[a].y - y) <= tol) {
                stroke = int(s), anchor = int(a);
                return 1;
            }
    // Segments: the nearest point on each, sampled.
    double best = tol;
    int found = 0;
    for (std::size_t s = 0; s < d.strokes.size(); ++s) {
        const auto &knots = d.strokes[s].knots;
        const std::size_t segments = knots.size() < 2 ? 0 : d.strokes[s].closed ? knots.size() : knots.size() - 1;
        for (std::size_t i = 0; i < segments; ++i) {
            const paths::Knot &a = knots[i], &b = knots[(i + 1) % knots.size()];
            for (int step = 1; step < 64; ++step) {
                const double u = step / 64.0, v = 1 - u;
                const double px = v * v * v * a.x + 3 * v * v * u * a.outX + 3 * v * u * u * b.inX + u * u * u * b.x;
                const double py = v * v * v * a.y + 3 * v * v * u * a.outY + 3 * v * u * u * b.inY + u * u * u * b.y;
                const double dist = std::hypot(px - x, py - y);
                if (dist <= best) best = dist, stroke = int(s), anchor = int(i), t = u, found = 4;
            }
        }
    }
    return found;
}

// A segment split at t (de Casteljau): the new anchor after knot i, its handles on the curve.
inline int splitSegment(paths::Stroke &s, int i, double t) {
    paths::Knot &a = s.knots[std::size_t(i)];
    paths::Knot &b = s.knots[(std::size_t(i) + 1) % s.knots.size()];
    const auto lerp = [&](double p, double q) { return p + (q - p) * t; };
    const double ax = lerp(a.x, a.outX), ay = lerp(a.y, a.outY), bx = lerp(a.outX, b.inX), by = lerp(a.outY, b.inY);
    const double cx = lerp(b.inX, b.x), cy = lerp(b.inY, b.y);
    const double dx = lerp(ax, bx), dy = lerp(ay, by), ex = lerp(bx, cx), ey = lerp(by, cy);
    const double mx = lerp(dx, ex), my = lerp(dy, ey);
    a.outX = ax, a.outY = ay;
    b.inX = cx, b.inY = cy;
    paths::Knot k{dx, dy, mx, my, ex, ey, true};
    s.knots.insert(s.knots.begin() + i + 1, k);
    return i + 1;
}

}  // namespace

extern "C" {

int oma_pen_active(void);
#if BRIDGE_HERE
int oma_pen_active(void) { return penNow().open >= 0 ? 1 : 0; }
#endif
int oma_pen_path(void);
#if BRIDGE_HERE
int oma_pen_path(void) { return penNow().path; }
#endif
int oma_pen_dragging(void);
#if BRIDGE_HERE
int oma_pen_dragging(void) {
    const PenState &p = penNow();
    return p.dragging || p.editKind ? 1 : 0;
}
#endif

int oma_pen_set_path(int id);
#if BRIDGE_HERE
int oma_pen_set_path(int id) {
    PenState &p = penNow();
    Document *d = doc();
    if (!d || (id >= 0 && !pathById(d->state(), id))) return 1;
    if (p.editKind) finishPenEdit(p, false);
    p.path = id;
    p.open = -1;
    p.selStroke = p.selAnchor = -1;
    p.dragging = false;
    p.editKind = 0;
    return 0;
}
#endif

int oma_pen_press(double x, double y);
#if BRIDGE_HERE
int oma_pen_press(double x, double y) {
    PenState &p = penNow();
    Document *d = doc();
    if (!d || !std::isfinite(x) || !std::isfinite(y) || p.dragging) return 1;
    DocumentState base = d->state();
    paths::Decoded decoded;
    // The pen's path: the one it holds, the selected one, or the Work Path, which a new drawing
    // replaces (a new Work Path when there is none).
    if (p.path < 0 || !pathById(base, p.path)) {
        if (const DocPath *chosen = pathById(base, base.selectedPath)) {
            p.path = chosen->id;
        } else {
            int work = -1;
            for (const auto &path : base.paths)
                if (path->work) work = path->id;
            if (work < 0) {
                auto path = std::make_shared<DocPath>();
                path->id = work = engine().nextItemId++;
                path->name = "Work Path";
                path->work = true;
                path->visible = true;
                base.paths.insert(base.paths.begin(), std::move(path));
            }
            const int at = pathIndex(base, work);
            auto emptied = std::make_shared<DocPath>(*base.paths[std::size_t(at)]);
            emptied->records = paths::encode(paths::Decoded{}, base.width, base.height);
            base.paths[std::size_t(at)] = std::move(emptied);
            p.path = work;
        }
        p.open = -1;
    }
    const DocPath *path = pathById(base, p.path);
    if (!path || !decodedPath(base, *path, decoded)) return 1;
    if (p.open < 0 || p.open >= int(decoded.strokes.size())) {
        decoded.strokes.push_back({});
        p.open = int(decoded.strokes.size()) - 1;
        p.kept = 0;
    }
    paths::Stroke &s = decoded.strokes[std::size_t(p.open)];
    s.knots.push_back({x, y, x, y, x, y, false});
    p.selStroke = p.selAnchor = -1;   // drawing selects nothing; editing does
    beginPenStep();
    penStore("Add Anchor", decoded, &base);
    p.dragging = true;
    return 0;
}
#endif

int oma_pen_drag(double x, double y);
#if BRIDGE_HERE
int oma_pen_drag(double x, double y) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (!p.dragging || p.open < 0 || !penDecoded(decoded) || p.open >= int(decoded.strokes.size())) return 1;
    paths::Knot &k = decoded.strokes[std::size_t(p.open)].knots.back();
    k.outX = x, k.outY = y;
    k.inX = 2 * k.x - x, k.inY = 2 * k.y - y;
    k.linked = std::hypot(x - k.x, y - k.y) > 0;
    penStore("Add Anchor", decoded);
    return 0;
}
#endif

int oma_pen_release(void);
#if BRIDGE_HERE
int oma_pen_release(void) {
    PenState &p = penNow();
    p.dragging = false;
    return 0;
}
#endif

int oma_pen_hit_first(double x, double y, double tol);
#if BRIDGE_HERE
int oma_pen_hit_first(double x, double y, double tol) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open < 0 || !penDecoded(decoded) || p.open >= int(decoded.strokes.size())) return 0;
    const auto &knots = decoded.strokes[std::size_t(p.open)].knots;
    return knots.size() >= 2 && std::hypot(knots[0].x - x, knots[0].y - y) <= tol ? 1 : 0;
}
#endif

int oma_pen_close(void);
#if BRIDGE_HERE
int oma_pen_close(void) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open < 0 || !penDecoded(decoded) || p.open >= int(decoded.strokes.size())) return 1;
    decoded.strokes[std::size_t(p.open)].closed = true;
    p.key.clear();
    penStore("Close Path", decoded);
    p.open = -1;
    p.dragging = false;
    return 0;
}
#endif

int oma_pen_finish(void);
#if BRIDGE_HERE
int oma_pen_finish(void) {
    PenState &p = penNow();
    if (p.open < 0) return 1;
    p.open = -1;
    p.dragging = false;
    p.key.clear();
    return 0;
}
#endif

int oma_pen_cancel(void);
#if BRIDGE_HERE
int oma_pen_cancel(void) {
    PenState &p = penNow();
    Document *d = doc();
    paths::Decoded decoded;
    if (p.open < 0 || !penDecoded(decoded) || p.open >= int(decoded.strokes.size())) return 1;
    // A stroke taken up again loses only what was added to it; a new one goes whole.
    auto &knots = decoded.strokes[std::size_t(p.open)].knots;
    const int kept = std::min(p.kept, int(knots.size()));
    const bool shortened = kept > 0 && kept < int(knots.size());
    if (kept > 0) knots.resize(std::size_t(kept));
    else decoded.strokes.erase(decoded.strokes.begin() + p.open);
    p.open = -1;
    p.kept = 0;
    p.dragging = false;
    p.key.clear();
    p.selStroke = p.selAnchor = -1;
    if (kept > 0) {
        if (shortened) penStore("Delete Path Component", decoded);
        return 0;
    }
    if (decoded.strokes.empty() && !isShapePath(d->state(), p.path)) {
        // An emptied path goes with it.
        DocumentState next = d->state();
        const int at = pathIndex(next, p.path);
        next.paths.erase(next.paths.begin() + at);
        if (next.selectedPath == p.path) next.selectedPath = -1;
        d->commit("Delete Path", std::move(next));
        p.path = -1;
        p.revision = d->revision();
        notifyPaths();
        return 0;
    }
    penStore("Delete Path Component", decoded);
    return 0;
}
#endif

int oma_pen_delete_last(void);
#if BRIDGE_HERE
int oma_pen_delete_last(void) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open < 0 || p.dragging || !penDecoded(decoded) || p.open >= int(decoded.strokes.size())) return 1;
    auto &knots = decoded.strokes[std::size_t(p.open)].knots;
    if (knots.size() <= 1) return oma_pen_cancel();
    knots.pop_back();
    p.key.clear();
    penStore("Delete Anchor", decoded);
    return 0;
}
#endif

int oma_pen_handles(double *xy6);
#if BRIDGE_HERE
int oma_pen_handles(double *xy6) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open < 0 || !penDecoded(decoded) || p.open >= int(decoded.strokes.size())) return 0;
    const auto &knots = decoded.strokes[std::size_t(p.open)].knots;
    if (knots.empty()) return 0;
    const paths::Knot &k = knots.back();
    if (xy6) {
        const double v[6] = {k.inX, k.inY, k.x, k.y, k.outX, k.outY};
        std::copy_n(v, 6, xy6);
    }
    return 1;
}
#endif

int oma_pen_hit(double x, double y, double tol);
#if BRIDGE_HERE
int oma_pen_hit(double x, double y, double tol) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open >= 0 || !penDecoded(decoded)) return 0;
    int s = -1, a = -1;
    double t = 0;
    return penHitAt(decoded, x, y, tol, s, a, t);
}
#endif

int oma_pen_edit_begin(double x, double y, double tol, int mode);
#if BRIDGE_HERE
int oma_pen_edit_begin(double x, double y, double tol, int mode) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open >= 0 || p.dragging || p.editKind || !penDecoded(decoded)) return 0;
    int s = -1, a = -1;
    double t = 0;
    int kind = penHitAt(decoded, x, y, tol, s, a, t);
    if (!kind) return 0;
    beginPenStep();
    p.editKind = kind;
    if (kind == 4) {
        // A click on a segment adds an anchor there and drags it.
        a = splitSegment(decoded.strokes[std::size_t(s)], a, t);
        penStore("Add Anchor Point", decoded);
        kind = 1;
    } else if (kind == 1 && mode == 1) {
        kind = 4;   // Alt on an anchor: convert, pulling symmetric handles out
    }
    p.editKind = kind;
    p.editStroke = s;
    p.editAnchor = a;
    p.editX = x;
    p.editY = y;
    p.editFrom = decoded.strokes[std::size_t(s)].knots[std::size_t(a)];
    p.selStroke = s;
    p.selAnchor = a;
    return kind;
}
#endif

int oma_pen_edit_drag(double x, double y, int symmetric);
#if BRIDGE_HERE
int oma_pen_edit_drag(double x, double y, int symmetric) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (!p.editKind || !penDecoded(decoded) || p.editStroke >= int(decoded.strokes.size())) return 1;
    auto &knots = decoded.strokes[std::size_t(p.editStroke)].knots;
    if (p.editAnchor < 0 || p.editAnchor >= int(knots.size())) return 1;
    paths::Knot &k = knots[std::size_t(p.editAnchor)];
    const paths::Knot &f = p.editFrom;
    switch (p.editKind) {
    case 1: {   // the anchor, its handles with it
        const double dx = x - p.editX, dy = y - p.editY;
        k = f;
        k.x += dx, k.y += dy, k.inX += dx, k.inY += dy, k.outX += dx, k.outY += dy;
        break;
    }
    case 2: case 3: {   // a handle alone (the anchor becomes a corner); Shift mirrors the other
        double &hx = p.editKind == 2 ? k.inX : k.outX, &hy = p.editKind == 2 ? k.inY : k.outY;
        double &ox = p.editKind == 2 ? k.outX : k.inX, &oy = p.editKind == 2 ? k.outY : k.inY;
        hx = x, hy = y;
        if (symmetric) {
            ox = 2 * k.x - x, oy = 2 * k.y - y;
            k.linked = true;
        } else {
            ox = p.editKind == 2 ? f.outX : f.inX;
            oy = p.editKind == 2 ? f.outY : f.inY;
            k.linked = false;
        }
        break;
    }
    case 4:   // converting: symmetric handles from the anchor
        k.outX = x, k.outY = y;
        k.inX = 2 * k.x - x, k.inY = 2 * k.y - y;
        k.linked = true;
        break;
    default:
        return 1;
    }
    penStore(p.editKind == 4 ? "Convert Point" : "Edit Anchor", decoded);
    return 0;
}
#endif

int oma_pen_edit_retract(void);
#if BRIDGE_HERE
int oma_pen_edit_retract(void) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.editKind != 4 || !penDecoded(decoded)) return 1;
    paths::Knot &k = decoded.strokes[std::size_t(p.editStroke)].knots[std::size_t(p.editAnchor)];
    k.inX = k.outX = k.x;
    k.inY = k.outY = k.y;
    k.linked = false;
    penStore("Convert Point", decoded);
    return 0;
}
#endif

int oma_pen_edit_end(void);
#if BRIDGE_HERE
int oma_pen_edit_end(void) {
    finishPenEdit(penNow(), false);
    return 0;
}
#endif

int oma_pen_edit_cancel(void);
#if BRIDGE_HERE
int oma_pen_edit_cancel(void) {
    finishPenEdit(penNow(), true);
    return 0;
}
#endif

inline int deleteAnchor(int s, int a) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (!penDecoded(decoded) || s < 0 || s >= int(decoded.strokes.size())) return 1;
    auto &stroke = decoded.strokes[std::size_t(s)];
    if (a < 0 || a >= int(stroke.knots.size())) return 1;
    stroke.knots.erase(stroke.knots.begin() + a);
    if (stroke.knots.size() < 2) decoded.strokes.erase(decoded.strokes.begin() + s);
    p.selStroke = p.selAnchor = -1;
    p.key.clear();
    penStore("Delete Anchor Point", decoded);
    return 0;
}

int oma_pen_delete_at(double x, double y, double tol);
#if BRIDGE_HERE
int oma_pen_delete_at(double x, double y, double tol) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open >= 0 || !penDecoded(decoded)) return 1;
    int s = -1, a = -1;
    double t = 0;
    if (penHitAt(decoded, x, y, tol, s, a, t) != 1) return 1;
    return deleteAnchor(s, a);
}
#endif
int oma_pen_delete_selected(void);
#if BRIDGE_HERE
int oma_pen_delete_selected(void) {
    PenState &p = penNow();
    if (p.open >= 0 || p.selStroke < 0) return 1;
    return deleteAnchor(p.selStroke, p.selAnchor);
}
#endif

int oma_pen_selected(double *xy6);
#if BRIDGE_HERE
int oma_pen_selected(double *xy6) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.selStroke < 0 || !penDecoded(decoded) || p.selStroke >= int(decoded.strokes.size())) return 0;
    const auto &knots = decoded.strokes[std::size_t(p.selStroke)].knots;
    if (p.selAnchor < 0 || p.selAnchor >= int(knots.size())) return 0;
    const paths::Knot &k = knots[std::size_t(p.selAnchor)];
    if (xy6) {
        const double v[6] = {k.inX, k.inY, k.x, k.y, k.outX, k.outY};
        std::copy_n(v, 6, xy6);
    }
    return 1;
}
#endif
int oma_pen_deselect(void);
#if BRIDGE_HERE
int oma_pen_deselect(void) {
    PenState &p = penNow();
    p.selStroke = p.selAnchor = -1;
    return 0;
}
#endif

int oma_pen_nudge(double dx, double dy, int whole);
#if BRIDGE_HERE
int oma_pen_nudge(double dx, double dy, int whole) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open >= 0 || !penDecoded(decoded) || (!whole && p.selStroke < 0)) return 1;
    const auto shift = [&](paths::Knot &k) {
        k.x += dx, k.y += dy, k.inX += dx, k.inY += dy, k.outX += dx, k.outY += dy;
    };
    if (whole) {
        for (auto &s : decoded.strokes)
            for (auto &k : s.knots) shift(k);
    } else {
        if (p.selStroke >= int(decoded.strokes.size()) || p.selAnchor >= int(decoded.strokes[std::size_t(p.selStroke)].knots.size())) return 1;
        shift(decoded.strokes[std::size_t(p.selStroke)].knots[std::size_t(p.selAnchor)]);
    }
    // Repeated nudges of the same anchor, or of the whole path, are one step; another target starts its own.
    p.key = "pen-nudge-" + std::to_string(p.path) + (whole ? "-all" : "-" + std::to_string(p.selStroke) + "-" + std::to_string(p.selAnchor));
    penStore("Nudge", decoded);
    return 0;
}
#endif

int oma_pen_continue_at(double x, double y, double tol);
#if BRIDGE_HERE
int oma_pen_continue_at(double x, double y, double tol) {
    PenState &p = penNow();
    paths::Decoded decoded;
    if (p.open >= 0 || !penDecoded(decoded)) return 1;
    for (std::size_t s = 0; s < decoded.strokes.size(); ++s) {
        auto &stroke = decoded.strokes[s];
        if (stroke.closed || stroke.knots.empty()) continue;
        const bool atLast = std::hypot(stroke.knots.back().x - x, stroke.knots.back().y - y) <= tol;
        const bool atFirst = !atLast && std::hypot(stroke.knots.front().x - x, stroke.knots.front().y - y) <= tol;
        if (!atLast && !atFirst) continue;
        if (atFirst) {
            // Reversed, so the pen goes on from what was its first anchor.
            std::reverse(stroke.knots.begin(), stroke.knots.end());
            for (auto &k : stroke.knots) std::swap(k.inX, k.outX), std::swap(k.inY, k.outY);
            p.key.clear();
            penStore("Continue Path", decoded);
        }
        p.open = int(s);
        p.kept = int(stroke.knots.size());
        p.selStroke = int(s);
        p.selAnchor = int(stroke.knots.size()) - 1;
        return 0;
    }
    return 1;
}
#endif

int oma_pen_reset(void);
#if BRIDGE_HERE
int oma_pen_reset(void) {
    PenState &p = penNow();
    const int document = p.document;
    const uint64_t revision = p.revision;
    p = PenState();
    p.document = document;
    p.revision = revision;
    return 0;
}
#endif

int oma_pen_index_path(int *indexes, int capacity);
#if BRIDGE_HERE
int oma_pen_index_path(int *indexes, int capacity) {
    PenState &p = penNow();
    Document *d = doc();
    const int at = d ? pathIndex(d->state(), p.path) : -1;
    if (at < 0) return -1;
    if (indexes && capacity > 0) indexes[0] = at;
    return 1;
}
#endif
int oma_pen_open_stroke(void);
#if BRIDGE_HERE
int oma_pen_open_stroke(void) { return penNow().open; }
#endif
int oma_pen_selected_index(int *stroke, int *anchor);
#if BRIDGE_HERE
int oma_pen_selected_index(int *stroke, int *anchor) {
    PenState &p = penNow();
    if (p.selStroke < 0) return 0;
    if (stroke) *stroke = p.selStroke;
    if (anchor) *anchor = p.selAnchor;
    return 1;
}
#endif
int oma_pen_stroke_count(int *anchors);
#if BRIDGE_HERE
int oma_pen_stroke_count(int *anchors) {
    penNow();
    paths::Decoded decoded;
    if (!penDecoded(decoded)) return -1;
    int total = 0;
    for (const auto &s : decoded.strokes) total += int(s.knots.size());
    if (anchors) *anchors = total;
    return int(decoded.strokes.size());
}
#endif
// The pen path's geometry at float32, digested: it survives a save and a reload.
int oma_pen_geometry_digest(char *hex, int size);
#if BRIDGE_HERE
int oma_pen_geometry_digest(char *hex, int size) {
    penNow();
    paths::Decoded decoded;
    if (!hex || size < 65 || !penDecoded(decoded)) return 1;
    std::vector<float> values;
    for (const auto &s : decoded.strokes) {
        values.push_back(s.closed ? 1.f : 0.f);
        for (const auto &k : s.knots)
            for (double v : {k.inX, k.inY, k.x, k.y, k.outX, k.outY}) values.push_back(float(v));
    }
    const std::string digest = sha256Hex(values.data(), values.size() * sizeof(float));
    std::snprintf(hex, std::size_t(size), "%s", digest.c_str());
    return 0;
}
#endif
int oma_pen_rebind(const int *indexes, int depth, int openStroke, int selStroke, int selAnchor);
#if BRIDGE_HERE
int oma_pen_rebind(const int *indexes, int depth, int openStroke, int selStroke, int selAnchor) {
    PenState &p = penNow();
    Document *d = doc();
    if (!d || !indexes || depth != 1 || indexes[0] < 0 || indexes[0] >= int(d->state().paths.size())) return 1;
    const int id = d->state().paths[std::size_t(indexes[0])]->id;
    paths::Decoded decoded;
    if (!decodedPath(d->state(), *pathById(d->state(), id), decoded)) return 1;
    const int strokes = int(decoded.strokes.size());
    if (openStroke >= strokes || selStroke >= strokes) return 1;
    if (selStroke >= 0 && (selAnchor < 0 || selAnchor >= int(decoded.strokes[std::size_t(selStroke)].knots.size()))) return 1;
    if (p.editKind) finishPenEdit(p, false);
    p.path = id;
    p.open = openStroke;
    p.kept = 0;
    p.selStroke = selStroke;
    p.selAnchor = selStroke >= 0 ? selAnchor : -1;
    p.dragging = false;
    p.editKind = 0;
    p.key.clear();
    return 0;
}
#endif

}  // extern "C"
