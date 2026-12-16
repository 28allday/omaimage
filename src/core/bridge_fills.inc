// Fill layers: the reference editor’s Solid Color, Gradient and Pattern fill layers, whose paint is drawn
// from a record (SoCo, GdFl, PtFl) rather than painted. A fill session edits the record with the
// Layer Style calls, as the overlay that draws the same thing (Color, Gradient, Pattern Overlay),
// and draws the layer again from it after every change; the session is one undo step. The layer's
// own effects are a separate record (lfx2) that the style session edits. Included by
// bridge_core.cpp after the style session.

namespace bridge {

const char *const kFillKeys[3] = {"SoCo", "GdFl", "PtFl"};
const int kFillOverlays[3] = {se::kColorOverlay, se::kGradientOverlay, se::kPatternOverlay};
const char *const kOverlayKeys[3] = {"SoFi", "GrFl", "patternFill"};
const char *const kFillNames[3] = {"Color Fill", "Gradient Fill", "Pattern Fill"};

// 1 Solid Color, 2 Gradient, 3 Pattern; 0 for any other layer.
inline int fillKindOf(const Layer *l) {
    if (!l || l->isGroup || !l->psd) return 0;
    for (int k = 0; k < 3; ++k)
        for (const auto &b : l->psd->blocks)
            if (b.key == kFillKeys[k]) return k + 1;
    return 0;
}

// The fill's record, and the version word in front of it.
inline std::shared_ptr<psd::Descriptor> fillRecord(const Layer &l, int kind, std::vector<uint8_t> *version) {
    for (const auto &b : l.psd->blocks)
        if (b.key == kFillKeys[kind - 1] && b.data.size() > 4) {
            if (version) version->assign(b.data.begin(), b.data.begin() + 4);
            return psd::parseDescriptor(b.data.data() + 4, b.data.size() - 4);
        }
    return nullptr;
}

// What an overlay has that a fill record does not: its switch, blend mode and opacity.
inline bool overlayOnly(const std::string &key) {
    return key == "enab" || key == "present" || key == "showInDialog" || key == "Md  " || key == "Opct";
}

inline bool sameValue(const psd::DescriptorValue &a, const psd::DescriptorValue &b) {
    psd::Descriptor x, y;
    x.items.emplace_back("v", a);
    y.items.emplace_back("v", b);
    return psd::writeDescriptor(x) == psd::writeDescriptor(y);
}

inline void putItem(psd::Descriptor &d, const std::string &key, const psd::DescriptorValue &value) {
    for (auto &item : d.items)
        if (item.first == key) {
            item.second = value;
            return;
        }
    d.items.emplace_back(key, value);
}

// The fill as the overlay that draws it: what the Layer Style calls edit.
inline std::shared_ptr<psd::Descriptor> overlayOf(const psd::Descriptor &record, int kind) {
    auto style = se::read(nullptr);
    se::setEnabled(*style, kFillOverlays[kind - 1], true);
    for (auto &item : style->items)
        if (item.first == kOverlayKeys[kind - 1] && item.second.object) {
            auto overlay = std::make_shared<psd::Descriptor>(*item.second.object);
            for (const auto &field : record.items) putItem(*overlay, field.first, field.second);
            item.second.object = overlay;
        }
    return style;
}

// The record with the overlay's values: the fields it had, and those the session changed (start
// is the overlay as the session began; null takes every field, for a new record).
inline psd::Descriptor recordOf(const psd::Descriptor &style, const psd::Descriptor *start, const psd::Descriptor &record, int kind) {
    psd::Descriptor out = record;
    const psd::Descriptor *overlay = style.child(kOverlayKeys[kind - 1]);
    const psd::Descriptor *was = start ? start->child(kOverlayKeys[kind - 1]) : nullptr;
    if (!overlay) return out;
    for (const auto &field : overlay->items) {
        if (overlayOnly(field.first)) continue;
        const bool had = record.find(field.first.c_str()) != nullptr;
        const psd::DescriptorValue *before = was ? was->find(field.first.c_str()) : nullptr;
        if (had || !before || !sameValue(*before, field.second)) putItem(out, field.first, field.second);
    }
    return out;
}

inline std::vector<uint8_t> fillBlock(const psd::Descriptor &record, const std::vector<uint8_t> &version) {
    std::vector<uint8_t> data = version.size() == 4 ? version : std::vector<uint8_t>{0, 0, 0, 16};
    const std::vector<uint8_t> body = psd::writeDescriptor(record);
    data.insert(data.end(), body.begin(), body.end());
    return data;
}

// Paint held at the document's own levels (8 and 16 bits), as a save stores it: a reopened file
// shows exactly what was drawn.
inline void storageLevels(const DocumentState &state, std::vector<float> &rgba) {
    // A save writes 16-bit layers in 65535 steps (the composite is held at the reference editor’s 32768).
    const int levels = state.compositeLevels == 255 ? 255 : state.compositeLevels == 32768 ? 65535 : 0;
    if (!levels) return;
    for (float &v : rgba) v = std::round(std::clamp(v, 0.f, 1.f) * levels) / levels;
}

// A shape's stroke as its vstk record has it. Only a solid colour stroke is drawn here.
struct ShapeStroke {
    bool enabled = false, fill = true;
    double width = 3;
    int align = 0;               // 0 centred on the path, 1 inside, 2 outside
    float colour[3] = {0, 0, 0}; // in the document's encoding
    double opacity = 1;
    bool drawable = true;
};
inline ShapeStroke shapeStrokeOf(const Layer &l) {
    ShapeStroke s;
    if (!l.psd) return s;
    for (const auto &b : l.psd->blocks) {
        if (b.key != "vstk" || b.data.size() <= 4) continue;
        auto d = psd::parseDescriptor(b.data.data() + 4, b.data.size() - 4);
        if (!d) continue;
        s.enabled = d->boolean("strokeEnabled", false);
        s.fill = d->boolean("fillEnabled", true);
        s.width = std::max(0.0, d->number("strokeStyleLineWidth", 3));
        const std::string align = d->enumValue("strokeStyleLineAlignment");
        s.align = align == "strokeStyleAlignInside" ? 1 : align == "strokeStyleAlignOutside" ? 2 : 0;
        s.opacity = std::clamp(d->number("strokeStyleOpacity", 100) / 100.0, 0.0, 1.0);
        const psd::Descriptor *content = d->child("strokeStyleContent");
        const psd::Descriptor *colour = content ? content->child("Clr ") : nullptr;
        if (content && !colour) s.drawable = false;   // a gradient or pattern stroke
        if (colour) {
            s.colour[0] = float(colour->number("Rd  ") / 255.0);
            s.colour[1] = float(colour->number("Grn ") / 255.0);
            s.colour[2] = float(colour->number("Bl  ") / 255.0);
        }
    }
    return s;
}

// The stroke's coverage over area: a band of the stroke's width along the outlines, centred on
// them, or held inside or outside the shape (fill, the shape's own coverage, canvas sized).
inline std::vector<float> strokeCoverage(const std::vector<std::vector<double>> &outlines, const ShapeStroke &s, const Rect &area,
                                  const std::vector<float> &fill, int canvasWidth) {
    const double reach = s.align == 0 ? s.width / 2 : s.width;
    std::vector<float> nearest(std::size_t(area.w) * area.h, 1e30f);
    for (const auto &line : outlines)
        for (std::size_t i = 0; i + 3 < line.size(); i += 2) {
            const double ax = line[i], ay = line[i + 1], bx = line[i + 2], by = line[i + 3];
            const int x0 = std::max(area.x, int(std::floor(std::min(ax, bx) - reach - 1))), x1 = std::min(area.x + area.w, int(std::ceil(std::max(ax, bx) + reach + 1)));
            const int y0 = std::max(area.y, int(std::floor(std::min(ay, by) - reach - 1))), y1 = std::min(area.y + area.h, int(std::ceil(std::max(ay, by) + reach + 1)));
            const double vx = bx - ax, vy = by - ay, len = vx * vx + vy * vy;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const double px = x + .5, py = y + .5;
                    const double t = len > 0 ? std::clamp(((px - ax) * vx + (py - ay) * vy) / len, 0.0, 1.0) : 0;
                    float &n = nearest[std::size_t(y - area.y) * area.w + (x - area.x)];
                    n = std::min(n, float(std::hypot(ax + t * vx - px, ay + t * vy - py)));
                }
        }
    std::vector<float> out(nearest.size(), 0.f);
    for (int y = 0; y < area.h; ++y)
        for (int x = 0; x < area.w; ++x) {
            const std::size_t at = std::size_t(y) * area.w + x;
            const float inside = fill[std::size_t(area.y + y) * canvasWidth + (area.x + x)];
            const float band = float(std::clamp(reach + .5 - nearest[at], 0.0, 1.0));
            out[at] = s.align == 1 ? std::min(band, inside) : s.align == 2 ? std::min(band, 1.f - inside) : band;
        }
    return out;
}

