// Text layout and drawing. Ported from GIMP (app/text/gimptextlayout.c,
// gimptextlayout-render.c, gimptextlayer.c): Copyright (C) 1995 Spencer Kimball and Peter
// Mattis, Copyright (C) 2002-2004 Sven Neumann; GPL-3 or later. The PSD placement is this
// project's (formerly applied to legacy by bin/prepare-text).
#include "textlayout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <cairo.h>
#include <fontconfig/fontconfig.h>
#include <glib.h>
#include <hb-ot.h>
#include <hb.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-fontmap.h>

#include "fonts.h"

extern "C" {
#include "omatextdecoration.h"
#include "omatextraster.h"
#include "omatextwarp.h"
}

namespace oma::core::textlayer {

std::string escapeMarkup(const std::string &text) {
    gchar *e = g_markup_escape_text(text.c_str(), -1);
    std::string out = e;
    g_free(e);
    return out;
}

std::string TextContent::plain() const {
    if (markup.empty()) return text;
    gchar *out = nullptr;
    if (!pango_parse_markup(markup.c_str(), -1, 0, nullptr, &out, nullptr, nullptr)) return text;
    std::string s = out ? out : "";
    g_free(out);
    return s;
}

bool TextContent::usualProportions() const {
    static const double usual[5] = {.583, .333, .583, .333, .7};
    for (int i = 0; i < 5; ++i)
        if (std::fabs(proportions[i] - usual[i]) > .0015) return false;
    return true;
}

namespace {

struct Extents { int x = 0, y = 0, width = 0, height = 0; };

PangoContext *makeContext(const TextContent &t, double yres) {
    PangoFontMap *map = pango_cairo_font_map_new_for_font_type(CAIRO_FONT_TYPE_FT);
    if (!map) return nullptr;
    // A font that goes missing mid-session must not turn every face into the default one.
    pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(map), FcConfigGetCurrent());
    // PSD character scale: private variation tags become the face's matrix.
    pango_fc_font_map_set_default_substitute(PANGO_FC_FONT_MAP(map), oma_text_scale_substitute, nullptr, nullptr);
    pango_cairo_font_map_set_resolution(PANGO_CAIRO_FONT_MAP(map), yres);
    PangoContext *context = pango_font_map_create_context(map);
    g_object_unref(map);
    cairo_font_options_t *options = cairo_font_options_create();
    cairo_font_options_set_antialias(options, t.antialias ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_NONE);
    cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_MEDIUM);
    pango_cairo_context_set_font_options(context, options);
    cairo_font_options_destroy(options);
    if (!t.language.empty()) pango_context_set_language(context, pango_language_from_string(t.language.c_str()));
    pango_context_set_base_dir(context, PANGO_DIRECTION_LTR);
    pango_context_set_gravity_hint(context, PANGO_GRAVITY_HINT_NATURAL);
    pango_context_set_base_gravity(context, PANGO_GRAVITY_SOUTH);
    return context;
}

// Whether the described face has small capitals of its own.
bool ownSmallCaps(PangoContext *context, const PangoFontDescription *desc) {
    PangoFont *font = pango_context_load_font(context, desc);
    bool found = false;
    if (font) {
        hb_face_t *face = hb_font_get_face(pango_font_get_hb_font(font));
        hb_tag_t tags[64];
        unsigned offset = 0, count = 64;
        while (!found && count == 64) {
            count = 64;
            hb_ot_layout_table_get_feature_tags(face, HB_OT_TAG_GSUB, offset, &count, tags);
            for (unsigned i = 0; i < count; ++i) found |= tags[i] == HB_TAG('s', 'm', 'c', 'p');
            offset += count;
        }
        g_object_unref(font);
    }
    return found;
}

