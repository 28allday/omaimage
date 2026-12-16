// The tool stack on src/core: the canvas hands pointer, key and modifier events to the tool that
// owns them, and draws what the tool shows over the image (shim.h). Included by bridge_core.cpp.
//
// Tools so far: Rectangular and Elliptical Marquee, Lasso, Move, the paint tools' strokes, and the
// transform tools (bridge_transform.inc). A tool this stack does not
// have refuses oma_ts_select_tool, and the canvas falls back to its direct path. The functions of
// tools not here yet answer "nothing" plainly, never a success they did not have.
//
// Selection gestures follow PSD, with the legacy engine’s modifier bits as the canvas sends them:
//   - Shift at the press adds, Control (the reference editor’s Alt) subtracts, both intersect. Pressed during
//     a drag instead, Shift makes a marquee square (or the fixed ratio) and Control draws it from
//     its centre.
//   - A marquee commits on release; a click without a drag deselects.
//   - A lasso dragged freehand commits on release. Clicks place the corners of a polygon, which
//     a click on its first corner, a double click or Enter closes; Backspace takes the last corner
//     back and Esc drops it.
//   - Arrow keys move the selection outline when there is one, the selected layers otherwise.

namespace bridge {

inline void (*g_overlayTicker)(void) = nullptr;   // starts the interface's crawl timer

enum : unsigned { kShift = OMA_TS_SHIFT, kControl = OMA_TS_CONTROL, kAlt = OMA_TS_ALT };
// Releasing while the right button is held aborts the drag (GDK_BUTTON3_MASK), as the reference editor’s abort does.
constexpr unsigned kAbort = 1u << 10;

struct ToolStack {
    int known = -1;                        // OMA_TOOL_STACK, read once: -1 unread
    double scale = 1, offsetX = 0, offsetY = 0;
    int displayW = 0, displayH = 0;
    int tool = -1;                         // the stack tool that owns input; -1 none
    std::map<int, std::map<std::string, double>> options;
    Document *document = nullptr;          // what the gesture state belongs to
    // A pointer gesture.
    bool down = false, moved = false;
    double startX = 0, startY = 0, x = 0, y = 0;
    unsigned pressState = 0, state = 0;
    std::vector<double> stroke;            // a lasso's freehand points during a drag
    std::vector<double> polygon;           // a lasso's placed corners, pending
    SelectOp polygonOp = SelectOp::Replace; // decided by the modifiers at its first corner
    unsigned lastClickTime = 0;
    double lastClickX = -1e9, lastClickY = -1e9;
    bool hover = false;
    double hoverX = 0, hoverY = 0;
    int brushDocument = -1, brushLayer = -1;
    double brushX = 0, brushY = 0;
    bool brushMask = false;
    bool canJoinBrush() const {
        return tool == OMA_TOOL_BRUSH && doc() && doc()->id() == brushDocument &&
               brushLayer >= 0 && oma_layer_selected_id() == brushLayer &&
               bool(oma_layer_mask_get_edit(brushLayer)) == brushMask &&
               !oma_layer_filter_mask_edit_active() && !doc()->state().quickMask;
    }
    // A Move drag.
    std::vector<int> moving;
    bool movingSelection = false;
    int movedX = 0, movedY = 0;
    Rect moveBox;                          // what moves, at the press: its edges and centre snap
    // Handlers.
    OmaTsOverlayFunc overlay = nullptr;
    void *overlayData = nullptr;
    OmaTsStatusFunc status = nullptr;
    void *statusData = nullptr;
    // The ants of one selection, as unit edges merged into runs, image coordinates.
    struct Run { int x0, y0, x1, y1; };
    std::shared_ptr<const Surface> antsFor;
    std::vector<Run> ants;
};

inline ToolStack &stack() {
    static ToolStack instance;
    return instance;
}

// The interface's current tool (oma_tool_set).
inline int g_tool = OMA_TOOL_BRUSH;

inline bool isLasso(int tool) { return tool == OMA_TOOL_LASSO || tool == OMA_TOOL_MAGNETIC; }
inline bool isRepair(int tool) { return tool == OMA_TOOL_PATCH || tool == OMA_TOOL_AWARE_MOVE || tool == OMA_TOOL_EXTEND; }
inline void retouchSelection(int tool, int dx, int dy, double adaptation);
inline bool isSelectTool(int tool) {
    return tool == OMA_TOOL_RECTSELECT || tool == OMA_TOOL_ELLIPSESELECT || isLasso(tool);
}
// The paint tools whose strokes the stack hands to the paint core.
inline bool isStrokeTool(int tool) {
    return oma_tool_is_paint(tool);
}
// The transform tools (bridge_transform.inc).
bool isTransformTool(int tool);
bool transformActive();
bool transformPreviewFloating();
int transformPress(double x, double y, unsigned state);
void transformMotion(double x, double y, unsigned state);
void transformRelease(double x, double y, unsigned state);
void transformModifiers(unsigned state);
int transformKey(unsigned key, unsigned state);
void endTransform(bool apply);
// The Crop tool (bridge_crop.inc).
bool cropActive();
void dropCrop();
int cropPress(double x, double y);
void cropMotion(double x, double y);
void cropRelease(double x, double y);
int cropKey(unsigned key);
struct Canvas;
void drawCrop(Canvas &canvas);
// Foreground Select (bridge_fgselect.inc).
bool foregroundActive();
void foregroundReset();
int foregroundPress(double x, double y);
void foregroundMotion(double x, double y);
void foregroundRelease(double x, double y);
int foregroundKey(unsigned key);
void drawForeground(Canvas &canvas);
// The Warp tool (bridge_warp.inc).
bool warpActive();
void endWarp(bool apply);
int warpPress(double x, double y);
void warpMotion(double x, double y);
void warpRelease(double x, double y);
int warpKey(unsigned key);
// Perspective Clone (bridge_pclone.inc).
int pclonePress(double x, double y, unsigned state);
void pcloneMotion(double x, double y);
void pcloneRelease(double x, double y);
void cancelPclone();
bool pcloneShown();
void drawPclone(Canvas &canvas);
inline bool isStackTool(int tool) {
    return isSelectTool(tool) || isRepair(tool) || tool == OMA_TOOL_MOVE || tool == OMA_TOOL_CROP || tool == OMA_TOOL_FGSELECT || tool == OMA_TOOL_WARP || tool == OMA_TOOL_PCLONE ||
           isStrokeTool(tool) || isTransformTool(tool);
}

// Each tool's options with their defaults (the legacy engine’s names, which the interface uses).
inline const std::map<std::string, double> &optionDefaults(int tool) {
    static const std::map<std::string, double> marquee = {
        {"operation", 2}, {"antialias", 1}, {"feather", 0}, {"feather-radius", 10},
        {"fixed-rule-active", 0}, {"fixed-rule", 0}, {"aspect-numerator", 1}, {"aspect-denominator", 1},
        {"desired-fixed-size-width", 100}, {"desired-fixed-size-height", 100},
        {"round-corners", 0}, {"corner-radius", 10}};
    static const std::map<std::string, double> lasso = {
        {"operation", 2}, {"antialias", 1}, {"feather", 0}, {"feather-radius", 10}};
    static const std::map<std::string, double> move = {{"move-type", 0}, {"move-current", 0}};
    // The paint tools': hard edges (no antialiasing), and opacity, which is the brush's own.
    static const std::map<std::string, double> paint = {{"hard", 0}, {"opacity", 1}};
    // the legacy engine’s transform options, which the interface uses: interpolation 0 none .. 4 LoHalo, clip
    // 0 adjust .. 3 crop with aspect, type 0 layer / 1 selection.
    static const std::map<std::string, double> transform = {
        {"interpolation", 2}, {"clip", 0}, {"type", 0}, {"direction", 0},
        {"show-preview", 1}, {"preview-opacity", 1}, {"grid-type", 0}, {"grid-size", 15}};
    // PSD deletes what a crop cuts away unless told not to.
    static const std::map<std::string, double> crop = {{"allow-growing", 0}, {"layer-only", 0}, {"delete-pixels", 1}};
    static const std::map<std::string, double> foreground = {
        {"operation", 2}, {"draw-mode", 0}, {"preview-mode", 0}, {"stroke-width", 10}, {"engine", 0}, {"levels", 2},
        {"active-levels", 2}, {"iterations", 2}, {"antialias", 1}, {"feather", 0}, {"feather-radius", 10}};
    // Warp: Move pixels, 40 px at 50 %, half hard, a dab every 20 % of the brush.
    static const std::map<std::string, double> warp = {
        {"behavior", 0}, {"effect-size", 40}, {"effect-hardness", 0.5}, {"effect-strength", 50}, {"stroke-spacing", 20},
        {"interpolation", 2}, {"abyss-policy", 0}, {"high-quality-preview", 0}, {"real-time-preview", 1},
        {"stroke-during-motion", 1}, {"stroke-periodically", 0}, {"stroke-periodically-rate", 50}, {"n-animation-frames", 3}};
    // Perspective Clone: Modify the plane first; Aligned.
    static const std::map<std::string, double> pcloneOptions = {{"clone-mode", 0}, {"clone-type", 0}, {"clone-align-mode", 1}, {"sample-merged", 0}};
    static const std::map<std::string, double> none;
    switch (tool) {
    case OMA_TOOL_CROP: return crop;
    case OMA_TOOL_WARP: return warp;
    case OMA_TOOL_PCLONE: return pcloneOptions;
    case OMA_TOOL_FGSELECT: return foreground;
    case OMA_TOOL_BRUSH: case OMA_TOOL_PENCIL: case OMA_TOOL_ERASER: case OMA_TOOL_AIRBRUSH: return paint;
    case OMA_TOOL_RECTSELECT: case OMA_TOOL_ELLIPSESELECT: return marquee;
    case OMA_TOOL_LASSO: return lasso;
    case OMA_TOOL_MAGNETIC: {
        static const std::map<std::string,double> magnetic = {
            {"operation",2},{"antialias",1},{"feather",0},{"feather-radius",10},{"edge-radius",8}};
        return magnetic;
    }
    case OMA_TOOL_PATCH: case OMA_TOOL_AWARE_MOVE: case OMA_TOOL_EXTEND: {
        static const std::map<std::string,double> patch = {{"adaptation",80}}, move = {{"adaptation",25}};
        return tool==OMA_TOOL_PATCH ? patch : move;
    }
    case OMA_TOOL_MOVE: return move;
    case OMA_TOOL_TRANSFORM: case OMA_TOOL_SCALE: case OMA_TOOL_ROTATE: case OMA_TOOL_PERSPECTIVE: case OMA_TOOL_HANDLE:
        return transform;
    default: return none;
    }
}

// Whose options the calls reach: the stack's tool while it has one, else the interface's (the
// paint tools stroke outside the stack).
inline int optionTool() { return stack().tool >= 0 ? stack().tool : g_tool; }

inline double option(const char *name) {
    ToolStack &s = stack();
    const int tool = optionTool();
    if (!std::strcmp(name, "opacity") && optionDefaults(tool).count(name)) return oma_brush_get_opacity();
    auto &values = s.options[tool];
    if (auto it = values.find(name); it != values.end()) return it->second;
    const auto &defaults = optionDefaults(tool);
    auto it = defaults.find(name);
    return it == defaults.end() ? 0 : it->second;
}

inline void repaintOverlay() {
    ToolStack &s = stack();
    if (s.overlay) s.overlay(s.overlayData);
}

void cancelStroke();

// A tool switch applies pending transforms and paint. Explicit Escape discards them.
inline void cancelGesture(bool discard = false) {
    ToolStack &s = stack();
    if (transformActive()) {
        s.down = false;
        endTransform(!discard);
        if (transformActive()) endTransform(false);
    }
    if (s.down && isStrokeTool(s.tool)) {
        if (discard) cancelStroke();
        else oma_stroke_end();
    }
    if (s.down && s.tool == OMA_TOOL_PCLONE && discard) cancelPclone();
    if (s.down && !s.moving.empty() && s.document && s.document == doc() && s.document->inAction()) {
        s.document->endAction(true);
        notify();
    } else if (s.down && s.movingSelection && s.document && s.document == doc() && s.document->inAction()) {
        s.document->endAction(true);
        notify(false);
    }
    s.down = s.moved = false;
    s.stroke.clear();
    s.polygon.clear();
    s.moving.clear();
    s.movingSelection = false;
    s.movedX = s.movedY = 0;
    dropCrop();
    foregroundReset();
    if (warpActive()) endWarp(!discard);
    repaintOverlay();
}

// The gesture belongs to one document: another one coming forward ends it.
inline bool ready() {
    ToolStack &s = stack();
    Document *d = doc();
    if (s.document != d) {
        if (s.document) {
            s.down = false;
            s.stroke.clear();
            s.polygon.clear();
            s.moving.clear();
            s.movingSelection = false;
        }
        s.document = d;
    }
    transformActive();   // drops a transform whose document went
    return d != nullptr && s.tool >= 0;
}

inline SelectOp operationFor(unsigned pressState) {
    const bool shift = pressState & kShift, control = pressState & kControl;
    if (shift && control) return SelectOp::Intersect;
    if (shift) return SelectOp::Add;
    if (control) return SelectOp::Subtract;
    switch (int(option("operation"))) {
    case 0: return SelectOp::Add;
    case 1: return SelectOp::Subtract;
    case 3: return SelectOp::Intersect;
    default: return SelectOp::Replace;
    }
}

// The marquee's box from the gesture, whole pixels, with its constraints.
inline Rect marqueeBox() {
    ToolStack &s = stack();
    const bool square = (s.state & kShift) && !(s.pressState & kShift);
    const bool centred = (s.state & kControl) && !(s.pressState & kControl);
    double dx = s.x - s.startX, dy = s.y - s.startY;
    double ratio = 0, fixedW = 0, fixedH = 0;
    if (option("fixed-rule-active") != 0) {
        switch (int(option("fixed-rule"))) {
        case 0: ratio = option("aspect-denominator") > 0 ? option("aspect-numerator") / option("aspect-denominator") : 0; break;
        case 1: fixedW = option("desired-fixed-size-width"); break;
        case 2: fixedH = option("desired-fixed-size-height"); break;
        case 3: fixedW = option("desired-fixed-size-width"); fixedH = option("desired-fixed-size-height"); break;
        }
    }
    if (square && ratio == 0 && fixedW == 0 && fixedH == 0) ratio = 1;
    if (fixedW > 0) dx = std::copysign(fixedW / (centred ? 2 : 1), dx == 0 ? 1 : dx);
    if (fixedH > 0) dy = std::copysign(fixedH / (centred ? 2 : 1), dy == 0 ? 1 : dy);
    if (ratio > 0) {
        // The longer side leads, as a constrained drag does.
        const double w = std::fabs(dx), h = std::fabs(dy);
        if (w / ratio >= h) dy = std::copysign(w / ratio, dy == 0 ? 1 : dy);
        else dx = std::copysign(h * ratio, dx == 0 ? 1 : dx);
    }
    double x0 = s.startX, y0 = s.startY, x1 = s.startX + dx, y1 = s.startY + dy;
    if (centred) { x0 = s.startX - dx; y0 = s.startY - dy; }
    const int left = int(std::lround(std::min(x0, x1))), top = int(std::lround(std::min(y0, y1)));
    const int right = int(std::lround(std::max(x0, x1))), bottom = int(std::lround(std::max(y0, y1)));
    return {left, top, right - left, bottom - top};
}

// A shape through the tool's feather option.
inline Coverage feathered(Coverage shape, int width, int height) {
    if (option("feather") == 0 || option("feather-radius") <= 0 || shape.rect.empty()) return shape;
    const double radius = option("feather-radius");
    const int reach = int(std::ceil(radius / 3.5 * 4)) + 1;
    Coverage wide(Rect{shape.rect.x - reach, shape.rect.y - reach, shape.rect.w + 2 * reach, shape.rect.h + 2 * reach});
    for (int y = shape.rect.y; y < shape.rect.y + shape.rect.h; ++y)
        for (int x = shape.rect.x; x < shape.rect.x + shape.rect.w; ++x) wide.ref(x, y) = shape.at(x, y);
    featherCoverage(wide, radius);
    Coverage out(wide.rect.intersected({0, 0, width, height}));
    for (int y = out.rect.y; y < out.rect.y + out.rect.h; ++y)
        for (int x = out.rect.x; x < out.rect.x + out.rect.w; ++x) out.ref(x, y) = wide.at(x, y);
    return out;
}

inline void applyShape(const char *name, const Coverage &shape, SelectOp op) {
    Document *d = doc();
    const DocumentState &st = d->state();
    selectionStep(name, combine(st.selection, st.width, st.height, feathered(shape, st.width, st.height), op));
}

#include "bridge_magnetic.inc"

inline void commitPolygon(const std::vector<double> &points, SelectOp op) {
    Document *d = doc();
    if (!d || points.size() < 6) return;
    const DocumentState &st = d->state();
    if (stack().tool == OMA_TOOL_MAGNETIC)
        applyShape("Magnetic Lasso",polygonShape(magneticPath(d->composite(),points,true),option("antialias")!=0,st.width,st.height),op);
    else applyShape("Lasso", polygonShape(points, option("antialias") != 0, st.width, st.height), op);
}

// The selection outline moved by whole pixels; what leaves the canvas is gone.
inline SelectionPtr movedSelection(const SelectionPtr &selection, int width, int height, int dx, int dy) {
    const Rect box = selectionBounds(selection);
    if (box.empty()) return selection;
    const Coverage from = readSelection(selection, box);
    Coverage to(Rect{box.x + dx, box.y + dy, box.w, box.h});
    to.values = from.values;
    return makeSelection(width, height, to);
}

// The topmost visible layer with paint at the point.
inline int pickLayer(const std::vector<LayerPtr> &layers, double x, double y) {
    for (const LayerPtr &layer : layers) {
        if (!layer->visible) continue;
        if (layer->isGroup) {
            if (int id = pickLayer(layer->children, x, y); id >= 0) return id;
            continue;
        }
        if (layer->isAdjustment || layer->derived) continue;   // derived: an artboard's own backdrop, not a layer to pick
        const int px = int(std::floor(x)) - layer->x, py = int(std::floor(y)) - layer->y;
        if (px < 0 || py < 0 || px >= layer->pixels.width() || py >= layer->pixels.height()) continue;
        float alpha = layer->pixels.pixel(px, py)[3];
        if (layer->mask && !layer->mask->disabled) {
            const LayerMask &m = *layer->mask;
            const int mx = int(std::floor(x)) - m.x, my = int(std::floor(y)) - m.y;
            alpha *= mx >= 0 && my >= 0 && mx < m.pixels.width() && my < m.pixels.height() ? m.pixels.pixel(mx, my)[0] : m.outside;
        }
        if (alpha > 0) return layer->id;
    }
    return -1;
}

// Moves the Move drag on to the pointer: whole pixels, inside the open action.
inline void moveTo(double x, double y) {
    ToolStack &s = stack();
    Document *d = doc();
    double ox = x - s.startX, oy = y - s.startY;
    if (!s.moveBox.empty()) {
        const Rect &b = s.moveBox;
        double tx = b.x + ox, ty = b.y + oy;
        if (snapBox(d->state(), b.x + ox, b.y + oy, b.x + b.w + ox, b.y + b.h + oy, 8 / s.scale, s.moving, tx, ty)) {
            ox = tx - b.x;
            oy = ty - b.y;
        }
    }
    const int dx = int(std::lround(ox)) - s.movedX, dy = int(std::lround(oy)) - s.movedY;
    if (!dx && !dy) return;
    DocumentState next = d->state();
    if (s.movingSelection) {
        next.selection = movedSelection(next.selection, next.width, next.height, dx, dy);
    } else {
        for (int id : s.moving) {
            // The Smart Filters' mask as the target, not linked to the object: it moves alone.
            if (filterMaskTargeted(next, id) && !smartfilters::maskLinked(*filterStack(findLayer(next, id)))) {
                if (!filterStack(findLayer(next, id))->mask) continue;   // white everywhere: nothing moves
                LayerMask mask = filterMaskProxy(next, id);
                mask.x += dx;
                mask.y += dy;
                if (!putFilterMask(next, id, mask, nullptr)) return;
                continue;
            }
            if (!moveLayerRelative(next, id, dx, dy)) {
                // The drag ends here, and takes back what it moved so far.
                if (d->inAction()) d->endAction(true);
                s.moving.clear();
                notify();
                return;
            }
        }
    }
    s.movedX += dx;
    s.movedY += dy;
    d->commit(s.movingSelection ? "Move Selection" : "Move", std::move(next));
    notify(!s.movingSelection);
}

// ---- the overlay ----

inline void computeAnts(const SelectionPtr &selection) {
    ToolStack &s = stack();
    if (s.antsFor == selection) return;
    s.antsFor = selection;
    s.ants.clear();
    const Rect box = selectionBounds(selection);
    if (box.empty()) return;
    // Edges between pixels on either side of half selected; outside the box nothing is.
    const Rect area{box.x - 1, box.y - 1, box.w + 2, box.h + 2};
    const Coverage c = readSelection(selection, area);
    auto in = [&](int x, int y) { return c.at(x, y) >= 0.5f; };
    for (int y = box.y; y <= box.y + box.h; ++y) {
        int run = -1;
        for (int x = box.x; x <= box.x + box.w; ++x) {
            const bool edge = x < box.x + box.w && in(x, y) != in(x, y - 1);
            if (edge && run < 0) run = x;
            if (!edge && run >= 0) { s.ants.push_back({run, y, x, y}); run = -1; }
        }
    }
    for (int x = box.x; x <= box.x + box.w; ++x) {
        int run = -1;
        for (int y = box.y; y <= box.y + box.h; ++y) {
            const bool edge = y < box.y + box.h && in(x, y) != in(x - 1, y);
            if (edge && run < 0) run = y;
            if (!edge && run >= 0) { s.ants.push_back({x, run, x, y}); run = -1; }
        }
    }
}

struct Canvas {
    uint32_t *data;
    int width, height, stride;   // stride in pixels
    int phase;
    void dot(int x, int y) {
        if (x < 0 || y < 0 || x >= width || y >= height) return;
        data[std::size_t(y) * stride + x] = ((x + y + phase) >> 2) & 1 ? 0xffffffffu : 0xff000000u;
    }
    void line(double fx0, double fy0, double fx1, double fy1) {
        int x0 = int(std::lround(fx0)), y0 = int(std::lround(fy0)), x1 = int(std::lround(fx1)), y1 = int(std::lround(fy1));
        // Clip roughly: a line far outside is skipped.
        if ((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0) || (x0 >= width && x1 >= width) || (y0 >= height && y1 >= height)) return;
        const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (int guard = 0; guard < 1 << 22; ++guard) {
            dot(x0, y0);
            if (x0 == x1 && y0 == y1) break;
            const int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
};

inline double toViewX(double x) { return x * stack().scale - stack().offsetX; }
inline double toViewY(double y) { return y * stack().scale - stack().offsetY; }
void drawTransform(Canvas &canvas);   // bridge_transform.inc

inline bool brushOutlineShown() {
    const ToolStack &s = stack();
    return s.hover && !s.down && s.tool == OMA_TOOL_BRUSH && g_tool == s.tool && s.document == doc();
}

inline void drawBrushOutline(Canvas &canvas) {
    const ToolStack &s = stack();
    const double cx = toViewX(s.hoverX), cy = toViewY(s.hoverY);
    const double radius = std::max(1., oma_brush_get_size() * s.scale * .5);
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(radius)) return;
    canvas.phase = 0;
    if ((s.state & kShift) && s.canJoinBrush())
        canvas.line(toViewX(s.brushX), toViewY(s.brushY), cx, cy);
    const int steps = int(std::clamp(4 * radius, 16., 4096.));
    double x = cx + radius, y = cy;
    for (int i = 1; i <= steps; ++i) {
        const double t = 2 * M_PI * i / steps;
        const double nx = cx + radius * std::cos(t), ny = cy + radius * std::sin(t);
        canvas.line(x, y, nx, ny);
        x = nx;
        y = ny;
    }
}

inline bool gestureShown() {
    ToolStack &s = stack();
    if (isRepair(s.tool)) return s.down && s.moved;
    if (!isSelectTool(s.tool)) return false;
    if (isLasso(s.tool)) return !s.polygon.empty() || (s.down && s.stroke.size() >= 2);
    return s.down && s.moved;
}

}  // namespace

extern "C" {

// The current tool. Paint tools draw on the direct stroke path; the stack owns the others it has.
int oma_tool_get(void);
#if BRIDGE_HERE
int oma_tool_get(void) { return g_tool; }
#endif
void oma_tool_set(int tool);
#if BRIDGE_HERE
void oma_tool_set(int tool) {
    if (tool < OMA_TOOL_BRUSH || tool > OMA_TOOL_LAST || stack().down) return;   // never mid-gesture
    g_tool = tool;
    // A tool the stack does not handle takes over from the one it had.
    ToolStack &s = stack();
    if (!isStackTool(tool) && s.tool >= 0) {
        cancelGesture();
        s.tool = -1;
    }
}
#endif
int oma_tool_is_paint(int tool);
#if BRIDGE_HERE
int oma_tool_is_paint(int tool) {
    return (tool >= OMA_TOOL_BRUSH && tool <= OMA_TOOL_CLONE && tool != OMA_TOOL_PICKER) || tool == OMA_TOOL_HEAL ||
           tool == OMA_TOOL_DODGEBURN || tool == OMA_TOOL_CONVOLVE || tool == OMA_TOOL_INK ||
           (tool >= OMA_TOOL_HISTORY_BRUSH && tool <= OMA_TOOL_BACKGROUND_ERASER);
}
#endif

int oma_ts_enabled(void);
#if BRIDGE_HERE
int oma_ts_enabled(void) {
    ToolStack &s = stack();
    if (s.known < 0) {
        const char *value = std::getenv("OMA_TOOL_STACK");
        s.known = !(value && std::strcmp(value, "0") == 0);
    }
    return s.known;
}
#endif
void oma_ts_set_document(void *, void *);
#if BRIDGE_HERE
void oma_ts_set_document(void *, void *) {}
#endif
void oma_ts_viewport(double scale, double offsetX, double offsetY, int width, int height);
#if BRIDGE_HERE
void oma_ts_viewport(double scale, double offsetX, double offsetY, int width, int height) {
    ToolStack &s = stack();
    s.scale = scale > 0 ? scale : 1;
    s.offsetX = offsetX;
    s.offsetY = offsetY;
    s.displayW = width;
    s.displayH = height;
}
#endif
int oma_ts_select_tool(int tool);
#if BRIDGE_HERE
int oma_ts_select_tool(int tool) {
    if (!oma_ts_enabled()) return 1;
    ToolStack &s = stack();
    const bool ours = isStackTool(tool);
    if (s.tool != (ours ? tool : -1)) {
        cancelGesture();
        s.tool = ours ? tool : -1;
    }
    return ours ? 0 : 1;
}
#endif
int oma_ts_edit_pending(void);
#if BRIDGE_HERE
int oma_ts_edit_pending(void) {
    ready();
    const ToolStack &s = stack();
    return s.down || !s.polygon.empty() || transformActive() || cropActive() || (s.tool == OMA_TOOL_FGSELECT && foregroundActive()) || warpActive();
}
#endif
int oma_ts_pending_kind(void);
#if BRIDGE_HERE
int oma_ts_pending_kind(void) {
    ready();
    const ToolStack &s = stack();
    if (s.down) return OMA_TS_PENDING_DRAG;
    if (!s.polygon.empty()) return OMA_TS_PENDING_POLYGON;
    if (transformActive()) return OMA_TS_PENDING_TRANSFORM;
    if (cropActive()) return OMA_TS_PENDING_CROP;
    if (s.tool == OMA_TOOL_FGSELECT && foregroundActive()) return OMA_TS_PENDING_FOREGROUND;
    if (warpActive()) return OMA_TS_PENDING_TRANSFORM;
    return OMA_TS_PENDING_NONE;
}
#endif

int oma_ts_button_press_pressure(double x, double y, double pressure, unsigned, unsigned state);
#if BRIDGE_HERE
int oma_ts_button_press_pressure(double x, double y, double pressure, unsigned, unsigned state) {
    if (!ready()) return 1;
    ToolStack &s = stack();
    if (s.down) return 1;
    if (isStrokeTool(s.tool)) {
        // A paint stroke: the paint core's, one undo step.
        const bool join = (state & kShift) && s.canJoinBrush();
        if (oma_stroke_begin(join ? s.brushX : x, join ? s.brushY : y, pressure) != 0) return 1;
        if (join) oma_stroke_motion(x, y, pressure);
        s.x = x;
        s.y = y;
        s.hover = false;
        s.down = true;
        s.state = s.pressState = state;
        return 0;
    }
    if (isTransformTool(s.tool)) return transformPress(x, y, state);
    if (s.tool == OMA_TOOL_CROP) {
        s.pressState = s.state = state;
        return cropPress(x, y);
    }
    if (s.tool == OMA_TOOL_FGSELECT) {
        s.pressState = s.state = state;
        return foregroundPress(x, y);
    }
    if (s.tool == OMA_TOOL_WARP) {
        s.pressState = s.state = state;
        return warpPress(x, y);
    }
    if (s.tool == OMA_TOOL_PCLONE) {
        s.pressState = s.state = state;
        return pclonePress(x, y, state);
    }
    Document *d = doc();
    if (s.tool == OMA_TOOL_RECTSELECT || s.tool == OMA_TOOL_ELLIPSESELECT) snapPoint(d->state(), x, y, 8 / s.scale, {}, x, y);
    s.down = true;
    s.moved = false;
    s.startX = s.x = x;
    s.startY = s.y = y;
    s.pressState = s.state = state;
    s.stroke.clear();
    if (isRepair(s.tool)) {
        if (d->state().quickMask) { s.down=false; refuse("Exit Quick Mask before repairing pixels."); return 1; }
        // Start outside the selection to outline a new area with this tool.
        if (selectionValue(d->state().selection,int(std::floor(x)),int(std::floor(y)))<=0) s.stroke={x,y};
        return 0;
    }
    if (isLasso(s.tool)) {
        // A click on the first corner closes the polygon.
        if (s.polygon.size() >= 6) {
            const double fx = s.polygon[0], fy = s.polygon[1];
            const double reach = 6 / s.scale;
            if (std::hypot(x - fx, y - fy) <= reach) {
                const std::vector<double> points = s.polygon;
                s.polygon.clear();
                s.down = false;
                commitPolygon(points, s.polygonOp);
                repaintOverlay();
                return 0;
            }
        }
        s.stroke = {x, y};
        return 0;
    }
    if (s.tool == OMA_TOOL_MOVE) {
        const DocumentState &st = d->state();
        s.moving.clear();
        s.movingSelection = option("move-type") == 1;
        s.movedX = s.movedY = 0;
        if (s.movingSelection) {
            if (!st.selection) { s.down = false; return 1; }
        } else {
            std::vector<int> ids;
            if (option("move-current") != 0 || (state & kControl)) {
                ids = selectedRoots(st);
            } else if (int picked = pickLayer(st.layers, x, y); picked >= 0) {
                ids = {picked};
                if (st.selected != ids) {
                    DocumentState next = st;
                    next.selected = ids;
                    d->replaceQuietly(std::move(next));
                    notify();
                }
            }
            for (int id : ids)
                if (findLayer(d->state(), id) && !(inheritedLocks(d->state(), id) & kLockPosition)) s.moving.push_back(id);
            if (!ids.empty() && s.moving.empty()) refuse("The layer's position is locked.");
        }
        s.moveBox = s.movingSelection ? selectionBounds(d->state().selection) : Rect{};
        for (int id : s.moving)
            if (const Layer *l = findLayer(d->state(), id)) s.moveBox = s.moveBox.united(paintBounds(*l));
        if (s.movingSelection || !s.moving.empty()) d->beginAction(s.movingSelection ? "Move Selection" : "Move");
        return 0;
    }
    return 0;
}
#endif
int oma_ts_button_press(double x, double y, unsigned time, unsigned state);
#if BRIDGE_HERE
int oma_ts_button_press(double x, double y, unsigned time, unsigned state) {
    return oma_ts_button_press_pressure(x, y, 1.0, time, state);
}
#endif

void oma_ts_motion_pressure(double x, double y, double pressure, unsigned, unsigned state);
#if BRIDGE_HERE
void oma_ts_motion_pressure(double x, double y, double pressure, unsigned, unsigned state) {
    if (!ready()) return;
    ToolStack &s = stack();
    if (!s.down) return;
    if (isStrokeTool(s.tool)) {
        s.state = state;
        s.x = x;
        s.y = y;
        oma_stroke_motion(x, y, pressure);
        return;
    }
    if (isTransformTool(s.tool)) {
        transformMotion(x, y, state);
        return;
    }
    if (s.tool == OMA_TOOL_CROP) {
        s.state = state;
        cropMotion(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_FGSELECT) {
        s.state = state;
        foregroundMotion(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_WARP) {
        s.state = state;
        warpMotion(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_PCLONE) {
        s.state = state;
        pcloneMotion(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_RECTSELECT || s.tool == OMA_TOOL_ELLIPSESELECT) snapPoint(doc()->state(), x, y, 8 / s.scale, {}, x, y);
    s.x = x;
    s.y = y;
    s.state = state;
    // A drag starts past a few screen pixels: less is a click.
    if (!s.moved && std::hypot(x - s.startX, y - s.startY) * s.scale >= 3) s.moved = true;
    if (s.tool == OMA_TOOL_MOVE) {
        if (!s.moving.empty() || s.movingSelection) moveTo(x, y);
        return;
    }
    if (isLasso(s.tool) || (isRepair(s.tool) && !s.stroke.empty())) {
        const double lx = s.stroke[s.stroke.size() - 2], ly = s.stroke.back();
        if (std::hypot(x - lx, y - ly) * s.scale >= 1) {
            s.stroke.push_back(x);
            s.stroke.push_back(y);
        }
    }
    if (s.moved) repaintOverlay();
}
#endif
void oma_ts_motion(double x, double y, unsigned time, unsigned state);
#if BRIDGE_HERE
void oma_ts_motion(double x, double y, unsigned time, unsigned state) { oma_ts_motion_pressure(x, y, 1.0, time, state); }
#endif

void oma_ts_button_release_pressure(double x, double y, double pressure, unsigned time, unsigned state);
#if BRIDGE_HERE
void oma_ts_button_release_pressure(double x, double y, double pressure, unsigned time, unsigned state) {
    if (!ready()) return;
    ToolStack &s = stack();
    if (!s.down) return;
    if (isStrokeTool(s.tool)) {
        // Lifting the pen lays nothing more; an abort takes the whole stroke back.
        if (state & kAbort) cancelStroke();
        else {
            if (s.tool == OMA_TOOL_BRUSH) {
                s.brushDocument = doc()->id();
                s.brushLayer = doc()->state().quickMask ? -1 : oma_layer_selected_id();
                s.brushMask = s.brushLayer >= 0 && oma_layer_mask_get_edit(s.brushLayer);
                s.brushX = s.x;
                s.brushY = s.y;
            }
            oma_stroke_end();
        }
        s.down = false;
        return;
    }
    if (isTransformTool(s.tool)) {
        transformRelease(x, y, state);
        return;
    }
    if (s.tool == OMA_TOOL_CROP) {
        if (state & kAbort) cancelGesture();
        else cropRelease(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_FGSELECT) {
        if (state & kAbort) cancelGesture();
        else foregroundRelease(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_WARP) {
        warpRelease(x, y);
        return;
    }
    if (s.tool == OMA_TOOL_PCLONE) {
        pcloneRelease(x, y);
        return;
    }
    if ((s.tool == OMA_TOOL_MOVE || isRepair(s.tool) || isLasso(s.tool)) && (state & kAbort)) {
        cancelGesture();
        return;
    }
    oma_ts_motion_pressure(x, y, 1.0, time, state);
    s.down = false;
    Document *d = doc();
    if (s.tool == OMA_TOOL_MOVE) {
        if ((!s.moving.empty() || s.movingSelection) && d->inAction()) {
            d->endAction(false);
            notify(!s.movingSelection);
        }
        s.moving.clear();
        s.movingSelection = false;
        return;
    }
    if (isRepair(s.tool)) {
        if (s.moved && !s.stroke.empty()) {
            const auto &st = d->state();
            if (s.stroke.size()>=6)
                applyShape("Lasso",polygonShape(s.stroke,true,st.width,st.height),SelectOp::Replace);
        } else if (s.moved) {
            const int dx = int(std::round(std::clamp(x-s.startX,-100000.,100000.)));
            const int dy = int(std::round(std::clamp(y-s.startY,-100000.,100000.)));
            retouchSelection(s.tool,dx,dy,std::clamp(option("adaptation")/100.,0.,1.));
        }
        s.stroke.clear();
        repaintOverlay();
        return;
    }
    const SelectOp op = operationFor(s.pressState);
    const DocumentState &st = d->state();
    if (isLasso(s.tool)) {
        std::vector<double> stroke = std::move(s.stroke);
        s.stroke.clear();
        if (s.moved) {
            if (s.polygon.empty()) {
                commitPolygon(stroke, op);   // freehand: done on release
            } else {
                s.polygon.insert(s.polygon.end(), stroke.begin() + 2, stroke.end());
            }
        } else {
            // A click: a corner, or a double click closing the polygon.
            const bool twice = s.lastClickTime && time - s.lastClickTime <= 400 &&
                               std::hypot(x - s.lastClickX, y - s.lastClickY) * s.scale <= 4;
            if (twice && s.polygon.size() >= 6) {
                const std::vector<double> points = std::move(s.polygon);
                s.polygon.clear();
                commitPolygon(points, s.polygonOp);
            } else if (!twice) {
                if (s.polygon.empty()) s.polygonOp = op;
                s.polygon.push_back(x);
                s.polygon.push_back(y);
            }
            s.lastClickTime = time ? time : 1;
            s.lastClickX = x;
            s.lastClickY = y;
        }
        repaintOverlay();
        return;
    }
    // Marquees. A click deselects, unless the marquee has a fixed size to place there.
    const bool fixedSize = option("fixed-rule-active") != 0 && int(option("fixed-rule")) == 3;
    if (!s.moved && !fixedSize) {
        if (op == SelectOp::Replace && st.selection) oma_sel_none();
        repaintOverlay();
        return;
    }
    const Rect box = marqueeBox();
    if (box.empty()) {
        repaintOverlay();
        return;
    }
    if (s.tool == OMA_TOOL_ELLIPSESELECT)
        applyShape("Elliptical Marquee", ellipseShape(box.x, box.y, box.w, box.h, option("antialias") != 0, st.width, st.height), op);
    else
        applyShape("Rectangular Marquee", rectangleShape(box.x, box.y, box.w, box.h, st.width, st.height), op);
    repaintOverlay();
}
#endif
void oma_ts_button_release(double x, double y, unsigned time, unsigned state);
#if BRIDGE_HERE
void oma_ts_button_release(double x, double y, unsigned time, unsigned state) {
    oma_ts_button_release_pressure(x, y, 1.0, time, state);
}
#endif

void oma_ts_hover(double x, double y, unsigned, int proximity);
#if BRIDGE_HERE
void oma_ts_hover(double x, double y, unsigned state, int proximity) {
    ToolStack &s = stack();
    if (s.tool == OMA_TOOL_BRUSH && !s.down) {
        ready();
        s.state = state;
    }
    const bool was = s.hover;
    s.hover = proximity != 0;
    s.hoverX = x;
    s.hoverY = y;
    if (!s.polygon.empty() || was != s.hover || brushOutlineShown()) repaintOverlay();
}
#endif
void oma_ts_modifiers(unsigned state);
#if BRIDGE_HERE
void oma_ts_modifiers(unsigned state) {
    ToolStack &s = stack();
    if (s.state == state) return;
    s.state = state;
    if (isTransformTool(s.tool)) {
        transformModifiers(state);
        return;
    }
    if ((s.down && s.moved) || brushOutlineShown()) repaintOverlay();
}
#endif

int oma_ts_key(int press, unsigned key, unsigned state);
#if BRIDGE_HERE
int oma_ts_key(int press, unsigned key, unsigned state) {
    if (!ready() || !press) return 0;
    ToolStack &s = stack();
    Document *d = doc();
    if (isTransformTool(s.tool) && transformActive()) return transformKey(key, state);
    if (s.tool == OMA_TOOL_CROP && cropActive() && !s.down) return cropKey(key);
    if (s.tool == OMA_TOOL_FGSELECT && !s.down)
        if (const int used = foregroundKey(key)) return used;
    if (s.tool == OMA_TOOL_WARP && !s.down)
        if (const int used = warpKey(key)) return used;
    switch (key) {
    case OMA_TS_KEY_ESCAPE:
        if (!s.down && s.polygon.empty()) return 0;
        cancelGesture(true);
        return 1;
    case OMA_TS_KEY_RETURN:
        if (s.polygon.size() >= 6 && !s.down) {
            const std::vector<double> points = std::move(s.polygon);
            s.polygon.clear();
            commitPolygon(points, s.polygonOp);
            repaintOverlay();
            return 1;
        }
        return 0;
    case OMA_TS_KEY_BACKSPACE:
        if (s.polygon.empty() || s.down) return 0;
        s.polygon.resize(s.polygon.size() - 2);
        repaintOverlay();
        return 1;
    case OMA_TS_KEY_LEFT: case OMA_TS_KEY_RIGHT: case OMA_TS_KEY_UP: case OMA_TS_KEY_DOWN: {
        if (s.down || !s.polygon.empty()) return 1;
        const int step = (state & kShift) ? 10 : 1;
        const int dx = key == OMA_TS_KEY_LEFT ? -step : key == OMA_TS_KEY_RIGHT ? step : 0;
        const int dy = key == OMA_TS_KEY_UP ? -step : key == OMA_TS_KEY_DOWN ? step : 0;
        const DocumentState &st = d->state();
        if (isSelectTool(s.tool) && st.selection)
            selectionStep("Nudge Selection", movedSelection(st.selection, st.width, st.height, dx, dy));
        else
            oma_layers_nudge(dx, dy);
        return 1;
    }
    default:
        return 0;
    }
}
#endif

int oma_ts_option_reset(const char *name);
#if BRIDGE_HERE
int oma_ts_option_reset(const char *name) {
    ToolStack &s = stack();
    const int tool = optionTool();
    const auto &defaults = optionDefaults(tool);
    if (!name || !defaults.count(name)) return 1;
    if (!std::strcmp(name, "opacity")) oma_brush_set_opacity(defaults.at(name));
    s.options[tool].erase(name);
    return 0;
}
#endif
inline int setOption(const char *name, double value) {
    ToolStack &s = stack();
    const int tool = optionTool();
    if (!name || !optionDefaults(tool).count(name) || !std::isfinite(value)) return 1;
    if (!std::strcmp(name, "opacity")) {
        oma_brush_set_opacity(value);
        return 0;
    }
    s.options[tool][name] = value;
    return 0;
}
inline int getOption(const char *name, double *value) {
    if (!name || !optionDefaults(optionTool()).count(name)) return 1;
    if (value) *value = option(name);
    return 0;
}
int oma_ts_option_set_bool(const char *name, int value);
#if BRIDGE_HERE
int oma_ts_option_set_bool(const char *name, int value) { return setOption(name, value ? 1 : 0); }
#endif
int oma_ts_option_set_int(const char *name, int value);
#if BRIDGE_HERE
int oma_ts_option_set_int(const char *name, int value) { return setOption(name, value); }
#endif
int oma_ts_option_set_double(const char *name, double value);
#if BRIDGE_HERE
int oma_ts_option_set_double(const char *name, double value) { return setOption(name, value); }
#endif
int oma_ts_option_get_bool(const char *name, int *value);
#if BRIDGE_HERE
int oma_ts_option_get_bool(const char *name, int *value) {
    double v = 0;
    if (getOption(name, &v)) return 1;
    if (value) *value = v != 0;
    return 0;
}
#endif
int oma_ts_option_get_int(const char *name, int *value);
#if BRIDGE_HERE
int oma_ts_option_get_int(const char *name, int *value) {
    double v = 0;
    if (getOption(name, &v)) return 1;
    if (value) *value = int(std::lround(v));
    return 0;
}
#endif
int oma_ts_option_get_double(const char *name, double *value);
#if BRIDGE_HERE
int oma_ts_option_get_double(const char *name, double *value) { return getOption(name, value); }
#endif

int oma_ts_polygon_get(double *xy, int maxPoints, int *tool);
#if BRIDGE_HERE
int oma_ts_polygon_get(double *xy, int maxPoints, int *tool) {
    ready();
    const ToolStack &s = stack();
    if (tool) *tool = s.tool;
    const int points = int(s.polygon.size() / 2);
    if (!xy || points == 0) return 0;
    const int n = std::min(points, maxPoints);
    std::copy(s.polygon.begin(), s.polygon.begin() + 2 * n, xy);
    return n;
}
#endif
int oma_ts_polygon_restore(int tool, const double *xy, int points, char *reason, int reasonSize);
#if BRIDGE_HERE
int oma_ts_polygon_restore(int tool, const double *xy, int points, char *reason, int reasonSize) {
    auto fail = [&](const char *why) {
        if (reason && reasonSize > 0) std::snprintf(reason, std::size_t(reasonSize), "%s", why);
        return 1;
    };
    if (!ready()) return fail("No document is open.");
    ToolStack &s = stack();
    if (!isLasso(tool) || s.tool != tool) return fail("The Lasso is not the current tool.");
    if (s.down || !s.polygon.empty()) return fail("Another selection is under way.");
    if (!xy || points < 1) return fail("There are no corners to restore.");
    s.polygon.assign(xy, xy + 2 * points);
    repaintOverlay();
    return 0;
}
#endif
int oma_ts_move_items(int *ids, int max);
#if BRIDGE_HERE
int oma_ts_move_items(int *ids, int max) {
    const ToolStack &s = stack();
    if (!s.down || s.tool != OMA_TOOL_MOVE || s.movingSelection) return 0;
    const int n = int(s.moving.size());
    if (ids)
        for (int i = 0; i < std::min(n, max); ++i) ids[i] = s.moving[std::size_t(i)];
    return n;
}
#endif

void oma_ts_set_overlay_handler(OmaTsOverlayFunc fn, void *data);
#if BRIDGE_HERE
void oma_ts_set_overlay_handler(OmaTsOverlayFunc fn, void *data) {
    ToolStack &s = stack();
    s.overlay = fn;
    s.overlayData = data;
    if (fn && g_overlayTicker) g_overlayTicker();
}
#endif
void oma_ts_set_status_handler(OmaTsStatusFunc fn, void *data);
#if BRIDGE_HERE
void oma_ts_set_status_handler(OmaTsStatusFunc fn, void *data) {
    stack().status = fn;
    stack().statusData = data;
}
#endif
int oma_ts_overlay_count(void);
#if BRIDGE_HERE
int oma_ts_overlay_count(void) {
    Document *d = doc();
    if (!d) return 0;
    const ToolStack &s = stack();
    const bool foregroundShown = s.tool == OMA_TOOL_FGSELECT && (foregroundActive() || s.down);
    return (brushOutlineShown() ? 1 : 0) + (d->state().selection ? 1 : 0) + (gestureShown() ? 1 : 0) + (transformActive() ? 1 : 0) + (cropActive() ? 1 : 0) + (foregroundShown ? 1 : 0) + (pcloneShown() ? 1 : 0);
}
#endif
int oma_ts_overlay_render(unsigned char *data, int width, int height, int stride);
#if BRIDGE_HERE
int oma_ts_overlay_render(unsigned char *data, int width, int height, int stride) {
    Document *d = doc();
    if (!d || !data || width <= 0 || height <= 0) return 0;
    ToolStack &s = stack();
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    Canvas canvas{reinterpret_cast<uint32_t *>(data), width, height, stride / 4,
                  int(std::chrono::duration_cast<std::chrono::milliseconds>(now).count() / 120 % 8)};
    int drawn = 0;
    if (cropActive()) {   // first: it dims what it cuts away, and the outlines go over that
        drawCrop(canvas);
        ++drawn;
    }
    if (s.tool == OMA_TOOL_FGSELECT && (foregroundActive() || s.down)) {
        drawForeground(canvas);
        ++drawn;
    }
    if (pcloneShown()) {
        drawPclone(canvas);
        ++drawn;
    }
    if (const SelectionPtr &selection = d->state().selection) {
        computeAnts(selection);
        if (!transformPreviewFloating())
            for (const auto &run : s.ants) canvas.line(toViewX(run.x0), toViewY(run.y0), toViewX(run.x1), toViewY(run.y1));
        ++drawn;
    }
    if (brushOutlineShown()) {
        drawBrushOutline(canvas);
        ++drawn;
    }
    if (gestureShown()) {
        canvas.phase = 0;
        if (isRepair(s.tool) && s.stroke.empty()) {
            const int dx = int(std::round(s.x-s.startX)), dy = int(std::round(s.y-s.startY));
            for (const auto &r : s.ants)
                canvas.line(toViewX(r.x0+dx),toViewY(r.y0+dy),toViewX(r.x1+dx),toViewY(r.y1+dy));
            canvas.line(toViewX(s.startX),toViewY(s.startY),toViewX(s.x),toViewY(s.y));
        } else if (isLasso(s.tool) || isRepair(s.tool)) {
            std::vector<double> path = s.polygon;
            if (s.down && s.stroke.size() >= 2) path.insert(path.end(), s.stroke.begin(), s.stroke.end());
            if (s.tool==OMA_TOOL_MAGNETIC) {
                if (!s.down && s.hover && !path.empty()) path.insert(path.end(),{s.hoverX,s.hoverY});
                path=magneticPath(d->composite(),path,false);
            }
            for (std::size_t i = 2; i < path.size(); i += 2)
                canvas.line(toViewX(path[i - 2]), toViewY(path[i - 1]), toViewX(path[i]), toViewY(path[i + 1]));
            // The polygon's open side follows the pointer.
            if (!s.down && s.hover && path.size() >= 2)
                canvas.line(toViewX(path[path.size() - 2]), toViewY(path.back()), toViewX(s.hoverX), toViewY(s.hoverY));
        } else {
            const Rect box = marqueeBox();
            const double x0 = toViewX(box.x), y0 = toViewY(box.y), x1 = toViewX(box.x + box.w), y1 = toViewY(box.y + box.h);
            if (s.tool == OMA_TOOL_ELLIPSESELECT) {
                const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, a = (x1 - x0) / 2, b = (y1 - y0) / 2;
                const int steps = std::clamp(int((a + b) * 2), 16, 4096);
                for (int i = 0; i < steps; ++i) {
                    const double t0 = 2 * M_PI * i / steps, t1 = 2 * M_PI * (i + 1) / steps;
                    canvas.line(cx + a * std::cos(t0), cy + b * std::sin(t0), cx + a * std::cos(t1), cy + b * std::sin(t1));
                }
            } else {
                canvas.line(x0, y0, x1, y0);
                canvas.line(x1, y0, x1, y1);
                canvas.line(x1, y1, x0, y1);
                canvas.line(x0, y1, x0, y0);
            }
        }
        ++drawn;
    }
    if (transformActive()) {
        drawTransform(canvas);
        ++drawn;
    }
    return drawn;
}
#endif

// Advances the ants: the interface's timer calls it; 0 tells it nothing is crawling.
// The repaint also follows the selection going away, by undo or another document coming forward.
int oma_core_overlay_tick(void);
#if BRIDGE_HERE
int oma_core_overlay_tick(void) {
    static const Surface *shown = nullptr;
    ToolStack &s = stack();
    Document *d = doc();
    const Surface *now = d ? d->state().selection.get() : nullptr;
    if (!s.overlay || (!now && !shown)) return 0;
    shown = now;
    s.overlay(s.overlayData);
    return 1;
}
#endif
void oma_core_set_overlay_ticker(void (*ticker)(void));
#if BRIDGE_HERE
void oma_core_set_overlay_ticker(void (*ticker)(void)) { g_overlayTicker = ticker; }
#endif


}  // extern "C"
