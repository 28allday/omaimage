// The Warp tool (the reference editor’s Liquify brush on the canvas): strokes push the selected pixel layer
// through a displacement field (move, grow, shrink, swirl either way, erase or smooth the
// warping), each dab effect-size wide at effect-strength, softened by effect-hardness. Shown live
// without a history step; Enter (or another tool) merges it as one step, Escape drops it.
// Included after bridge_tools.inc.

namespace bridge {

struct WarpSession {
    Document *document = nullptr;
    int layer = -1;
    std::shared_ptr<const DocumentState> start;
    std::shared_ptr<const DocumentState> shown;   // the preview state last put in place
    int x = 0, y = 0, w = 0, h = 0;          // the layer's pixels, image coordinates
    std::vector<float> original;             // their RGBA
    std::vector<float> dx, dy;               // where each pixel takes its colour from, relative
    Surface warped;
    double lastX = 0, lastY = 0, travelled = 0;
    bool changed = false;
};
inline WarpSession &warpSession() {
    static WarpSession s;
    return s;
}

inline bool warpActive() {
    WarpSession &s = warpSession();
    if (s.document && s.document != doc()) s = WarpSession();
    return s.document != nullptr;
}

inline void endWarp(bool apply) {
    WarpSession &s = warpSession();
    Document *d = s.document;
    if (!d) return;
    const bool current = d == doc();
    const Layer *shown = current ? findLayer(d->state(), s.layer) : nullptr;
    const Layer *began = shown ? findLayer(*s.start, s.layer) : nullptr;
    if (current && (d->snapshot() == s.shown || d->snapshot() == s.start)) {
        // Nothing but the warp touched the document: the state it began from, exactly.
        DocumentState next = d->state();
        d->restoreQuietly(s.start);
        if (apply && s.changed) d->commit("Warp Transform", std::move(next));
    } else if (shown && began) {
        // Only the warped layer's pixels are the session's: whatever else changed meanwhile stays.
        DocumentState next = d->state();
        DocumentState before = next;
        editLayer(before, s.layer, [&](Layer &l) { l.pixels = began->pixels; });
        d->restoreQuietly(std::make_shared<const DocumentState>(std::move(before)));
        if (apply && s.changed) d->commit("Warp Transform", std::move(next));
    }
    s = WarpSession();
    notify();
    repaintOverlay();
}

inline void settleWarp() {
    if (warpSession().document) endWarp(true);
}

// The layer the warp works on: the selected pixel layer.
inline bool beginWarp() {
    Document *d = doc();
    if (!d) return false;
    const DocumentState &st = d->state();
    const int id = st.selected.size() == 1 ? st.selected.front() : -1;
    const Layer *l = findLayer(st, id);
    if (!l || l->isGroup || l->isAdjustment || l->text || l->smart || fillKindOf(l) || l->alphaIsShape || !l->visible) {
        refuse("Warp works on a pixel layer. Rasterize it first, or choose one.");
        return false;
    }
    if (inheritedLocks(st, id) & (kLockPixels | kLockAll)) {
        refuse("The layer is locked.");
        return false;
    }
    if (l->pixels.width() <= 0 || l->pixels.height() <= 0) return false;
    WarpSession &s = warpSession();
    s = WarpSession();
    s.document = d;
    s.layer = id;
    s.start = d->snapshot();
    s.x = l->x, s.y = l->y, s.w = l->pixels.width(), s.h = l->pixels.height();
    s.original.resize(std::size_t(s.w) * s.h * 4);
    l->pixels.read({0, 0, s.w, s.h}, s.original.data());
    s.dx.assign(std::size_t(s.w) * s.h, 0.f);
    s.dy.assign(s.dx.size(), 0.f);
    s.warped = l->pixels;
    return true;
}

// One dab at (cx, cy) moving by (mx, my) since the last: the field changed under the brush, and
// the pixels there drawn again from the original.
inline void warpDab(double cx, double cy, double mx, double my) {
    WarpSession &s = warpSession();
    const double radius = std::max(1.0, option("effect-size") / 2), strength = std::clamp(option("effect-strength") / 100, 0.0, 1.0);
    const double hardness = std::clamp(option("effect-hardness"), 0.0, 1.0);
    const int behavior = int(option("behavior"));
    const double lx = cx - s.x, ly = cy - s.y;
    const int x0 = std::max(0, int(std::floor(lx - radius))), x1 = std::min(s.w, int(std::ceil(lx + radius)) + 1);
    const int y0 = std::max(0, int(std::floor(ly - radius))), y1 = std::min(s.h, int(std::ceil(ly + radius)) + 1);
    if (x0 >= x1 || y0 >= y1) return;
    const std::vector<float> oldX = behavior == 6 ? s.dx : std::vector<float>{}, oldY = behavior == 6 ? s.dy : std::vector<float>{};
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const double rx = x + .5 - lx, ry = y + .5 - ly, d = std::hypot(rx, ry) / radius;
            if (d >= 1) continue;
            // Full strength within the hard core, falling smoothly to nothing at the edge.
            const double t = d <= hardness ? 0 : (d - hardness) / std::max(1e-6, 1 - hardness);
            const double weight = strength * (1 - t * t * (3 - 2 * t));
            const std::size_t i = std::size_t(y) * s.w + x;
            switch (behavior) {
            case 1: case 2: {   // grow or shrink: sample from nearer the centre, or farther
                const double k = (behavior == 1 ? -1 : 1) * weight * .1;
                s.dx[i] += float(rx * k), s.dy[i] += float(ry * k);
                break;
            }
            case 3: case 4: {   // swirl clockwise or anticlockwise
                const double angle = (behavior == 3 ? -1 : 1) * weight * .1;
                const double c = std::cos(angle), sn = std::sin(angle);
                s.dx[i] += float((c * rx - sn * ry) - rx), s.dy[i] += float((sn * rx + c * ry) - ry);
                break;
            }
            case 5:   // erase the warping
                s.dx[i] *= float(1 - weight), s.dy[i] *= float(1 - weight);
                break;
            case 6: {   // smooth it
                double ax = 0, ay = 0;
                int n = 0;
                for (int ny = std::max(0, y - 1); ny <= std::min(s.h - 1, y + 1); ++ny)
                    for (int nx = std::max(0, x - 1); nx <= std::min(s.w - 1, x + 1); ++nx, ++n) {
                        ax += oldX[std::size_t(ny) * s.w + nx];
                        ay += oldY[std::size_t(ny) * s.w + nx];
                    }
                s.dx[i] += float((ax / n - s.dx[i]) * weight), s.dy[i] += float((ay / n - s.dy[i]) * weight);
                break;
            }
            default:   // move: what was behind the brush comes forward
                s.dx[i] -= float(mx * weight), s.dy[i] -= float(my * weight);
                break;
            }
        }
    // The pixels under the brush drawn again: each from its source, bilinear.
    const auto sample = [&](double sx, double sy, float *out) {
        sx -= .5, sy -= .5;
        const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
        const double fx = sx - ix, fy = sy - iy;
        double acc[4] = {0, 0, 0, 0}, alpha = 0;
        for (int j = 0; j < 2; ++j)
            for (int k = 0; k < 2; ++k) {
                const int px = std::clamp(ix + k, 0, s.w - 1), py = std::clamp(iy + j, 0, s.h - 1);
                const double wgt = (k ? fx : 1 - fx) * (j ? fy : 1 - fy);
                const float *p = &s.original[(std::size_t(py) * s.w + px) * 4];
                for (int c = 0; c < 3; ++c) acc[c] += p[c] * p[3] * wgt;
                alpha += p[3] * wgt;
            }
        for (int c = 0; c < 3; ++c) out[c] = alpha > 0 ? float(acc[c] / alpha) : 0.f;
        out[3] = float(alpha);
    };
    std::vector<float> row(std::size_t(x1 - x0) * 4);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t i = std::size_t(y) * s.w + x;
            sample(x + .5 + s.dx[i], y + .5 + s.dy[i], &row[std::size_t(x - x0) * 4]);
        }
        s.warped.write({x0, y, x1 - x0, 1}, row.data());
    }
    s.changed = true;
}