// The description with its character scale multiplied: the face's matrix draws it smaller
// while leading keeps following the full size, as the reference editor’s does.
PangoFontDescription *scaledDescription(const PangoFontDescription *desc, double factor) {
    PangoFontDescription *out = pango_font_description_copy(desc);
    pango_font_description_set_variant(out, PANGO_VARIANT_NORMAL);
    if (factor == 1) return out;
    double h = 1, v = 1;
    const char *variations = pango_font_description_get_variations(desc);
    oma_text_scale_parse(variations, &h, &v);
    std::string tags;
    gchar **items = g_strsplit(variations ? variations : "", ",", -1);
    for (int i = 0; items[i]; ++i) {
        if (!*items[i] || !std::strncmp(items[i], OMA_TEXT_HSCALE_TAG "=", 5) || !std::strncmp(items[i], OMA_TEXT_VSCALE_TAG "=", 5)) continue;
        tags += std::string(tags.empty() ? "" : ",") + items[i];
    }
    g_strfreev(items);
    const double scale[2] = {std::clamp(h * factor, .01, 10.0), std::clamp(v * factor, .01, 10.0)};
    const char *names[2] = {OMA_TEXT_HSCALE_TAG, OMA_TEXT_VSCALE_TAG};
    for (int k = 0; k < 2; ++k) {
        char number[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(number, sizeof number, "%.6g", scale[k]);
        tags += std::string(tags.empty() ? "" : ",") + names[k] + "=" + number;
    }
    pango_font_description_set_variations(out, tags.c_str());
    return out;
}

void change(PangoAttrList *list, PangoAttribute *attr, int begin, int end) {
    attr->start_index = guint(begin);
    attr->end_index = guint(end);
    pango_attr_list_change(list, attr);
}

gboolean scriptOrSmallCaps(PangoAttribute *attr, gpointer) {
    const int value = attr->klass->type == PANGO_ATTR_VARIANT || attr->klass->type == PANGO_ATTR_BASELINE_SHIFT ||
                              attr->klass->type == PANGO_ATTR_FONT_SCALE
                          ? reinterpret_cast<PangoAttrInt *>(attr)->value
                          : 0;
    switch (attr->klass->type) {
    case PANGO_ATTR_VARIANT: return value == PANGO_VARIANT_SMALL_CAPS;
    case PANGO_ATTR_BASELINE_SHIFT: return value == PANGO_BASELINE_SHIFT_SUPERSCRIPT || value == PANGO_BASELINE_SHIFT_SUBSCRIPT;
    case PANGO_ATTR_FONT_SCALE: return value == PANGO_FONT_SCALE_SUPERSCRIPT || value == PANGO_FONT_SCALE_SUBSCRIPT;
    default: return FALSE;
    }
}

// Superscript, subscript, small capitals and All Caps as PSD draws them. The runs keep
// Pango's own attributes for them (what the editor sets and the type writer reads); the layout
// gets the document's proportions in their place (proportions: TextContent's), where Pango would
// take each font's. A manual
// pair value (the run's private tag, thousandths of an em after each of its characters) joins the
// run's letter spacing here, so every way of laying type out spaces it as it does tracking. The
// attributes as written stay on the layout for the type writer. Text without these settings is
// left exactly as it was.
void expandCharacterSettings(PangoLayout *layout, const double *proportions) {
    PangoAttrList *source = pango_layout_get_attributes(layout);
    if (!source) return;
    const char *text = pango_layout_get_text(layout);
    const int size = int(std::strlen(text));
    struct Piece {
        int begin, end, rise, script;
        bool small, capitals;
        PangoFontDescription *desc;
        std::string features;
    };
    std::vector<Piece> pieces;
    struct Spaced {
        int begin, end, spacing;
    };
    std::vector<Spaced> spaced;
    PangoContext *context = pango_layout_get_context(layout);
    const auto pixels = [&](const PangoFontDescription *desc) {
        double px = pango_font_description_get_size(desc) / double(PANGO_SCALE);
        // The resolution is the font map's (makeContext); the context itself has none set.
        if (!pango_font_description_get_size_is_absolute(desc))
            px *= pango_cairo_font_map_get_resolution(PANGO_CAIRO_FONT_MAP(pango_context_get_font_map(context))) / 72.;
        return px;
    };
    PangoAttrIterator *it = pango_attr_list_get_iterator(source);
    do {
        int begin, end;
        pango_attr_iterator_range(it, &begin, &end);
        begin = std::min(begin, size);
        end = std::min(end, size);
        if (begin >= end) continue;
        if (const auto *face = reinterpret_cast<PangoAttrFontDesc *>(pango_attr_iterator_get(it, PANGO_ATTR_FONT_DESC))) {
            if (const int pair = oma_text_pair_parse(pango_font_description_get_variations(face->desc))) {
                PangoFontDescription *whole = pango_font_description_copy(pango_layout_get_font_description(layout));
                pango_attr_iterator_get_font(it, whole, nullptr, nullptr);
                const auto *tracking = reinterpret_cast<PangoAttrInt *>(pango_attr_iterator_get(it, PANGO_ATTR_LETTER_SPACING));
                const double total = (tracking ? tracking->value : 0) + pair * pixels(whole) / 1000. * PANGO_SCALE;
                pango_font_description_free(whole);
                // Even, as the mixed-spacing origin rule needs (omatexttracking.inc).
                if (std::isfinite(total) && std::fabs(total) < 8192. * PANGO_SCALE) spaced.push_back({begin, end, int(std::lround(total / 2)) * 2});
            }
        }
        const auto *shift = reinterpret_cast<PangoAttrInt *>(pango_attr_iterator_get(it, PANGO_ATTR_BASELINE_SHIFT));
        const int script = !shift ? 0 : shift->value == PANGO_BASELINE_SHIFT_SUPERSCRIPT ? 1 : shift->value == PANGO_BASELINE_SHIFT_SUBSCRIPT ? 2 : 0;
        const auto *variant = reinterpret_cast<PangoAttrInt *>(pango_attr_iterator_get(it, PANGO_ATTR_VARIANT));
        const auto *described = reinterpret_cast<PangoAttrFontDesc *>(pango_attr_iterator_get(it, PANGO_ATTR_FONT_DESC));
        const auto *transform = reinterpret_cast<PangoAttrInt *>(pango_attr_iterator_get(it, PANGO_ATTR_TEXT_TRANSFORM));
        const bool capitals = transform && transform->value == PANGO_TEXT_TRANSFORM_UPPERCASE;
        // Ordinary runs stop here, before anything is merged.
        if (!script && !capitals && !(variant && variant->value == PANGO_VARIANT_SMALL_CAPS) &&
            !(described && pango_font_description_get_variant(described->desc) == PANGO_VARIANT_SMALL_CAPS))
            continue;
        PangoFontDescription *desc = pango_font_description_copy(pango_layout_get_font_description(layout));
        pango_attr_iterator_get_font(it, desc, nullptr, nullptr);
        const bool small = pango_font_description_get_variant(desc) == PANGO_VARIANT_SMALL_CAPS;
        if (!script && !small && !capitals) {
            pango_font_description_free(desc);
            continue;
        }
        const auto *rise = reinterpret_cast<PangoAttrInt *>(pango_attr_iterator_get(it, PANGO_ATTR_RISE));
        const auto *features = reinterpret_cast<PangoAttrFontFeatures *>(pango_attr_iterator_get(it, PANGO_ATTR_FONT_FEATURES));
        // All Caps leaves no lower case for small capitals to replace.
        pieces.push_back({begin, end, rise ? rise->value : 0, script, small && !capitals, capitals, desc,
                          features && features->features ? features->features : ""});
    } while (pango_attr_iterator_next(it));
    pango_attr_iterator_destroy(it);
    if (pieces.empty() && spaced.empty()) return;
    PangoAttrList *drawn = pango_attr_list_copy(source);
    if (!pieces.empty())
        if (PangoAttrList *removed = pango_attr_list_filter(drawn, scriptOrSmallCaps, nullptr)) pango_attr_list_unref(removed);
    for (const Spaced &sp : spaced) change(drawn, pango_attr_letter_spacing_new(sp.spacing), sp.begin, sp.end);
    for (Piece &p : pieces) {
        const double factor = p.script ? proportions[p.script == 1 ? 0 : 2] : 1;
        PangoFontDescription *whole = scaledDescription(p.desc, factor);
        if (p.script || pango_font_description_get_variant(p.desc) != PANGO_VARIANT_NORMAL) {
            change(drawn, pango_attr_font_desc_new(whole), p.begin, p.end);
            change(drawn, pango_attr_variant_new(PANGO_VARIANT_NORMAL), p.begin, p.end);
        }
        // Use capital spacing and capital punctuation when the face provides them for All
        // Caps.
        if (p.capitals) {
            const std::string spaced = p.features.empty() ? "cpsp=1,case=1" : p.features + ",cpsp=1,case=1";
            change(drawn, pango_attr_font_features_new(spaced.c_str()), p.begin, p.end);
        }
        if (p.script) {
            const double px = pixels(p.desc);
            const int shift = int(std::lround(proportions[p.script == 1 ? 1 : 3] * px * PANGO_SCALE));
            change(drawn, pango_attr_rise_new(p.rise + (p.script == 1 ? shift : -shift)), p.begin, p.end);
        }
        // True OpenType small capitals keep their design size at every document
        // proportion. PSD scales only the synthesized capitals.
        if (p.small && ownSmallCaps(context, whole)) {
            change(drawn, pango_attr_font_features_new((p.features.empty() ? std::string("smcp=1") : p.features + ",smcp=1").c_str()), p.begin, p.end);
        } else if (p.small) {
            // No small capitals in the face: its lower case as capitals at the document's size.
            PangoFontDescription *lower = scaledDescription(p.desc, factor * proportions[4]);
            for (const char *c = text + p.begin; c < text + p.end;) {
                const char *stop = c;
                while (stop < text + p.end && g_unichar_islower(g_utf8_get_char(stop))) stop = g_utf8_next_char(stop);
                if (stop > c) {
                    change(drawn, pango_attr_font_desc_new(lower), int(c - text), int(stop - text));
                    change(drawn, pango_attr_text_transform_new(PANGO_TEXT_TRANSFORM_UPPERCASE), int(c - text), int(stop - text));
                    c = stop;
                } else {
                    c = g_utf8_next_char(c);
                }
            }
            pango_font_description_free(lower);
        }
        pango_font_description_free(whole);
        pango_font_description_free(p.desc);
    }
    g_object_set_data_full(G_OBJECT(layout), "oma-source-attributes", pango_attr_list_ref(source),
                           reinterpret_cast<GDestroyNotify>(pango_attr_list_unref));
    pango_layout_set_attributes(layout, drawn);
    pango_attr_list_unref(drawn);
}

// The markup Pango lays out: the layer's colour around everything, then its language and
// letter spacing (gimp_text_layout_apply_tags). Colours go in 16-bit, in the document's
// encoding, so a dark colour does not move a level on its way through 8 bits.
bool setMarkup(PangoLayout *layout, const TextContent &t, std::string *error) {
    std::string open = "<markup>", content, close = "</markup>";
    if (!t.markup.empty()) {
        const std::size_t a = t.markup.find("<markup>"), b = t.markup.rfind("</markup>");
        if (a == std::string::npos || b == std::string::npos || b < a + 8) {
            content.clear();
        } else {
            open = t.markup.substr(0, a + 8);
            content = t.markup.substr(a + 8, b - a - 8);
            close = t.markup.substr(b);
        }
    } else {
        content = escapeMarkup(t.text);
    }
    char colour[64];
    const auto level = [](double v) { return unsigned(std::lround(std::clamp(v, 0.0, 1.0) * 65535)); };
    if (t.layoutVersion == 1)
        std::snprintf(colour, sizeof colour, "#%04x%04x%04x", level(t.colour[0]), level(t.colour[1]), level(t.colour[2]));
    else
        std::snprintf(colour, sizeof colour, "#%02x%02x%02x", unsigned(std::lround(std::clamp(t.colour[0], 0.0, 1.0) * 255)),
                      unsigned(std::lround(std::clamp(t.colour[1], 0.0, 1.0) * 255)), unsigned(std::lround(std::clamp(t.colour[2], 0.0, 1.0) * 255)));
    std::string tagged = std::string("<span color=\"") + colour + "\">" + content + "</span>";
    if (!t.language.empty()) tagged = "<span lang=\"" + escapeMarkup(t.language) + "\">" + tagged + "</span>";
    if (std::fabs(t.letterSpacing) > 0.1)
        tagged = "<span letter_spacing=\"" + std::to_string(int(t.letterSpacing * PANGO_SCALE)) + "\">" + tagged + "</span>";
    const std::string markup = open + tagged + close;
    GError *e = nullptr;
    if (!pango_parse_markup(markup.c_str(), -1, 0, nullptr, nullptr, nullptr, &e)) {
        if (error) *error = e && e->domain == G_MARKUP_ERROR && e->code == G_MARKUP_ERROR_INVALID_CONTENT
                                ? "The new text layout cannot be generated. Most likely the font size is too big."
                                : std::string(e ? e->message : "The text markup is not valid.");
        if (e) g_error_free(e);
        return false;
    }
    pango_layout_set_markup(layout, markup.c_str(), -1);
    expandCharacterSettings(layout, t.proportions);
    return true;
}

bool usesPsdLayout(const TextContent &t) { return t.layoutVersion == 1; }

OmaTextPath cPath(const TextPath &p) {
    OmaTextPath c{};
    c.nsegs = p.points.size() / 8;
    c.closed = p.closed;
    c.t0 = p.t0;
    c.t1 = p.t1;
    c.flip = p.flip;
    c.align = p.align;
    c.vertical = p.vertical;
    c.effect = p.effect;
    c.points = const_cast<double *>(p.points.data());
    return c;
}

OmaTextWarp cWarp(const TextWarp &w) {
    OmaTextWarp c{};
    c.style = w.style;
    c.bend = w.bend;
    c.hdist = w.hdist;
    c.vdist = w.vdist;
    c.vertical = w.vertical;
    std::copy(w.bounds, w.bounds + 4, c.bounds);
    c.has_reference = w.hasReference;
    std::copy(w.reference, w.reference + 4, c.reference);
    return c;
}

// Layout units to the layer's pixels: horizontal resolution against vertical, then the text's
// own transform (gimp_text_layout_get_transform), without the anchor's phase.
cairo_matrix_t deviceMatrix(const TextContent &t, double xres, double yres) {
    const double r = xres / yres;
    if (!t.affine()) return {r, 0, 0, 1, 0, 0};
    return {t.transform[0] * r, t.transform[2] * r, t.transform[1], t.transform[3], 0, 0};
}
// Point metrics through the layout's matrix: the anchor from the layout's offset.
void anchorOf(PangoLayout *layout, const TextContent &t, double xres, double yres, double *x, double *y) {
    *x = *y = 0;
    if (t.originAnchored()) return;   // the text origin itself
    if (!t.affine()) {
        if (!t.boxFixed) oma_text_point_metrics(layout, xres / yres, x, y);
        return;
    }
    if (!t.boxFixed) oma_text_point_metrics(layout, 1, x, y);
    const cairo_matrix_t m = deviceMatrix(t, xres, yres);
    cairo_matrix_transform_distance(&m, x, y);
}

// gimp_text_layout_position, with the reference editor’s leading, baseline, kerning and point
// placement for version 1 layouts.
Extents position(PangoLayout *layout, const TextContent &t, double xres, double yres) {
    Extents e;
    if (usesPsdLayout(t)) {
        oma_text_paragraph_height(layout, t.boxFixed ? t.boxHeight : -1);
        oma_text_first_baseline(layout, t.firstBaseline);
        oma_text_leading_enable(layout);
        // Settle the shaping attributes, then draw Optical kerning before the point anchor
        // measures the line.
        oma_text_leading_attributes(layout);
        oma_text_optical_apply(layout, t.opticalPairs.empty() ? nullptr : t.opticalPairs.c_str());
        // Vertical type anchors at its text origin, not a baseline.
        if (t.positionedFrame()) oma_text_point_setup_origin(layout, t.frameOrigin.c_str());
        else if (!t.boxFixed && !t.affine()) {
            if (t.originAnchored()) oma_text_point_setup_origin(layout, t.frameOrigin.empty() ? nullptr : t.frameOrigin.c_str());
            else oma_text_point_setup(layout, t.frameOrigin.empty() ? nullptr : t.frameOrigin.c_str(), xres / yres);
        }
    }
    oma_text_optical_apply(layout, t.opticalPairs.empty() ? nullptr : t.opticalPairs.c_str());
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    if (usesPsdLayout(t)) {
        oma_text_leading_extents(layout, &ink, &logical);
        if (t.antialias || outlinedType(t)) oma_text_raster_extents(layout, &ink);
        oma_text_decoration_extents(layout, &ink);
    }
    ink.width = int(std::ceil(double(ink.width) * xres / yres));
    logical.width = int(std::ceil(double(logical.width) * xres / yres));
    oma_text_point_extents(layout, &ink);
    oma_text_point_extents(layout, &logical);
    if (ink.width < 1 || ink.height < 1) {
        e.width = 1;
        e.height = logical.height;
        return e;
    }
    const int x1 = std::min(ink.x, logical.x);
    int y1 = std::min(ink.y, logical.y);
    // A lowered first line must not move the paragraph's logical origin.
    if (t.boxFixed && usesPsdLayout(t)) y1 = std::min(0, y1);
    const int x2 = std::max(ink.x + ink.width, logical.x + logical.width);
    const int y2 = std::max(ink.y + ink.height, logical.y + logical.height);
    e.x = -x1;
    e.y = -y1;
    e.width = x2 - x1;
    e.height = y2 - y1;
    // A frame offsets centred and right-aligned text, unless alignment belongs to each line
    // (the reference editor’s paragraphs: recentring the ink would move the frame by a pixel when an
    // edit changes its width's parity).
    if (pango_layout_get_width(layout) > 0) {
        const PangoAlignment align = pango_layout_get_alignment(layout);
        if (usesPsdLayout(t) && (t.justify == Centre || t.justify == Right)) e.x = 0;
        else if (align == PANGO_ALIGN_RIGHT) e.x += PANGO_PIXELS(pango_layout_get_width(layout)) - e.width;
        else if (align == PANGO_ALIGN_CENTER) e.x += (PANGO_PIXELS(pango_layout_get_width(layout)) - e.width) / 2;
    }
    return e;
}

}  // namespace

