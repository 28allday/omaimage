// Shape layers, as the reference editor’s: a Solid Color fill (SoCo) inside a path (vmsk) with a stroke
// record (vstk), drawn by redrawFill. The Rectangle, Ellipse, Polygon, Line and custom shapes
// make them; the layer's path is its own (the Paths panel lists it while the layer is selected,
// bridge_paths.inc). Fill in the foreground colour, stroke in the background colour. Included
// after bridge_fills.inc.

namespace bridge {

struct ShapeOptions {
    double cornerRadius = 10, starInner = 0.5;
    int sides = 5;
};
inline ShapeOptions &shapeOptions() {
    static ShapeOptions o;
    return o;
}

inline paths::Knot corner(double x, double y) { return {x, y, x, y, x, y, false}; }

inline paths::Stroke rectangleStroke(double x, double y, double w, double h) {
    paths::Stroke s;
    s.closed = true;
    s.knots = {corner(x, y), corner(x + w, y), corner(x + w, y + h), corner(x, y + h)};
    return s;
}

// Four smooth anchors, handles at the circle constant.
inline paths::Stroke ellipseStroke(double x, double y, double w, double h) {
    constexpr double k = 0.5522847498;
    const double cx = x + w / 2, cy = y + h / 2, rx = w / 2, ry = h / 2;
    paths::Stroke s;
    s.closed = true;
    s.knots = {{cx - rx * k, y, cx, y, cx + rx * k, y, true},
               {x + w, cy - ry * k, x + w, cy, x + w, cy + ry * k, true},
               {cx + rx * k, y + h, cx, y + h, cx - rx * k, y + h, true},
               {x, cy + ry * k, x, cy, x, cy - ry * k, true}};
    return s;
}

inline paths::Stroke roundedStroke(double x, double y, double w, double h, double r) {
    r = std::clamp(r, 0.0, std::min(w, h) / 2);
    if (r <= 0) return rectangleStroke(x, y, w, h);
    constexpr double k = 0.5522847498;
    paths::Stroke s;
    s.closed = true;
    // Anchors at the tangent points, handles toward the corners.
    const auto arc = [&](double ax, double ay, double bx, double by, double cornerX, double cornerY) {
        paths::Knot a{ax, ay, ax, ay, ax + (cornerX - ax) * k, ay + (cornerY - ay) * k, false};
        paths::Knot b{bx + (cornerX - bx) * k, by + (cornerY - by) * k, bx, by, bx, by, false};
        s.knots.push_back(a);
        s.knots.push_back(b);
    };
    arc(x + w - r, y, x + w, y + r, x + w, y);
    arc(x + w, y + h - r, x + w - r, y + h, x + w, y + h);
    arc(x + r, y + h, x, y + h - r, x, y + h);
    arc(x, y + r, x + r, y, x, y);
    return s;
}

// A regular polygon (or a star, with inner points between) in the box, its first point up.
inline paths::Stroke polygonStroke(double x, double y, double w, double h, int sides, double inner, bool star) {
    paths::Stroke s;
    s.closed = true;
    const double cx = x + w / 2, cy = y + h / 2, rx = w / 2, ry = h / 2;
    const int n = std::clamp(sides, 3, 64), points = star ? 2 * n : n;
    for (int i = 0; i < points; ++i) {
        const double angle = -M_PI / 2 + 2 * M_PI * i / points;
        const double f = star && i % 2 ? std::clamp(inner, 0.05, 0.95) : 1.0;
        s.knots.push_back(corner(cx + rx * f * std::cos(angle), cy + ry * f * std::sin(angle)));
    }
    return s;
}

inline psd::DescriptorValue enumOf(const char *type, const char *value) {
    psd::DescriptorValue v;
    v.kind = psd::DescriptorValue::Enum;
    v.unit = type;
    v.text = value;
    return v;
}
inline psd::DescriptorValue unitOf(const char *unit, double number) {
    psd::DescriptorValue v;
    v.kind = psd::DescriptorValue::Unit;
    v.unit = unit;
    v.number = number;
    return v;
}
inline psd::DescriptorValue flagOf(bool on) {
    psd::DescriptorValue v;
    v.kind = psd::DescriptorValue::Boolean;
    v.flag = on;
    return v;
}
inline psd::Descriptor rgbOf(const Colour &c) {
    psd::Descriptor rgb;
    rgb.classId = "RGBC";
    rgb.items.emplace_back("Rd  ", numberValue(c[0] * 255.0));
    rgb.items.emplace_back("Grn ", numberValue(c[1] * 255.0));
    rgb.items.emplace_back("Bl  ", numberValue(c[2] * 255.0));
    return rgb;
}

// the reference editor’s stroke record for a new shape: a solid stroke centred on the path.
inline std::vector<uint8_t> strokeBlock(bool stroke, bool fill, double width, const Colour &colour) {
    psd::Descriptor d;
    d.classId = "strokeStyle";
    psd::DescriptorValue version;
    version.kind = psd::DescriptorValue::Integer;
    version.integer = 2;
    psd::Descriptor content;
    content.classId = "solidColorLayer";
    content.items.emplace_back("Clr ", objectValue(rgbOf(colour)));
    psd::DescriptorValue dashes;
    dashes.kind = psd::DescriptorValue::List;
    d.items = {{"strokeStyleVersion", version},
               {"strokeEnabled", flagOf(stroke)},
               {"fillEnabled", flagOf(fill)},
               {"strokeStyleLineWidth", unitOf("#Pxl", width)},
               {"strokeStyleLineDashOffset", unitOf("#Pnt", 0)},
               {"strokeStyleMiterLimit", numberValue(100)},
               {"strokeStyleLineCapType", enumOf("strokeStyleLineCapType", "strokeStyleButtCap")},
               {"strokeStyleLineJoinType", enumOf("strokeStyleLineJoinType", "strokeStyleMiterJoin")},
               {"strokeStyleLineAlignment", enumOf("strokeStyleLineAlignment", "strokeStyleAlignCenter")},
               {"strokeStyleScaleLock", flagOf(false)},
               {"strokeStyleStrokeAdjust", flagOf(false)},
               {"strokeStyleLineDashSet", dashes},
               {"strokeStyleBlendMode", enumOf("BlnM", "Nrml")},
               {"strokeStyleOpacity", unitOf("#Prc", 100)},
               {"strokeStyleContent", objectValue(content)},
               {"strokeStyleResolution", numberValue(72)}};
    std::vector<uint8_t> data{0, 0, 0, 16};
    const std::vector<uint8_t> body = psd::writeDescriptor(d);
    data.insert(data.end(), body.begin(), body.end());
    return data;
}

inline std::string nextLayerName(const DocumentState &st, const std::string &stem) {
    int highest = 0;
    forEachLayer(st, [&](const Layer &l) {
        if (l.name.rfind(stem + " ", 0) == 0) highest = std::max(highest, std::atoi(l.name.c_str() + stem.size() + 1));
    });
    return stem + " " + std::to_string(highest + 1);
}

// A shape layer of the path above the selection, selected: one step.
inline int newShapeLayer(const char *step, const std::string &stem, const paths::Decoded &path, int fill, int stroke, double width) {
    Document *d = doc();
    if (!d) return -1;
    Engine &e = engine();
    DocumentState next = d->state();
    if (path.strokes.empty()) return -1;
    auto layer = std::make_shared<Layer>();
    layer->id = e.nextItemId++;
    layer->name = nextLayerName(next, stem);
    layer->alphaIsShape = true;
    psd::Descriptor record;
    record.classId = "null";
    record.items.emplace_back("Clr ", objectValue(rgbOf(documentColour(next, e.foreground))));
    auto source = std::make_shared<PsdLayerSource>();
    source->blocks.push_back({"SoCo", fillBlock(record, {0, 0, 0, 16})});
    std::vector<uint8_t> mask{0, 0, 0, 3, 0, 0, 0, 0};
    const std::vector<uint8_t> records = paths::encode(path, next.width, next.height);
    mask.insert(mask.end(), records.begin(), records.end());
    source->blocks.push_back({"vmsk", std::move(mask)});
    source->blocks.push_back({"vstk", strokeBlock(stroke != 0, fill != 0, std::isfinite(width) && width > 0 ? width : 3,
                                                  documentColour(next, e.background))});
    layer->psd = std::move(source);
    if (!redrawFill(next, *layer)) return -1;
    int parent = -1, index = 0;
    if (!next.selected.empty() && ownerList(next, next.selected.front(), &index)) parent = parentOf(next, next.selected.front());
    const int id = layer->id;
    insertLayer(next, std::move(layer), parent, index);
    next.selected = {id};
    next.selectedPath = id;   // its path is the Paths panel's active one
    d->commit(step, std::move(next));
    notify();
    return id;
}

// The stroke record of a shape, changed by edit and drawn again: one step.
inline int editShapeStroke(int id, const char *step, const std::function<void(psd::Descriptor &)> &edit) {
    Document *d = doc();
    const DocumentState *st = d ? &d->state() : nullptr;
    if (!st || !shapeLayer(*st, id)) return 1;
    DocumentState next = *st;
    bool ok = true;
    const DocumentState drawnIn = next;
    editLayer(next, id, [&](Layer &l) {
        auto source = std::make_shared<PsdLayerSource>(*l.psd);
        bool found = false;
        for (auto &b : source->blocks)
            if (b.key == "vstk" && b.data.size() > 4)
                if (auto parsed = psd::parseDescriptor(b.data.data() + 4, b.data.size() - 4)) {
                    edit(*parsed);
                    std::vector<uint8_t> data(b.data.begin(), b.data.begin() + 4);
                    const std::vector<uint8_t> body = psd::writeDescriptor(*parsed);
                    data.insert(data.end(), body.begin(), body.end());
                    b.data = std::move(data);
                    found = true;
                }
        if (!found) {
            // A shape with no stroke record: the reference editor’s defaults, with the change.
            const auto made = strokeBlock(false, true, 3, documentColour(drawnIn, engine().background));
            auto parsed = psd::parseDescriptor(made.data() + 4, made.size() - 4);
            edit(*parsed);
            std::vector<uint8_t> data{0, 0, 0, 16};
            const std::vector<uint8_t> body = psd::writeDescriptor(*parsed);
            data.insert(data.end(), body.begin(), body.end());
            source->blocks.push_back({"vstk", std::move(data)});
        }
        l.psd = std::move(source);
        ok = redrawFill(drawnIn, l);
    });
    if (!ok) return 1;
    d->commit(step, std::move(next));
    notify();
    return 0;
}

inline void setFlag(psd::Descriptor &d, const char *key, bool on) { putItem(d, key, flagOf(on)); }

// A document colour (encoded 0..1) as sRGB, as the interface gives colours.
inline void toSrgb(const DocumentState &st, const float *encoded, double *r, double *g, double *b) {
    float c[4] = {encoded[0], encoded[1], encoded[2], 1.f};
    st.encoding->toLinear(c, 1);
    if (r) *r = srgbEncode(std::clamp(c[0], 0.f, 1.f));
    if (g) *g = srgbEncode(std::clamp(c[1], 0.f, 1.f));
    if (b) *b = srgbEncode(std::clamp(c[2], 0.f, 1.f));
}

}  // namespace

