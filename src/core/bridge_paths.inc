// The Paths panel: a document's paths (DocumentState::paths, path records as PSD keeps
// them, src/core/paths.h), each change one undo step; the selected path and which paths show are
// not image data and make none. Make Selection, Fill Path and Stroke Path draw from the records.
// Included after bridge_tools.inc.

namespace bridge {

// A shape layer's path (its vmsk or vsms record), where the layer now is.
inline const PsdLayerSource::Block *shapeBlock(const Layer &l) {
    if (!l.alphaIsShape || !l.psd) return nullptr;
    for (const auto &b : l.psd->blocks)
        if ((b.key == "vmsk" || b.key == "vsms") && b.data.size() >= 8) return &b;
    return nullptr;
}
inline const Layer *shapeLayer(const DocumentState &st, int id) {
    const Layer *l = findLayer(st, id);
    return l && shapeBlock(*l) ? l : nullptr;
}
// A shape layer's path as a path of the panel, as PSD lists "<layer> Shape Path": its id
// is the layer's. Kept per layer record, so a pointer stays good while that record lives.
inline const DocPath *shapePath(const DocumentState &st, const Layer &l) {
    struct Kept { std::weak_ptr<const PsdLayerSource> source; double x, y; int w, h; std::string name; std::shared_ptr<DocPath> path; };
    static std::map<int, Kept> kept;
    const PsdLayerSource::Block *b = shapeBlock(l);
    if (!b) return nullptr;
    Kept &k = kept[l.id];
    if (k.path && k.source.lock() == l.psd && k.x == l.pathX && k.y == l.pathY && k.w == st.width && k.h == st.height && k.name == l.name)
        return k.path.get();
    const std::vector<uint8_t> moved = psd::translatedVectorMask(b->data.data(), b->data.size(), l.pathX, l.pathY, st.width, st.height);
    auto p = std::make_shared<DocPath>();
    p->id = l.id;
    p->name = l.name + " Shape Path";
    p->records.assign(moved.begin() + 8, moved.end());
    p->records.resize(p->records.size() / 26 * 26);
    k = {l.psd, l.pathX, l.pathY, st.width, st.height, l.name, std::move(p)};
    return k.path.get();
}
inline const DocPath *pathById(const DocumentState &st, int id) {
    for (const auto &p : st.paths)
        if (p->id == id) return p.get();
    if (const Layer *l = shapeLayer(st, id)) return shapePath(st, *l);
    return nullptr;
}
inline bool isShapePath(const DocumentState &st, int id) {
    for (const auto &p : st.paths)
        if (p->id == id) return false;
    return shapeLayer(st, id) != nullptr;
}
// The panel's paths: the document's, then the selected shape layer's, as PSD lists it last.
inline std::vector<int> panelPaths(const DocumentState &st) {
    std::vector<int> ids;
    for (const auto &p : st.paths) ids.push_back(p->id);
    for (int id : st.selected)
        if (shapeLayer(st, id)) {
            ids.push_back(id);
            break;
        }
    return ids;
}
bool redrawFill(const DocumentState &state, Layer &l);   // bridge_fills.inc
// A path's records written back: into the document's path, or a shape layer's path (drawn again).
inline bool putPathRecords(DocumentState &next, int id, const std::vector<uint8_t> &records) {
    for (auto &p : next.paths)
        if (p->id == id) {
            auto changed = std::make_shared<DocPath>(*p);
            changed->records = records;
            p = std::move(changed);
            return true;
        }
    if (!shapeLayer(next, id)) return false;
    bool ok = true;
    const DocumentState drawnIn = next;
    editLayer(next, id, [&](Layer &l) {
        auto source = std::make_shared<PsdLayerSource>(*l.psd);
        for (auto &b : source->blocks)
            if ((b.key == "vmsk" || b.key == "vsms") && b.data.size() >= 8) {
                std::vector<uint8_t> block(b.data.begin(), b.data.begin() + 8);
                block.insert(block.end(), records.begin(), records.end());
                b.data = std::move(block);
                break;
            }
        l.psd = std::move(source);
        l.pathX = l.pathY = 0;
        ok = redrawFill(drawnIn, l);
    });
    return ok;
}
int pathIndexOf(const DocumentState &st, int id);
inline int pathIndex(const DocumentState &st, int id) { return pathIndexOf(st, id); }
inline int pathIndexOf(const DocumentState &st, int id) {
    for (std::size_t i = 0; i < st.paths.size(); ++i)
        if (st.paths[i]->id == id) return int(i);
    return -1;
}
inline bool decodedPath(const DocumentState &st, const DocPath &p, paths::Decoded &out) {
    return paths::decode(p.records.data(), p.records.size(), st.width, st.height, out);
}

// What the selected or shown paths offer snapping: the nearest point on any of them.
inline bool nearestOnPaths(const DocumentState &st, double x, double y, double &nx, double &ny) {
    double best = std::numeric_limits<double>::max();
    bool any = false;
    for (const auto &p : st.paths) {
        if (p->id != st.selectedPath && !p->visible) continue;
        paths::Decoded d;
        double px = 0, py = 0;
        if (!decodedPath(st, *p, d) || !paths::nearest(d, x, y, px, py)) continue;
        const double dist = std::hypot(px - x, py - y);
        if (dist < best) best = dist, nx = px, ny = py, any = true;
    }
    return any;
}

// A unique name: "Path 1", "Path 2"... or the given one with " copy" (and a number) as PSD
// names a duplicate.
inline std::string freePathName(const DocumentState &st, const std::string &base) {
    const auto taken = [&](const std::string &name) {
        return std::any_of(st.paths.begin(), st.paths.end(), [&](const auto &p) { return p->name == name; });
    };
    if (!base.empty() && !taken(base)) return base;
    const std::string stem = base.empty() ? "Path" : base;
    for (int n = base.empty() ? 1 : 2;; ++n) {
        const std::string name = stem + " " + std::to_string(n);
        if (!taken(name)) return name;
    }
}

inline void notifyPaths() { notify(false); }

inline int addPath(const char *step, std::shared_ptr<DocPath> path, int index) {
    Document *d = doc();
    if (!d) return -1;
    DocumentState next = d->state();
    path->id = engine().nextItemId++;
    const int id = path->id;
    next.paths.insert(next.paths.begin() + std::clamp(index, 0, int(next.paths.size())), std::move(path));
    next.selectedPath = id;
    d->commit(step, std::move(next));
    notifyPaths();
    return id;
}

// The thick line along a polyline (round joins and ends) as coverage, antialiased across a pixel.
inline Coverage strokeShape(const std::vector<std::vector<double>> &lines, double width, int w, int h) {
    const double r = std::max(width, 0.0) / 2;
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (const auto &l : lines)
        for (std::size_t i = 0; i + 1 < l.size(); i += 2) {
            x0 = std::min(x0, l[i]), x1 = std::max(x1, l[i]);
            y0 = std::min(y0, l[i + 1]), y1 = std::max(y1, l[i + 1]);
        }
    if (x0 > x1) return Coverage{};
    const Rect box = Rect{int(std::floor(x0 - r - 1)), int(std::floor(y0 - r - 1)), 0, 0};
    Rect area{box.x, box.y, int(std::ceil(x1 + r + 1)) - box.x, int(std::ceil(y1 + r + 1)) - box.y};
    area = area.intersected({0, 0, w, h});
    Coverage out(area);
    if (area.empty()) return out;
    for (const auto &l : lines) {
        for (std::size_t i = 0; i + 1 < l.size(); i += 2) {
            const double ax = l[i], ay = l[i + 1];
            const double bx = i + 3 < l.size() ? l[i + 2] : ax, by = i + 3 < l.size() ? l[i + 3] : ay;
            const int sx0 = std::max(area.x, int(std::floor(std::min(ax, bx) - r - 1))), sx1 = std::min(area.x + area.w, int(std::ceil(std::max(ax, bx) + r + 1)));
            const int sy0 = std::max(area.y, int(std::floor(std::min(ay, by) - r - 1))), sy1 = std::min(area.y + area.h, int(std::ceil(std::max(ay, by) + r + 1)));
            const double vx = bx - ax, vy = by - ay, len = vx * vx + vy * vy;
            for (int y = sy0; y < sy1; ++y)
                for (int x = sx0; x < sx1; ++x) {
                    const double px = x + .5, py = y + .5;
                    const double t = len > 0 ? std::clamp(((px - ax) * vx + (py - ay) * vy) / len, 0.0, 1.0) : 0;
                    const double d = std::hypot(ax + t * vx - px, ay + t * vy - py);
                    const float c = float(std::clamp(r + .5 - d, 0.0, 1.0));
                    float &v = out.ref(x, y);
                    v = std::max(v, c);
                }
        }
    }
    return out;
}

inline std::string svgNumber(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4f", v);
    std::string s = text;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}

// SVG path data (M L H V C S Q Z, absolute and relative) as strokes. Quadratics become cubics.
inline bool parseSvgPath(const std::string &d, std::vector<paths::Stroke> &out) {
    std::size_t at = 0;
    const auto skip = [&] { while (at < d.size() && (std::isspace((unsigned char)d[at]) || d[at] == ',')) ++at; };
    const auto number = [&](double &v) {
        skip();
        const char *begin = d.c_str() + at;
        char *end = nullptr;
        v = std::strtod(begin, &end);
        if (end == begin) return false;
        at += std::size_t(end - begin);
        return std::isfinite(v);
    };
    double cx = 0, cy = 0, sx = 0, sy = 0, lastCx = 0, lastCy = 0;
    char command = 0, previous = 0;
    paths::Stroke *stroke = nullptr;
    const auto start = [&](double x, double y) {
        out.push_back({});
        stroke = &out.back();
        stroke->knots.push_back({x, y, x, y, x, y, false});
        sx = cx = x, sy = cy = y;
    };
    const auto curveTo = [&](double x1, double y1, double x2, double y2, double x, double y) {
        if (!stroke) start(cx, cy);
        paths::Knot &last = stroke->knots.back();
        last.outX = x1, last.outY = y1;
        stroke->knots.push_back({x2, y2, x, y, x, y, false});
        lastCx = x2, lastCy = y2;
        cx = x, cy = y;
    };
    while (true) {
        skip();
        if (at >= d.size()) break;
        if (std::isalpha((unsigned char)d[at])) command = d[at++];
        else if (!command) return false;
        const bool rel = std::islower((unsigned char)command);
        const char c = char(std::toupper((unsigned char)command));
        double v[6];
        const auto read = [&](int n) {
            for (int i = 0; i < n; ++i)
                if (!number(v[i])) return false;
            return true;
        };
        if (c == 'Z') {
            if (stroke && stroke->knots.size() > 1) {
                // A last anchor on the first one is that anchor.
                paths::Knot &first = stroke->knots.front(), &last = stroke->knots.back();
                if (std::abs(last.x - first.x) < 1e-9 && std::abs(last.y - first.y) < 1e-9) {
                    first.inX = last.inX, first.inY = last.inY;
                    stroke->knots.pop_back();
                }
                stroke->closed = true;
            }
            stroke = nullptr;
            cx = sx, cy = sy;
            previous = 'Z';
            command = 0;
            continue;
        }
        switch (c) {
        case 'M':
            if (!read(2)) return false;
            if (rel) v[0] += cx, v[1] += cy;
            start(v[0], v[1]);
            command = rel ? 'l' : 'L';   // further pairs are lines
            break;
        case 'L':
            if (!read(2)) return false;
            if (rel) v[0] += cx, v[1] += cy;
            curveTo(cx, cy, v[0], v[1], v[0], v[1]);
            break;
        case 'H':
            if (!read(1)) return false;
            if (rel) v[0] += cx;
            curveTo(cx, cy, v[0], cy, v[0], cy);
            break;
        case 'V':
            if (!read(1)) return false;
            if (rel) v[0] += cy;
            curveTo(cx, cy, cx, v[0], cx, v[0]);
            break;
        case 'C':
            if (!read(6)) return false;
            if (rel) for (int i = 0; i < 6; i += 2) v[i] += cx, v[i + 1] += cy;
            curveTo(v[0], v[1], v[2], v[3], v[4], v[5]);
            break;
        case 'S': {
            if (!read(4)) return false;
            if (rel) for (int i = 0; i < 4; i += 2) v[i] += cx, v[i + 1] += cy;
            const bool smooth = previous == 'C' || previous == 'S';
            curveTo(smooth ? 2 * cx - lastCx : cx, smooth ? 2 * cy - lastCy : cy, v[0], v[1], v[2], v[3]);
            break;
        }
        case 'Q': {
            if (!read(4)) return false;
            if (rel) for (int i = 0; i < 4; i += 2) v[i] += cx, v[i + 1] += cy;
            const double x0 = cx, y0 = cy;
            curveTo(x0 + 2.0 / 3 * (v[0] - x0), y0 + 2.0 / 3 * (v[1] - y0), v[2] + 2.0 / 3 * (v[0] - v[2]),
                    v[3] + 2.0 / 3 * (v[1] - v[3]), v[2], v[3]);
            break;
        }
        default:
            return false;   // arcs and the rest are not read
        }
        previous = c;
    }
    return true;
}

// The selection's outline (where it is at least half selected) as closed strokes of corners,
// pixel edges joined and straight runs merged, as the reference editor’s Make Work Path traces at its
// tightest tolerance.
inline std::vector<paths::Stroke> traceSelection(const SelectionPtr &selection, int width, int height) {
    std::vector<paths::Stroke> out;
    const Rect box = selectionBounds(selection).intersected({0, 0, width, height});
    if (box.empty()) return out;
    const Coverage c = readSelection(selection, box);
    const auto in = [&](int x, int y) { return x >= box.x && y >= box.y && x < box.x + box.w && y < box.y + box.h && c.at(x, y) >= .5f; };
    // Directed boundary edges, inside on the left: each starts at a grid corner.
    const int W = box.w + 2, H = box.h + 2;
    const auto key = [&](int x, int y) { return std::size_t(y - box.y + 1) * W + std::size_t(x - box.x + 1); };
    std::vector<std::vector<std::pair<int, int>>> from(std::size_t(W) * H);   // end corners of edges starting here
    for (int y = box.y; y < box.y + box.h; ++y)
        for (int x = box.x; x < box.x + box.w; ++x) {
            if (!in(x, y)) continue;
            if (!in(x, y - 1)) from[key(x + 1, y)].push_back({x, y});           // top, right to left
            if (!in(x - 1, y)) from[key(x, y)].push_back({x, y + 1});           // left, down
            if (!in(x, y + 1)) from[key(x, y + 1)].push_back({x + 1, y + 1});   // bottom, left to right
            if (!in(x + 1, y)) from[key(x + 1, y + 1)].push_back({x + 1, y});   // right, up
        }
    for (int sy = box.y; sy <= box.y + box.h; ++sy)
        for (int sx = box.x; sx <= box.x + box.w; ++sx)
            while (!from[key(sx, sy)].empty()) {
                std::vector<std::pair<int, int>> loop{{sx, sy}};
                int x = sx, y = sy;
                for (std::size_t guard = 0; guard < from.size() * 4; ++guard) {
                    auto &next = from[key(x, y)];
                    if (next.empty()) break;
                    const auto to = next.back();
                    next.pop_back();
                    x = to.first, y = to.second;
                    if (x == sx && y == sy) break;
                    loop.push_back(to);
                }
                // Corners only: a point where the outline keeps its direction goes.
                std::vector<std::pair<int, int>> corners;
                const std::size_t n = loop.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const auto &a = loop[(i + n - 1) % n], &b = loop[i], &d = loop[(i + 1) % n];
                    const long cross = long(b.first - a.first) * (d.second - b.second) - long(b.second - a.second) * (d.first - b.first);
                    if (cross != 0) corners.push_back(b);
                }
                if (corners.size() < 3) continue;
                paths::Stroke s;
                s.closed = true;
                if (!out.empty()) s.operation = -1;   // one compound outline: a hole in the selection stays one
                for (const auto &p : corners) s.knots.push_back({double(p.first), double(p.second), double(p.first), double(p.second),
                                                                 double(p.first), double(p.second), false});
                out.push_back(std::move(s));
            }
    return out;
}