// Carried as private font tags on the run (omatextraster.h).
bool outlinedType(const TextContent &t) {
    return t.markup.find(OMA_TEXT_OUTLINE_TAG "=") != std::string::npos || t.markup.find(OMA_TEXT_UNFILLED_TAG "=") != std::string::npos;
}

namespace {
struct Laid {
    PangoContext *context = nullptr;
    PangoLayout *layout = nullptr;
    Extents e;
    ~Laid() {
        if (layout) g_object_unref(layout);
        if (context) g_object_unref(context);
    }
};
// The Pango layout of the text and its raster extents (gimp_text_layout_new).
bool lay(const TextContent &t, double xres, double yres, Laid &out, std::string *error) {
    if (!(xres > 0) || !(yres > 0)) return false;
    if (outlinedType(t) && (!usesPsdLayout(t) || xres != yres)) {
        if (error) *error = "Outlined type needs PSD layout with square pixels.";
        return false;
    }
    const Font *face = findFont(t.font);
    const std::string lookup = face ? face->lookup : standardFont().lookup;
    PangoFontDescription *desc = pango_font_description_from_string(lookup.c_str());
    // Pixels to points at the layout's resolution, which Pango turns back into pixels.
    pango_font_description_set_size(desc, std::max(1, pango_units_from_double(t.size * 72.0 / yres)));
    PangoContext *context = out.context = makeContext(t, yres);
    if (!context) {
        pango_font_description_free(desc);
        if (error) *error = "No font backend is available.";
        return false;
    }
    if (t.glyphWidths == 1 || t.glyphWidths == 2) pango_context_set_round_glyph_positions(context, t.glyphWidths == 1);
    // the reference editor’s justified paragraphs use fractional advances even when the document rounds them.
    if (t.justify == Fill && usesPsdLayout(t)) {
        g_object_set_data(G_OBJECT(context), "oma-psd-justify-rounding",
                          GINT_TO_POINTER(pango_context_get_round_glyph_positions(context) ? 1 : 2));
        pango_context_set_round_glyph_positions(context, FALSE);
    }
    PangoLayout *layout = out.layout = pango_layout_new(context);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    if (!setMarkup(layout, t, error)) return false;
    PangoAlignment alignment = PANGO_ALIGN_LEFT;
    if (t.justify == Right) alignment = PANGO_ALIGN_RIGHT;
    else if (t.justify == Centre) alignment = PANGO_ALIGN_CENTER;
    else if (t.justify == Fill) pango_layout_set_justify(layout, TRUE);
    pango_layout_set_alignment(layout, alignment);
    if (t.boxFixed) pango_layout_set_width(layout, pango_units_from_double(t.boxWidth));
    pango_layout_set_indent(layout, pango_units_from_double(t.indent));
    pango_layout_set_spacing(layout, pango_units_from_double(t.lineSpacing));
    Extents e = position(layout, t, xres, yres);
    if (t.boxFixed) {
        if (usesPsdLayout(t)) {
            // Lines that fit keep their whole ink, even below the logical frame.
            e.width = std::max(e.width, int(std::ceil(t.boxWidth)) + std::max(0, e.x));
            e.height = std::max(e.height, int(std::ceil(t.boxHeight)) + std::max(0, e.y));
        } else {
            e.width = int(std::ceil(t.boxWidth));
            e.height = int(std::ceil(t.boxHeight));
        }
    }
    // Type on a path: its glyphs along the path, in text space.
    if (usesPsdLayout(t) && t.path) {
        const OmaTextPath p = cPath(*t.path);
        double box[4];
        if (oma_text_path_extents(layout, &p, t.justify, box)) {
            const int x1 = int(std::floor(box[0])) - 1, y1 = int(std::floor(box[1])) - 1;
            const int x2 = int(std::ceil(box[2])) + 1, y2 = int(std::ceil(box[3])) + 1;
            e = {-x1, -y1, x2 - x1, y2 - y1};
        }
    }
    // Vertical type: point type's glyph columns in text space; paragraph type is its frame
    // (the reference editor’s ink outside it is the import's frame padding).
    if (usesPsdLayout(t) && t.vertical && !t.path) {
        double box[4];
        if (t.boxFixed) {
            e = {0, 0, int(std::ceil(t.boxWidth)), int(std::ceil(t.boxHeight))};
        } else if (oma_text_vertical_extents(layout, t.justify, -1, -1, box)) {
            const int x1 = int(std::floor(box[0])) - 1, y1 = int(std::floor(box[1])) - 1;
            const int x2 = int(std::ceil(box[2])) + 1, y2 = int(std::ceil(box[3])) + 1;
            e = {-x1, -y1, x2 - x1, y2 - y1};
        }
    }
    // Warp Text: the raster holds the warped outlines, which reach well outside the frame. In
    // text space: a transform applies after the warp.
    if (usesPsdLayout(t) && t.warp) {
        const OmaTextWarp w = cWarp(*t.warp);
        double ax, ay, box[4];
        oma_text_warp_anchor(layout, t.boxFixed, xres / yres, &ax, &ay);
        if (oma_text_warp_extents(layout, &w, ax, ay, box)) {
            const int x1 = std::min(-e.x, int(std::floor(box[0])) - 1), y1 = std::min(-e.y, int(std::floor(box[1])) - 1);
            const int x2 = std::max(-e.x + e.width, int(std::ceil(box[2])) + 1), y2 = std::max(-e.y + e.height, int(std::ceil(box[3])) + 1);
            e.x = -x1;
            e.y = -y1;
            e.width = x2 - x1;
            e.height = y2 - y1;
        }
    }
    // Transformed type: the same logical frame through its matrix, then any cache margins.
    if (usesPsdLayout(t) && t.affine()) {
        const cairo_matrix_t matrix = deviceMatrix(t, xres, yres);
        // Vertical type anchors at its text origin, not a baseline.
        if (!oma_text_affine_layout(layout, t.frameOrigin.c_str(), t.boxFixed || t.originAnchored(), &matrix, &e.x, &e.y, &e.width, &e.height)) {
            if (error) *error = "The transformed text cannot be laid out.";
            return false;
        }
    }
    // Cache margins that keep an imported paragraph's frame where the reference editor’s ink reaches past it.
    if (usesPsdLayout(t) && !t.framePadding.empty() && t.framePadding.size() < 64) {
        long long margin[4] = {};
        const char *cursor = t.framePadding.c_str();
        bool valid = true;
        for (int i = 0; i < 4 && valid; ++i) {
            char *end = nullptr;
            margin[i] = g_ascii_strtoll(cursor, &end, 10);
            valid = end != cursor && margin[i] >= 0 && margin[i] <= 100000 && *end == (i < 3 ? ',' : 0);
            cursor = i < 3 ? end + 1 : end;
        }
        const long long w = e.width + margin[0] + margin[2], h = e.height + margin[1] + margin[3];
        if (valid && w > 0 && h > 0 && w <= 100000 && h <= 100000 && w * h <= 64ll * 1024 * 1024) {
            e.x += int(margin[0]);
            e.y += int(margin[1]);
            e.width = int(w);
            e.height = int(h);
        }
    }
    if (e.width < 1 || e.height < 1 || double(e.width) * e.height > 268435456.0) {
        if (error) *error = "Your text cannot be rendered. It is likely too big. Please make it shorter or use a smaller font.";
        return false;
    }
    out.e = e;
    return true;
}
}  // namespace

