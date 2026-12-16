// Text layers: their words and settings (text/textlayout.h), drawn into the layer's pixels on
// every change, so history, saves and compositing treat them as any layer. The font catalogue
// is text/fonts.h. Colours cross this boundary as sRGB values, as the interface holds them.

namespace tx = oma::core::textlayer;

namespace bridge {

struct TextDefaults {
    double size = 48;
    bool sizeChosen = false;   // until the user picks a size, new text scales with the image
    int justify = tx::Left;
    double letter = 0, line = 0;
    std::string font;          // empty: the standard face
};
inline TextDefaults &textDefaults() {
    static TextDefaults d;
    return d;
}

inline const tx::TextContent *textOf(int id) {
    const Layer *l = layerById(id);
    return l && l->text ? l->text.get() : nullptr;
}

// sRGB values to the document's encoding, and back.
inline void srgbToDocument(const DocumentState &state, const double in[3], double out[3]) {
    float rgba[4] = {srgbDecode(float(std::clamp(in[0], 0.0, 1.0))), srgbDecode(float(std::clamp(in[1], 0.0, 1.0))),
                     srgbDecode(float(std::clamp(in[2], 0.0, 1.0))), 1.f};
    state.encoding->fromLinear(rgba, 1);
    for (int c = 0; c < 3; ++c) out[c] = std::clamp(double(rgba[c]), 0.0, 1.0);
}
inline void documentToSrgb(const DocumentState &state, const double in[3], double out[3]) {
    float rgba[4] = {float(in[0]), float(in[1]), float(in[2]), 1.f};
    state.encoding->toLinear(rgba, 1);
    for (int c = 0; c < 3; ++c) out[c] = std::clamp(double(srgbEncode(std::clamp(rgba[c], 0.f, 1.f))), 0.0, 1.0);
}

// the legacy engine’s layer name for text: its first line, at most 30 characters, then "...".
inline std::string textLayerName(const tx::TextContent &t) {
    const std::string words = t.plain();
    std::string out;
    int chars = 0;
    for (const char *p = words.c_str(); *p; p = g_utf8_next_char(p)) {
        const gunichar c = g_utf8_get_char(p);
        const GUnicodeBreakType type = g_unichar_break_type(c);
        if (++chars > 30 || type == G_UNICODE_BREAK_MANDATORY || type == G_UNICODE_BREAK_LINE_FEED) {
            if (chars <= 30) out += ' ';
            return out + "...";
        }
        out.append(p, std::size_t(g_utf8_next_char(p) - p));
    }
    return out;
}

// Draws the layer's text into its pixels; its origin stays where it is.
inline bool drawText(Layer &layer, const DocumentState &state, std::string *error) {
    if (!layer.text) return false;
    tx::TextRaster raster;
    if (!tx::renderText(*layer.text, state.xResolution, state.yResolution, &raster, error)) return false;
    layer.pixels = std::move(raster.pixels);
    layer.textGamma = layer.text->compositionVersion == 1;
    return true;
}

// The layer's text replaced and drawn where the old text sat: point and transformed type keep
// their anchor, a paragraph its frame (the old engine's frame layout).
inline bool placeText(Layer &layer, tx::TextContent &changed, const DocumentState &state, std::string *error) {
    int x = layer.x, y = layer.y;
    if (!tx::keepPlace(layer.text.get(), changed, state.xResolution, state.yResolution, &x, &y)) {
        if (error && error->empty()) *error = "The text cannot be drawn.";
        return false;
    }
    const tx::TextPtr old = layer.text;
    layer.text = std::make_shared<const tx::TextContent>(changed);
    if (!drawText(layer, state, error)) {
        layer.text = old;
        return false;
    }
    layer.x = x;
    layer.y = y;
    return true;
}

// Use the same Txt2 settings for the first drawing and the saved PSD story.
inline void documentTypeSettings(const DocumentState &state, double out[5], int *glyphWidths = nullptr) {
    const uint8_t *data = nullptr;
    std::size_t size = 0;
    if (state.psd)
        for (const auto &g : state.psd->globals)
            if (g.key == "Txt2") {
                data = g.data.data();
                size = g.data.size();
            }
    if (!size && state.psd) {
        if (const auto *record = tx::recordSettings(state)) {
            std::copy_n(record->proportions, 5, out);
            if (glyphWidths) *glyphWidths = record->glyphWidths;
            return;
        }
    }
    tx::tableSettings(data, size, out, glyphWidths);
}

// Type arriving in another document is laid out again in that document's proportions, as
// PSD lays it out there. False when it cannot be drawn.
inline bool adoptProportions(LayerPtr &layer, const DocumentState &state, const double proportions[5]) {
    const bool differs = layer->text && !std::equal(proportions, proportions + 5, layer->text->proportions);
    if (!differs && layer->children.empty()) return true;
    auto copy = std::make_shared<Layer>(*layer);
    for (auto &child : copy->children)
        if (!adoptProportions(child, state, proportions)) return false;
    if (differs) {
        tx::TextContent changed = *copy->text;
        std::copy(proportions, proportions + 5, changed.proportions);
        changed.sourceRecord = false;
        std::string error;
        if (!placeText(*copy, changed, state, &error)) return false;
    }
    layer = std::move(copy);
    return true;
}

// One undoable change to a text layer: the edit, a fresh drawing, and the name when it still
// follows the words.
inline int editText(int id, const char *history, const std::function<bool(tx::TextContent &)> &edit) {
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !l || !l->text) return 1;
    if (l->locks & (kLockPixels | kLockAll)) {
        refuse("The layer's pixels are locked.");
        return 1;
    }
    auto changed = std::make_shared<tx::TextContent>(*l->text);
    if (!edit(*changed)) return 1;
    changed->sourceRecord = false;
    DocumentState next = d->state();
    std::string error;
    bool drawn = true;
    editLayer(next, id, [&](Layer &layer) {
        const bool followsWords = layer.text && layer.name == textLayerName(*layer.text);
        drawn = placeText(layer, *changed, next, &error);
        if (followsWords) layer.name = textLayerName(*changed);
    });
    if (!drawn) {
        refuse(error.empty() ? "The text cannot be drawn." : error);
        return 1;
    }
    d->commit(history, std::move(next));
    notify();
    return 0;
}