inline std::string xmlAttribute(const std::string &tag, const char *name) {
    const std::string key = std::string(" ") + name + "=";
    const std::size_t at = tag.find(key);
    if (at == std::string::npos || at + key.size() >= tag.size()) return {};
    const char quote = tag[at + key.size()];
    if (quote != '"' && quote != '\'') return {};
    const std::size_t end = tag.find(quote, at + key.size() + 1);
    return end == std::string::npos ? std::string{} : tag.substr(at + key.size() + 1, end - at - key.size() - 1);
}

}  // namespace

extern "C" {

int oma_path_count(void);
#if BRIDGE_HERE
int oma_path_count(void) {
    Document *d = doc();
    return d ? int(panelPaths(d->state()).size()) : 0;
}
#endif
int oma_path_at(int i);
#if BRIDGE_HERE
int oma_path_at(int i) {
    Document *d = doc();
    if (!d) return -1;
    const std::vector<int> ids = panelPaths(d->state());
    return i >= 0 && i < int(ids.size()) ? ids[std::size_t(i)] : -1;
}
#endif
const char *oma_path_name(int id);
#if BRIDGE_HERE
const char *oma_path_name(int id) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    return p ? p->name.c_str() : "";
}
#endif
int oma_path_get_visible(int id);
#if BRIDGE_HERE
int oma_path_get_visible(int id) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    return p && (p->visible || isShapePath(d->state(), id)) ? 1 : 0;
}
#endif
int oma_path_set_visible(int id, int on);
#if BRIDGE_HERE
int oma_path_set_visible(int id, int on) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    if (!p) return 1;
    if (p->visible == (on != 0) || isShapePath(d->state(), id)) return 0;
    DocumentState next = d->state();
    auto shown = std::make_shared<DocPath>(*p);
    shown->visible = on != 0;
    next.paths[std::size_t(pathIndex(next, id))] = std::move(shown);
    d->commit(on ? "Show Path" : "Hide Path", std::move(next));
    notifyPaths();
    return 0;
}
#endif
int oma_path_is_selected(int id);
#if BRIDGE_HERE
int oma_path_is_selected(int id) {
    Document *d = doc();
    return d && d->state().selectedPath == id && pathById(d->state(), id) ? 1 : 0;
}
#endif
int oma_path_select(int id);
#if BRIDGE_HERE
int oma_path_select(int id) {
    Document *d = doc();
    if (!d || (id >= 0 && !pathById(d->state(), id))) return 1;
    if (d->state().selectedPath == id) return 0;
    DocumentState next = d->state();
    next.selectedPath = id;
    d->replaceQuietly(std::move(next));
    notifyPaths();
    return 0;
}
#endif
int oma_path_new(const char *name);
#if BRIDGE_HERE
int oma_path_new(const char *name) {
    Document *d = doc();
    if (!d) return -1;
    auto path = std::make_shared<DocPath>();
    path->name = freePathName(d->state(), name ? name : "");
    path->visible = true;
    path->records = paths::encode(paths::Decoded{}, d->state().width, d->state().height);
    return addPath("New Path", std::move(path), 0);
}
#endif
int oma_path_duplicate(int id);
#if BRIDGE_HERE
int oma_path_duplicate(int id) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    if (!p) return -1;
    auto copy = std::make_shared<DocPath>(*p);
    copy->name = freePathName(d->state(), p->name + " copy");
    copy->work = false;
    copy->visible = true;
    return addPath("Duplicate Path", std::move(copy), std::max(0, pathIndex(d->state(), id)));
}
#endif
int oma_path_rename(int id, const char *name);
#if BRIDGE_HERE
int oma_path_rename(int id, const char *name) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    if (!p || !name || !*name || isShapePath(d->state(), id)) return 1;   // a shape's path is named by its layer
    if (p->name == name && !p->work) return 0;
    DocumentState next = d->state();
    auto renamed = std::make_shared<DocPath>(*p);
    renamed->name = name;
    renamed->work = false;   // a named Work Path is saved, as the reference editor’s Save Path makes it
    next.paths[std::size_t(pathIndex(next, id))] = std::move(renamed);
    d->commit("Rename Path", std::move(next));
    notifyPaths();
    return 0;
}
#endif
int oma_path_remove(int id);
#if BRIDGE_HERE
int oma_path_remove(int id) {
    Document *d = doc();
    const int at = d ? pathIndex(d->state(), id) : -1;
    if (at < 0) return 1;
    DocumentState next = d->state();
    next.paths.erase(next.paths.begin() + at);
    if (next.selectedPath == id) next.selectedPath = -1;
    d->commit("Delete Path", std::move(next));
    notifyPaths();
    return 0;
}
#endif
inline int movePath(int id, int by) {
    Document *d = doc();
    const int at = d ? pathIndex(d->state(), id) : -1;
    if (at < 0 || at + by < 0 || at + by >= int(d->state().paths.size())) return 1;
    DocumentState next = d->state();
    std::swap(next.paths[std::size_t(at)], next.paths[std::size_t(at + by)]);
    d->commit("Move Path", std::move(next));
    notifyPaths();
    return 0;
}
int oma_path_raise(int id);
#if BRIDGE_HERE
int oma_path_raise(int id) { return movePath(id, -1); }
#endif
int oma_path_lower(int id);
#if BRIDGE_HERE
int oma_path_lower(int id) { return movePath(id, 1); }
#endif