bool renderText(const TextContent &t, double xres, double yres, TextRaster *out, std::string *error) {
    if (!out) return false;
    Laid laid;
    if (!lay(t, xres, yres, laid, error)) return false;
    PangoLayout *layout = laid.layout;
    const Extents e = laid.e;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGBA128F, e.width, e.height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        if (error) *error = "Your text cannot be rendered. It is likely too big. Please make it shorter or use a smaller font.";
        return false;
    }
    cairo_t *cr = cairo_create(surface);
    cairo_translate(cr, e.x, e.y);
    cairo_matrix_t matrix = deviceMatrix(t, xres, yres);
    oma_text_point_phase(layout, &matrix.x0, &matrix.y0);
    cairo_transform(cr, &matrix);
    bool drawn = false;
    if (usesPsdLayout(t) && t.path) {
        const OmaTextPath p = cPath(*t.path);
        drawn = oma_text_path_draw(cr, layout, &p, t.justify, FALSE, t.antialias);
        if (!drawn) cairo_new_path(cr);
    }
    if (!drawn && usesPsdLayout(t) && t.vertical && !t.path) {
        drawn = oma_text_vertical_draw(cr, layout, t.justify, t.boxFixed ? t.boxWidth : -1, t.boxFixed ? t.boxHeight : -1, FALSE, t.antialias);
        if (!drawn) cairo_new_path(cr);
    }
    if (!drawn && usesPsdLayout(t) && t.warp) {
        // Warp Text: the glyph outlines warped, then filled (non-zero winding, the layer's
        // anti-aliasing), as PSD draws warped type.
        const OmaTextWarp w = cWarp(*t.warp);
        double ax, ay;
        oma_text_warp_anchor(layout, t.boxFixed, xres / yres, &ax, &ay);
        drawn = oma_text_warp_fill(cr, layout, &w, ax, ay, t.antialias);
        if (!drawn) cairo_new_path(cr);
    }
    if (!drawn && usesPsdLayout(t) && (t.affine() || !t.antialias) && outlinedType(t)) {
        // Stroke in text space before the layer transform. Draw the rules
        // separately in that same space so they never inherit the stroke.
        drawn = oma_text_warp_fill(cr, layout, nullptr, 0, 0, t.antialias);
        cairo_new_path(cr);
        if (drawn) oma_text_decoration_rules_psd(layout, cr, t.antialias);
    }
    if (drawn) {
    } else if (usesPsdLayout(t)) {
        oma_text_decoration_render_psd(layout, cr, FALSE, t.antialias);
    } else {
        pango_cairo_show_layout(cr, layout);
    }
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    // Premultiplied float RGBA to the layer's straight samples.
    const int stride = cairo_image_surface_get_stride(surface);
    const unsigned char *data = cairo_image_surface_get_data(surface);
    std::vector<float> row(std::size_t(e.width) * 4);
    out->pixels = Surface(e.width, e.height);
    for (int y = 0; y < e.height; ++y) {
        const float *p = reinterpret_cast<const float *>(data + std::size_t(y) * stride);
        for (int x = 0; x < e.width; ++x) {
            const float a = p[x * 4 + 3];
            float *q = row.data() + std::size_t(x) * 4;
            q[3] = std::clamp(a, 0.f, 1.f);
            // Un-premultiplied glyph edges can land a rounding step past 0..1.
            for (int c = 0; c < 3; ++c) q[c] = a > 0 ? std::clamp(p[x * 4 + c] / a, 0.f, 1.f) : float(t.colour[c]);
        }
        out->pixels.write({0, y, e.width, 1}, row.data());
    }
    cairo_surface_destroy(surface);
    out->x = e.x;
    out->y = e.y;
    return true;
}