inline int addText(double x, double y, const char *utf8, bool box, double w, double h) {
    Document *d = doc();
    if (!d || !utf8 || !*utf8 || !g_utf8_validate(utf8, -1, nullptr) ||
        !(std::abs(x) <= 1000000 && std::abs(y) <= 1000000 && std::isfinite(w) && std::isfinite(h))) return -1;
    Engine &e = engine();
    TextDefaults &defaults = textDefaults();
    DocumentState next = d->state();
    auto t = std::make_shared<tx::TextContent>();
    t->text = utf8;
    t->font = !defaults.font.empty() && tx::findFont(defaults.font) ? defaults.font : tx::standardFont().name;
    t->size = defaults.sizeChosen ? defaults.size : std::clamp(next.height * 0.05, defaults.size, 1000.0);
    t->justify = defaults.justify;
    t->letterSpacing = defaults.letter;
    t->lineSpacing = defaults.line;
    const char *composition = std::getenv("OMA_PSD_TEXT_COMPOSITION");
    t->compositionVersion = composition && !std::strcmp(composition, "0") ? 0 : 1;
    srgbToDocument(next, e.foreground, t->colour);
    documentTypeSettings(next, t->proportions, &t->glyphWidths);
    if (box) {
        t->boxFixed = true;
        t->boxWidth = std::max(w, 1.0);
        t->boxHeight = std::max(h, 1.0);
    }
    auto layer = std::make_shared<Layer>();
    layer->id = e.nextItemId++;
    layer->text = t;
    layer->name = textLayerName(*t);
    layer->x = int(x);
    layer->y = int(y);
    if (x != layer->x || y != layer->y) {
        if (!box) {
            // The add API takes the top left. Point type stores its first baseline.
            tx::TextMeasure m;
            if (!tx::measureText(*t, next.xResolution, next.yResolution, &m, nullptr)) return -1;
            x += m.x + m.anchorX;
            y += m.y + m.baseline;
            if (std::abs(x) > 1000000 || std::abs(y) > 1000000) return -1;
        }
        t->setFramePosition(x, y, layer->x, layer->y);
        if (!tx::keepPlace(nullptr, *t, next.xResolution, next.yResolution, &layer->x, &layer->y)) return -1;
    }
    std::string error;
    if (!drawText(*layer, next, &error)) {
        refuse(error.empty() ? "The text cannot be drawn." : error);
        return -1;
    }
    int parent = -1, index = 0;
    if (!next.selected.empty() && ownerList(next, next.selected.front(), &index)) parent = parentOf(next, next.selected.front());
    const int id = layer->id;
    insertLayer(next, layer, parent, index);
    next.selected = {id};
    d->commit("Add Text Layer", std::move(next));
    notify();
    return id;
}

}  // namespace

// ---- Layers ----------------------------------------------------------------------------------

int oma_text_add(double x, double y, const char *utf8);
#if BRIDGE_HERE
int oma_text_add(double x, double y, const char *utf8) { return addText(x, y, utf8, false, 0, 0); }
#endif
int oma_text_add_box(double x, double y, double w, double h, const char *utf8);
#if BRIDGE_HERE
int oma_text_add_box(double x, double y, double w, double h, const char *utf8) {
    if (!(w >= 1.0) || !(h >= 1.0)) return -1;
    return addText(x, y, utf8, true, w, h);
}
#endif
int oma_text_is(int id);
#if BRIDGE_HERE
int oma_text_is(int id) { return textOf(id) ? 1 : 0; }
#endif
const char *oma_text_style_link(int id);
#if BRIDGE_HERE
const char *oma_text_style_link(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->styleLink.c_str() : "";
}
#endif
int oma_text_set_style_link(int id, const char *name);
#if BRIDGE_HERE
int oma_text_set_style_link(int id, const char *name) {
    Document *d = doc();
    const tx::TextContent *t = textOf(id);
    if (!d || !t || !name || !g_utf8_validate(name, -1, nullptr) || (inheritedLocks(d->state(), id) & kLockPixels)) return 1;
    const std::string key(name);
    if (key.size() > 256 || std::any_of(key.begin(), key.end(), [](unsigned char c) { return c < 32 || c == 127; })) return 1;
    if (key == t->styleLink) return 0;
    DocumentState next = d->state();
    editLayer(next, id, [&](Layer &layer) {
        auto changed = std::make_shared<tx::TextContent>(*layer.text);
        changed->styleLink = key;
        layer.text = std::move(changed);
    });
    d->commit(key.empty() ? "Unlink Text Style" : "Link Text Style", std::move(next));
    notify();
    return 0;
}
#endif
int oma_text_shape(int id, double *bend);
#if BRIDGE_HERE
int oma_text_shape(int id, double *bend) {
    const tx::TextContent *t = textOf(id);
    if (bend) *bend = t && t->warp ? t->warp->bend : 0;
    if (!t) return -1;
    return t->path ? 2 : t->vertical ? 1 : t->warp ? 2 + t->warp->style : 0;
}
#endif

