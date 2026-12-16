// Perspective Clone (the reference editor’s Vanishing Point clone, on the canvas): in Modify mode the plane's
// four corners are dragged (a drag away from them moves the plane); in Paint mode Ctrl-click sets
// the source, and each stroke clones along the plane: positions go into the plane, take the source's
// offset there, and come back out through the plane's perspective. Each stroke is one step, on the
// selected pixel layer, with the brush's size, hardness and opacity. Included after bridge_tools.inc.

namespace bridge {

struct PerspectiveClone {
    Document *document = nullptr;
    double quad[8] = {0, 0, 0, 0, 0, 0, 0, 0};   // top left, top right, bottom right, bottom left
    bool placed = false;
    int grabbed = -1;                             // a corner, 4 the whole plane, -1 none
    double pressX = 0, pressY = 0, from[8] = {};
    bool sourceSet = false;
    double sourceX = 0, sourceY = 0;
    bool aligned = false;                         // the offset is fixed by the first stroke
    double offsetU = 0, offsetV = 0;
    // A stroke.
    int layer = -1;
    std::vector<float> before;
    int lx = 0, ly = 0, lw = 0, lh = 0;
    Surface painted;
    double lastX = 0, lastY = 0;
    bool painting = false;
    bool wasAligned = false;
};
inline PerspectiveClone &pclone() {
    static PerspectiveClone p;
    return p;
}

// The plane on the canvas: placed over the whole canvas until moved.
inline void pclonePlane() {
    PerspectiveClone &p = pclone();
    Document *d = doc();
    if (p.document != d) {
        p = PerspectiveClone();
        p.document = d;
    }
    if (!p.placed && d) {
        const double w = d->state().width, h = d->state().height;
        const double q[8] = {0, 0, w, 0, w, h, 0, h};
        std::copy_n(q, 8, p.quad);
        p.placed = true;
    }
}

// The homography from the unit square to the quad (and back), solved from its four corners.
inline bool homography(const double *quad, double *m) {
    const double x0 = quad[0], y0 = quad[1], x1 = quad[2], y1 = quad[3], x2 = quad[4], y2 = quad[5], x3 = quad[6], y3 = quad[7];
    const double dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2;
    const double sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3;
    double g = 0, h = 0;
    if (std::abs(sx) > 1e-12 || std::abs(sy) > 1e-12) {
        const double det = dx1 * dy2 - dx2 * dy1;
        if (std::abs(det) < 1e-12) return false;
        g = (sx * dy2 - dx2 * sy) / det;
        h = (dx1 * sy - sx * dy1) / det;
    }
    const double a = x1 - x0 + g * x1, b = x3 - x0 + h * x3, c = x0;
    const double d = y1 - y0 + g * y1, e = y3 - y0 + h * y3, f = y0;
    const double out[9] = {a, b, c, d, e, f, g, h, 1};
    std::copy_n(out, 9, m);
    return true;
}
inline bool invert3(const double *m, double *inv) {
    const double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (std::abs(det) < 1e-15) return false;
    const double r[9] = {m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                         m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                         m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
    for (int i = 0; i < 9; ++i) inv[i] = r[i] / det;
    return true;
}
inline void apply3(const double *m, double x, double y, double &ox, double &oy) {
    const double w = m[6] * x + m[7] * y + m[8];
    ox = (m[0] * x + m[1] * y + m[2]) / w;
    oy = (m[3] * x + m[4] * y + m[5]) / w;
}

// One dab at (cx, cy): the source through the plane, over the stroke's pixels.
inline void pcloneDab(double cx, double cy, const double *toPlane, const double *fromPlane) {
    PerspectiveClone &p = pclone();
    const double radius = std::max(.5, oma_brush_get_size() / 2), hardness = std::clamp(oma_brush_get_hardness(), 0.0, 1.0);
    const double opacity = std::clamp(oma_brush_get_opacity(), 0.0, 1.0);
    const int x0 = std::max(p.lx, int(std::floor(cx - radius))), x1 = std::min(p.lx + p.lw, int(std::ceil(cx + radius)) + 1);
    const int y0 = std::max(p.ly, int(std::floor(cy - radius))), y1 = std::min(p.ly + p.lh, int(std::ceil(cy + radius)) + 1);
    if (x0 >= x1 || y0 >= y1) return;
    std::vector<float> row(std::size_t(x1 - x0) * 4);
    const auto sample = [&](double sx, double sy, float *out) {
        sx -= p.lx + .5, sy -= p.ly + .5;
        const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
        const double fx = sx - ix, fy = sy - iy;
        double acc[3] = {0, 0, 0}, alpha = 0;
        for (int j = 0; j < 2; ++j)
            for (int k = 0; k < 2; ++k) {
                const int px = ix + k, py = iy + j;
                if (px < 0 || py < 0 || px >= p.lw || py >= p.lh) continue;
                const double wgt = (k ? fx : 1 - fx) * (j ? fy : 1 - fy);
                const float *q = &p.before[(std::size_t(py) * p.lw + px) * 4];
                for (int c = 0; c < 3; ++c) acc[c] += q[c] * q[3] * wgt;
                alpha += q[3] * wgt;
            }
        for (int c = 0; c < 3; ++c) out[c] = alpha > 0 ? float(acc[c] / alpha) : 0.f;
        out[3] = float(alpha);
    };
    for (int y = y0; y < y1; ++y) {
        p.painted.read({x0 - p.lx, y - p.ly, x1 - x0, 1}, row.data());
        for (int x = x0; x < x1; ++x) {
            const double d = std::hypot(x + .5 - cx, y + .5 - cy) / radius;
            if (d >= 1) continue;
            const double t = d <= hardness ? 0 : (d - hardness) / std::max(1e-6, 1 - hardness);
            const double a = opacity * (1 - t * t * (3 - 2 * t));
            double u = 0, v = 0, sx = 0, sy = 0;
            apply3(toPlane, x + .5, y + .5, u, v);
            apply3(fromPlane, u + p.offsetU, v + p.offsetV, sx, sy);
            float src[4];
            sample(sx, sy, src);
            float *o = &row[std::size_t(x - x0) * 4];
            const double sa = src[3] * a, oa = o[3], na = sa + oa * (1 - sa);
            for (int c = 0; c < 3; ++c) o[c] = na > 0 ? float((src[c] * sa + o[c] * oa * (1 - sa)) / na) : 0.f;
            o[3] = float(na);
        }
        p.painted.write({x0 - p.lx, y - p.ly, x1 - x0, 1}, row.data());
    }
}

inline int pclonePress(double x, double y, unsigned state) {
    ToolStack &s = stack();
    PerspectiveClone &p = pclone();
    pclonePlane();
    s.down = true;
    s.startX = s.x = x;
    s.startY = s.y = y;
    if (option("clone-mode") == 0) {
        // Modify: the corner within reach, or the whole plane.
        const double reach = 10 / s.scale;
        p.grabbed = 4;
        for (int i = 0; i < 4; ++i)
            if (std::hypot(p.quad[i * 2] - x, p.quad[i * 2 + 1] - y) <= reach) p.grabbed = i;
        p.pressX = x, p.pressY = y;
        std::copy_n(p.quad, 8, p.from);
        return 0;
    }
    if (state & kControl) {
        p.sourceSet = true;
        p.sourceX = x, p.sourceY = y;
        p.aligned = false;
        s.down = false;
        repaintOverlay();
        return 0;
    }
    if (!p.sourceSet) {
        s.down = false;
        refuse("Ctrl-click to set the source first.");
        return 1;
    }
    Document *d = doc();
    const DocumentState &st = d->state();
    const int id = st.selected.size() == 1 ? st.selected.front() : -1;
    const Layer *l = findLayer(st, id);
    if (!l || l->isGroup || l->isAdjustment || l->text || l->smart || fillKindOf(l) || l->alphaIsShape || (inheritedLocks(st, id) & (kLockPixels | kLockAll)) ||
        l->pixels.width() <= 0) {
        s.down = false;
        refuse("Perspective Clone paints on a pixel layer that is not locked.");
        return 1;
    }
    double m[9], inv[9];
    if (!homography(p.quad, m) || !invert3(m, inv)) {
        s.down = false;
        return 1;
    }
    p.wasAligned = p.aligned;
    if (!p.aligned) {
        double su = 0, sv = 0, du = 0, dv = 0;
        apply3(inv, p.sourceX, p.sourceY, su, sv);
        apply3(inv, x, y, du, dv);
        p.offsetU = su - du, p.offsetV = sv - dv;
        p.aligned = true;
    }
    p.layer = id;
    p.lx = l->x, p.ly = l->y, p.lw = l->pixels.width(), p.lh = l->pixels.height();
    p.before.resize(std::size_t(p.lw) * p.lh * 4);
    l->pixels.read({0, 0, p.lw, p.lh}, p.before.data());
    p.painted = l->pixels;
    p.painting = true;
    p.lastX = x, p.lastY = y;
    d->beginAction("Perspective Clone");
    pcloneDab(x, y, inv, m);
    DocumentState next = d->state();
    editLayer(next, id, [&](Layer &layer) { layer.pixels = p.painted; });
    d->commit("Perspective Clone", std::move(next));
    notify();
    return 0;
}

inline void pcloneMotion(double x, double y) {
    ToolStack &s = stack();
    PerspectiveClone &p = pclone();
    if (!s.down) return;
    s.x = x, s.y = y;
    if (option("clone-mode") == 0) {
        const double dx = x - p.pressX, dy = y - p.pressY;
        std::copy_n(p.from, 8, p.quad);
        if (p.grabbed == 4)
            for (int i = 0; i < 4; ++i) p.quad[i * 2] += dx, p.quad[i * 2 + 1] += dy;
        else if (p.grabbed >= 0)
            p.quad[p.grabbed * 2] += dx, p.quad[p.grabbed * 2 + 1] += dy;
        repaintOverlay();
        return;
    }
    if (!p.painting) return;
    double m[9], inv[9];
    if (!homography(p.quad, m) || !invert3(m, inv)) return;
    const double spacing = std::max(1.0, oma_brush_get_size() * .15);
    const double length = std::hypot(x - p.lastX, y - p.lastY);
    if (length < spacing) return;
    const int steps = int(length / spacing);
    double ax = p.lastX, ay = p.lastY;
    for (int k = 1; k <= steps; ++k) {
        ax = p.lastX + (x - p.lastX) * k * spacing / length, ay = p.lastY + (y - p.lastY) * k * spacing / length;
        pcloneDab(ax, ay, inv, m);
    }
    p.lastX = ax, p.lastY = ay;
    Document *d = doc();
    DocumentState next = d->state();
    editLayer(next, p.layer, [&](Layer &layer) { layer.pixels = p.painted; });
    d->commit("Perspective Clone", std::move(next));
    notify();
}

inline void cancelPclone() {
    PerspectiveClone &p = pclone();
    if (p.painting) {
        if (p.document == doc() && p.document && p.document->inAction()) p.document->endAction(true);
        p.painting = false;
        p.aligned = p.wasAligned;
        p.before.clear();
        p.painted = {};
        notify();
    } else if (p.grabbed >= 0) {
        std::copy_n(p.from, 8, p.quad);
    }
    p.grabbed = -1;
}

inline void pcloneRelease(double x, double y) {
    PerspectiveClone &p = pclone();
    pcloneMotion(x, y);
    if (p.painting) {
        Document *d = doc();
        if (d && d->inAction()) d->endAction(false);
        p.painting = false;
        p.before.clear();
        notify();
    }
    p.grabbed = -1;
    stack().down = false;
    repaintOverlay();
}

inline bool pcloneShown() { return stack().tool == OMA_TOOL_PCLONE && pclone().placed && pclone().document == doc(); }

inline void drawPclone(Canvas &canvas) {
    const PerspectiveClone &p = pclone();
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        canvas.line(toViewX(p.quad[i * 2]), toViewY(p.quad[i * 2 + 1]), toViewX(p.quad[j * 2]), toViewY(p.quad[j * 2 + 1]));
        const double cx = toViewX(p.quad[i * 2]), cy = toViewY(p.quad[i * 2 + 1]), r = 4;
        canvas.line(cx - r, cy - r, cx + r, cy - r);
        canvas.line(cx + r, cy - r, cx + r, cy + r);
        canvas.line(cx + r, cy + r, cx - r, cy + r);
        canvas.line(cx - r, cy + r, cx - r, cy - r);
    }
    if (p.sourceSet) {
        const double cx = toViewX(p.sourceX), cy = toViewY(p.sourceY);
        canvas.line(cx - 6, cy, cx + 6, cy);
        canvas.line(cx, cy - 6, cx, cy + 6);
    }
}

}  // namespace