int oma_path_to_selection_mode(int id, int operation);
#if BRIDGE_HERE
int oma_path_to_selection_mode(int id, int operation) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    if (!p) return 1;
    const DocumentState &st = d->state();
    paths::Decoded decoded;
    std::vector<float> values;
    if (!decodedPath(st, *p, decoded) || !paths::coverage(decoded, st.width, st.height, values)) {
        refuse("The path has no area to select.");
        return 1;
    }
    Coverage shape(Rect{0, 0, st.width, st.height});
    shape.values = std::move(values);
    const SelectOp op = operation == 1 ? SelectOp::Add : operation == 2 ? SelectOp::Subtract : operation == 3 ? SelectOp::Intersect : SelectOp::Replace;
    return selectionStep("Make Selection", combine(st.selection, st.width, st.height, shape, op));
}
#endif
int oma_path_to_selection(int id);
#if BRIDGE_HERE
int oma_path_to_selection(int id) { return oma_path_to_selection_mode(id, 0); }
#endif

int oma_path_fill(int id);
#if BRIDGE_HERE
int oma_path_fill(int id) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    if (!p) return 1;
    const DocumentState &st = d->state();
    paths::Decoded decoded;
    std::vector<float> values;
    if (!decodedPath(st, *p, decoded) || !paths::coverage(decoded, st.width, st.height, values)) {
        refuse("The path has no area to fill.");
        return 1;
    }
    Coverage shape(Rect{0, 0, st.width, st.height});
    shape.values = std::move(values);
    return paintSelection("Fill Path", false, engine().foreground, &shape);
}
#endif
int oma_path_stroke(int id, double width);
#if BRIDGE_HERE
int oma_path_stroke(int id, double width) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    if (!p || !std::isfinite(width) || width <= 0) return 1;
    const DocumentState &st = d->state();
    paths::Decoded decoded;
    if (!decodedPath(st, *p, decoded)) return 1;
    std::vector<std::vector<double>> lines;
    for (const auto &s : decoded.strokes)
        if (!s.knots.empty()) lines.push_back(paths::polyline(s));
    const Coverage shape = strokeShape(lines, width, st.width, st.height);
    if (shape.rect.empty()) {
        refuse("The path has nothing to stroke.");
        return 1;
    }
    return paintSelection("Stroke Path", false, engine().foreground, &shape);
}
#endif