bool measureText(const TextContent &t, double xres, double yres, TextMeasure *out, std::string *error) {
    if (!out) return false;
    Laid laid;
    if (!lay(t, xres, yres, laid, error)) return false;
    out->x = laid.e.x;
    out->y = laid.e.y;
    out->width = laid.e.width;
    out->height = laid.e.height;
    anchorOf(laid.layout, t, xres, yres, &out->anchorX, &out->baseline);
    oma_text_point_phase(laid.layout, &out->phaseX, &out->phaseY);
    return true;
}

bool caretLine(const TextContent &t, double xres, double yres, int index, double line[4]) {
    if (!line) return false;
    if (usesPsdLayout(t) && (t.vertical || t.path)) {
        Laid laid;
        if (!lay(t, xres, yres, laid, nullptr)) return false;
        PangoLayout *pango = laid.layout;
        const int length = int(std::strlen(pango_layout_get_text(pango)));
        double l[4];
        if (t.path) {
            const OmaTextPath p = cPath(*t.path);
            if (!oma_text_path_caret(pango, &p, t.justify, std::clamp(index, 0, length), l)) return false;
        } else if (!oma_text_vertical_caret(pango, t.justify, t.boxFixed ? t.boxWidth : -1, t.boxFixed ? t.boxHeight : -1,
                                            std::clamp(index, 0, length), l)) {
            return false;
        }
        cairo_matrix_t matrix = deviceMatrix(t, xres, yres);
        oma_text_point_phase(pango, &matrix.x0, &matrix.y0);
        for (int i = 0; i < 4; i += 2) {
            cairo_matrix_transform_point(&matrix, &l[i], &l[i + 1]);
            line[i] = l[i] + laid.e.x;
            line[i + 1] = l[i + 1] + laid.e.y;
        }
        return true;
    }
    double x, y, h;
    if (!caretAt(t, xres, yres, index, &x, &y, &h)) return false;
    // The caret's foot: down the line through the type's own transform.
    const cairo_matrix_t m = deviceMatrix(t, xres, yres);
    double dx = 0, dy = 1;
    cairo_matrix_transform_distance(&m, &dx, &dy);
    const double n = std::hypot(dx, dy);
    dx = n > 0 ? dx / n * h : 0;
    dy = n > 0 ? dy / n * h : h;
    line[0] = x;
    line[1] = y;
    line[2] = x + dx;
    line[3] = y + dy;
    return true;
}

bool caretAt(const TextContent &t, double xres, double yres, int index, double *x, double *y, double *height) {
    Laid laid;
    if (!lay(t, xres, yres, laid, nullptr)) return false;
    PangoLayout *pango = laid.layout;
    const int length = int(std::strlen(pango_layout_get_text(pango)));
    index = std::clamp(index, 0, length);
    oma_text_optical_refresh(pango);   // carets follow the drawn pair spacing
    PangoRectangle strong;
    pango_layout_get_cursor_pos(pango, index, &strong, nullptr);
    double px = double(strong.x) / PANGO_SCALE, py = double(strong.y) / PANGO_SCALE;
    if (usesPsdLayout(t)) {
        px += oma_text_alignment_caret_offset(pango, index);
        py += oma_text_leading_offset(pango, index);
    }
    const double bottom = py + double(strong.height) / PANGO_SCALE;
    // The layout's transform, then the anchor's phase.
    cairo_matrix_t matrix = deviceMatrix(t, xres, yres);
    oma_text_point_phase(pango, &matrix.x0, &matrix.y0);
    double tx = px, ty = py, hx = 0, hy = bottom - py;
    cairo_matrix_transform_point(&matrix, &tx, &ty);
    cairo_matrix_transform_distance(&matrix, &hx, &hy);
    if (x) *x = tx + laid.e.x;
    if (y) *y = ty + laid.e.y;
    if (height) *height = std::max(1.0, std::hypot(hx, hy));
    return true;
}