extern "C" {

int oma_layer_is_vector(int id);
#if BRIDGE_HERE
int oma_layer_is_vector(int id) {
    Document *d = doc();
    return d && shapeLayer(d->state(), id) && fillKindOf(findLayer(d->state(), id)) ? 1 : 0;
}
#endif
int oma_vector_path(int id);
#if BRIDGE_HERE
int oma_vector_path(int id) { return oma_layer_is_vector(id) ? id : -1; }
#endif

void oma_shape_set_corner_radius(double px);
#if BRIDGE_HERE
void oma_shape_set_corner_radius(double px) { if (std::isfinite(px)) shapeOptions().cornerRadius = std::max(0.0, px); }
#endif
void oma_shape_set_sides(int n);
#if BRIDGE_HERE
void oma_shape_set_sides(int n) { shapeOptions().sides = std::clamp(n, 3, 64); }
#endif
void oma_shape_set_star_inner(double ratio);
#if BRIDGE_HERE
void oma_shape_set_star_inner(double ratio) { if (std::isfinite(ratio)) shapeOptions().starInner = std::clamp(ratio, 0.05, 0.95); }
#endif

int oma_shape_new(int kind, double x, double y, double w, double h, int fill, int stroke, double width);
#if BRIDGE_HERE
int oma_shape_new(int kind, double x, double y, double w, double h, int fill, int stroke, double width) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)) return -1;
    if (w < 0) x += w, w = -w;
    if (h < 0) y += h, h = -h;
    if (w < 1 || h < 1) return -1;
    const ShapeOptions &o = shapeOptions();
    paths::Decoded path;
    const char *stem = "Rectangle";
    switch (kind) {
    case 0: path.strokes.push_back(rectangleStroke(x, y, w, h)); break;
    case 1: path.strokes.push_back(ellipseStroke(x, y, w, h)); stem = "Ellipse"; break;
    case 2: path.strokes.push_back(roundedStroke(x, y, w, h, o.cornerRadius)); break;
    case 3: path.strokes.push_back(polygonStroke(x, y, w, h, o.sides, 1, false)); stem = "Polygon"; break;
    case 4: path.strokes.push_back(polygonStroke(x, y, w, h, o.sides, o.starInner, true)); stem = "Polygon"; break;
    default: return -1;
    }
    return newShapeLayer("New Shape Layer", stem, path, fill, stroke, width);
}
#endif