int oma_text_set_shape(int id, int kind, double bend);
#if BRIDGE_HERE
int oma_text_set_shape(int id, int kind, double bend) {
    const Layer *layer = layerById(id);
    if (!layer || !layer->text || !doc() || kind < 0 || kind > 17 || !std::isfinite(bend) || std::abs(bend) > 100) return 1;
    const auto &state = doc()->state();
    if (inheritedLocks(state, id) & (kLockPixels | kLockPosition)) return 1;
    double was = 0;
    if (oma_text_shape(id, &was) == kind && kind != 2 && (kind < 3 || bend == was)) return 0;
    return editText(id, "Shape Text", [&](tx::TextContent &t) {
        if (t.layoutVersion != 1) return false;
        const double xres = state.xResolution, yres = state.yResolution;
        if (kind == 2) {
            if (t.boxFixed || t.affine()) return false;
            const auto it = std::find_if(state.paths.begin(), state.paths.end(),
                [&](const auto &path) { return path->id == state.selectedPath; });
            if (it == state.paths.end()) return false;
            const auto &data = (*it)->records;
            paths::Decoded decoded;
            if (!paths::decode(data.data(), data.size(), state.width, state.height, decoded) || decoded.strokes.size() != 1) return false;
            const auto &stroke = decoded.strokes.front();
            const auto &knots = stroke.knots;
            if (knots.size() < 2 || knots.size() > 4096) return false;
            // The path resource is in canvas pixels. A type layer keeps a
            // separate set of cubic segments relative to its baseline anchor.
            tx::TextMeasure m;
            if (!tx::measureText(t, xres, yres, &m, nullptr)) return false;
            const double x = layer->x + m.x + m.anchorX + m.phaseX;
            const double y = layer->y + m.y + m.baseline + m.phaseY;
            auto path = std::make_shared<tx::TextPath>();
            path->closed = stroke.closed;
            const std::size_t n = knots.size() - (stroke.closed ? 0 : 1);
            double distance = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const auto &a = knots[i], &b = knots[(i + 1) % knots.size()];
                distance += std::hypot(b.x - a.x, b.y - a.y);
                path->points.insert(path->points.end(), {a.x - x, a.y - y, a.outX - x, a.outY - y,
                                                        b.inX - x, b.inY - y, b.x - x, b.y - y});
            }
            if (distance < 1) return false;
            path->t1 = double(n);
            t.path = path;
        } else {
            t.path.reset();
        }
        t.vertical = kind == 1;
        if (kind < 3) {
            t.warp.reset();
        } else {
            const bool fresh = !t.warp;
            auto warp = fresh ? std::make_shared<tx::TextWarp>() : std::make_shared<tx::TextWarp>(*t.warp);
            warp->style = kind - 2;
            warp->bend = bend;
            t.warp = warp;
            if (fresh) {
                if (!tx::seedWarpReference(t, xres, yres)) return false;
                warp = std::make_shared<tx::TextWarp>(*t.warp);
                std::copy_n(warp->reference, 4, warp->bounds);
                if (!(warp->bounds[2] > warp->bounds[0]) || !(warp->bounds[3] > warp->bounds[1])) return false;
                t.warp = warp;
            }
        }
        return true;
    });
}
#endif

int oma_text_layout_version(int id);
#if BRIDGE_HERE
int oma_text_layout_version(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->layoutVersion : -1;
}
#endif
int oma_text_composition_version(int id);
#if BRIDGE_HERE
int oma_text_composition_version(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->compositionVersion : -1;
}
#endif
const char *oma_text_get(int id);
#if BRIDGE_HERE
const char *oma_text_get(int id) {
    static std::string holder;
    const tx::TextContent *t = textOf(id);
    if (!t) return nullptr;
    holder = t->plain();
    return holder.c_str();
}
#endif
int oma_text_set_string(int id, const char *utf8);
#if BRIDGE_HERE
int oma_text_set_string(int id, const char *utf8) {
    if (!utf8 || !g_utf8_validate(utf8, -1, nullptr) || !textOf(id)) return 1;
    const std::string value = utf8;   // utf8 may be oma_text_get's buffer
    if (textOf(id)->plain() == value) return 0;
    // As the legacy engine’s text property: new words replace the runs' styling.
    return editText(id, "Edit Text", [&](tx::TextContent &t) {
        t.text = value;
        t.markup.clear();
        return true;
    });
}
#endif
const char *oma_text_markup(int id);
#if BRIDGE_HERE
const char *oma_text_markup(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->markup.c_str() : "";
}
#endif
int oma_text_markup_valid(const char *markup);
#if BRIDGE_HERE
int oma_text_markup_valid(const char *markup) {
    if (!markup || std::strlen(markup) > 32u * 1024 * 1024) return 1;
    return pango_parse_markup(markup, -1, 0, nullptr, nullptr, nullptr, nullptr) ? 0 : 1;
}
#endif
int oma_text_set_markup(int id, const char *markup);
#if BRIDGE_HERE
int oma_text_set_markup(int id, const char *markup) {
    if (!markup || oma_text_markup_valid(markup) || !textOf(id)) return 1;
    if (textOf(id)->markup == markup) return 0;
    const std::string value = markup;
    return editText(id, "Format Text", [&](tx::TextContent &t) {
        t.markup = value;
        return true;
    });
}
#endif

// ---- Character and paragraph -----------------------------------------------------------------

double oma_text_get_size(int id);
#if BRIDGE_HERE
double oma_text_get_size(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->size : textDefaults().size;
}
#endif
int oma_text_set_size(int id, double px);
#if BRIDGE_HERE
int oma_text_set_size(int id, double px) {
    if (!std::isfinite(px) || px <= 0) return 1;
    px = std::clamp(px, 1.0, 8192.0);
    textDefaults().size = px;
    textDefaults().sizeChosen = true;
    if (!textOf(id)) return 0;
    if (textOf(id)->size == px) return 0;
    return editText(id, "Text Size", [&](tx::TextContent &t) { t.size = px; return true; });
}
#endif
void oma_text_reset_defaults(void);
#if BRIDGE_HERE
void oma_text_reset_defaults(void) { textDefaults() = TextDefaults(); }
#endif