// Ported from the old engine's textresolution.inc: explicit sizes become device units, each run
// keeping the face, weight and style it inherits (a size-only description resets them in Pango).
namespace {
struct Absolute {
    std::string xml, parents;
    std::vector<std::size_t> parentLengths;
    std::vector<bool> spanTag;
    std::size_t probeBytes = 0;
    std::string baseFont;
    double pixelsPerPoint = 1;
    bool changed = false, failed = false;
};
int deviceSize(double size, double factor, Absolute *a) {
    const double scaled = std::round(size * factor);
    if (!std::isfinite(scaled) || scaled < 1 || scaled > 2147483647.0) { a->failed = true; return 0; }
    return int(scaled);
}
// The font this element inherits: its open ancestors around one placeholder character.
PangoFontDescription *inherited(Absolute *a, GMarkupParseContext *context) {
    std::string probe = a->parents + "x";
    for (const GSList *l = g_markup_parse_context_get_element_stack(context); l; l = l->next)
        probe += std::string("</") + static_cast<const char *>(l->data) + ">";
    a->probeBytes += probe.size();
    PangoAttrList *attrs = nullptr;
    if (a->probeBytes > 64u * 1024 * 1024 || !pango_parse_markup(probe.c_str(), -1, 0, &attrs, nullptr, nullptr, nullptr)) {
        a->failed = true;
        return nullptr;
    }
    PangoFontDescription *desc = pango_font_description_from_string(a->baseFont.c_str());
    PangoAttrIterator *it = pango_attr_list_get_iterator(attrs);
    pango_attr_iterator_get_font(it, desc, nullptr, nullptr);
    PangoFontDescription *owned = pango_font_description_copy(desc);
    pango_font_description_free(desc);
    pango_attr_iterator_destroy(it);
    pango_attr_list_unref(attrs);
    return owned;
}
void absoluteStart(GMarkupParseContext *context, const gchar *name, const gchar **names, const gchar **values, gpointer data, GError **error) {
    auto *a = static_cast<Absolute *>(data);
    if (a->failed || a->parentLengths.size() >= 128 || a->xml.size() > 32u * 1024 * 1024) {
        a->failed = true;
        g_set_error_literal(error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT, "size");
        return;
    }
    a->parentLengths.push_back(a->parents.size());
    a->spanTag.push_back(false);
    a->parents += std::string("<") + name;
    for (int i = 0; names[i]; ++i) a->parents += std::string(" ") + names[i] + "=\"" + escapeMarkup(values[i]) + "\"";
    a->parents += '>';
    int fontIndex = -1, sizeIndex = -1;
    PangoFontDescription *desc = nullptr;
    bool rewrite = false, namedSize = false;
    const bool convenience = !std::strcmp(name, "big") || !std::strcmp(name, "small");
    if (!std::strcmp(name, "span")) {
        for (int i = 0; names[i]; ++i) {
            if (!std::strcmp(names[i], "font") || !std::strcmp(names[i], "font_desc")) fontIndex = i;
            if (!std::strcmp(names[i], "size") || !std::strcmp(names[i], "font_size")) sizeIndex = i;
        }
        if (fontIndex >= 0) {
            desc = pango_font_description_from_string(values[fontIndex]);
            if ((pango_font_description_get_set_fields(desc) & PANGO_FONT_MASK_SIZE) && !pango_font_description_get_size_is_absolute(desc)) {
                const int pixels = deviceSize(pango_font_description_get_size(desc), a->pixelsPerPoint, a);
                if (!a->failed) { pango_font_description_set_absolute_size(desc, pixels); rewrite = true; }
            }
        }
        if (sizeIndex >= 0 && !a->failed) {
            const char *value = values[sizeIndex];
            char *end = nullptr;
            g_ascii_strtod(value, &end);
            if (end != value && (!*end || !std::strcmp(end, "pt"))) {
                // Pango's own reading of the size, merged into the description in place of the attribute.
                gchar *probe = g_markup_printf_escaped("<span size='%s'>x</span>", value);
                PangoAttrList *attrs = nullptr;
                if (!pango_parse_markup(probe, -1, 0, &attrs, nullptr, nullptr, nullptr)) a->failed = true;
                g_free(probe);
                if (attrs) {
                    PangoAttrIterator *it = pango_attr_list_get_iterator(attrs);
                    auto *size = reinterpret_cast<PangoAttrSize *>(pango_attr_iterator_get(it, PANGO_ATTR_SIZE));
                    const int pixels = size ? deviceSize(size->size, a->pixelsPerPoint, a) : 0;
                    if (!size) a->failed = true;
                    if (!a->failed) {
                        if (!desc) desc = pango_font_description_new();
                        pango_font_description_set_absolute_size(desc, pixels);
                        rewrite = true;
                    }
                    pango_attr_iterator_destroy(it);
                    pango_attr_list_unref(attrs);
                }
            } else if (std::strchr(value, '%')) {
                sizeIndex = -1;   // percentages scale device sizes as they are
            } else {
                namedSize = true;
            }
        }
    }
    if ((convenience || namedSize) && !a->failed) {
        // big/small and named sizes resolve against an explicit ancestor: at the old resolution too.
        if (PangoFontDescription *effective = inherited(a, context)) {
            const int size = pango_font_description_get_size(effective);
            if (size > 0) {
                const int pixels = deviceSize(size, pango_font_description_get_size_is_absolute(effective) ? 1 : a->pixelsPerPoint, a);
                if (!a->failed) {
                    if (desc) pango_font_description_free(desc);
                    desc = effective;
                    effective = nullptr;
                    pango_font_description_set_absolute_size(desc, pixels);
                    rewrite = true;
                    a->spanTag.back() = convenience;
                }
            } else {
                sizeIndex = -1;
            }
            if (effective) pango_font_description_free(effective);
        }
    }
    std::string replacement;
    bool replaced = false;
    if (rewrite && !a->failed) {
        if (PangoFontDescription *effective = inherited(a, context)) {
            pango_font_description_set_absolute_size(effective, pango_font_description_get_size(desc));
            gchar *str = pango_font_description_to_string(effective);
            replacement = str;
            replaced = true;
            g_free(str);
            pango_font_description_free(effective);
        }
    }
    if (desc) pango_font_description_free(desc);
    if (a->failed) {
        g_set_error_literal(error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT, "size");
        return;
    }
    a->xml += std::string("<") + (a->spanTag.back() ? "span" : name);
    for (int i = 0; names[i]; ++i) {
        if (replaced && i == sizeIndex) continue;
        const std::string value = replaced && i == fontIndex ? replacement : std::string(values[i]);
        a->xml += std::string(" ") + names[i] + "=\"" + escapeMarkup(value) + "\"";
    }
    if (replaced && fontIndex < 0) a->xml += " font_desc=\"" + escapeMarkup(replacement) + "\"";
    if (replaced) a->changed = true;
    a->xml += '>';
}
void absoluteEnd(GMarkupParseContext *, const gchar *name, gpointer data, GError **) {
    auto *a = static_cast<Absolute *>(data);
    if (a->parentLengths.empty()) return;
    a->parents.resize(a->parentLengths.back());
    a->parentLengths.pop_back();
    const bool span = a->spanTag.back();
    a->spanTag.pop_back();
    a->xml += std::string("</") + (span ? "span" : name) + ">";
}
void absoluteText(GMarkupParseContext *, const gchar *text, gsize length, gpointer data, GError **) {
    static_cast<Absolute *>(data)->xml += escapeMarkup(std::string(text, length));
}
}  // namespace

std::string absoluteSizes(const std::string &markup, double yres, const std::string &baseFont) {
    if (markup.empty() || !(yres > 0) || markup.size() > 32u * 1024 * 1024) return markup;
    Absolute a;
    a.baseFont = baseFont;
    a.pixelsPerPoint = yres / 72.0;
    GMarkupParser parser = {absoluteStart, absoluteEnd, absoluteText, nullptr, nullptr};
    GMarkupParseContext *context = g_markup_parse_context_new(&parser, GMarkupParseFlags(0), &a, nullptr);
    const bool ok = g_markup_parse_context_parse(context, markup.c_str(), -1, nullptr) &&
                    g_markup_parse_context_end_parse(context, nullptr) && !a.failed &&
                    pango_parse_markup(a.xml.c_str(), -1, 0, nullptr, nullptr, nullptr, nullptr);
    g_markup_parse_context_free(context);
    return ok && a.changed ? a.xml : markup;
}