inline int warpPress(double x, double y) {
    ToolStack &s = stack();
    if (!warpActive() && !beginWarp()) return 1;
    WarpSession &w = warpSession();
    s.down = true;
    s.startX = s.x = x;
    s.startY = s.y = y;
    w.lastX = x, w.lastY = y, w.travelled = 0;
    return 0;
}
inline void warpMotion(double x, double y) {
    ToolStack &s = stack();
    WarpSession &w = warpSession();
    if (!s.down || !warpActive()) return;
    s.x = x, s.y = y;
    // Dabs along the way, stroke-spacing percent of the brush apart.
    const double spacing = std::max(1.0, option("effect-size") * std::clamp(option("stroke-spacing"), 1.0, 100.0) / 100);
    double ax = w.lastX, ay = w.lastY;
    const double length = std::hypot(x - ax, y - ay);
    if (length < spacing) return;
    const int steps = int(length / spacing);
    for (int k = 1; k <= steps; ++k) {
        const double bx = w.lastX + (x - w.lastX) * k * spacing / length, by = w.lastY + (y - w.lastY) * k * spacing / length;
        warpDab(bx, by, bx - ax, by - ay);
        ax = bx, ay = by;
    }
    w.lastX = ax, w.lastY = ay;
    DocumentState next = w.document->state();
    editLayer(next, w.layer, [&](Layer &l) { l.pixels = w.warped; });
    w.document->replaceQuietly(std::move(next));
    w.shown = w.document->snapshot();
    notify();
}
inline void warpRelease(double x, double y) {
    warpMotion(x, y);
    stack().down = false;
}
inline int warpKey(unsigned key) {
    if (!warpActive()) return 0;
    if (key == OMA_TS_KEY_RETURN) {
        endWarp(true);
        return 1;
    }
    if (key == OMA_TS_KEY_ESCAPE) {
        endWarp(false);
        return 1;
    }
    return 0;
}

}  // namespace