const char *oma_text_get_font(int id);
#if BRIDGE_HERE
const char *oma_text_get_font(int id) {
    const tx::TextContent *t = textOf(id);
    static std::string holder;
    holder = t ? t->font : (!textDefaults().font.empty() ? textDefaults().font : tx::standardFont().name);
    return holder.c_str();
}
#endif
int oma_text_set_font(int id, const char *name);
#if BRIDGE_HERE
int oma_text_set_font(int id, const char *name) {
    const tx::Font *font = name && *name ? tx::findFont(name) : nullptr;
    if (!font) return 1;
    const std::string chosen = font->name;
    textDefaults().font = chosen;
    if (!textOf(id) || textOf(id)->font == chosen) return 0;
    return editText(id, "Text Font", [&](tx::TextContent &t) { t.font = chosen; return true; });
}
#endif
int oma_text_get_justify(int id);
#if BRIDGE_HERE
int oma_text_get_justify(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->justify : textDefaults().justify;
}
#endif
int oma_text_set_justify(int id, int justify);
#if BRIDGE_HERE
int oma_text_set_justify(int id, int justify) {
    if (justify < 0 || justify > 3) return 1;
    textDefaults().justify = justify;
    if (!textOf(id) || textOf(id)->justify == justify) return 0;
    return editText(id, "Text Alignment", [&](tx::TextContent &t) { t.justify = justify; return true; });
}
#endif
double oma_text_get_letter_spacing(int id);
#if BRIDGE_HERE
double oma_text_get_letter_spacing(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->letterSpacing : textDefaults().letter;
}
#endif
int oma_text_set_letter_spacing(int id, double px);
#if BRIDGE_HERE
int oma_text_set_letter_spacing(int id, double px) {
    if (!std::isfinite(px) || std::fabs(px) > 8192) return 1;
    textDefaults().letter = px;
    if (!textOf(id) || textOf(id)->letterSpacing == px) return 0;
    return editText(id, "Letter Spacing", [&](tx::TextContent &t) { t.letterSpacing = px; return true; });
}
#endif
double oma_text_get_line_spacing(int id);
#if BRIDGE_HERE
double oma_text_get_line_spacing(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->lineSpacing : textDefaults().line;
}
#endif
int oma_text_set_line_spacing(int id, double px);
#if BRIDGE_HERE
int oma_text_set_line_spacing(int id, double px) {
    if (!std::isfinite(px) || std::fabs(px) > 8192) return 1;
    textDefaults().line = px;
    if (!textOf(id) || textOf(id)->lineSpacing == px) return 0;
    return editText(id, "Line Spacing", [&](tx::TextContent &t) { t.lineSpacing = px; return true; });
}
#endif
double oma_text_get_indent(int id);
#if BRIDGE_HERE
double oma_text_get_indent(int id) {
    const tx::TextContent *t = textOf(id);
    return t ? t->indent : 0;
}
#endif
int oma_text_set_indent(int id, double px);
#if BRIDGE_HERE
int oma_text_set_indent(int id, double px) {
    if (!std::isfinite(px) || std::fabs(px) > 8192 || !textOf(id)) return 1;
    if (textOf(id)->indent == px) return 0;
    return editText(id, "Indent", [&](tx::TextContent &t) { t.indent = px; return true; });
}
#endif
int oma_text_get_color(int id, double *r, double *g, double *b, double *a);
#if BRIDGE_HERE
int oma_text_get_color(int id, double *r, double *g, double *b, double *a) {
    const tx::TextContent *t = textOf(id);
    if (!t || !doc()) return 1;
    double rgb[3];
    documentToSrgb(doc()->state(), t->colour, rgb);
    if (r) *r = rgb[0];
    if (g) *g = rgb[1];
    if (b) *b = rgb[2];
    if (a) *a = 1;
    return 0;
}
#endif
int oma_text_set_color(int id, double r, double g, double b, double a);
#if BRIDGE_HERE
int oma_text_set_color(int id, double r, double g, double b, double a) {
    if (!textOf(id) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a)) return 1;
    const double in[3] = {r, g, b};
    double out[3];
    srgbToDocument(doc()->state(), in, out);
    const tx::TextContent *t = textOf(id);
    if (t->colour[0] == out[0] && t->colour[1] == out[1] && t->colour[2] == out[2]) return 0;
    return editText(id, "Text Color", [&](tx::TextContent &c) {
        std::copy(out, out + 3, c.colour);
        return true;
    });
}
#endif
// A run colour from the markup (the document's encoding) to sRGB, or back.
int oma_text_run_color(int id, int toSrgb, double *r, double *g, double *b);
#if BRIDGE_HERE
int oma_text_run_color(int id, int toSrgb, double *r, double *g, double *b) {
    if (!textOf(id) || !r || !g || !b) return 1;
    const double in[3] = {*r, *g, *b};
    double out[3];
    if (toSrgb) documentToSrgb(doc()->state(), in, out);
    else srgbToDocument(doc()->state(), in, out);
    *r = out[0];
    *g = out[1];
    *b = out[2];
    return 0;
}
#endif
// A Pango font description without its size, for the character editor: the returned string
// lasts until the next call; size is -1 when absent.
const char *oma_text_font_without_size(const char *value, double *size, int *pixels);
#if BRIDGE_HERE
const char *oma_text_font_without_size(const char *value, double *size, int *pixels) {
    static std::string result;
    PangoFontDescription *desc = pango_font_description_from_string(value ? value : "");
    if (size) *size = (pango_font_description_get_set_fields(desc) & PANGO_FONT_MASK_SIZE) ? pango_font_description_get_size(desc) / double(PANGO_SCALE) : -1;
    if (pixels) *pixels = pango_font_description_get_size_is_absolute(desc);
    pango_font_description_unset_fields(desc, PANGO_FONT_MASK_SIZE);
    gchar *text = pango_font_description_to_string(desc);
    result = text;
    g_free(text);
    // A size-only description inherits the surrounding font rather than naming "Normal".
    if (!pango_font_description_get_family(desc) && result == "Normal") result.clear();
    pango_font_description_free(desc);
    return result.c_str();
}
#endif

// ---- Boxes -----------------------------------------------------------------------------------