// The layer's paint drawn again from its record. A shape is drawn inside its path (where the path
// has moved to), its alpha the path's coverage times the fill's own; a fill over the canvas spans
// its masks, as the importer draws it.
inline bool redrawFill(const DocumentState &state, Layer &l) {
    const int w = state.width, h = state.height;
    const Rect canvas{0, 0, w, h};
    const PsdLayerSource::Block *path = nullptr;
    for (const auto &b : l.psd->blocks)
        if (!path && (b.key == "vmsk" || b.key == "vsms")) path = &b;
    std::vector<float> rgba;
    if (l.alphaIsShape && path) {
        // Its stroke is in the same pixels, over its fill.
        const ShapeStroke stroke = shapeStrokeOf(l);
        if (stroke.enabled && !stroke.drawable) {
            refuse("This shape's gradient or pattern stroke cannot be drawn again here yet.");
            return false;
        }
        const auto moved = psd::translatedVectorMask(path->data.data(), path->data.size(), l.pathX, l.pathY, w, h);
        psd::VectorMask drawn;
        if (!psd::rasterizeVectorMask(moved.data(), moved.size(), w, h, drawn)) return false;
        std::vector<float> box(std::size_t(w) * h, drawn.outside);
        for (int y = 0; y < drawn.height; ++y)
            for (int x = 0; x < drawn.width; ++x) {
                const int cx = drawn.x + x, cy = drawn.y + y;
                if (cx >= 0 && cy >= 0 && cx < w && cy < h) box[std::size_t(cy) * w + cx] = drawn.coverage[std::size_t(y) * drawn.width + x];
            }
        const int strokeReach = stroke.enabled && stroke.width > 0 ? int(std::ceil(stroke.align == 0 ? stroke.width / 2 : stroke.width)) + 1 : 0;
        // The pixels hold what it paints, as the reference editor’s do: the path's coverage, and the stroke's reach.
        Rect painted;
        if (drawn.outside <= 0) {
            int left = w, top = h, right = -1, bottom = -1;
            for (int y = std::max(drawn.y, 0); y < std::min(drawn.y + drawn.height, h); ++y)
                for (int x = std::max(drawn.x, 0); x < std::min(drawn.x + drawn.width, w); ++x)
                    // Half an 8-bit level or more: the 8.24 grid's slivers along an edge do not count.
                    if (box[std::size_t(y) * w + x] >= .5f / 255) left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
            if (right >= left) painted = {left, top, right - left + 1, bottom - top + 1};
        }
        const Rect area = drawn.outside > 0 ? canvas
                                            : Rect{painted.x - strokeReach, painted.y - strokeReach, painted.w + 2 * strokeReach, painted.h + 2 * strokeReach}
                                                  .intersected(canvas);
        if (area.empty() || !renderFillFromLayer(state, l, box.data(), rgba)) return false;
        std::vector<float> paint(std::size_t(area.w) * area.h * 4), shape(std::size_t(area.w) * area.h);
        for (int y = 0; y < area.h; ++y)
            for (int x = 0; x < area.w; ++x) {
                const std::size_t at = std::size_t(area.y + y) * w + (area.x + x);
                float *o = &paint[(std::size_t(y) * area.w + x) * 4];
                std::copy_n(&rgba[at * 4], 4, o);
                o[3] *= stroke.fill ? box[at] : 0.f;
                shape[std::size_t(y) * area.w + x] = box[at];
            }
        if (stroke.enabled && stroke.width > 0) {
            paths::Decoded outline;
            std::vector<std::vector<double>> lines;
            if (moved.size() >= 8 && paths::decode(moved.data() + 8, (moved.size() - 8) / 26 * 26, w, h, outline))
                for (const auto &s : outline.strokes)
                    if (s.knots.size() >= 2) lines.push_back(paths::polyline(s));
            const std::vector<float> band = strokeCoverage(lines, stroke, area, box, w);
            for (std::size_t i = 0; i < band.size(); ++i) {
                float *o = &paint[i * 4];
                const float sa = float(band[i] * stroke.opacity), fa = o[3], a = sa + fa * (1 - sa);
                // Its effects follow what it paints: the fill's shape (when filled) and the stroke.
                shape[i] = band[i] + (stroke.fill ? shape[i] : 0.f) * (1 - band[i]);
                if (a <= 0) continue;
                for (int c = 0; c < 3; ++c) o[c] = (stroke.colour[c] * sa + o[c] * fa * (1 - sa)) / a;
                o[3] = a;
            }
        }
        storageLevels(state, paint);
        l.pixels = Surface(area.w, area.h);
        l.pixels.write({0, 0, area.w, area.h}, paint.data());
        l.x = area.x;
        l.y = area.y;
        // Its effects follow the path, not the paint, with its masks in it, as the importer has them.
        for (const MaskPtr *slot : {&l.mask, &l.secondMask}) {
            if (!*slot || (*slot)->disabled || (*slot)->hidesEffects) continue;
            const LayerMask &m = **slot;
            std::vector<float> row(std::size_t(std::max(m.pixels.width(), 0)) * 4);
            for (int y = 0; y < area.h; ++y) {
                const int my = area.y + y - m.y;
                const bool inside = my >= 0 && my < m.pixels.height();
                if (inside) m.pixels.read({0, my, m.pixels.width(), 1}, row.data());
                for (int x = 0; x < area.w; ++x) {
                    const int mx = area.x + x - m.x;
                    const float v = inside && mx >= 0 && mx < m.pixels.width() ? row[std::size_t(mx) * 4] : m.outside;
                    shape[std::size_t(y) * area.w + x] *= 1.f - m.density * (1.f - v);
                }
            }
        }
        l.effectShape = std::make_shared<const std::vector<float>>(std::move(shape));
    } else if (l.alphaIsShape && l.pixels.width() > 0) {
        // A shape with no path record: the colour from the record, the edge it had.
        std::vector<float> box(std::size_t(w) * h, 0.f), row(std::size_t(l.pixels.width()) * 4);
        for (int y = 0; y < l.pixels.height(); ++y) {
            l.pixels.read({0, y, l.pixels.width(), 1}, row.data());
            for (int x = 0; x < l.pixels.width(); ++x) {
                const int cx = l.x + x, cy = l.y + y;
                if (cx >= 0 && cy >= 0 && cx < w && cy < h) box[std::size_t(cy) * w + cx] = row[std::size_t(x) * 4 + 3];
            }
        }
        if (!renderFillFromLayer(state, l, box.data(), rgba)) return false;
        Surface out(l.pixels.width(), l.pixels.height());
        for (int y = 0; y < l.pixels.height(); ++y) {
            l.pixels.read({0, y, l.pixels.width(), 1}, row.data());
            for (int x = 0; x < l.pixels.width(); ++x) {
                const int cx = l.x + x, cy = l.y + y;
                if (cx >= 0 && cy >= 0 && cx < w && cy < h) std::copy_n(&rgba[(std::size_t(cy) * w + cx) * 4], 3, &row[std::size_t(x) * 4]);
            }
            storageLevels(state, row);
            out.write({0, y, l.pixels.width(), 1}, row.data());
        }
        l.pixels = std::move(out);
    } else {
        if (!renderFillFromLayer(state, l, nullptr, rgba)) return false;
        storageLevels(state, rgba);
        l.pixels = Surface(w, h);
        l.pixels.write({0, 0, w, h}, rgba.data());
        l.x = l.y = 0;
        // A gradient or pattern with a path: its effects follow the path (its masks), not the paint.
        l.effectShape.reset();
        bool vector = false;
        for (const MaskPtr *slot : {&l.mask, &l.secondMask}) vector = vector || (*slot && (*slot)->fromVector);
        if (vector && fillKindOf(&l) > 1) {
            std::vector<float> shape(std::size_t(w) * h, 1.f);
            for (const MaskPtr *slot : {&l.mask, &l.secondMask}) {
                if (!*slot || (*slot)->disabled || (*slot)->hidesEffects) continue;
                const LayerMask &m = **slot;
                std::vector<float> row(std::size_t(std::max(m.pixels.width(), 0)) * 4);
                for (int y = 0; y < h; ++y) {
                    const int my = y - m.y;
                    const bool inside = my >= 0 && my < m.pixels.height();
                    if (inside) m.pixels.read({0, my, m.pixels.width(), 1}, row.data());
                    for (int x = 0; x < w; ++x) {
                        const int mx = x - m.x;
                        const float v = inside && mx >= 0 && mx < m.pixels.width() ? row[std::size_t(mx) * 4] : m.outside;
                        shape[std::size_t(y) * w + x] *= 1.f - m.density * (1.f - v);
                    }
                }
            }
            l.effectShape = std::make_shared<const std::vector<float>>(std::move(shape));
        }
    }
    if (fillKindOf(&l) == 2) l.gradientPixels = std::make_shared<const Surface>(l.pixels);
    if (l.effects) l.style = renderLayerEffects(state, l, *l.effects);
    return true;
}

