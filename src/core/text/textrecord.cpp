// A text layer's private PSD record. See textrecord.h.
#include "textrecord.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <vector>

#include <glib.h>
#include <pango/pango.h>

#include "../sha256.h"
#include "fonts.h"

namespace oma::core::textlayer {
namespace {

std::string escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out;
}
std::string unescape(const std::string &s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) { out += s[i]; continue; }
        const char c = s[++i];
        out += c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c;
    }
    return out;
}
std::string number(double v) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.17g", v);
    return buffer;
}

// The Pango families the markup's runs name (font and font_desc attributes).
void runFamilies(const std::string &markup, std::set<std::string> &out) {
    PangoAttrList *attrs = nullptr;
    if (markup.empty() || !pango_parse_markup(markup.c_str(), -1, 0, &attrs, nullptr, nullptr, nullptr) || !attrs) return;
    PangoAttrIterator *it = pango_attr_list_get_iterator(attrs);
    do {
        if (PangoAttribute *a = pango_attr_iterator_get(it, PANGO_ATTR_FONT_DESC))
            if (const char *family = pango_font_description_get_family(reinterpret_cast<PangoAttrFontDesc *>(a)->desc)) out.insert(family);
    } while (pango_attr_iterator_next(it));
    pango_attr_iterator_destroy(it);
    pango_attr_list_unref(attrs);
}

// Replaces whole family names in font descriptions: family attributes and font_desc values.
struct Rename {
    std::string out;
    const std::map<std::string, std::string> *families;
};
void renameStart(GMarkupParseContext *, const gchar *element, const gchar **names, const gchar **values, gpointer data, GError **) {
    auto *r = static_cast<Rename *>(data);
    r->out += std::string("<") + element;
    for (int i = 0; names[i]; ++i) {
        std::string value = values[i];
        if (!std::strcmp(names[i], "font") || !std::strcmp(names[i], "font_desc") || !std::strcmp(names[i], "face") ||
            !std::strcmp(names[i], "font_family")) {
            PangoFontDescription *desc = pango_font_description_from_string(value.c_str());
            const char *family = pango_font_description_get_family(desc);
            const auto found = family ? r->families->find(family) : r->families->end();
            if (found != r->families->end()) {
                if (!std::strcmp(names[i], "face") || !std::strcmp(names[i], "font_family")) {
                    value = found->second;
                } else {
                    pango_font_description_set_family(desc, found->second.c_str());
                    gchar *s = pango_font_description_to_string(desc);
                    value = s;
                    g_free(s);
                }
            }
            pango_font_description_free(desc);
        }
        gchar *e = g_markup_escape_text(value.c_str(), -1);
        r->out += std::string(" ") + names[i] + "=\"" + e + "\"";
        g_free(e);
    }
    r->out += '>';
}
void renameEnd(GMarkupParseContext *, const gchar *element, gpointer data, GError **) {
    static_cast<Rename *>(data)->out += std::string("</") + element + ">";
}
void renameText(GMarkupParseContext *, const gchar *text, gsize length, gpointer data, GError **) {
    gchar *e = g_markup_escape_text(text, gssize(length));
    static_cast<Rename *>(data)->out += e;
    g_free(e);
}
bool renameFamilies(const std::string &markup, const std::map<std::string, std::string> &families, std::string *out) {
    Rename r{{}, &families};
    GMarkupParser parser = {renameStart, renameEnd, renameText, nullptr, nullptr};
    GMarkupParseContext *context = g_markup_parse_context_new(&parser, GMarkupParseFlags(0), &r, nullptr);
    const bool ok = g_markup_parse_context_parse(context, markup.c_str(), -1, nullptr) &&
                    g_markup_parse_context_end_parse(context, nullptr);
    g_markup_parse_context_free(context);
    if (ok) *out = std::move(r.out);
    return ok;
}

}  // namespace