int oma_text_get_box(int id, int *mode, double *w, double *h);
#if BRIDGE_HERE
int oma_text_get_box(int id, int *mode, double *w, double *h) {
    const tx::TextContent *t = textOf(id);
    if (!t) return 1;
    if (mode) *mode = t->boxFixed ? 1 : 0;
    if (w) *w = t->boxFixed ? t->boxWidth : 0;
    if (h) *h = t->boxFixed ? t->boxHeight : 0;
    return 0;
}
#endif
int oma_text_set_box(int id, int mode, double w, double h);
#if BRIDGE_HERE
int oma_text_set_box(int id, int mode, double w, double h) {
    if (!textOf(id) || (mode && (!(w >= 1.0) || !(h >= 1.0) || !std::isfinite(w) || !std::isfinite(h)))) return 1;
    return editText(id, mode ? "Text Box" : "Point Text", [&](tx::TextContent &t) {
        if (!mode && t.positionedFrame()) t.frameOrigin.clear();
        t.boxFixed = mode != 0;
        t.boxWidth = mode ? w : 0;
        t.boxHeight = mode ? h : 0;
        return true;
    });
}
#endif
// Moves and resizes a box as one step (the on-canvas handles).
int oma_text_set_box_rect(int id, double x, double y, double w, double h);
#if BRIDGE_HERE
int oma_text_set_box_rect(int id, double x, double y, double w, double h) {
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !l || !l->text || !(w >= 1.0) || !(h >= 1.0) || !std::isfinite(w) || !std::isfinite(h) ||
        !(std::abs(x) <= 1000000 && std::abs(y) <= 1000000)) return 1;
    if (l->locks & (kLockPixels | kLockAll)) return 1;
    const int nx = int(std::floor(x)), ny = int(std::floor(y));
    auto changed = std::make_shared<tx::TextContent>(*l->text);
    changed->sourceRecord = false;
    changed->boxFixed = true;
    changed->boxWidth = w;
    changed->boxHeight = h;
    DocumentState next = d->state();
    std::string error;
    bool drawn = true;
    if (l->text->affine()) return 1;
    tx::TextMeasure m;
    changed->frameOrigin.clear();
    if (nx != x || ny != y) changed->setFramePosition(x, y, nx, ny);
    if (!tx::measureText(*changed, next.xResolution, next.yResolution, &m, &error)) {
        refuse(error.empty() ? "The text cannot be drawn." : error);
        return 1;
    }
    // x, y: where the frame goes; the layer's pixels start before it by the frame's offset.
    if (changed->positionedFrame()) changed->setFramePosition(x, y, nx - m.x, ny - m.y);
    else changed->frameOrigin = std::to_string(m.x) + "," + std::to_string(m.y);
    editLayer(next, id, [&](Layer &layer) {
        if (nx - m.x != layer.x || ny - m.y != layer.y) translateLayer(layer, nx - m.x - layer.x, ny - m.y - layer.y);
        layer.text = changed;
        drawn = drawText(layer, next, &error);
    });
    if (!drawn) {
        refuse(error.empty() ? "The text cannot be drawn." : error);
        return 1;
    }
    d->commit("Resize Text Box", std::move(next));
    notify();
    return 0;
}
#endif

// The topmost text layer whose bounds, padded, hold the point.
int oma_text_pick(double x, double y, double pad);
#if BRIDGE_HERE
int oma_text_pick(double x, double y, double pad) {
    Document *d = doc();
    if (!d) return -1;
    pad = std::max(pad, 0.0);
    int found = -1;
    const std::function<void(const std::vector<LayerPtr> &)> visit = [&](const std::vector<LayerPtr> &layers) {
        for (const auto &layer : layers) {
            if (found >= 0) return;
            if (layer->text) {
                const Rect b = layer->bounds();
                if (x >= b.x - pad && y >= b.y - pad && x < b.x + b.w + pad && y < b.y + b.h + pad) found = layer->id;
            }
            visit(layer->children);
        }
    };
    visit(d->state().layers);
    return found;
}
#endif

// ---- Fonts -----------------------------------------------------------------------------------

int oma_text_font_count(void);
#if BRIDGE_HERE
int oma_text_font_count(void) { return int(tx::fonts().size()); }
#endif
const char *oma_text_font_name_at(int index);
#if BRIDGE_HERE
const char *oma_text_font_name_at(int index) {
    const auto &list = tx::fonts();
    return index >= 0 && index < int(list.size()) ? list[std::size_t(index)].name.c_str() : nullptr;
}
#endif
inline const char *fontField(const tx::Font *f, int field) {
    if (!f) return "";
    switch (field) {
    case 0: return f->family.c_str();
    case 1: return f->style.c_str();
    case 2: return f->file.c_str();
    case 3: return f->fullname.c_str();
    case 4: return f->psname.c_str();
    case 5: return f->lookup.c_str();
    default: return "";
    }
}
const char *oma_text_font_field_at(int index, int field);
#if BRIDGE_HERE
const char *oma_text_font_field_at(int index, int field) {
    const auto &list = tx::fonts();
    return index >= 0 && index < int(list.size()) ? fontField(&list[std::size_t(index)], field) : "";
}
#endif
int oma_text_font_face_at(int index);
#if BRIDGE_HERE
int oma_text_font_face_at(int index) {
    const auto &list = tx::fonts();
    return index >= 0 && index < int(list.size()) ? list[std::size_t(index)].index : 0;
}
#endif
// 0 name, 1 alias, 2 family, 3 style, 4 file.
const char *oma_font_lookup_field(const char *name, int field);
#if BRIDGE_HERE
const char *oma_font_lookup_field(const char *name, int field) {
    const tx::Font *f = name ? tx::findFont(name) : nullptr;
    if (!f) return "";
    switch (field) {
    case 0: return f->name.c_str();
    case 1: return f->lookup.c_str();
    case 2: return f->family.c_str();
    case 3: return f->style.c_str();
    case 4: return f->file.c_str();
    default: return "";
    }
}
#endif