bool withLayout(const TextContent &t, double xres, double yres, const std::function<bool(void *, const TextMeasure &)> &use) {
    Laid laid;
    if (!lay(t, xres, yres, laid, nullptr)) return false;
    TextMeasure m;
    m.x = laid.e.x;
    m.y = laid.e.y;
    m.width = laid.e.width;
    m.height = laid.e.height;
    anchorOf(laid.layout, t, xres, yres, &m.anchorX, &m.baseline);
    oma_text_point_phase(laid.layout, &m.phaseX, &m.phaseY);
    return use(laid.layout, m);
}

namespace {
struct Recolour {
    std::string out;
    const std::function<void(float *)> *map;    // a run's colour, or none
    const std::function<void(float *)> *edge;   // an outline's colour (omatextraster.h's tags), or none
};
// A font description's outline colour passed through map: its three tags' numbers rewritten.
std::string recolourOutline(const std::string &description, const std::function<void(float *)> &map) {
    static const char *const tags[3] = {OMA_TEXT_OUTLINE_RED_TAG "=", OMA_TEXT_OUTLINE_GREEN_TAG "=", OMA_TEXT_OUTLINE_BLUE_TAG "="};
    std::size_t at[3], length[3];
    float rgba[4] = {0, 0, 0, 1};
    for (int c = 0; c < 3; ++c) {
        at[c] = description.find(tags[c]);
        if (at[c] == std::string::npos) return description;
        at[c] += 5;
        char *end = nullptr;
        const double v = g_ascii_strtod(description.c_str() + at[c], &end);
        length[c] = std::size_t(end - (description.c_str() + at[c]));
        if (!length[c] || !std::isfinite(v)) return description;
        rgba[c] = float(std::clamp(v / 65535., 0.0, 1.0));
    }
    const float in[3] = {rgba[0], rgba[1], rgba[2]};
    map(rgba);
    std::string out = description;
    // Later tags first, so the earlier positions stay where they were found.
    int order[3] = {0, 1, 2};
    std::sort(order, order + 3, [&](int a, int b) { return at[a] > at[b]; });
    for (int c : order) {
        const long now = std::lround(std::clamp(rgba[c], 0.f, 1.f) * 65535);
        if (now != std::lround(in[c] * 65535)) out.replace(at[c], length[c], std::to_string(now));
    }
    return out;
}
void recolourStart(GMarkupParseContext *, const gchar *name, const gchar **names, const gchar **values, gpointer data, GError **) {
    auto *r = static_cast<Recolour *>(data);
    r->out += std::string("<") + name;
    for (int i = 0; names[i]; ++i) {
        std::string value = values[i];
        if (r->edge && (!std::strcmp(names[i], "font_desc") || !std::strcmp(names[i], "font"))) value = recolourOutline(value, *r->edge);
        if (r->map && (!std::strcmp(names[i], "foreground") || !std::strcmp(names[i], "fgcolor") || !std::strcmp(names[i], "color"))) {
            PangoColor c;
            if (pango_color_parse(&c, values[i])) {
                const float in[3] = {c.red / 65535.f, c.green / 65535.f, c.blue / 65535.f};
                float rgba[4] = {in[0], in[1], in[2], 1.f};
                (*r->map)(rgba);
                // A colour the conversion leaves alone keeps its own text; others keep its precision.
                const double steps = std::strlen(values[i]) == 7 ? 255 : 65535;
                bool same = true;
                for (int k = 0; k < 3; ++k) same &= std::lround(std::clamp(rgba[k], 0.f, 1.f) * steps) == std::lround(in[k] * steps);
                if (!same) {
                    char hex[16];
                    if (steps == 255)
                        std::snprintf(hex, sizeof hex, "#%02x%02x%02x", unsigned(std::lround(std::clamp(rgba[0], 0.f, 1.f) * 255)),
                                      unsigned(std::lround(std::clamp(rgba[1], 0.f, 1.f) * 255)), unsigned(std::lround(std::clamp(rgba[2], 0.f, 1.f) * 255)));
                    else
                        std::snprintf(hex, sizeof hex, "#%04x%04x%04x", unsigned(std::lround(std::clamp(rgba[0], 0.f, 1.f) * 65535)),
                                      unsigned(std::lround(std::clamp(rgba[1], 0.f, 1.f) * 65535)), unsigned(std::lround(std::clamp(rgba[2], 0.f, 1.f) * 65535)));
                    value = hex;
                }
            }
        }
        r->out += std::string(" ") + names[i] + "=\"" + escapeMarkup(value) + "\"";
    }
    r->out += '>';
}
void recolourEnd(GMarkupParseContext *, const gchar *name, gpointer data, GError **) {
    static_cast<Recolour *>(data)->out += std::string("</") + name + ">";
}
void recolourText(GMarkupParseContext *, const gchar *text, gsize length, gpointer data, GError **) {
    static_cast<Recolour *>(data)->out += escapeMarkup(std::string(text, length));
}
}  // namespace

namespace {
std::string recoloured(const std::string &markup, const std::function<void(float *rgba)> *map, const std::function<void(float *rgba)> *edge) {
    if (markup.empty()) return markup;
    Recolour r{{}, map, edge};
    GMarkupParser parser = {recolourStart, recolourEnd, recolourText, nullptr, nullptr};
    GMarkupParseContext *context = g_markup_parse_context_new(&parser, GMarkupParseFlags(0), &r, nullptr);
    const bool ok = g_markup_parse_context_parse(context, markup.c_str(), -1, nullptr) &&
                    g_markup_parse_context_end_parse(context, nullptr);
    g_markup_parse_context_free(context);
    return ok ? r.out : markup;
}
}  // namespace

std::string mapColours(const std::string &markup, const std::function<void(float *rgba)> &map) {
    // An outline's colour is in the document's encoding like the run's: it goes the same way.
    return recoloured(markup, &map, markup.find(OMA_TEXT_OUTLINE_RED_TAG "=") != std::string::npos ? &map : nullptr);
}

std::string mapOutlineColours(const std::string &markup, const std::function<void(float *rgba)> &map) {
    if (markup.find(OMA_TEXT_OUTLINE_RED_TAG "=") == std::string::npos) return markup;
    return recoloured(markup, nullptr, &map);
}

// In a 32-bit document PSD takes an outline's colour as a value in an 8-bit, gamma 2.2
// encoding (its fill colour it takes as the document's linear value): 0.61 is drawn as
// (156 / 255) ^ 2.2 = 0.339.
std::string outlineColoursFromDeepRecord(const std::string &markup) {
    return mapOutlineColours(markup, [](float *rgba) {
        for (int c = 0; c < 3; ++c) rgba[c] = float(std::pow(std::round(std::clamp(double(rgba[c]), 0.0, 1.0) * 255) / 255, 2.2));
    });
}
std::string outlineColoursToDeepRecord(const std::string &markup) {
    return mapOutlineColours(markup, [](float *rgba) {
        for (int c = 0; c < 3; ++c) rgba[c] = float(std::pow(std::clamp(double(rgba[c]), 0.0, 1.0), 1 / 2.2));
    });
}

// ---- Where type sits ---------------------------------------------------------------------------