int oma_path_stroke_count(int id);
#if BRIDGE_HERE
int oma_path_stroke_count(int id) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    paths::Decoded decoded;
    if (!p || !decodedPath(d->state(), *p, decoded)) return 0;
    return int(decoded.strokes.size());
}
#endif
int oma_path_stroke_points(int id, int s, double *xy, int maxPoints, int *closed);
#if BRIDGE_HERE
int oma_path_stroke_points(int id, int s, double *xy, int maxPoints, int *closed) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    paths::Decoded decoded;
    if (!p || !decodedPath(d->state(), *p, decoded) || s < 0 || s >= int(decoded.strokes.size())) return 0;
    const auto &stroke = decoded.strokes[std::size_t(s)];
    if (closed) *closed = stroke.closed ? 1 : 0;
    const std::vector<double> line = paths::polyline(stroke);
    const int n = int(line.size() / 2);
    if (xy) std::copy_n(line.begin(), 2 * std::min(n, maxPoints), xy);
    return n;
}
#endif
int oma_path_anchors(int id, int s, double *xy, int maxPoints);
#if BRIDGE_HERE
int oma_path_anchors(int id, int s, double *xy, int maxPoints) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    paths::Decoded decoded;
    if (!p || !decodedPath(d->state(), *p, decoded) || s < 0 || s >= int(decoded.strokes.size())) return 0;
    const auto &knots = decoded.strokes[std::size_t(s)].knots;
    if (xy)
        for (int i = 0; i < std::min<int>(int(knots.size()), maxPoints); ++i) {
            xy[2 * i] = knots[std::size_t(i)].x;
            xy[2 * i + 1] = knots[std::size_t(i)].y;
        }
    return int(knots.size());
}
#endif