// ---- Font manager ----------------------------------------------------------------------------

namespace bridge {

// The faces a text layer uses: its own, then each run's (from the markup's font descriptions).
inline std::vector<const tx::Font *> textFonts(const tx::TextContent &t) {
    std::vector<const tx::Font *> out;
    if (const tx::Font *f = tx::findFont(t.font)) out.push_back(f);
    PangoAttrList *attrs = nullptr;
    if (!t.markup.empty() && pango_parse_markup(t.markup.c_str(), -1, 0, &attrs, nullptr, nullptr, nullptr) && attrs) {
        PangoAttrIterator *it = pango_attr_list_get_iterator(attrs);
        do {
            if (PangoAttribute *a = pango_attr_iterator_get(it, PANGO_ATTR_FONT_DESC)) {
                gchar *name = pango_font_description_to_string(reinterpret_cast<PangoAttrFontDesc *>(a)->desc);
                const tx::Font *f = tx::fontForDescription(name);
                g_free(name);
                if (f && std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
            }
        } while (pango_attr_iterator_next(it));
        pango_attr_iterator_destroy(it);
        pango_attr_list_unref(attrs);
    }
    return out;
}
inline bool fontUnavailable(const tx::Font &f) {
    return f.missing || (!f.file.empty() && !g_file_test(f.file.c_str(), G_FILE_TEST_IS_REGULAR));
}
inline void visitText(const std::vector<LayerPtr> &layers, const std::function<void(const Layer &)> &visit) {
    for (const auto &l : layers) {
        if (l->text) visit(*l);
        visitText(l->children, visit);
    }
}

// The markup with every run in the required face moved to the replacement, all else kept.
struct Rewrite {
    std::string out;
    std::string required;
    const tx::Font *replacement;
};
inline void rewriteStart(GMarkupParseContext *, const gchar *element, const gchar **names, const gchar **values, gpointer data, GError **) {
    auto *r = static_cast<Rewrite *>(data);
    r->out += std::string("<") + element;
    for (int i = 0; names[i]; ++i) {
        std::string value = values[i];
        if (!std::strcmp(names[i], "font") || !std::strcmp(names[i], "font_desc")) {
            const tx::Font *f = tx::fontForDescription(value);
            if (f && f->name == r->required) {
                PangoFontDescription *desc = pango_font_description_from_string(value.c_str());
                pango_font_description_set_family(desc, r->replacement->lookup.c_str());
                gchar *changed = pango_font_description_to_string(desc);
                value = changed;
                g_free(changed);
                pango_font_description_free(desc);
            }
        }
        r->out += std::string(" ") + names[i] + "=\"" + tx::escapeMarkup(value) + "\"";
    }
    r->out += '>';
}
inline void rewriteEnd(GMarkupParseContext *, const gchar *element, gpointer data, GError **) {
    static_cast<Rewrite *>(data)->out += std::string("</") + element + ">";
}
inline void rewriteText(GMarkupParseContext *, const gchar *text, gsize length, gpointer data, GError **) {
    static_cast<Rewrite *>(data)->out += tx::escapeMarkup(std::string(text, length));
}
inline bool rewriteMarkup(const std::string &markup, const std::string &required, const tx::Font *replacement, std::string *out) {
    Rewrite r{{}, required, replacement};
    GMarkupParser parser = {rewriteStart, rewriteEnd, rewriteText, nullptr, nullptr};
    GMarkupParseContext *context = g_markup_parse_context_new(&parser, GMarkupParseFlags(0), &r, nullptr);
    const bool ok = g_markup_parse_context_parse(context, markup.c_str(), -1, nullptr) &&
                    g_markup_parse_context_end_parse(context, nullptr);
    g_markup_parse_context_free(context);
    if (ok) *out = std::move(r.out);
    return ok;
}

}  // namespace

// Fonts may change under no open text edit: its preview holds a laid-out face.
static int textEditOpen();
int oma_fonts_can_refresh(void);
#if BRIDGE_HERE
int oma_fonts_can_refresh(void) { return textEditOpen() ? 0 : 1; }
#endif
int oma_fonts_refresh(void);
#if BRIDGE_HERE
int oma_fonts_refresh(void) {
    if (!oma_fonts_can_refresh()) return 1;
    tx::refreshFonts();
    // A default face whose file has gone falls back to the standard one.
    TextDefaults &defaults = textDefaults();
    const tx::Font *f = defaults.font.empty() ? nullptr : tx::findFont(defaults.font);
    if (f && fontUnavailable(*f)) defaults.font.clear();
    return 0;
}
#endif
void oma_fonts_usage(OmaFontUsageFunc visit, void *user);
#if BRIDGE_HERE
void oma_fonts_usage(OmaFontUsageFunc visit, void *user) {
    if (!visit) return;
    Engine &e = engine();
    for (std::size_t i = 0; i < e.documents.size(); ++i)
        visitText(e.documents[i]->state().layers, [&](const Layer &layer) {
            for (const tx::Font *f : textFonts(*layer.text))
                visit(int(i), layer.id, layer.name.c_str(), f->name.c_str(), f->file.c_str(), fontUnavailable(*f), user);
        });
}
#endif
// Every text layer in the current document that uses `required` moves to `replacement`, in one
// step. The count of layers changed; -1 when it cannot, -2 when a layer that uses it is locked.
int oma_fonts_replace(const char *required, const char *replacement);
#if BRIDGE_HERE
int oma_fonts_replace(const char *required, const char *replacement) {
    Document *d = doc();
    const tx::Font *font = replacement ? tx::findFont(replacement) : nullptr;
    if (!d || !required || !font || fontUnavailable(*font) || !oma_fonts_can_refresh()) return -1;
    const std::string need = required;
    std::vector<int> targets;
    bool locked = false;
    visitText(d->state().layers, [&](const Layer &layer) {
        for (const tx::Font *f : textFonts(*layer.text))
            if (f->name == need) {
                if (inheritedLocks(d->state(), layer.id) & kLockPixels) locked = true;
                targets.push_back(layer.id);
                break;
            }
    });
    if (locked) return -2;
    if (targets.empty()) return 0;
    DocumentState next = d->state();
    for (int id : targets) {
        bool drawn = true;
        std::string error;
        editLayer(next, id, [&](Layer &layer) {
            auto changed = std::make_shared<tx::TextContent>(*layer.text);
            changed->sourceRecord = false;
            std::string markup;
            if (!changed->markup.empty() && rewriteMarkup(changed->markup, need, font, &markup)) changed->markup = markup;
            const tx::Font *base = tx::findFont(changed->font);
            if (base && base->name == need) changed->font = font->name;
            drawn = placeText(layer, *changed, next, &error);
        });
        if (!drawn) {
            refuse(error.empty() ? "The text cannot be drawn." : error);
            return -1;
        }
    }
    d->commit("Replace Missing Font", std::move(next));
    notify();
    return int(targets.size());
}
#endif

// The selected face, or a font file not yet installed, drawn as a specimen: native-endian
// premultiplied ARGB32, as QImage::Format_ARGB32_Premultiplied holds it.
int oma_font_preview(const char *name, const char *file, int face, const char *text, int size, int width, int height, unsigned char *pixels);
#if BRIDGE_HERE
int oma_font_preview(const char *name, const char *file, int face, const char *text, int size, int width, int height,
                     unsigned char *pixels) {
    if (!pixels || width < 1 || width > 2048 || height < 1 || height > 1024 || !text) return 1;
    FcConfig *config = nullptr;
    PangoFontDescription *desc = nullptr;
    if (file && *file) {
        config = FcConfigCreate();
        if (!FcConfigAppFontAddFile(config, reinterpret_cast<const FcChar8 *>(file)) || !FcConfigBuildFonts(config)) {
            FcConfigDestroy(config);
            return 1;
        }
        int count = 0;
        if (FcPattern *pattern = FcFreeTypeQuery(reinterpret_cast<const FcChar8 *>(file), face, nullptr, &count)) {
            desc = pango_fc_font_description_from_pattern(pattern, FALSE);
            FcPatternDestroy(pattern);
        }
    } else if (const tx::Font *f = name ? tx::findFont(name) : nullptr) {
        desc = pango_font_description_from_string(f->lookup.c_str());
    }
    if (!desc) {
        if (config) FcConfigDestroy(config);
        return 1;
    }
    PangoFontMap *map = pango_cairo_font_map_new_for_font_type(CAIRO_FONT_TYPE_FT);
    pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(map), config ? config : FcConfigGetCurrent());
    PangoContext *context = pango_font_map_create_context(map);
    PangoLayout *layout = pango_layout_new(context);
    pango_font_description_set_absolute_size(desc, std::clamp(size, 8, 144) * PANGO_SCALE);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text, -1);
    pango_layout_set_width(layout, (width - 24) * PANGO_SCALE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_height(layout, (height - 24) * PANGO_SCALE);
    cairo_surface_t *surface = cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_ARGB32, width, height, width * 4);
    cairo_t *cr = cairo_create(surface);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgb(cr, 231. / 255., 237. / 255., 247. / 255.);
    cairo_move_to(cr, 12, 12);
    pango_cairo_show_layout(cr, layout);
    cairo_surface_flush(surface);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    g_object_unref(layout);
    g_object_unref(context);
    g_object_unref(map);
    pango_font_description_free(desc);
    if (config) FcConfigDestroy(config);
    return 0;
}
#endif