int oma_shape_new_line(double x0, double y0, double x1, double y1, double weight, int fill, int stroke, double width);
#if BRIDGE_HERE
int oma_shape_new_line(double x0, double y0, double x1, double y1, double weight, int fill, int stroke, double width) {
    const double len = std::hypot(x1 - x0, y1 - y0);
    if (!std::isfinite(len) || len <= 0 || !std::isfinite(weight) || weight <= 0) return -1;
    const double nx = -(y1 - y0) / len * weight / 2, ny = (x1 - x0) / len * weight / 2;
    paths::Decoded path;
    paths::Stroke s;
    s.closed = true;
    s.knots = {corner(x0 + nx, y0 + ny), corner(x1 + nx, y1 + ny), corner(x1 - nx, y1 - ny), corner(x0 - nx, y0 - ny)};
    path.strokes.push_back(std::move(s));
    return newShapeLayer("New Shape Layer", "Line", path, fill, stroke, width);
}
#endif

// points: (x, y) points per contour, three to each anchor as oma_shape_contour gives them, in a unit
// box that x, y, w, h place.
int oma_shape_custom(const double *xy, const int *points, const int *closed, int contours, const char *name, double x, double y, double w, double h, int fill, int stroke, double width);
#if BRIDGE_HERE
int oma_shape_custom(const double *xy, const int *points, const int *closed, int contours, const char *name, double x, double y,
                     double w, double h, int fill, int stroke, double width) {
    if (!xy || !points || contours < 1 || !(w > 0) || !(h > 0)) return -1;
    // The points are in a unit box (0..1 across the shape's bounds), laid onto x, y, w, h.
    const auto X = [&](double v) { return x + v * w; };
    const auto Y = [&](double v) { return y + v * h; };
    std::size_t at = 0;
    paths::Decoded path;
    for (int c = 0; c < contours; ++c) {
        paths::Stroke s;
        s.closed = !closed || closed[c];
        for (int i = 0; i < points[c] / 3; ++i, at += 6)
            s.knots.push_back({X(xy[at]), Y(xy[at + 1]), X(xy[at + 2]), Y(xy[at + 3]), X(xy[at + 4]), Y(xy[at + 5]), false});
        // Later contours continue the first: one compound shape, filled even-odd, so a contour
        // inside another is a hole, as PSD keeps a custom shape.
        if (!path.strokes.empty()) s.operation = -1;
        if (!s.knots.empty()) path.strokes.push_back(std::move(s));
    }
    return newShapeLayer("New Shape Layer", name && *name ? name : "Shape", path, fill, stroke, width);
}
#endif