char *oma_path_export_svg(int id);
#if BRIDGE_HERE
char *oma_path_export_svg(int id) {
    Document *d = doc();
    const DocPath *p = d ? pathById(d->state(), id) : nullptr;
    paths::Decoded decoded;
    if (!p || !decodedPath(d->state(), *p, decoded)) return nullptr;
    const DocumentState &st = d->state();
    std::string data;
    for (const auto &s : decoded.strokes) {
        if (s.knots.empty()) continue;
        const auto &k0 = s.knots[0];
        data += (data.empty() ? "M " : " M ") + svgNumber(k0.x) + "," + svgNumber(k0.y);
        const auto segment = [&](const paths::Knot &a, const paths::Knot &b) {
            data += " C " + svgNumber(a.outX) + "," + svgNumber(a.outY) + " " + svgNumber(b.inX) + "," + svgNumber(b.inY) + " " +
                    svgNumber(b.x) + "," + svgNumber(b.y);
        };
        for (std::size_t i = 0; i + 1 < s.knots.size(); ++i) segment(s.knots[i], s.knots[i + 1]);
        if (s.closed && s.knots.size() > 1) {
            segment(s.knots.back(), s.knots.front());
            data += " Z";
        }
    }
    std::string name;
    for (char c : p->name) {
        if (c == '&') name += "&amp;";
        else if (c == '<') name += "&lt;";
        else if (c == '"') name += "&quot;";
        else name += c;
    }
    const std::string svg = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" +
                            std::to_string(st.width) + "\" height=\"" + std::to_string(st.height) + "\" viewBox=\"0 0 " + std::to_string(st.width) +
                            " " + std::to_string(st.height) + "\">\n  <path id=\"" + name + "\" fill=\"none\" stroke=\"black\" d=\"" + data +
                            "\"/>\n</svg>\n";
    return strdup(svg.c_str());
}
#endif