// The design axes of the face a font alias resolves to (its fvar table), for the character
// panel: JSON [{"tag","name","min","max","value"}], "[]" for a static face.
const char *oma_font_axes(const char *alias);
#if BRIDGE_HERE
const char *oma_font_axes(const char *alias) {
    static std::string result, last;
    if (!result.empty() && alias && last == alias) return result.c_str();
    result = "[]";
    last = alias ? alias : "";
    if (!alias || !*alias || std::strlen(alias) > 512) return result.c_str();
    FcPattern *pattern = FcPatternCreate();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>(alias));
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult status;
    FcPattern *match = FcFontMatch(nullptr, pattern, &status);
    FcPatternDestroy(pattern);
    FcChar8 *file = nullptr;
    int index = 0;
    if (!match || FcPatternGetString(match, FC_FILE, 0, &file) != FcResultMatch || !file) {
        if (match) FcPatternDestroy(match);
        return result.c_str();
    }
    FcPatternGetInteger(match, FC_INDEX, 0, &index);
    static FT_Library library;
    if (!library && FT_Init_FreeType(&library)) library = nullptr;
    FT_Face face = nullptr;
    FT_MM_Var *mm = nullptr;
    if (library && !FT_New_Face(library, reinterpret_cast<const char *>(file), index & 0xffff, &face) && FT_HAS_MULTIPLE_MASTERS(face) &&
        !FT_Get_MM_Var(face, &mm) && mm && mm->num_axis <= 16) {
        std::string s = "[";
        for (FT_UInt i = 0; i < mm->num_axis; ++i) {
            const FT_Var_Axis &axis = mm->axis[i];
            const char tag[5] = {char(axis.tag >> 24), char(axis.tag >> 16), char(axis.tag >> 8), char(axis.tag), 0};
            gchar *n = g_strescape(axis.name ? axis.name : tag, nullptr);
            char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE], c[G_ASCII_DTOSTR_BUF_SIZE];
            s += std::string(i ? "," : "") + "{\"tag\":\"" + tag + "\",\"name\":\"" + n + "\",\"min\":" + g_ascii_dtostr(a, sizeof a, axis.minimum / 65536.) +
                 ",\"max\":" + g_ascii_dtostr(b, sizeof b, axis.maximum / 65536.) + ",\"value\":" + g_ascii_dtostr(c, sizeof c, axis.def / 65536.) + "}";
            g_free(n);
        }
        result = s + "]";
    }
    if (mm) FT_Done_MM_Var(library, mm);
    if (face) FT_Done_Face(face);
    FcPatternDestroy(match);
    return result.c_str();
}
#endif