// Each anchor as three points (in handle, anchor, out handle); points counts them.
double *oma_shape_contour(int pathId, int s, int *points, int *closed);
#if BRIDGE_HERE
double *oma_shape_contour(int pathId, int s, int *points, int *closed) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), pathId) : nullptr;
    paths::Decoded decoded;
    if (points) *points = 0;
    if (!p || !decodedPath(d->state(), *p, decoded) || s < 0 || s >= int(decoded.strokes.size())) return nullptr;
    const auto &knots = decoded.strokes[std::size_t(s)].knots;
    auto *out = static_cast<double *>(std::malloc(sizeof(double) * 6 * std::max<std::size_t>(knots.size(), 1)));
    if (!out) return nullptr;
    for (std::size_t i = 0; i < knots.size(); ++i) {
        const paths::Knot &k = knots[i];
        const double v[6] = {k.inX, k.inY, k.x, k.y, k.outX, k.outY};
        std::copy_n(v, 6, out + i * 6);
    }
    if (points) *points = int(knots.size()) * 3;   // (x, y) points: in handle, anchor, out handle
    if (closed) *closed = decoded.strokes[std::size_t(s)].closed ? 1 : 0;
    return out;
}
#endif

// Layer > New Fill Layer with a path: a shape layer of that path.
int oma_vector_layer_new(int pathId);
#if BRIDGE_HERE
int oma_vector_layer_new(int pathId) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), pathId) : nullptr;
    paths::Decoded decoded;
    if (!p || !decodedPath(d->state(), *p, decoded) || decoded.strokes.empty()) return -1;
    return newShapeLayer("New Shape Layer", "Shape", decoded, 1, 0, 3);
}
#endif