std::string encodeText(const TextContent &t) {
    std::string out = "omtext=1\n";
    const auto put = [&](const char *key, const std::string &value) { out += std::string(key) + "=" + escape(value) + "\n"; };
    put("text", t.text);
    if (!t.styleLink.empty()) put("styleLink", t.styleLink);
    put("markup", t.markup);
    put("font", t.font);
    put("size", number(t.size));
    put("colour", number(t.colour[0]) + "," + number(t.colour[1]) + "," + number(t.colour[2]));
    put("justify", std::to_string(t.justify));
    put("indent", number(t.indent));
    put("lineSpacing", number(t.lineSpacing));
    put("letterSpacing", number(t.letterSpacing));
    put("box", t.boxFixed ? number(t.boxWidth) + "," + number(t.boxHeight) : std::string());
    put("antialias", t.antialias ? "1" : "0");
    put("language", t.language);
    put("layoutVersion", std::to_string(t.layoutVersion));
    put("compositionVersion", std::to_string(t.compositionVersion));
    put("frameOrigin", t.frameOrigin);
    if (t.affine())
        put("transform", number(t.transform[0]) + "," + number(t.transform[1]) + "," + number(t.transform[2]) + "," + number(t.transform[3]));
    put("framePadding", t.framePadding);
    if (t.vertical) put("vertical", "1");
    if (t.path) {
        const TextPath &p = *t.path;
        std::string v = std::string(p.closed ? "1" : "0") + "," + number(p.t0) + "," + number(p.t1) + "," + (p.flip ? "1" : "0") + "," +
                        std::to_string(p.align) + "," + (p.vertical ? "1" : "0") + "," + std::to_string(p.effect);
        for (double d : p.points) v += "," + number(d);
        put("path", v);
    }
    if (t.warp) {
        const TextWarp &w = *t.warp;
        std::string v = std::to_string(w.style) + "," + number(w.bend) + "," + number(w.hdist) + "," + number(w.vdist) + "," + (w.vertical ? "1" : "0");
        for (double b : w.bounds) v += "," + number(b);
        v += w.hasReference ? ",1" : ",0";
        for (double b : w.reference) v += "," + number(b);
        put("warp", v);
    }
    put("opticalPairs", t.opticalPairs);
    put("firstBaseline", number(t.firstBaseline));
    put("glyphWidths", std::to_string(t.glyphWidths));
    // Only where they are not the original, so other type writes the record it always has.
    if (!t.usualProportions())
        put("proportions", number(t.proportions[0]) + "," + number(t.proportions[1]) + "," + number(t.proportions[2]) + "," +
                               number(t.proportions[3]) + "," + number(t.proportions[4]));
    // Every face it uses: the layer's (by name) and the runs' (by Pango family).
    std::set<std::string> families;
    runFamilies(t.markup, families);
    std::vector<const Font *> used;
    if (const Font *f = findFont(t.font)) used.push_back(f);
    for (const std::string &family : families)
        if (const Font *f = findFont(family)) used.push_back(f);
    for (const Font *f : used)
        put("face", f->lookup + "\t" + f->name + "\t" + f->psname + "\t" + f->fullname + "\t" + f->family + "\t" + f->style +
                        "\t" + (f->missing ? "1" : "0") + "\t" + (f->internal ? "1" : "0"));
    return out;
}

