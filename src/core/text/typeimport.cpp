// PSD type into an editable text layer. The run and frame rules are the old engine's PSD
// codec additions (text-markup.inc, text-frame.inc, text-baseline.h) and its frame adoption
// (the old text importer), on this engine's records.
#include "typeimport.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <cairo.h>
#include <glib.h>
#include <pango/pango.h>

#include "../psd/descriptor.h"
#include "../psd/enginedata.h"
#include "fonts.h"
extern "C" {
#include "omatextraster.h"
#include "omatextwarp.h"
}

namespace oma::core::textlayer {
namespace {

using psd::EngineValue;

// the reference editor’s soft return (U+0003) starts a new line in the same paragraph. Here it is the line
// separator, which Pango breaks at without ending the paragraph; both are one UTF-16 unit, so run
// lengths count the same either way.
const char kLineSeparator[] = "\xe2\x80\xa8";

double readDouble(const uint8_t *p) {
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = bits << 8 | p[i];
    double v;
    std::memcpy(&v, &bits, 8);
    return v;
}
const EngineValue *member(const EngineValue *v, const char *key) { return v && v->kind == EngineValue::Dict ? v->find(key) : nullptr; }
const EngineValue *at(const EngineValue *v, std::size_t i) {
    return v && v->kind == EngineValue::Array && i < v->items.size() ? &v->items[i] : nullptr;
}
double num(const EngineValue *v, double fallback) { return v && v->kind == EngineValue::Number ? v->number : fallback; }
bool flag(const EngineValue *v, bool fallback) { return v && v->kind == EngineValue::Boolean ? v->flag : fallback; }

// One character run's settings (the reference editor’s StyleSheetData), with the document's normal style
// filling what the run leaves out.
struct Style {
    std::string font;
    double size = 12, tracking = 0, baselineShift = 0, leading = 0, hscale = 1, vscale = 1;
    double colour[3] = {0, 0, 0};
    bool explicitLeading = false, bold = false, italic = false, underline = false, strike = false;
    int kerning = -1;   // Txt2 only: 0 manual, 1 metrics, 2 optical
    int caps = 0;       // the reference editor’s FontCaps: 1 small capitals, 2 all capitals
    int script = 0;     // the reference editor’s FontBaseline: 1 superscript, 2 subscript
    int pair = 0;       // a manual pair value: thousandths of an em after each character of the run
    double before = 0;  // the layer's own record keeps that value on the character after the gap
    // the reference editor’s FillFlag, StrokeFlag, OutlineWidth, StrokeColor and FillFirst.
    bool fill = true, stroke = false, fillFirst = true;
    double outline = 1, strokeColour[3] = {0, 0, 0};
    // The outline's line, which only the text table says: its joins and dash ends (1 round,
    // 2 bevelled or square), its miter limit, and the offset into a dash pattern.
    int join = 0, cap = 0;
    double miter = 4, dashOffset = 0;
    std::vector<double> dashes;
};
// A paint's RGB: << /Type 1 /Values [ alpha r g b ] >> in a layer's record. False for another kind
// of colour, or one that is not opaque.
bool rgbPaint(const EngineValue *values, double *rgb) {
    if (!values || values->kind != EngineValue::Array || values->items.size() != 4 || num(&values->items[0], 0) != 1) return false;
    for (int c = 0; c < 3; ++c) {
        rgb[c] = num(&values->items[std::size_t(c) + 1], NAN);
        if (!(rgb[c] >= 0 && rgb[c] <= 1)) return false;
    }
    return true;
}
bool outlineWidth(double w) { return std::isfinite(w) && w > 0 && w <= 1000; }
// A whole-numbered setting within its range, else -1.
int choice(double value, int most) { return value >= 0 && value <= most && std::floor(value) == value ? int(value) : -1; }
bool readStyle(const EngineValue *data, const EngineValue *normal, const EngineValue *fontSet, Style *out) {
    const auto get = [&](const char *key) -> const EngineValue * {
        if (const EngineValue *v = member(data, key)) return v;
        return member(normal, key);
    };
    const EngineValue *font = get("Font");
    const EngineValue *face = member(at(fontSet, std::size_t(std::max(0.0, num(font, 0)))), "Name");
    if (!face || face->kind != EngineValue::String) return false;
    out->font = face->text();
    out->size = num(get("FontSize"), 12);
    out->tracking = num(get("Tracking"), 0);
    out->baselineShift = num(get("BaselineShift"), 0);
    out->explicitLeading = !flag(get("AutoLeading"), true);
    out->leading = num(get("Leading"), NAN);
    out->hscale = num(get("HorizontalScale"), 1);
    out->vscale = num(get("VerticalScale"), 1);
    out->bold = flag(get("FauxBold"), false);
    out->italic = flag(get("FauxItalic"), false);
    out->underline = flag(get("Underline"), false);
    out->strike = flag(get("Strikethrough"), false);
    out->caps = choice(num(get("FontCaps"), 0), 2);
    out->script = choice(num(get("FontBaseline"), 0), 2);
    if (out->caps < 0 || out->script < 0) return false;
    out->before = num(get("Kerning"), 0);
    out->fill = flag(get("FillFlag"), true);
    out->stroke = flag(get("StrokeFlag"), false);
    if (out->stroke) {
        out->fillFirst = flag(get("FillFirst"), true);
        out->outline = num(get("OutlineWidth"), 1);
        if (num(member(get("StrokeColor"), "Type"), 1) != 1 || !rgbPaint(member(get("StrokeColor"), "Values"), out->strokeColour) ||
            !outlineWidth(out->outline))
            return false;
    }
    const EngineValue *values = member(get("FillColor"), "Values");
    if (values && values->kind == EngineValue::Array && values->items.size() == 4)
        for (int c = 0; c < 3; ++c) out->colour[c] = num(&values->items[std::size_t(c) + 1], 0);
    return true;
}

// Without a document table PSD takes the script and small-cap sizes
// from each layer's ResourceDict. Keep these with the editable story so
// TypeTable::admit can initialise a table when that story is rewritten.
bool recordProportions(const EngineValue &root, double values[5]) {
    const auto *resources = root.find("ResourceDict");
    static const char *const keys[] = {"SuperscriptSize", "SuperscriptPosition", "SubscriptSize", "SubscriptPosition", "SmallCapSize"};
    for (int i = 0; i < 5; ++i) {
        const auto *item = member(resources, keys[i]);
        if (!item) continue;
        const double value = num(item, -1);
        if (!std::isfinite(value) || value < 0 || value > 100) return false;
        values[i] = value;
    }
    return true;
}

// PSD names a variable-font face away from its named instances "<prefix>_<value><tag>_…"; it
// is kept by name, as a missing face when no such face is installed.
const Font &faceFor(const std::string &psname) { return fontForPostScript(psname); }

// The runs as Pango markup (the old codec's create_text_markup): one span per run with its face
// and pixel size, rise, leading, tracking, faux styles, decorations and colour; paragraphs with
// automatic leading carry their ratio.
bool runsMarkup(const std::string &words, const std::vector<Style> &styles, const std::vector<int> &lengths,
                const std::vector<double> &ratios, std::string *out) {
    if (styles.empty() || styles.size() != lengths.size() || styles.size() > 4096 || words.size() > 4u * 1024 * 1024) return false;
    std::string markup = "<markup>";
    const char *cursor = words.c_str();
    std::size_t paragraph = 0;
    for (std::size_t i = 0; i < styles.size(); ++i) {
        const Style &s = styles[i];
        if (!std::isfinite(s.size) || s.size <= 0 || s.size > 100000 || !std::isfinite(s.tracking) || !std::isfinite(s.baselineShift) ||
            std::fabs(s.baselineShift) > 8192 || (s.explicitLeading && (!std::isfinite(s.leading) || s.leading < 0 || s.leading > 8192)) ||
            std::fabs(s.tracking * s.size / 1000.) > 8192 || lengths[i] <= 0)
            return false;
        const char *start = cursor;
        int remaining = lengths[i];
        while (*cursor && remaining > 0) {
            const int units = g_utf8_get_char(cursor) > 0xffff ? 2 : 1;
            if (remaining < units) return false;
            cursor = g_utf8_next_char(cursor);
            remaining -= units;
        }
        // A separate last style can cover only the reference editor’s closing return.
        if (remaining && !(i + 1 == styles.size() && remaining == 1 && !*cursor)) return false;
        for (double c : s.colour)
            if (!std::isfinite(c) || c < 0 || c > 1) return false;
        const Font &face = faceFor(s.font);
        PangoFontDescription *desc = pango_font_description_from_string(face.lookup.c_str());
        pango_font_description_set_absolute_size(desc, s.size * PANGO_SCALE);
        // Character scale and kerning travel as private variation tags (omatextraster.c); 1 is left out.
        std::string tags;
        const double scale[2] = {s.hscale, s.vscale};
        const char *names[2] = {"Xhsc", "Xvsc"};
        for (int k = 0; k < 2; ++k) {
            if (!std::isfinite(scale[k]) || scale[k] < .01 || scale[k] > 10 || scale[k] == 1) continue;
            char number[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(number, sizeof number, "%.6g", scale[k]);
            tags += std::string(tags.empty() ? "" : ",") + names[k] + "=" + number;
        }
        // Kerning mode (Txt2 only): manual and optical; metrics is the default. A manual pair
        // value sits on a run in manual mode and rides beside it.
        const int kerning = s.pair ? 0 : s.kerning;
        if (kerning == 0 || kerning == 2) tags += std::string(tags.empty() ? "" : ",") + OMA_TEXT_KERN_TAG "=" + std::to_string(kerning);
        if (s.pair) tags += std::string(",") + OMA_TEXT_PAIR_TAG "=" + std::to_string(s.pair);
        // An outline and unfilled glyphs (omatextraster.h): only where set, like the scale.
        if (s.stroke) {
            char number[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(number, sizeof number, "%.6g", s.outline);
            tags += std::string(tags.empty() ? "" : ",") + OMA_TEXT_OUTLINE_TAG "=" + number;
            const char *channels[3] = {OMA_TEXT_OUTLINE_RED_TAG, OMA_TEXT_OUTLINE_GREEN_TAG, OMA_TEXT_OUTLINE_BLUE_TAG};
            for (int c = 0; c < 3; ++c)
                tags += std::string(",") + channels[c] + "=" + std::to_string(int(std::lround(std::clamp(s.strokeColour[c], 0.0, 1.0) * 65535)));
            if (!s.fillFirst) tags += "," OMA_TEXT_OUTLINE_UNDER_TAG "=1";
            const auto real = [&](const std::string &tag, double v) {
                g_ascii_formatd(number, sizeof number, "%.6g", v);
                tags += "," + tag + "=" + number;
            };
            if (s.join) tags += std::string(",") + OMA_TEXT_OUTLINE_JOIN_TAG "=" + std::to_string(s.join);
            if (s.miter != 4) real(OMA_TEXT_OUTLINE_MITER_TAG, s.miter);
            if (s.dashOffset != 0) real(OMA_TEXT_OUTLINE_OFFSET_TAG, s.dashOffset);
            for (std::size_t i = 0; i < s.dashes.size(); ++i)
                real(std::string("Xol") + OMA_TEXT_DASH_IDS[i], s.dashes[i]);
            if (s.cap) tags += std::string(",") + OMA_TEXT_OUTLINE_CAP_TAG "=" + std::to_string(s.cap);
        }
        if (!s.fill) tags += std::string(tags.empty() ? "" : ",") + OMA_TEXT_UNFILLED_TAG "=1";
        if (!tags.empty()) pango_font_description_set_variations(desc, tags.c_str());
        gchar *description = pango_font_description_to_string(desc);
        pango_font_description_free(desc);
        markup += "<span font_desc=\"" + escapeMarkup(description) + "\"";
        g_free(description);
        if (s.baselineShift) markup += " rise=\"" + std::to_string(int(std::lround(s.baselineShift * PANGO_SCALE))) + "\"";
        if (s.explicitLeading) markup += " line_height=\"" + std::to_string(int(std::lround(s.leading * PANGO_SCALE))) + "\"";
        if (s.tracking) {
            double spacing = s.tracking * s.size / 1000.;
            // Whole pixels when re-encoding them gives exactly the file's thousandths.
            const double pixels = std::round(spacing);
            if (std::round(pixels / s.size * 1000.) == s.tracking) spacing = pixels;
            markup += " letter_spacing=\"" + std::to_string(int(std::lround(spacing * PANGO_SCALE))) + "\"";
        }
        // Capitals and script positions are Pango's own attributes, as the editor sets them; the
        // layout draws them in the reference editor’s proportions (textlayout.cpp).
        if (s.caps == 2) markup += " text_transform=\"uppercase\"";
        else if (s.caps == 1) markup += " font_variant=\"small-caps\"";
        if (s.script) markup += s.script == 1 ? " baseline_shift=\"superscript\" font_scale=\"superscript\""
                                             : " baseline_shift=\"subscript\" font_scale=\"subscript\"";
        if (s.bold) markup += " weight=\"bold\"";
        if (s.italic) markup += " style=\"italic\"";
        if (s.underline) markup += " underline=\"single\"";
        if (s.strike) markup += " strikethrough=\"true\"";
        if (std::memcmp(s.colour, styles[0].colour, sizeof s.colour)) {
            char colour[16];
            std::snprintf(colour, sizeof colour, "#%02x%02x%02x", unsigned(std::lround(s.colour[0] * 255)),
                          unsigned(std::lround(s.colour[1] * 255)), unsigned(std::lround(s.colour[2] * 255)));
            markup += std::string(" foreground=\"") + colour + "\"";
        }
        markup += '>';
        for (const char *part = start; part < cursor;) {
            const char *end = part;
            while (end < cursor && *end != '\r' && *end != '\n') ++end;
            const bool newline = end < cursor;
            if (newline) ++end;
            if (!s.explicitLeading) {
                const double ratio = paragraph < ratios.size() ? ratios[paragraph] : 1.2;
                if (!std::isfinite(ratio)) return false;
                char number[G_ASCII_DTOSTR_BUF_SIZE];
                g_ascii_formatd(number, sizeof number, "%.17f", ratio);
                // A decimal point: Pango reads a whole number as an absolute height in 1/1024 units.
                markup += std::string("<span line_height=\"") + number + (std::strchr(number, '.') ? "" : ".0") + "\">";
            }
            markup += escapeMarkup(std::string(part, std::size_t(end - part)));
            if (!s.explicitLeading) markup += "</span>";
            paragraph += newline;
            part = end;
        }
        markup += "</span>";
        if (markup.size() > 32u * 1024 * 1024) return false;
    }
    markup += "</markup>";
    if (*cursor || !pango_parse_markup(markup.c_str(), -1, 0, nullptr, nullptr, nullptr, nullptr)) return false;
    *out = std::move(markup);
    return true;
}

// A paragraph frame's first baseline from the document's text table (text-baseline.h): -1 is
// the reference editor’s default ascender, a value an explicit baseline. False when the table does not say.
bool firstBaseline(const uint8_t *txt2, std::size_t size, std::size_t editorIndex, double *out) {
    if (!txt2 || !size) return false;
    const auto root = psd::parseEngineData(txt2, size);
    if (!root) return false;
    const EngineValue *editor = at(member(member(root.get(), "1"), "1"), editorIndex);
    const EngineValue *refs = member(member(editor, "1"), "0");
    if (!refs || refs->kind != EngineValue::Array || refs->items.size() != 1) return false;
    const EngineValue *frameIndex = member(&refs->items[0], "0");
    if (!frameIndex || frameIndex->kind != EngineValue::Number || frameIndex->number < 0) return false;
    const EngineValue *frames = member(member(member(root.get(), "0"), "8"), "0");
    const EngineValue *geometry = member(member(at(frames, std::size_t(frameIndex->number)), "0"), "2");
    if (num(member(geometry, "0"), -1) != 1) return false;
    double value = -1;
    if (const EngineValue *setting = member(geometry, "10")) {
        const EngineValue *n = member(setting, "1");
        if (setting->dict.size() != 2 || num(member(setting, "0"), -1) != 2 || !n || n->kind != EngineValue::Number) return false;
        value = n->number;
        // A whole number in this real-valued field is 16.16.
        if (n->integer) value /= 65536.;
        if (!(value >= 0 && value <= 100000)) return false;
    }
    *out = value;
    return true;
}


// What a type layer says, from either source.
struct Story {
    std::vector<Style> styles;
    std::vector<int> counts;
    std::vector<double> ratios;
    double justify = 0, indent = 0, width = 0, height = 0;
    bool fixed = false;
    int widths = 2;
};

// Every run's UTF-16 length covers the words exactly; a separate last run may cover only the
// closing return.
bool cover(const std::string &words, const std::vector<int> &lengths) {
    const char *cursor = words.c_str();
    for (std::size_t i = 0; i < lengths.size(); ++i) {
        int remaining = lengths[i];
        if (remaining <= 0) return false;
        while (*cursor && remaining > 0) {
            const int units = g_utf8_get_char(cursor) > 0xffff ? 2 : 1;
            if (remaining < units) return false;
            cursor = g_utf8_next_char(cursor);
            remaining -= units;
        }
        if (remaining && !(i + 1 == lengths.size() && remaining == 1 && !*cursor)) return false;
    }
    return !*cursor && !lengths.empty();
}

// PSD keeps manual pair values apart from the style runs. per[u] is the value for the gap
// after UTF-16 unit u (both units of a pair carry it); the runs are cut so each has one value.
bool cutAtPairs(Story &s, const std::vector<int> &per) {
    std::vector<Style> styles;
    std::vector<int> counts;
    std::size_t at = 0;
    const auto value = [&](std::size_t u) { return u < per.size() ? per[u] : 0; };
    for (std::size_t i = 0; i < s.styles.size(); ++i) {
        for (int left = s.counts[i]; left > 0;) {
            int n = 1;
            while (n < left && value(at + std::size_t(n)) == value(at)) ++n;
            Style st = s.styles[i];
            st.pair = value(at);
            styles.push_back(std::move(st));
            counts.push_back(n);
            at += std::size_t(n);
            left -= n;
            if (styles.size() > 4096) return false;
        }
    }
    s.styles = std::move(styles);
    s.counts = std::move(counts);
    return true;
}
bool pairValue(double v) { return std::isfinite(v) && std::fabs(v) <= 10000 && std::floor(v) == v; }

// The layer's own EngineData (text-frame.inc and the codec's run reader).
// onPath: type on a path, whose shape reads as a box at the path's bounds; it is one line.
bool readLocal(const EngineValue &root, const std::string &words, Story *out, bool onPath) {
    const EngineValue *engine = root.find("EngineDict"), *resources = root.find("ResourceDict");
    const EngineValue *children = member(member(member(engine, "Rendered"), "Shapes"), "Children");
    if (!children || children->kind != EngineValue::Array || children->items.size() != 1) return false;
    const EngineValue *shape = member(member(&children->items[0], "Cookie"), "Photoshop");
    const double kind = num(member(shape, "ShapeType"), -1);
    if (kind != 0 && kind != 1) return false;
    Story s;
    s.fixed = kind == 1 && !onPath;
    if (s.fixed) {
        const EngineValue *bounds = member(shape, "BoxBounds");
        if (!bounds || bounds->kind != EngineValue::Array || bounds->items.size() != 4) return false;
        double box[4];
        for (int i = 0; i < 4; ++i) box[i] = num(&bounds->items[std::size_t(i)], NAN);
        if (box[0] || box[1] || !(box[2] >= 1) || !(box[3] >= 1) || box[2] > 100000 || box[3] > 100000) return false;
        s.width = box[2];
        s.height = box[3];
    }
    const EngineValue *paragraphs = member(member(engine, "ParagraphRun"), "RunArray");
    if (!paragraphs || paragraphs->kind != EngineValue::Array || paragraphs->items.empty() || paragraphs->items.size() > 4096) return false;
    for (std::size_t i = 0; i < paragraphs->items.size(); ++i) {
        const EngineValue *p = member(member(&paragraphs->items[i], "ParagraphSheet"), "Properties");
        const double j = num(member(p, "Justification"), 0), in = num(member(p, "FirstLineIndent"), 0);
        if (!p || j < 0 || j > 3 || std::floor(j) != j || !std::isfinite(in) || std::fabs(in) > 8192 || num(member(p, "StartIndent"), 0) ||
            num(member(p, "EndIndent"), 0) || num(member(p, "SpaceBefore"), 0) || num(member(p, "SpaceAfter"), 0))
            return false;
        if (i && (j != s.justify || in != s.indent)) return false;
        s.justify = j;
        s.indent = in;
        double ratio = num(member(p, "AutoLeading"), 1.2);
        if (!std::isfinite(ratio) || ratio <= 0 || ratio > 100) ratio = NAN;
        s.ratios.push_back(ratio);
    }
    const EngineValue *styleRun = member(engine, "StyleRun");
    const EngineValue *runs = member(styleRun, "RunArray"), *lengths = member(styleRun, "RunLengthArray");
    const EngineValue *fontSet = member(resources, "FontSet");
    const EngineValue *normal = member(at(member(resources, "StyleSheetSet"), 0), "StyleSheetData");
    if (!runs || !lengths || runs->kind != EngineValue::Array || lengths->kind != EngineValue::Array ||
        runs->items.size() != lengths->items.size() || runs->items.empty() || runs->items.size() > 4096)
        return false;
    for (std::size_t i = 0; i < runs->items.size(); ++i) {
        Style st;
        if (!readStyle(member(member(&runs->items[i], "StyleSheet"), "StyleSheetData"), normal, fontSet, &st)) return false;
        s.styles.push_back(st);
        const double n = num(&lengths->items[i], -1);
        if (!(n >= 1) || n > 4e6 || std::floor(n) != n) return false;
        s.counts.push_back(int(n));
    }
    if (!cover(words, s.counts)) return false;
    // A run's /Kerning is the value for the gap before each of its characters: it goes to the
    // character on the other side of that gap, where the layout and the text table keep it.
    if (std::any_of(s.styles.begin(), s.styles.end(), [](const Style &st) { return st.before != 0; })) {
        std::vector<double> before;
        for (std::size_t i = 0; i < s.styles.size(); ++i) before.insert(before.end(), std::size_t(s.counts[i]), s.styles[i].before);
        std::vector<int> per(before.size(), 0);
        std::size_t unit = 0, last = 0, lastUnits = 0;
        for (const char *c = words.c_str(); *c && unit < before.size(); c = g_utf8_next_char(c)) {
            const std::size_t units = g_utf8_get_char(c) > 0xffff ? 2 : 1;
            if (before[unit] != 0) {
                // Nothing stands before the first character, and a break has no gap to widen.
                if (!lastUnits || !pairValue(before[unit])) return false;
                for (std::size_t k = 0; k < lastUnits; ++k) per[last + k] = int(before[unit]);
            }
            last = unit;
            lastUnits = units;
            unit += units;
        }
        if (!cutAtPairs(s, per)) return false;
    }
    s.widths = flag(member(engine, "UseFractionalGlyphWidths"), true) ? 2 : 1;
    *out = std::move(s);
    return true;
}

// A Txt2 style member: the run's own, else its base sheet's, else the document's defaults.
const EngineValue *styleMember(const EngineValue *style, const EngineValue *base, const EngineValue *defaults, const char *key) {
    if (const EngineValue *v = member(style, key)) return v;
    if (const EngineValue *v = member(base, key)) return v;
    return member(defaults, key);
}
struct TableStory {
    const EngineValue *resources, *engine, *editor, *body, *defaults, *sheets;
};
bool tableStory(const EngineValue &root, double index, TableStory *out) {
    TableStory t;
    t.resources = root.find("0");
    t.engine = root.find("1");
    const EngineValue *editors = member(t.engine, "1");
    if (!editors || editors->kind != EngineValue::Array || index < 0 || std::floor(index) != index || index >= double(editors->items.size()))
        return false;
    t.editor = &editors->items[std::size_t(index)];
    t.body = member(t.editor, "0");
    t.defaults = member(t.engine, "2");
    t.sheets = member(member(t.resources, "5"), "0");
    *out = t;
    return true;
}
const EngineValue *runSheet(const TableStory &t, const EngineValue *run, const EngineValue **base) {
    const EngineValue *sheet = member(member(run, "0"), "0");
    *base = nullptr;
    const double baseIndex = num(member(sheet, "5"), -1);
    if (t.sheets && t.sheets->kind == EngineValue::Array && baseIndex >= 0 && std::floor(baseIndex) == baseIndex &&
        baseIndex < double(t.sheets->items.size()))
        *base = member(member(&t.sheets->items[std::size_t(baseIndex)], "0"), "6");
    return member(sheet, "6");
}
// The story's runs use what only the table can say: Manual or Optical kerning, or an outline
// with a line (joins, miter limit, dashes) other than the original.
bool tableOnlySettings(const EngineValue &root, double index) {
    TableStory t;
    if (!tableStory(root, index, &t)) return false;
    const EngineValue *runs = member(member(t.body, "6"), "0");
    for (std::size_t i = 0; runs && runs->kind == EngineValue::Array && i < runs->items.size() && i < 4096; ++i) {
        const EngineValue *base = nullptr;
        const EngineValue *style = runSheet(t, &runs->items[i], &base);
        const double kerning = num(styleMember(style, base, t.defaults, "11"), 1);
        if (kerning == 0 || kerning == 2) return true;
        if (!flag(styleMember(style, base, t.defaults, "57"), false)) continue;
        const EngineValue *dashes = styleMember(style, base, t.defaults, "66");
        if (num(styleMember(style, base, t.defaults, "61"), 0) != 0 || num(styleMember(style, base, t.defaults, "62"), 0) != 0 ||
            num(styleMember(style, base, t.defaults, "64"), 4) != 4 || num(styleMember(style, base, t.defaults, "65"), 0) != 0 ||
            (dashes && (dashes->kind != EngineValue::Array || !dashes->items.empty())))
            return true;
    }
    return false;
}
// The glyph run PSD composed for a story (its rendered layout's /99 /G object), or null.
const EngineValue *glyphRun(const EngineValue *v, int depth) {
    if (!v || depth > 16) return nullptr;
    if (v->kind == EngineValue::Dict) {
        const EngineValue *type = v->find("99");
        if (type && ((type->kind == EngineValue::Name && type->name == "G") || (type->kind == EngineValue::String && type->text() == "G"))) return v;
        for (const auto &entry : v->dict)
            if (const EngineValue *found = glyphRun(&entry.second, depth + 1)) return found;
    } else if (v->kind == EngineValue::Array && v->items.size() <= 4096) {
        for (const EngineValue &item : v->items)
            if (const EngineValue *found = glyphRun(&item, depth + 1)) return found;
    }
    return nullptr;
}
// Optical kerning as PSD set it: the text table keeps the pens it composed (one before
// each character, then the line's end), so each pair's value is read from them and kept
// with the type. One composed line only; any other story, and any pair typed later, uses
// the model.
void captureOptical(const EngineValue &root, double index, const std::string &words, TextContent &t, double xres, double yres) {
    TableStory story;
    if (!tableStory(root, index, &story)) return;
    const EngineValue *run = member(glyphRun(member(story.editor, "1"), 0), "21");
    const EngineValue *pens = member(run, "4");
    if (!pens) pens = member(run, "1");
    const glong count = g_utf8_strlen(words.c_str(), -1);
    if (!pens || pens->kind != EngineValue::Array || count < 2 || count > (1 << 20) || pens->items.size() != std::size_t(count) + 2) return;
    std::vector<double> advances(static_cast<std::size_t>(count));
    for (std::size_t i = 0; i < advances.size(); ++i) advances[i] = num(&pens->items[i + 1], NAN) - num(&pens->items[i], NAN);
    withLayout(t, xres, yres, [&](void *layout, const TextMeasure &) {
        if (gchar *pairs = oma_text_optical_record(static_cast<PangoLayout *>(layout), advances.data(), int(count))) {
            t.opticalPairs = pairs;
            g_free(pairs);
        }
        return true;
    });
}
// The document's text table (text-global.inc): the editor TextIndex names, its runs, paragraphs
// and frame (through its own frame reference).
bool readGlobal(const EngineValue &root, double index, const std::string &words, Story *out, bool onPath) {
    TableStory t;
    if (!tableStory(root, index, &t)) return false;
    const EngineValue *fonts = member(member(t.resources, "1"), "0");
    const EngineValue *text = member(t.body, "0");
    if (!fonts || fonts->kind != EngineValue::Array || fonts->items.size() > 65536 || !text || text->kind != EngineValue::String ||
        text->text() != words + "\r")
        return false;
    const EngineValue *runs = member(member(t.body, "6"), "0");
    if (!runs || runs->kind != EngineValue::Array || runs->items.empty() || runs->items.size() > 4096) return false;
    Story s;
    for (const EngineValue &run : runs->items) {
        const EngineValue *base = nullptr;
        const EngineValue *style = runSheet(t, &run, &base);
        const auto n = [&](const char *key, double fallback) { return num(styleMember(style, base, t.defaults, key), fallback); };
        const auto b = [&](const char *key) { return flag(styleMember(style, base, t.defaults, key), false); };
        const double length = num(member(&run, "1"), -1), font = n("0", -1);
        if (!style || length < 1 || length > 2 * double(words.size()) + 1 || std::floor(length) != length || font < 0 ||
            std::floor(font) != font || font >= double(fonts->items.size()))
            return false;
        Style st;
        // The table's fill (56) and outline (57): its paint (54), width (63), whether it lies
        // over the fill (58), the cap, join, miter limit, phase and dash array.
        st.fill = flag(styleMember(style, base, t.defaults, "56"), true);
        st.stroke = flag(styleMember(style, base, t.defaults, "57"), false);
        if (st.stroke) {
            const EngineValue *line = member(styleMember(style, base, t.defaults, "54"), "0");
            const EngineValue *dashes = styleMember(style, base, t.defaults, "66");
            st.fillFirst = flag(styleMember(style, base, t.defaults, "58"), true);
            st.outline = n("63", 1);
            st.cap = choice(n("61", 0), 2);
            st.join = choice(n("62", 0), 2);
            st.miter = n("64", 4);
            st.dashOffset = n("65", 0);
            if (num(member(line, "0"), -1) != 1 || !rgbPaint(member(line, "1"), st.strokeColour) || !outlineWidth(st.outline) || st.cap < 0 ||
                st.join < 0 || !(st.miter >= 1 && st.miter <= 1000) || !(std::fabs(st.dashOffset) <= 100000) ||
                (dashes && (dashes->kind != EngineValue::Array || dashes->items.size() > OMA_TEXT_DASH_LIMIT)))
                return false;
            if (dashes && !dashes->items.empty()) {
                double period = 0;
                for (const auto &value : dashes->items) {
                    const double length = num(&value, -1);
                    if (!(length >= 0 && length <= 100000)) return false;
                    period += length;
                    st.dashes.push_back(length);
                }
                if (period < .1) return false;
            }
        }
        // Its capitals (12) and super- or subscript (13).
        st.caps = choice(n("12", 0), 2);
        st.script = choice(n("13", 0), 2);
        if (st.caps < 0 || st.script < 0) return false;
        const EngineValue *name = member(member(member(&fonts->items[std::size_t(font)], "0"), "0"), "0");
        st.font = name && name->kind == EngineValue::String ? name->text() : std::string();
        st.size = n("1", NAN);
        st.tracking = n("8", 0);
        st.baselineShift = n("9", 0);
        const EngineValue *autoLeading = styleMember(style, base, t.defaults, "4");
        st.explicitLeading = autoLeading && autoLeading->kind == EngineValue::Boolean && !autoLeading->flag;
        st.leading = n("5", NAN);
        st.hscale = n("6", 1);
        st.vscale = n("7", 1);
        st.kerning = int(n("11", -1));
        st.bold = b("2");
        st.italic = b("3");
        st.strike = n("15", 0) != 0;
        st.underline = n("16", 0) != 0;
        const EngineValue *paint = member(styleMember(style, base, t.defaults, "53"), "0");
        const EngineValue *colour = member(paint, "1");
        if (st.font.empty() || !std::isfinite(st.size) || st.size <= 0 || st.size > 100000 || !colour || colour->kind != EngineValue::Array ||
            colour->items.size() != 4 || num(member(paint, "0"), -1) != 1)
            return false;
        for (int c = 0; c < 3; ++c) st.colour[c] = num(&colour->items[std::size_t(c) + 1], NAN);
        s.styles.push_back(st);
        s.counts.push_back(int(length));
    }
    if (!cover(words, s.counts)) return false;
    // Manual pair values (the story's /8): runs of << /0 << /0 value >> /1 length >> over the
    // text, a value for the gap after each character it covers, none where its sheet is empty.
    if (const EngineValue *pairs = member(member(t.body, "8"), "0")) {
        if (pairs->kind != EngineValue::Array || pairs->items.size() > 65536) return false;
        std::vector<int> per;
        bool any = false;
        for (const EngineValue &run : pairs->items) {
            const double length = num(member(&run, "1"), -1);
            const EngineValue *set = member(member(&run, "0"), "0");
            const double v = set ? num(set, NAN) : 0;
            if (length < 1 || std::floor(length) != length || length + double(per.size()) > 2 * double(words.size()) + 1 || !pairValue(v)) return false;
            per.insert(per.end(), std::size_t(length), int(v));
            any |= v != 0;
        }
        if (any && !cutAtPairs(s, per)) return false;
    }
    const EngineValue *paragraphs = member(member(t.body, "5"), "0");
    const EngineValue *paragraphDefault = member(t.engine, "3");
    if (!paragraphs || paragraphs->kind != EngineValue::Array || paragraphs->items.empty() || paragraphs->items.size() > 4096) return false;
    for (std::size_t i = 0; i < paragraphs->items.size(); ++i) {
        const EngineValue *p = member(member(member(&paragraphs->items[i], "0"), "0"), "5");
        const auto pn = [&](const char *key, double fallback) { return num(styleMember(p, nullptr, paragraphDefault, key), fallback); };
        const double j = pn("0", 0), in = pn("1", 0);
        if (!p || j < 0 || j > 3 || std::floor(j) != j || !std::isfinite(in) || std::fabs(in) > 8192 || pn("2", 0) || pn("3", 0) ||
            pn("4", 0) || pn("5", 0) || (i && (j != s.justify || in != s.indent)))
            return false;
        s.justify = j;
        s.indent = in;
        double ratio = pn("7", 1.2);
        if (!std::isfinite(ratio) || ratio <= 0 || ratio > 100) ratio = NAN;
        s.ratios.push_back(ratio);
    }
    // The frame, through the editor's own reference: the two tables can be ordered apart.
    const EngineValue *refs = member(member(t.editor, "1"), "0");
    const EngineValue *frames = member(member(t.resources, "8"), "0");
    if (!refs || refs->kind != EngineValue::Array || refs->items.size() != 1 || !frames || frames->kind != EngineValue::Array) return false;
    const double frameIndex = num(member(&refs->items[0], "0"), -1);
    if (frameIndex < 0 || std::floor(frameIndex) != frameIndex || frameIndex >= double(frames->items.size())) return false;
    const EngineValue *frame = member(&frames->items[std::size_t(frameIndex)], "0");
    const double kind = num(member(member(frame, "2"), "0"), 0);
    if (onPath ? kind != 2 : kind != 0 && kind != 1) return false;
    s.fixed = kind == 1;
    if (s.fixed) {
        // Only the plain rectangle at the origin.
        const EngineValue *path = member(member(frame, "1"), "0");
        if (!path || path->kind != EngineValue::Array || path->items.size() != 32) return false;
        const double w = num(&path->items[4], NAN), h = num(&path->items[13], NAN);
        const double rectangle[32] = {0, 0, 0, 0, w, 0, w, 0, w, 0, w, 0, w, h, w, h, w, h, w, h, 0, h, 0, h, 0, h, 0, h, 0, 0, 0, 0};
        for (int i = 0; i < 32; ++i)
            if (num(&path->items[std::size_t(i)], NAN) != rectangle[i]) return false;
        if (!(w >= 1) || !(h >= 1) || w > 100000 || h > 100000) return false;
        s.width = w;
        s.height = h;
    }
    s.widths = flag(member(member(t.engine, "0"), "8"), false) ? 2 : 1;
    *out = std::move(s);
    return true;
}

}  // namespace

bool retainRetypedRuns(const std::vector<uint8_t> &tysh, const EngineValue &table, const TextContent &t,
                       const std::string &words, const std::string &font, std::string &engine, std::string &paragraph, std::string &style) {
    if (words.empty() || words.find_first_of("\r\n") != std::string::npos || words.find(kLineSeparator) != std::string::npos ||
        t.markup.empty() || t.path || t.warp || t.vertical ||
        !t.language.empty() || t.lineSpacing || t.letterSpacing || tysh.size() <= 56 || tysh.size() > 64u * 1024 * 1024) return false;
    const auto desc = psd::parseDescriptor(tysh.data() + 56, tysh.size() - 56);
    if (!desc || desc->find("TxPT") || desc->enumValue("Ornt") != "Hrzn" || desc->enumValue("AntA") != (t.antialias ? "AnSm" : "Anno"))
        return false;
    std::string old = desc->text("Txt ");
    while (!old.empty() && old.back() == '\0') old.pop_back();
    if (old.empty() || old == words || old.find_first_of("\r\n\x03") != std::string::npos || old.find('\0') != std::string::npos) return false;
    const auto *data = desc->find("EngineData");
    auto local = data ? psd::parseEngineData(data->raw.data(), data->raw.size()) : nullptr;
    const double index = desc->number("TextIndex", -1);
    TableStory entry;
    Story source, global;
    if (!local || !readLocal(*local, old, &source, false) || !readGlobal(table, index, old, &global, false) ||
        !tableStory(table, index, &entry) || tableOnlySettings(table, index) || source.styles.size() != 1 || global.styles.size() != 1 ||
        source.ratios.size() != 1 || global.ratios.size() != 1) return false;
    const Style &s = source.styles.front();
    if (font != s.font || global.styles[0].font != s.font || global.styles[0].size != s.size || t.font != faceFor(s.font).name ||
        t.size != s.size || !std::equal(s.colour, s.colour + 3, t.colour) || t.justify != source.justify || t.indent != source.indent ||
        t.glyphWidths != source.widths) return false;

    // Compare in the editor's representation, including attributes it administers through
    // Pango (leading, scale, tracking, decorations). Both markups now cover the same UTF-8 bytes.
    const auto newText = EngineValue::fromText(words + "\r");
    const int count = int(newText.bytes.size() / 2 - 1);
    std::string markup;
    if (!runsMarkup(words, source.styles, {count}, source.ratios, &markup)) return false;
    PangoAttrList *a = nullptr, *b = nullptr;
    const bool same = pango_parse_markup(markup.c_str(), -1, 0, &a, nullptr, nullptr, nullptr) &&
                      pango_parse_markup(t.markup.c_str(), -1, 0, &b, nullptr, nullptr, nullptr) && pango_attr_list_equal(a, b);
    if (a) pango_attr_list_unref(a);
    if (b) pango_attr_list_unref(b);
    if (!same) return false;

    auto *dict = local->find("EngineDict");
    auto *editor = dict ? dict->find("Editor") : nullptr;
    auto *text = editor ? editor->find("Text") : nullptr;
    const auto oldText = EngineValue::fromText(old + "\r");
    const int oldCount = int(oldText.bytes.size() / 2 - 1);
    if (!text || text->kind != EngineValue::String || text->bytes != oldText.bytes) return false;
    *text = newText;
    std::string kept[2];
    for (int i = 0; i < 2; ++i) {
        auto *run = dict->find(i ? "StyleRun" : "ParagraphRun");
        auto *lengths = run ? run->find("RunLengthArray") : nullptr;
        const auto *list = member(member(entry.body, i ? "6" : "5"), "0");
        if (!lengths || lengths->kind != EngineValue::Array || lengths->items.size() != 1 || lengths->items[0].kind != EngineValue::Number ||
            lengths->items[0].number != oldCount || !list || list->kind != EngineValue::Array || list->items.size() != 1 ||
            list->items[0].num("1", -1) != oldCount) return false;
        auto globalRun = list->items[0];
        lengths->items[0] = *globalRun.find("1") = EngineValue::fromNumber(count, true);
        kept[i] = psd::writeEngineData(globalRun);
    }
    // Keep source-only style keys and font indices in their own resource tables. Layout and
    // glyphs belong to the replacement text; never carry either rendered cache across this edit.
    const auto fresh = psd::parseEngineData(reinterpret_cast<const uint8_t *>(engine.data()), engine.size());
    const auto *rendered = member(member(fresh.get(), "EngineDict"), "Rendered");
    auto *oldRendered = dict->find("Rendered");
    if (!rendered || !oldRendered) return false;
    *oldRendered = *rendered;
    engine = psd::writeEngineData(*local);
    paragraph = std::move(kept[0]);
    style = std::move(kept[1]);
    return true;
}

// Why a type layer stays as pixels, for OMA_PSD_TEXT_TRACE.
static bool declined(int reason) {
    if (std::getenv("OMA_PSD_TEXT_TRACE")) std::fprintf(stderr, "psdtext: type kept as pixels (reason %d)\n", reason);
    return false;
}

bool importType(const uint8_t *tysh, std::size_t size, const uint8_t *txt2, std::size_t txt2Size, double xres, double yres,
                const Surface &pixels, int x, int y, ImportedType *out) {
    if (!tysh || size < 56 || size > 64u * 1024 * 1024 || tysh[0] || tysh[1] != 1 || tysh[50] || tysh[51] != 50 || !out ||
        !(xres > 0) || xres != yres)
        return declined(1);
    double m[6];
    for (int i = 0; i < 6; ++i) m[i] = readDouble(tysh + 2 + 8 * i);
    // Transformed type is laid out through its matrix about its anchor.
    const bool affine = m[0] != 1 || m[1] != 0 || m[2] != 0 || m[3] != 1;
    const cairo_matrix_t check = {m[0], m[1], m[2], m[3], 0, 0};
    if ((affine && !oma_text_affine_matrix(&check)) || !std::isfinite(m[4]) || !std::isfinite(m[5]) || std::fabs(m[4]) > 1000000 ||
        std::fabs(m[5]) > 1000000)
        return declined(2);
    const auto desc = psd::parseDescriptor(tysh + 56, size - 56);
    if (!desc) return declined(3);
    // Warp follows the text descriptor: only "no warp" is laid out here.
    const std::size_t textSize = psd::writeDescriptor(*desc).size();
    if (56 + textSize + 6 > size) return declined(4);
    const auto warp = psd::parseDescriptor(tysh + 56 + textSize + 6, size - 56 - textSize - 6);
    if (!warp) return declined(5);
    // Warp Text: laid out unwarped, then warped over the reference editor’s bounds (omatextwarp.c).
    std::shared_ptr<TextWarp> warped;
    if (warp->enumValue("warpStyle") != "warpNone" && !warp->enumValue("warpStyle").empty()) {
        OmaTextWarp w;
        if (!oma_text_warp_from_record(tysh, size, &w)) return declined(5);
        warped = std::make_shared<TextWarp>();
        warped->style = w.style;
        warped->bend = w.bend;
        warped->hdist = w.hdist;
        warped->vdist = w.vdist;
        warped->vertical = w.vertical;
        std::copy(w.bounds, w.bounds + 4, warped->bounds);
    }
    const bool onPath = desc->find("TxPT") || desc->find("TxPR");
    const bool vertical = desc->enumValue("Ornt") == "Vrtc";
    // The words: the type's text, without its terminator.
    std::string content = desc->text("Txt ");
    while (!content.empty() && content.back() == '\0') content.pop_back();
    if (!g_utf8_validate(content.c_str(), -1, nullptr)) return declined(7);
    // Its runs, paragraphs and frame: from the layer's own EngineData, or from the document's
    // text table when the layer has none (recent saves), when its runs do not cover the words
    // (overflowing paragraphs), or when the table's runs use a kerning mode or an outline's line EngineData cannot say.
    const psd::DescriptorValue *engineData = desc->find("EngineData");
    const double textIndex = desc->number("TextIndex", -1);
    const auto table = txt2 && txt2Size ? psd::parseEngineData(txt2, txt2Size) : nullptr;
    Story story;
    bool read = false;
    const auto local = engineData && !engineData->raw.empty() ? psd::parseEngineData(engineData->raw.data(), engineData->raw.size()) : nullptr;
    if (local && !(table && tableOnlySettings(*table, textIndex))) read = readLocal(*local, content, &story, onPath);
    if (!read && !(table && readGlobal(*table, textIndex, content, &story, onPath))) return declined(8);
    // Type on a path is laid out as one line: a soft return has no second line to start.
    if (onPath && content.find('\x03') != std::string::npos) return declined(10);
    // Type on a path: its path is the story's frame in the text table. Its EngineData shape reads
    // as an empty box (the path's bounds); it is laid out as one line along the path.
    std::shared_ptr<TextPath> path;
    if (onPath) {
        OmaTextPath p;
        if (textIndex < 0 || !oma_text_path_read(reinterpret_cast<const char *>(txt2), txt2Size, unsigned(textIndex), &p)) return declined(6);
        path = std::make_shared<TextPath>();
        path->points.assign(p.points, p.points + p.nsegs * 8);
        path->closed = p.closed;
        path->t0 = p.t0;
        path->t1 = p.t1;
        path->flip = p.flip;
        path->align = p.align;
        path->vertical = p.vertical;
        path->effect = p.effect;
        g_free(p.points);
    }
    // The layer's own record gives vertical type's scales along and across the line, the other way
    // round from the glyph's width and height (which the text table has).
    if (read && (vertical || (path && path->vertical)))
        for (Style &s : story.styles) std::swap(s.hscale, s.vscale);
    const bool fixed = story.fixed;
    const std::vector<Style> &styles = story.styles;
    const std::vector<int> &counts = story.counts;
    const std::vector<double> &ratios = story.ratios;
    // The words: the type's text with paragraph returns as line breaks and soft returns as line
    // separators.
    std::string words;
    words.reserve(content.size());
    for (const char c : content) {
        if (c == '\x03') words += kLineSeparator;
        else words += c == '\r' ? '\n' : c;
    }
    ImportedType result;
    TextContent &t = result.text;
    if (!runsMarkup(words, styles, counts, ratios, &t.markup)) return declined(20);
    t.text = words;
    const Font &face = faceFor(styles[0].font);
    t.font = face.name;
    t.size = styles[0].size;
    std::copy(styles[0].colour, styles[0].colour + 3, t.colour);
    t.justify = int(story.justify);
    t.indent = story.indent;
    t.boxFixed = fixed;
    t.boxWidth = fixed ? story.width : 0;
    t.boxHeight = fixed ? story.height : 0;
    t.antialias = desc->enumValue("AntA") != "Anno";
    t.layoutVersion = 1;
    t.compositionVersion = 1;
    t.glyphWidths = story.widths;
    if (local && !table && !recordProportions(*local, t.proportions)) return declined(9);
    // Document keys 3 to 7 supply superscript, subscript and small-cap proportions for
    // every story, overriding per-layer values.
    if (table)
        if (const EngineValue *document = member(member(table.get(), "1"), "0"))
            for (int i = 0; i < 5; ++i) {
                const char key[2] = {char('3' + i), 0};
                const double v = num(document->find(key), t.proportions[i]);
                if (std::isfinite(v) && v >= 0 && v <= 100) t.proportions[i] = v;
            }
    t.sourceRecord = true;
    t.vertical = vertical && !path;
    t.path = path;
    if (fixed) {
        // A paragraph needs its first baseline from the document's text table.
        double baseline = -2;
        if (textIndex < 0 || !firstBaseline(txt2, txt2Size, std::size_t(textIndex), &baseline)) return declined(21);
        t.firstBaseline = baseline;
    }
    char origin[160];
    if (affine) {
        // the reference editor’s xx, xy, yx, yy: x' = xx x + yx y, y' = xy x + yy y.
        t.transform[0] = m[0];
        t.transform[1] = m[2];
        t.transform[2] = m[1];
        t.transform[3] = m[3];
        std::snprintf(origin, sizeof origin, "affine2:%.17g,%.17g,0,0", m[4], m[5]);
        t.frameOrigin = origin;
    } else if (fixed && (std::floor(m[4]) != m[4] || std::floor(m[5]) != m[5])) {
        t.setFramePosition(m[4], m[5], 0, 0);
    } else if (!fixed) {
        // The anchor's fraction decides the layout's phase before it is measured.
        std::snprintf(origin, sizeof origin, "point2:%.17g,%.17g,0,0", m[4], m[5]);
        t.frameOrigin = origin;
    }
    if (warped) {
        t.warp = warped;
        // This engine's box for the words as PSD left them: an edit moves the warp's
        // bounds by however far that box moves.
        if (!seedWarpReference(t, xres, yres)) return declined(25);
    }
    if (table && !fixed && !path && !warped && !vertical &&
        std::any_of(styles.begin(), styles.end(), [](const Style &s) { return s.kerning == 2 && !s.pair; }))
        captureOptical(*table, textIndex, content, t, xres, yres);
    TextMeasure measure;
    std::string error;
    if (!measureText(t, xres, yres, &measure, &error) || measure.width < 1 || measure.height < 1) return declined(22);
    const double originX = m[4] - measure.x - measure.anchorX - measure.phaseX;
    const double originY = m[5] - measure.y - measure.baseline - measure.phaseY;
    int rx = int(std::lround(originX)), ry = int(std::lround(originY));
    if (std::fabs(originX - rx) > .00001 || std::fabs(originY - ry) > .00001) return declined(23);
    // the reference editor’s pixels inside that raster: cache margins where its ink reaches past it.
    const int oldW = pixels.width(), oldH = pixels.height();
    bool empty = oldW == 0 || oldH == 0;
    if (oldW == 1 && oldH == 1) empty = pixels.pixel(0, 0)[3] == 0;
    int width = measure.width, height = measure.height, lx = measure.x, ly = measure.y;
    int dx = x - rx, dy = y - ry;
    if (!empty) {
        const long long left = std::max(0, -dx), top = std::max(0, -dy);
        const long long right = std::max(0, dx + oldW - width), bottom = std::max(0, dy + oldH - height);
        const long long paddedW = width + left + right, paddedH = height + top + bottom;
        if (paddedW > 100000 || paddedH > 100000 || paddedW * paddedH > 64ll * 1024 * 1024) return declined(24);
        if (left || top || right || bottom) {
            t.framePadding = std::to_string(left) + "," + std::to_string(top) + "," + std::to_string(right) + "," + std::to_string(bottom);
            rx -= int(left);
            ry -= int(top);
            dx += int(left);
            dy += int(top);
            width = int(paddedW);
            height = int(paddedH);
            lx += int(left);
            ly += int(top);
        }
        width = std::max(width, dx + oldW);
        height = std::max(height, dy + oldH);
    }
    if (affine) std::snprintf(origin, sizeof origin, "affine2:%.17g,%.17g,%d,%d", m[4], m[5], rx, ry);
    else if (fixed) std::snprintf(origin, sizeof origin, "%d,%d", lx, ly);
    else std::snprintf(origin, sizeof origin, "point2:%.17g,%.17g,%d,%d", m[4], m[5], rx, ry);
    if (t.positionedFrame()) t.setFramePosition(m[4], m[5], rx, ry);
    else t.frameOrigin = origin;
    result.pixels = Surface(width, height);
    if (!empty) {
        std::vector<float> row(std::size_t(oldW) * 4);
        for (int r = 0; r < oldH; ++r) {
            pixels.read({0, r, oldW, 1}, row.data());
            result.pixels.write({dx, dy + r, oldW, 1}, row.data());
        }
    }
    result.x = rx;
    result.y = ry;
    *out = std::move(result);
    return true;
}

}  // namespace oma::core::textlayer