// A fill over the canvas that moved: drawn again where its masks now are (Document's refresh).
// A shape keeps its paint, which moved with it.
inline bool fillNeedsRedrawAfterMove(const Layer &l) {
    const int kind = fillKindOf(&l);
    if (!kind || l.alphaIsShape) return false;
    // A relative move on a generator edits its record instead. A physical move
    // of masked or painted gradient pixels must keep the translated rectangle.
    return kind != 2 || std::any_of(l.psd->blocks.begin(), l.psd->blocks.end(),
                                    [](const auto &b) { return b.key == "vmsk" || b.key == "vsms"; });
}
inline bool redrawMovedFill(const DocumentState &state, Layer &l) {
    return fillNeedsRedrawAfterMove(l) && redrawFill(state, l);
}
const bool kFillRedrawSet = (setFillRedraw(&redrawMovedFill), true);

// The record onto the layer, and the layer drawn from it.
inline bool putFill(DocumentState &state, int id, int kind, const psd::Descriptor &record, const std::vector<uint8_t> &version) {
    bool ok = true;
    const bool found = editLayer(state, id, [&](Layer &l) {
        auto source = std::make_shared<PsdLayerSource>(*l.psd);
        for (auto &b : source->blocks)
            if (b.key == kFillKeys[kind - 1]) b.data = fillBlock(record, version);
        l.psd = std::move(source);
        ok = redrawFill(state, l);
    });
    return found && ok;
}