bool decodeText(const std::string &record, TextContent *out) {
    if (!out || record.rfind("omtext=1\n", 0) != 0 || record.size() > 64u * 1024 * 1024) return false;
    TextContent t;
    std::map<std::string, std::string> families;   // a recorded lookup -> this session's
    std::map<std::string, std::string> names;      // a recorded name -> this session's
    std::size_t start = 0;
    while (start < record.size()) {
        std::size_t end = record.find('\n', start);
        if (end == std::string::npos) end = record.size();
        const std::string line = record.substr(start, end - start);
        start = end + 1;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = unescape(line.substr(eq + 1));
        const auto real = [&](double *v) { char *e = nullptr; *v = std::strtod(value.c_str(), &e); return e && !*e && std::isfinite(*v); };
        double v = 0;
        if (key == "text") t.text = value;
        else if (key == "styleLink" && value.size() <= 256 && g_utf8_validate(value.data(), value.size(), nullptr) &&
                 std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; })) t.styleLink = value;
        else if (key == "markup") t.markup = value;
        else if (key == "font") t.font = value;
        else if (key == "size") { if (!real(&v) || v <= 0) return false; t.size = v; }
        else if (key == "colour") {
            if (std::sscanf(value.c_str(), "%lf,%lf,%lf", &t.colour[0], &t.colour[1], &t.colour[2]) != 3) return false;
        }
        else if (key == "justify") t.justify = std::clamp(std::atoi(value.c_str()), 0, 3);
        else if (key == "indent") { if (real(&v)) t.indent = v; }
        else if (key == "lineSpacing") { if (real(&v)) t.lineSpacing = v; }
        else if (key == "letterSpacing") { if (real(&v)) t.letterSpacing = v; }
        else if (key == "box") {
            t.boxFixed = !value.empty() && std::sscanf(value.c_str(), "%lf,%lf", &t.boxWidth, &t.boxHeight) == 2 && t.boxWidth >= 1 && t.boxHeight >= 1;
        }
        else if (key == "antialias") t.antialias = value != "0";
        else if (key == "language") t.language = value;
        else if (key == "layoutVersion") t.layoutVersion = std::atoi(value.c_str()) == 1 ? 1 : 0;
        else if (key == "compositionVersion") t.compositionVersion = std::atoi(value.c_str()) == 1 ? 1 : 0;
        else if (key == "frameOrigin") t.frameOrigin = value;
        else if (key == "transform") {
            double m[4];
            if (std::sscanf(value.c_str(), "%lf,%lf,%lf,%lf", &m[0], &m[1], &m[2], &m[3]) == 4)
                for (int i = 0; i < 4; ++i) t.transform[i] = std::isfinite(m[i]) ? m[i] : t.transform[i];
        }
        else if (key == "framePadding") t.framePadding = value;
        else if (key == "vertical") t.vertical = value == "1";
        else if (key == "path") {
            TextPath p;
            std::vector<double> numbers;
            const char *cursor = value.c_str();
            while (*cursor && numbers.size() <= 8u * 100000 + 7) {
                char *end = nullptr;
                const double d = g_ascii_strtod(cursor, &end);
                if (end == cursor || !std::isfinite(d)) break;
                numbers.push_back(d);
                cursor = *end == ',' ? end + 1 : end;
                if (!*end) break;
            }
            if (numbers.size() >= 7 + 8 && (numbers.size() - 7) % 8 == 0) {
                p.closed = numbers[0] != 0;
                p.t0 = numbers[1];
                p.t1 = numbers[2];
                p.flip = numbers[3] != 0;
                p.align = int(numbers[4]);
                p.vertical = numbers[5] != 0;
                p.effect = int(numbers[6]);
                p.points.assign(numbers.begin() + 7, numbers.end());
                t.path = std::make_shared<TextPath>(std::move(p));
            }
        }
        else if (key == "warp") {
            TextWarp w;
            int vertical = 0, reference = 0;
            if (std::sscanf(value.c_str(), "%d,%lf,%lf,%lf,%d,%lf,%lf,%lf,%lf,%d,%lf,%lf,%lf,%lf", &w.style, &w.bend, &w.hdist, &w.vdist, &vertical,
                            &w.bounds[0], &w.bounds[1], &w.bounds[2], &w.bounds[3], &reference, &w.reference[0], &w.reference[1],
                            &w.reference[2], &w.reference[3]) == 14 &&
                w.style > 0) {
                w.vertical = vertical != 0;
                w.hasReference = reference != 0;
                t.warp = std::make_shared<TextWarp>(w);
            }
        }
        else if (key == "opticalPairs") t.opticalPairs = value;
        else if (key == "firstBaseline") { if (real(&v)) t.firstBaseline = v; }
        else if (key == "glyphWidths") t.glyphWidths = std::clamp(std::atoi(value.c_str()), 0, 2);
        else if (key == "proportions") {
            double p[5];
            if (std::sscanf(value.c_str(), "%lf,%lf,%lf,%lf,%lf", &p[0], &p[1], &p[2], &p[3], &p[4]) == 5 &&
                std::all_of(p, p + 5, [](double v) { return std::isfinite(v) && v >= 0 && v <= 100; }))
                std::copy(p, p + 5, t.proportions);
        }
        else if (key == "face") {
            std::vector<std::string> f;
            std::size_t a = 0;
            for (;;) {
                const std::size_t b = value.find('\t', a);
                f.push_back(value.substr(a, b == std::string::npos ? std::string::npos : b - a));
                if (b == std::string::npos) break;
                a = b + 1;
            }
            if (f.size() < 8) continue;
            const std::string &lookup = f[0], &name = f[1], &psname = f[2], &fullname = f[3], &family = f[4], &style = f[5];
            const bool internal = f[7] == "1";
            // The same face here (its alias is stable), else one with its PostScript name, else
            // the face as missing.
            const Font *here = findFont(lookup);
            if (!here && internal) here = findFont(name);
            // A PSD names faces by PostScript name: a missing one is known by it, as on import.
            if (!here && !psname.empty()) here = &fontForPostScript(psname);
            if (!here) here = &missingFont(fullname, family, style, psname);
            families[lookup] = here->lookup;
            names[name] = here->name;
        }
    }
    if (const auto n = names.find(t.font); n != names.end()) t.font = n->second;
    if (!t.markup.empty()) {
        bool rename = false;
        for (const auto &[from, to] : families) rename |= from != to;
        std::string renamed;
        if (rename && renameFamilies(t.markup, families, &renamed)) t.markup = std::move(renamed);
    }
    *out = std::move(t);
    return true;
}

std::string channelsDigest(const std::vector<StoredChannel> &channels) {
    std::string all;
    for (const StoredChannel &c : channels) {
        if (c.id < -1 || c.id > 2) continue;
        all += char(c.id & 0xff);
        all.append(reinterpret_cast<const char *>(c.data), c.size);
    }
    return sha256Hex(all.data(), all.size());
}

}  // namespace oma::core::textlayer