// Make Work Path: the selection's outline as the Work Path (replacing it), one step.
int oma_path_from_selection(void);
#if BRIDGE_HERE
int oma_path_from_selection(void) {
    Document *d = doc();
    if (!d || !d->state().selection) return -1;
    DocumentState next = d->state();
    paths::Decoded decoded;
    decoded.strokes = traceSelection(next.selection, next.width, next.height);
    if (decoded.strokes.empty()) {
        refuse("The selection has no outline to make a path of.");
        return -1;
    }
    std::shared_ptr<DocPath> path;
    int at = -1;
    for (std::size_t i = 0; i < next.paths.size(); ++i)
        if (next.paths[i]->work) at = int(i);
    path = at >= 0 ? std::make_shared<DocPath>(*next.paths[std::size_t(at)]) : std::make_shared<DocPath>();
    if (at < 0) {
        path->id = engine().nextItemId++;
        path->name = "Work Path";
        path->work = true;
    }
    path->visible = true;
    path->records = paths::encode(decoded, next.width, next.height);
    const int id = path->id;
    if (at >= 0) next.paths[std::size_t(at)] = std::move(path);
    else next.paths.insert(next.paths.begin(), std::move(path));
    next.selectedPath = id;
    d->commit("Make Work Path", std::move(next));
    notifyPaths();
    return id;
}
#endif