// A white PSD mask also represents "no mask". Mask objects are immutable;
// do not scan the same bitmap on every motion event.
inline bool identityFillMask(const MaskPtr &mask) {
    if (!mask) return true;
    if (mask->fromVector || mask->outside != 1.f) return false;
    if (!mask->pixels.width() || !mask->pixels.height()) return true;
    static thread_local std::weak_ptr<const LayerMask> previous;
    static thread_local bool white = false;
    if (previous.lock() == mask) return white;
    previous = mask;
    const int w = mask->pixels.width();
    std::vector<float> row(std::size_t(w) * 4);
    white = false;
    for (int y = 0; y < mask->pixels.height(); ++y) {
        mask->pixels.read({0, y, w, 1}, row.data());
        for (int x = 0; x < w; ++x) if (row[std::size_t(x) * 4] != 1.f) return false;
    }
    return white = true;
}

inline bool positionedGradient(const DocumentState &state, const Layer &l) {
    if (fillKindOf(&l) != 2 || l.alphaIsShape || !(l.bounds() == Rect{0, 0, state.width, state.height})) return false;
    for (const auto &b : l.psd->blocks) if (b.key == "vmsk" || b.key == "vsms") return false;
    const Surface &generated = l.gradientPixels ? *l.gradientPixels : l.psd->pixels;
    return l.pixels.sharesAllTiles(generated) && identityFillMask(l.mask) && identityFillMask(l.secondMask);
}