namespace {
// A paragraph frame's offset inside its layer ("x,y", the old engine's text_frame_origin).
bool frameOffset(const std::string &value, int *x, int *y) {
    if (value.empty() || value.size() > 64 || !g_ascii_isdigit(value[0])) return false;
    char *end = nullptr;
    const long long a = g_ascii_strtoll(value.c_str(), &end, 10);
    if (*end != ',') return false;
    const char *next = end + 1;
    const long long b = g_ascii_strtoll(next, &end, 10);
    if (end == next || *end || a < 0 || b < 0 || a > 100000 || b > 100000) return false;
    *x = int(a);
    *y = int(b);
    return true;
}
std::string taken(gchar *value) {
    std::string s = value ? value : "";
    g_free(value);
    return s;
}
// The anchor's origin in document coordinates at the last reflow.
bool anchorOrigin(const TextContent &t, OmaTextPointOrigin *origin) {
    if (t.affine()) return oma_text_affine_origin(t.frameOrigin.c_str(), origin);
    if (t.positionedFrame()) return oma_text_point_read(t.frameOrigin.c_str(), origin);
    return !t.boxFixed && t.frameOrigin.rfind("point", 0) == 0 && oma_text_point_read(t.frameOrigin.c_str(), origin);
}
}  // namespace

void TextContent::setFramePosition(double x, double y, int layerX, int layerY) {
    frameOrigin = taken(oma_text_point_write(x, y, layerX, layerY));
    if (boxFixed) frameOrigin.replace(0, 5, "frame");
}

// Ported from the old engine's oma_text_frame_layout and oma_text_frame_prepare.
bool keepPlace(const TextContent *before, TextContent &after, double xres, double yres, int *x, int *y) {
    if (!x || !y || !usesPsdLayout(after)) return true;   // the legacy engine’s own layouts keep the layer's origin
    TextMeasure m;
    if (after.affine() || !after.boxFixed || after.positionedFrame()) {
        OmaTextPointOrigin origin;
        if (!anchorOrigin(after, &origin)) {
            if (after.affine() || after.positionedFrame()) return false;
            // No anchor yet: the old drawing's, or (a new kind of frame) where this one lands now.
            TextContent seed = before && !before->boxFixed && !before->affine() ? *before : after;
            seed.frameOrigin = anchorOrigin(seed, &origin) ? seed.frameOrigin : std::string();
            if (!measureText(seed, xres, yres, &m, nullptr)) return false;
            after.frameOrigin = taken(oma_text_point_write(*x + m.x + m.anchorX + m.phaseX, *y + m.y + m.baseline + m.phaseY, *x, *y));
            if (!anchorOrigin(after, &origin)) return false;
        }
        if (!measureText(after, xres, yres, &m, nullptr)) return false;
        double tx, ty;
        if (!oma_text_point_target(&origin, *x, *y, &tx, &ty)) return false;
        const double nx = tx - (m.x + m.anchorX + m.phaseX), ny = ty - (m.y + m.baseline + m.phaseY);
        // The layout's phase supplies the fraction; only whole pixels belong to the origin.
        if (!std::isfinite(nx) || !std::isfinite(ny) || std::fabs(nx) > 1000000 || std::fabs(ny) > 1000000 ||
            std::fabs(nx - std::round(nx)) > 1e-6 || std::fabs(ny - std::round(ny)) > 1e-6)
            return true;
        *x = int(std::lround(nx));
        *y = int(std::lround(ny));
        if (after.positionedFrame()) after.setFramePosition(tx, ty, *x, *y);
        else after.frameOrigin = taken(after.affine() ? oma_text_affine_write(tx, ty, *x, *y) : oma_text_point_write(tx, ty, *x, *y));
        return true;
    }
    // A paragraph keeps its frame: the layer moves by however far the frame moved inside it.
    int ox = 0, oy = 0;
    if (!frameOffset(after.frameOrigin, &ox, &oy)) {
        const TextContent &seed = before && before->boxFixed && !before->affine() ? *before : after;
        if (!measureText(seed, xres, yres, &m, nullptr)) return false;
        ox = m.x;
        oy = m.y;
    }
    if (!measureText(after, xres, yres, &m, nullptr)) return false;
    *x += ox - m.x;
    *y += oy - m.y;
    after.frameOrigin = std::to_string(m.x) + "," + std::to_string(m.y);
    return true;
}

// Ported from the old engine's oma_text_layer_live_transform.
bool transformType(TextContent &t, const double a[6], double xres, double yres, int *x, int *y) {
    if (!x || !y || !usesPsdLayout(t) || !(xres > 0) || !(yres > 0)) return false;
    for (int i = 0; i < 6; ++i)
        if (!std::isfinite(a[i])) return false;
    double ax, ay;
    OmaTextPointOrigin origin;
    TextMeasure m;
    if (anchorOrigin(t, &origin)) {
        if (!oma_text_point_target(&origin, *x, *y, &ax, &ay)) return false;
    } else if (t.affine()) {
        return false;
    } else {
        if (!measureText(t, xres, yres, &m, nullptr)) return false;
        int fx = m.x, fy = m.y;
        if (t.boxFixed) frameOffset(t.frameOrigin, &fx, &fy);
        ax = *x + (t.boxFixed ? fx : m.x + m.anchorX + m.phaseX);
        ay = *y + (t.boxFixed ? fy : m.y + m.baseline + m.phaseY);
    }
    const double nx = a[0] * ax + a[1] * ay + a[2], ny = a[3] * ax + a[4] * ay + a[5];
    const double own[4] = {t.affine() ? t.transform[0] : 1, t.affine() ? t.transform[1] : 0, t.affine() ? t.transform[2] : 0,
                           t.affine() ? t.transform[3] : 1};
    TextContent next = t;
    next.transform[0] = a[0] * own[0] + a[1] * own[2];
    next.transform[1] = a[0] * own[1] + a[1] * own[3];
    next.transform[2] = a[3] * own[0] + a[4] * own[2];
    next.transform[3] = a[3] * own[1] + a[4] * own[3];
    const cairo_matrix_t check = {next.transform[0], next.transform[2], next.transform[1], next.transform[3], 0, 0};
    if (!oma_text_affine_matrix(&check) || !std::isfinite(nx) || !std::isfinite(ny) || std::fabs(nx) > 1000000 || std::fabs(ny) > 1000000)
        return false;
    next.frameOrigin = taken(oma_text_affine_write(nx, ny, *x, *y));
    int px = *x, py = *y;
    if (!keepPlace(nullptr, next, xres, yres, &px, &py)) return false;
    t = std::move(next);
    *x = px;
    *y = py;
    return true;
}

bool seedWarpReference(TextContent &t, double xres, double yres) {
    if (!t.warp) return false;
    Laid laid;
    if (!lay(t, xres, yres, laid, nullptr)) return false;
    auto warp = std::make_shared<TextWarp>(*t.warp);
    double ax, ay;
    oma_text_warp_anchor(laid.layout, t.boxFixed, xres / yres, &ax, &ay);
    oma_text_warp_box(laid.layout, ax, ay, warp->reference);
    warp->hasReference = true;
    t.warp = std::move(warp);
    return true;
}

bool warpBounds(const TextContent &t, double xres, double yres, double bounds[4]) {
    if (!t.warp) return false;
    Laid laid;
    if (!lay(t, xres, yres, laid, nullptr)) return false;
    const OmaTextWarp w = cWarp(*t.warp);
    double ax, ay;
    oma_text_warp_anchor(laid.layout, t.boxFixed, xres / yres, &ax, &ay);
    oma_text_warp_bounds(&w, laid.layout, ax, ay, bounds);
    return true;
}

}  // namespace oma::core::textlayer