// ---- On-canvas editing -----------------------------------------------------------------------
// A text edit is one action on its document: every change while it is open folds into one
// history step when it ends, and cancelling returns the document to where the edit began.

namespace bridge {
struct TextEdit {
    int document = -1;   // Document::id(), -1 when no edit is open
    int layer = -1;
};
inline TextEdit &textEdit() {
    static TextEdit e;
    return e;
}
inline Document *documentById(int id) {
    for (auto &d : engine().documents)
        if (d->id() == id) return d.get();
    return nullptr;
}
}  // namespace

bool resumeRecoveredEdit(Document &d, int id, bool *added);   // bridge_recovery.inc

// The layer the canvas draws itself while it is edited: hidden without a history step, its own
// visibility kept to report and to put back.
namespace bridge {
struct HiddenText {
    int document = -1, layer = -1;
    bool visible = true;
    double fill = 1;                    // the layer's own Fill, put back when the editor closes
    // The states either side of hiding: when nothing changed meanwhile, showing puts back the
    // very state it hid, so an edit that changed nothing makes no history step.
    std::shared_ptr<const DocumentState> before, hidden;
};
inline HiddenText &hiddenText() {
    static HiddenText h;
    return h;
}
inline void showHidden() {
    HiddenText &h = hiddenText();
    if (h.document < 0) return;
    Document *d = documentById(h.document);
    const HiddenText was = h;
    h = HiddenText();
    if (!d) return;
    if (d->snapshot() == was.hidden) {
        d->restoreQuietly(was.before);
    } else {
        DocumentState next = d->state();
        if (editLayer(next, was.layer, [&](Layer &l) { l.fill = was.fill; })) d->replaceQuietly(std::move(next));
    }
    notify();
}
}  // namespace

int oma_text_edit_hide(int id, int hide);
#if BRIDGE_HERE
int oma_text_edit_hide(int id, int hide) {
    showHidden();
    if (!hide) return 0;
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !l || !l->text) return 1;
    HiddenText &h = hiddenText();
    h = {d->id(), id, l->visible, l->fill, d->snapshot(), nullptr};
    DocumentState next = d->state();
    editLayer(next, id, [](Layer &layer) { layer.fill = 0; });
    d->replaceQuietly(std::move(next));
    h.hidden = d->snapshot();
    notify();
    return 0;
}
#endif
int oma_text_edit_hidden(void);
#if BRIDGE_HERE
int oma_text_edit_hidden(void) {
    const HiddenText &h = hiddenText();
    return h.document >= 0 && doc() && doc()->id() == h.document ? h.layer : -1;
}
#endif
// The layer's own visibility, while the canvas draws it in its place.
inline bool hiddenTextVisibility(int id, bool *visible) {
    const HiddenText &h = hiddenText();
    if (h.layer != id || h.document < 0 || !doc() || doc()->id() != h.document) return false;
    *visible = h.visible;
    return true;
}

int oma_text_edit_end(int cancel);
#if BRIDGE_HERE
int oma_text_edit_end(int cancel) {
    TextEdit &edit = textEdit();
    showHidden();
    if (edit.document < 0) return 0;
    Document *d = documentById(edit.document);
    edit = TextEdit();
    if (!d) return 0;
    d->endAction(cancel != 0);
    notify();
    return 0;
}
#endif
int oma_text_edit_begin(int id, int resume);
#if BRIDGE_HERE
int oma_text_edit_begin(int id, int resume) {
    Document *d = doc();
    const Layer *l = layerById(id);
    if (!d || !l || !l->text) return 1;
    TextEdit &edit = textEdit();
    if (edit.document == d->id() && edit.layer == id) return 0;
    oma_text_edit_end(0);
    // A recovered layer's edit resumes from where the snapshot's edit started.
    if (!(resume && resumeRecoveredEdit(*d, id, nullptr))) d->beginAction("Edit Text");
    edit.document = d->id();
    edit.layer = id;
    return 0;
}
#endif
int oma_text_edit_add(double x, double y, double w, double h, const char *utf8);
#if BRIDGE_HERE
int oma_text_edit_add(double x, double y, double w, double h, const char *utf8) {
    Document *d = doc();
    if (!d) return -1;
    oma_text_edit_end(0);
    d->beginAction("Add Text");
    const int id = w > 0 && h > 0 ? oma_text_add_box(x, y, w, h, utf8) : oma_text_add(x, y, utf8);
    if (id < 0) {
        d->endAction(true);
        return -1;
    }
    textEdit().document = d->id();
    textEdit().layer = id;
    return id;
}
#endif
int oma_text_edit_current(void);
#if BRIDGE_HERE
int oma_text_edit_current(void) {
    const TextEdit &edit = textEdit();
    return edit.document >= 0 && doc() && doc()->id() == edit.document ? edit.layer : -1;
}
#endif
inline int textEditOpen() { return textEdit().document >= 0; }
namespace bridge {
inline bool textEditOn(const Document &d) { return textEdit().document == d.id(); }
}  // namespace

int oma_text_caret(int id, int index, double *x, double *y, double *height);
#if BRIDGE_HERE
int oma_text_caret(int id, int index, double *x, double *y, double *height) {
    const tx::TextContent *t = textOf(id);
    if (!t) return 1;
    return tx::caretAt(*t, doc()->state().xResolution, doc()->state().yResolution, index, x, y, height) ? 0 : 1;
}
#endif
int oma_text_caret_line(int id, int index, double line[4]);
#if BRIDGE_HERE
int oma_text_caret_line(int id, int index, double line[4]) {
    const tx::TextContent *t = textOf(id);
    if (!t || !line) return 1;
    return tx::caretLine(*t, doc()->state().xResolution, doc()->state().yResolution, index, line) ? 0 : 1;
}
#endif