inline bool containsPositionedGradient(const DocumentState &state, const Layer &l) {
    if (positionedGradient(state, l)) return true;
    for (const auto &child : l.children) if (containsPositionedGradient(state, *child)) return true;
    return false;
}

// Apply to the tentative document so a refused move cannot leave half a
// selection moved. The gradient moves inside its canvas; finite layers move bodily.
inline bool moveLayerRelative(DocumentState &state, int id, int dx, int dy) {
    const Layer *l = findLayer(state, id);
    if (!l) return false;
    if (positionedGradient(state, *l)) {
        std::vector<uint8_t> version;
        auto record = fillRecord(*l, 2, &version);
        if (!record) return false;
        const auto *offset = record->child("Ofst");
        const double x = (offset ? offset->number("Hrzn", 0) : 0) + 100. * dx / state.width;
        const double y = (offset ? offset->number("Vrtc", 0) : 0) + 100. * dy / state.height;
        return se::setGradientPosition(*record, x, y) && putFill(state, id, 2, *record, version);
    }
    if (l->isGroup && containsPositionedGradient(state, *l)) return false;
    editLayer(state, id, [&](Layer &layer) { translateLayer(layer, dx, dy); });
    return redrawFilters(state, id);
}

// The fill session's edits onto the layer (sessionApply).
inline bool applyFill(DocumentState &next) {
    StyleSession &s = styleSession();
    const psd::Descriptor record = recordOf(*s.style, s.start.get(), *s.fillRecord, s.fill);
    return putFill(next, s.layer, s.fill, record, s.fillVersion);
}

psd::DescriptorValue objectValue(const psd::Descriptor &d);
inline psd::DescriptorValue textValue(const std::string &v) {
    psd::DescriptorValue x;
    x.kind = psd::DescriptorValue::Text;
    x.text = v;
    return x;
}

// A library tile in the document: its record added to the document's patterns unless the
// document has it already (its own file's, or added before). Its identifier.
inline std::string documentPattern(DocumentState &state, const Pattern &tile) {
    const std::string id = patternIdentifier(tile);
    // Identifiers are UUIDs: one found in a pattern block is that tile.
    auto holds = [&](const std::vector<uint8_t> &block) {
        return std::search(block.begin(), block.end(), id.begin(), id.end()) != block.end();
    };
    if (state.patterns && holds(*state.patterns)) return id;
    if (state.psd)
        for (const auto &g : state.psd->globals)
            if ((g.key == "Patt" || g.key == "Pat2" || g.key == "Pat3") && holds(g.data)) return id;
    auto patterns = std::make_shared<std::vector<uint8_t>>(state.patterns ? *state.patterns : std::vector<uint8_t>{});
    const std::vector<uint8_t> record = patternRecord(tile, id);
    patterns->insert(patterns->end(), record.begin(), record.end());
    state.patterns = std::move(patterns);
    return id;
}