// Each <path> element of an SVG file as a path of its own (named by its id), in one step.
int oma_path_import_svg(const char *filename);
#if BRIDGE_HERE
int oma_path_import_svg(const char *filename) {
    Document *d = doc();
    if (!d || !filename) return 1;
    std::FILE *f = std::fopen(filename, "rb");
    if (!f) return 1;
    std::string text;
    char buffer[65536];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) text.append(buffer, n);
    std::fclose(f);
    DocumentState next = d->state();
    int added = 0, first = -1;
    for (std::size_t at = text.find("<path"); at != std::string::npos; at = text.find("<path", at + 5)) {
        const std::size_t end = text.find('>', at);
        if (end == std::string::npos) break;
        const std::string tag = text.substr(at, end - at);
        std::vector<paths::Stroke> strokes;
        if (!parseSvgPath(xmlAttribute(tag, "d"), strokes) || strokes.empty()) continue;
        for (std::size_t i = 1; i < strokes.size(); ++i) strokes[i].operation = -1;   // one compound shape: holes stay holes
        auto path = std::make_shared<DocPath>();
        path->id = engine().nextItemId++;
        path->name = freePathName(next, xmlAttribute(tag, "id"));
        path->visible = true;
        paths::Decoded decoded;
        decoded.strokes = std::move(strokes);
        path->records = paths::encode(decoded, next.width, next.height);
        if (first < 0) first = path->id;
        next.paths.insert(next.paths.begin() + added++, std::move(path));
    }
    if (!added) {
        refuse("The file has no paths this can read.");
        return 1;
    }
    next.selectedPath = first;
    d->commit("Import Paths", std::move(next));
    notifyPaths();
    return 0;
}
#endif

}  // extern "C"