// The marquee as a shape: a rectangle when the selection is one, fully selected.
int oma_shape_from_selection(int fill, int stroke, double width);
#if BRIDGE_HERE
int oma_shape_from_selection(int fill, int stroke, double width) {
    Document *d = doc();
    if (!d || !d->state().selection) return -1;
    const DocumentState &st = d->state();
    const Rect box = selectionBounds(st.selection);
    if (box.empty()) return -1;
    const Coverage c = readSelection(st.selection, box);
    paths::Decoded path;
    const bool rectangle = std::all_of(c.values.begin(), c.values.end(), [](float v) { return v >= 1.f; });
    if (rectangle) path.strokes.push_back(rectangleStroke(box.x, box.y, box.w, box.h));
    else path.strokes = traceSelection(st.selection, st.width, st.height);   // any other outline, traced
    if (path.strokes.empty()) return -1;
    return newShapeLayer("New Shape Layer", rectangle ? "Rectangle" : "Shape", path, fill, stroke, width);
}
#endif

int oma_vector_get_fill(int id);
#if BRIDGE_HERE
int oma_vector_get_fill(int id) {
    Document *d = doc();
    const Layer *l = d ? shapeLayer(d->state(), id) : nullptr;
    return l && shapeStrokeOf(*l).fill ? 1 : 0;
}
#endif
int oma_vector_set_fill(int id, int on);
#if BRIDGE_HERE
int oma_vector_set_fill(int id, int on) {
    return editShapeStroke(id, "Shape Fill", [&](psd::Descriptor &s) { setFlag(s, "fillEnabled", on != 0); });
}
#endif
int oma_vector_get_stroke(int id);
#if BRIDGE_HERE
int oma_vector_get_stroke(int id) {
    Document *d = doc();
    const Layer *l = d ? shapeLayer(d->state(), id) : nullptr;
    return l && shapeStrokeOf(*l).enabled ? 1 : 0;
}
#endif
int oma_vector_set_stroke(int id, int on);
#if BRIDGE_HERE
int oma_vector_set_stroke(int id, int on) {
    return editShapeStroke(id, "Shape Stroke", [&](psd::Descriptor &s) { setFlag(s, "strokeEnabled", on != 0); });
}
#endif
double oma_vector_get_stroke_width(int id);
#if BRIDGE_HERE
double oma_vector_get_stroke_width(int id) {
    Document *d = doc();
    const Layer *l = d ? shapeLayer(d->state(), id) : nullptr;
    return l ? shapeStrokeOf(*l).width : 0;
}
#endif
int oma_vector_set_stroke_width(int id, double px);
#if BRIDGE_HERE
int oma_vector_set_stroke_width(int id, double px) {
    if (!std::isfinite(px) || px < 0) return 1;
    return editShapeStroke(id, "Shape Stroke Width", [&](psd::Descriptor &s) { putItem(s, "strokeStyleLineWidth", unitOf("#Pxl", px)); });
}
#endif
int oma_vector_get_color(int id, int which, double *r, double *g, double *b);
#if BRIDGE_HERE
int oma_vector_get_color(int id, int which, double *r, double *g, double *b) {
    Document *d = doc();
    const Layer *l = d ? shapeLayer(d->state(), id) : nullptr;
    if (!l) return 1;
    if (which == 1) {
        const ShapeStroke s = shapeStrokeOf(*l);
        toSrgb(d->state(), s.colour, r, g, b);
        return 0;
    }
    auto record = fillRecord(*l, 1, nullptr);
    const psd::Descriptor *c = record ? record->child("Clr ") : nullptr;
    if (!c) return 1;
    const float v[3] = {float(c->number("Rd  ") / 255.0), float(c->number("Grn ") / 255.0), float(c->number("Bl  ") / 255.0)};
    toSrgb(d->state(), v, r, g, b);
    return 0;
}
#endif
int oma_vector_set_color(int id, int which, double r, double g, double b);
#if BRIDGE_HERE
int oma_vector_set_color(int id, int which, double r, double g, double b) {
    Document *d = doc();
    if (!d || !shapeLayer(d->state(), id) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) return 1;
    const double srgb[3] = {std::clamp(r, 0.0, 1.0), std::clamp(g, 0.0, 1.0), std::clamp(b, 0.0, 1.0)};
    const Colour c = documentColour(d->state(), srgb);
    if (which == 1)
        return editShapeStroke(id, "Shape Stroke Color", [&](psd::Descriptor &s) {
            psd::Descriptor content;
            content.classId = "solidColorLayer";
            content.items.emplace_back("Clr ", objectValue(rgbOf(c)));
            putItem(s, "strokeStyleContent", objectValue(content));
        });
    if (fillKindOf(findLayer(d->state(), id)) != 1) return 1;
    std::vector<uint8_t> version;
    auto record = fillRecord(*findLayer(d->state(), id), 1, &version);
    if (!record) return 1;
    putItem(*record, "Clr ", objectValue(rgbOf(c)));
    DocumentState next = d->state();
    if (!putFill(next, id, 1, *record, version)) return 1;
    d->commit("Shape Fill Color", std::move(next));
    notify();
    return 0;
}
#endif

}  // extern "C"