inline bool pointAtPattern(psd::Descriptor &style, int kind, const Pattern &tile, const std::string &id, int instance = 0) {
    if (kind == se::kPatternOverlay && !style.child(kOverlayKeys[2])) se::setEnabled(style, kind, true);
    psd::Descriptor pattern;
    pattern.classId = "Ptrn";
    pattern.items.emplace_back("Nm  ", textValue(tile.name));
    pattern.items.emplace_back("Idnt", textValue(id));
    return se::setPatternReference(style, kind, pattern, instance);
}

inline int setSessionPattern(int kind, const Pattern &tile) {
    if (!sessionLive() || (kind != se::kPatternOverlay && kind != se::kStroke) || !tile.valid()) return 1;
    StyleSession &s = styleSession();
    if (s.fill && (s.fill != 3 || kind != se::kPatternOverlay)) return 1;
    DocumentState next = s.document->state();
    auto style = std::make_shared<psd::Descriptor>(*s.style);
    if (!pointAtPattern(*style, kind, tile, documentPattern(next, tile), s.instance(kind))) return 1;
    if (next.patterns != s.document->state().patterns) s.document->commit("Layer Style", std::move(next));
    s.style = std::move(style);
    return sessionApply(false);
}

// Legacy presets stored a library index. Resolve it to a document pattern at apply time.
inline bool setPresetPattern(DocumentState &state, psd::Descriptor &style, int index) {
    const auto pattern = g_patterns.at(index);
    return pattern && pattern->data.valid() &&
           pointAtPattern(style, se::kPatternOverlay, pattern->data, documentPattern(state, pattern->data));
}

// A new or reset Pattern Overlay starts with the selected library tile. Existing overlays
// keep the pattern embedded in their document, even when it is absent from the library.
inline void defaultOverlayPattern(DocumentState &state, psd::Descriptor &style) {
    const auto *effect = style.child(kOverlayKeys[2]);
    if (!effect || effect->child("Ptrn") || !se::enabled(style, se::kPatternOverlay)) return;
    const auto pattern = currentPattern();
    if (pattern && pattern->data.valid())
        pointAtPattern(style, se::kPatternOverlay, pattern->data, documentPattern(state, pattern->data));
}

inline psd::DescriptorValue numberValue(double v) {
    psd::DescriptorValue x;
    x.kind = psd::DescriptorValue::Double;
    x.number = v;
    return x;
}
inline psd::DescriptorValue objectValue(const psd::Descriptor &d) {
    psd::DescriptorValue x;
    x.kind = psd::DescriptorValue::Object;
    x.object = std::make_shared<psd::Descriptor>(d);
    return x;
}

}  // namespace

extern "C" {

// Layer > New Fill Layer: Solid Color in the foreground colour, or Gradient from the foreground
// to the background colour (the reference editor’s defaults: linear, 90 degrees, aligned with the layer),
// drawn from the record a save writes; above the selection, selected. One undo step.
int oma_layer_new_fill(int kind);
#if BRIDGE_HERE
int oma_layer_new_fill(int kind) {
    Document *d = doc();
    if (!d || kind < 0 || kind > 2) return -1;
    Engine &e = engine();
    DocumentState next = d->state();
    const int fill = kind + 1;
    psd::Descriptor record;
    record.classId = "null";
    if (kind == 2) {
        // The current pattern (the one the Paint Bucket and Fill use), as PSD starts with its last.
        const PatternEntryPtr pattern = currentPattern();
        if (!pattern || !pattern->data.valid()) {
            refuse("There is no pattern to fill with.");
            return -1;
        }
        const std::string id = documentPattern(next, pattern->data);
        auto style = se::read(nullptr);
        se::setEnabled(*style, se::kPatternOverlay, true);
        pointAtPattern(*style, se::kPatternOverlay, pattern->data, id);
        record = recordOf(*style, nullptr, record, fill);
    } else if (kind == 0) {
        const Colour c = documentColour(next, e.foreground);
        psd::Descriptor rgb;
        rgb.classId = "RGBC";
        rgb.items.emplace_back("Rd  ", numberValue(c[0] * 255.0));
        rgb.items.emplace_back("Grn ", numberValue(c[1] * 255.0));
        rgb.items.emplace_back("Bl  ", numberValue(c[2] * 255.0));
        record.items.emplace_back("Clr ", objectValue(rgb));
    } else {
        auto style = se::read(nullptr);
        se::setEnabled(*style, se::kGradientOverlay, true);
        const Colour fg = documentColour(next, e.foreground), bg = documentColour(next, e.background);
        se::setGradientStops(*style, se::kGradientOverlay, {{0, fg[0], fg[1], fg[2], .5}, {1, bg[0], bg[1], bg[2], .5}}, {{0, 1, .5}, {1, 1, .5}});
        record = recordOf(*style, nullptr, record, fill);
    }
    int count = 0;
    forEachLayer(next, [&](const Layer &l) { count += fillKindOf(&l) == fill ? 1 : 0; });
    auto layer = std::make_shared<Layer>();
    layer->id = e.nextItemId++;
    layer->name = std::string(kFillNames[kind]) + " " + std::to_string(count + 1);
    auto source = std::make_shared<PsdLayerSource>();
    source->blocks.push_back({kFillKeys[kind], fillBlock(record, {0, 0, 0, 16})});
    layer->psd = std::move(source);
    std::vector<float> rgba;
    if (!renderFillFromLayer(next, *layer, nullptr, rgba)) return -1;
    storageLevels(next, rgba);
    layer->pixels = Surface(next.width, next.height);
    layer->pixels.write({0, 0, next.width, next.height}, rgba.data());
    if (fill == 2) layer->gradientPixels = std::make_shared<const Surface>(layer->pixels);
    int parent = -1, index = 0;
    if (!next.selected.empty() && ownerList(next, next.selected.front(), &index)) parent = parentOf(next, next.selected.front());
    const int id = layer->id;
    insertLayer(next, layer, parent, index);
    next.selected = {id};
    d->commit("New Fill Layer", std::move(next));
    notify();
    return id;
}
#endif


int oma_layer_fill_kind(int id);
#if BRIDGE_HERE
int oma_layer_fill_kind(int id) { return fillKindOf(layerById(id)); }
#endif

// Opens the fill of a fill layer for the Layer Style calls: its colour (OMA_STYLE_COLOR_OVERLAY),
// gradient (OMA_STYLE_GRADIENT_OVERLAY) or pattern (OMA_STYLE_PATTERN_OVERLAY). oma_style_end
// closes it: 1 keeps the edits as one undo step, 0 drops them.
int oma_fill_layer_begin(int id);
#if BRIDGE_HERE
int oma_fill_layer_begin(int id) {
    Document *d = doc();
    if (!d || !fillKindOf(layerById(id))) return 1;
    // A session left open ends first (it may be this layer's): the record is read after its edits land.
    if (styleSession().layer >= 0) oma_style_end(1);
    const Layer *l = layerById(id);
    const int kind = fillKindOf(l);
    if (d != doc() || !kind) return 1;
    std::vector<uint8_t> version;
    auto record = fillRecord(*l, kind, &version);
    if (!record) return 1;
    StyleSession &s = styleSession();
    s = StyleSession{};
    d->beginAction(std::string("Modify ") + kFillNames[kind - 1] + " Layer");
    s.document = d;
    s.layer = id;
    s.style = overlayOf(*record, kind);
    s.start = std::make_shared<psd::Descriptor>(*s.style);
    s.startGlobal = d->state().globalAngle;
    s.fill = kind;
    s.fillRecord = record;
    s.fillVersion = version;
    return 0;
}
#endif
int oma_fill_layer_active(void);
#if BRIDGE_HERE
int oma_fill_layer_active(void) { return sessionLive() && styleSession().fill ? 1 : 0; }
#endif

// The library pattern a Pattern Overlay (or a pattern fill) draws; -1 when it is not one of them.
int oma_style_get_pattern(int kind);
#if BRIDGE_HERE
int oma_style_get_pattern(int kind) {
    if (!sessionLive() || kind != se::kPatternOverlay) return -1;
    const psd::Descriptor *effect = styleSession().style->child(kOverlayKeys[2]);
    const psd::Descriptor *pattern = effect ? effect->child("Ptrn") : nullptr;
    if (!pattern) return -1;
    const std::string id = pattern->text("Idnt");
    for (int i = 0; i < g_patterns.count(); ++i)
        if (const PatternEntryPtr entry = g_patterns.at(i); entry && entry->data.valid() && patternIdentifier(entry->data) == id) return i;
    return -1;
}
#endif
// A library pattern for the Pattern Overlay (or the pattern fill): the tile goes into the document
// and the effect draws it. Part of the session's undo step.
int oma_style_set_pattern(int kind, int index);
#if BRIDGE_HERE
int oma_style_set_pattern(int kind, int index) {
    const PatternEntryPtr entry = g_patterns.at(index);
    return entry ? setSessionPattern(kind, entry->data) : 1;
}
#endif

// Rasterize Layer: type and Smart Objects become plain pixels as they are drawn now. A fill
// layer's fill becomes pixels over the canvas and its path stays, as its vector mask: the reference editor’s
// Rasterize > Fill Content, which is also what painting on one asks for. A shape with a stroke, or
// with its fill off, becomes the pixels it shows instead (Rasterize > Shape). One undo step.
int oma_vector_rasterize(int id);
#if BRIDGE_HERE
int oma_vector_rasterize(int id) {
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !l || l->isGroup || l->isAdjustment || strokeActive()) return 1;
    if (l->smart) return oma_smart_rasterize(id) >= 0 ? 0 : 1;
    if (!needsRasterize(*l)) return 1;
    DocumentState next = d->state();
    bool ok = true;
    editLayer(next, id, [&](Layer &layer) {
        rasterizeText(layer);
        if (!fillKindOf(&layer)) return;
        const int w = next.width, h = next.height;
        const PsdLayerSource::Block *path = nullptr;
        for (const auto &b : layer.psd->blocks)
            if (!path && (b.key == "vmsk" || b.key == "vsms")) path = &b;
        const ShapeStroke stroke = layer.alphaIsShape && path ? shapeStrokeOf(layer) : ShapeStroke{};
        if ((stroke.enabled && stroke.width > 0) || !stroke.fill) {
            // A stroke reaches outside the path and no fill is no paint: neither is a fill behind a
            // vector mask. The shape becomes the pixels it shows, and its path and stroke go.
            auto source = std::make_shared<PsdLayerSource>(*layer.psd);
            source->blocks.erase(std::remove_if(source->blocks.begin(), source->blocks.end(),
                                                [](const auto &b) { return b.key == "vmsk" || b.key == "vsms" || b.key == "vogk"; }),
                                 source->blocks.end());
            layer.psd = std::move(source);
            layer.pathX = layer.pathY = 0;
        } else if (layer.alphaIsShape && path) {
            // The shape's edge is in its paint: the fill drawn over the canvas instead, and the
            // path drawn as the vector mask it is.
            const auto moved = psd::translatedVectorMask(path->data.data(), path->data.size(), layer.pathX, layer.pathY, w, h);
            psd::VectorMask drawn;
            std::vector<float> rgba;
            if (!psd::rasterizeVectorMask(moved.data(), moved.size(), w, h, drawn)) { ok = false; return; }
            std::vector<float> box(std::size_t(w) * h, drawn.outside);
            for (int y = 0; y < drawn.height; ++y)
                for (int x = 0; x < drawn.width; ++x) {
                    const int cx = drawn.x + x, cy = drawn.y + y;
                    if (cx >= 0 && cy >= 0 && cx < w && cy < h) box[std::size_t(cy) * w + cx] = drawn.coverage[std::size_t(y) * drawn.width + x];
                }
            if (!renderFillFromLayer(next, layer, box.data(), rgba)) { ok = false; return; }
            storageLevels(next, rgba);
            layer.pixels = Surface(w, h);
            layer.pixels.write({0, 0, w, h}, rgba.data());
            layer.x = layer.y = 0;
            auto mask = std::make_shared<LayerMask>();
            mask->x = drawn.x;
            mask->y = drawn.y;
            mask->outside = drawn.outside;
            mask->disabled = drawn.disabled;
            mask->fromVector = true;
            mask->pixels = Surface(drawn.width, drawn.height);
            std::vector<float> row(std::size_t(std::max(drawn.width, 0)) * 4);
            for (int y = 0; y < drawn.height; ++y) {
                for (int x = 0; x < drawn.width; ++x) {
                    const float v = drawn.coverage[std::size_t(y) * drawn.width + x];
                    float *o = &row[std::size_t(x) * 4];
                    o[0] = o[1] = o[2] = v;
                    o[3] = 1.f;
                }
                mask->pixels.write({0, y, drawn.width, 1}, row.data());
            }
            // The path's place is now its mask's own.
            layer.pathX = layer.pathY = 0;
            auto source = std::make_shared<PsdLayerSource>(*layer.psd);
            for (auto &b : source->blocks)
                if (b.key == "vmsk" || b.key == "vsms") b.data = moved;
            layer.psd = std::move(source);
            (layer.mask ? layer.secondMask : layer.mask) = std::move(mask);
        }
        auto source = std::make_shared<PsdLayerSource>(*layer.psd);
        source->blocks.erase(std::remove_if(source->blocks.begin(), source->blocks.end(),
                                            [](const auto &b) {
                                                // The stroke record goes with the fill's: either one makes a shape of it again when opened.
                                                return b.key == "SoCo" || b.key == "GdFl" || b.key == "PtFl" || b.key == "vstk" || b.key == "vscg";
                                            }),
                             source->blocks.end());
        layer.psd = std::move(source);
        layer.alphaIsShape = false;
        layer.effectShape.reset();
        layer.gradientPixels.reset();
        if (layer.effects) layer.style = renderLayerEffects(next, layer, *layer.effects);
    });
    if (!ok) return 1;
    d->commit("Rasterize Layer", std::move(next));
    notify();
    return 0;
}
#endif

}  // extern "C"
