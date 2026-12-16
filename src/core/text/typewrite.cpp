// PSD text layer reader and writer. See typewrite.h, the PSD specification and ag-psd's
// documented EngineData schema.
#include "typewrite.h"
#include "../document.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_SFNT_NAMES_H
#include <glib.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-font.h>

#include "fonts.h"
#include "texttable.h"
#include "typeimport.h"
#include "../psd/enginedata.h"

extern "C" {
#include "omatextraster.h"
#include "omatextwarp.h"
#include "text-warp.h"
#include "vertical-type.h"
#include "path-type.h"
}

namespace oma::core::textlayer {
namespace {

// Complete defaults: incomplete character or paragraph defaults can make PSD loop while
// opening a file. They describe ordinary horizontal text; each run's writer overrides what it uses.
const char kCharacterDefaults[] =
    "/10 0.0 /12 0 /13 0 /14 0 /17 0.0 /19 false /20 false /21 false "
    "/22 false /23 false /24 false /25 false /26 false /27 false /28 false "
    "/29 false /30 0 /31 false /32 false /33 false /34 false /35 2 /36 0.0 "
    "/37 2 /38 0 /39 0 /40 false /41 2 /42 0 /43 << /0 0.5 >> /44 2 /45 2 "
    "/46 7 /47 0 /48 0 /49 -1.0 /50 -1.0 /51 0 /52 false "
    "/54 << /99 /SimplePaint /0 << /0 1 /1 [ 1.0 0.0 0.0 0.0 ] >> >> "
    "/55 << /99 /SimpleBlender >> /58 true /59 false /60 false /61 0 /62 0 "
    "/63 1.0 /64 4.0 /65 0.0 /66 [ ] /67 [ ] /68 0 /69 0 /70 0 /71 4 "
    "/72 0.0 /73 0.0 /74 false /75 false /76 false /77 true /78 true "
    "/79 << /99 /SimplePaint /0 << /0 1 /1 [ 1.0 1.0 1.0 0.0 ] >> >> "
    "/80 false /81 0 /82 3.0 /83 3.0 /84 false /85 0 "
    "/86 << /99 /SimpleCustomFeature >> /87 100.0 /88 true /91 3 /92 0.0 "
    "/95 << /0 0.0 /1 0 >> /96 true ";
const char kParagraphDefaults[] =
    "/6 1 /10 6 /11 2 /12 2 /13 0 /14 36.0 /15 true /16 0.5 /20 6 /22 0 "
    "/23 true /24 0 /25 0 /27 /nil /26 false /28 /nil /29 false /30 << >> "
    "/31 36.0 /32 << >> /33 0 /34 7 /35 1 /36 /nil /37 0 /38 false /39 0 "
    "/40 2 /41 0 /47 false /48 /nil ";
const char *const kAntialias[] = {"Anno", "AnCr", "AnSt", "AnSm", "antiAliasSharp"};

// EngineData reals keep a decimal point and no exponent: The reference reader uses /FontSize 26 as 16.16.
// Ten places keep every 1/1024-pixel Pango size exact through a save and reopen.
void number(std::string &s, double v) {
    char buffer[384];
    g_ascii_formatd(buffer, sizeof buffer, "%.10f", v);
    char *end = buffer + std::strlen(buffer) - 1;
    while (end > buffer && *end == '0' && end[-1] != '.') *end-- = 0;
    s += buffer;
}
// The line separator is this engine's soft return (typeimport.cpp); the reference editor’s is U+0003. One
// UTF-16 unit each, so every run length already counted stays right.
void softReturns(gunichar2 *u, glong n) {
    for (glong i = 0; u && i < n; ++i)
        if (u[i] == 0x2028) u[i] = 3;
}
// A string literal: UTF-16 with its byte-order mark, parentheses and backslashes escaped.
void literal(std::string &s, const std::string &utf8) {
    glong n = 0;
    gunichar2 *u = g_utf8_to_utf16(utf8.c_str(), -1, nullptr, &n, nullptr);
    softReturns(u, n);
    s += "(\xfe\xff";
    for (glong i = 0; u && i < n; ++i)
        for (int shift = 8; shift >= 0; shift -= 8) {
            const char c = char((u[i] >> shift) & 255);
            if (c == '(' || c == ')' || c == '\\') s += '\\';
            s += c;
        }
    s += ')';
    g_free(u);
}
int units(const char *s, int bytes) {
    int count = 0;
    for (const char *p = s; p < s + bytes; p = g_utf8_next_char(p)) count += g_utf8_get_char(p) > 0xffff ? 2 : 1;
    return count;
}

// Runs a GString helper over s.
bool withGString(std::string &s, const std::function<bool(GString *)> &edit) {
    GString *g = g_string_new_len(s.data(), gssize(s.size()));
    const bool ok = edit(g);
    if (ok) s.assign(g->str, g->len);
    g_string_free(g, TRUE);
    return ok;
}

// Descriptor bytes.
void put16(std::vector<uint8_t> &b, unsigned v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
void put32(std::vector<uint8_t> &b, uint32_t v) { for (int s = 24; s >= 0; s -= 8) b.push_back(uint8_t(v >> s)); }
void putDouble(std::vector<uint8_t> &b, double v) {
    uint64_t bits;
    std::memcpy(&bits, &v, 8);
    for (int s = 56; s >= 0; s -= 8) b.push_back(uint8_t(bits >> s));
}
void putFloat(std::vector<uint8_t> &b, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    put32(b, bits);
}
void putString(std::vector<uint8_t> &b, const std::string &utf8) {
    glong n = 0;
    gunichar2 *u = g_utf8_to_utf16(utf8.c_str(), -1, nullptr, &n, nullptr);
    softReturns(u, n);
    put32(b, uint32_t(n + 1));
    for (glong i = 0; i < n; ++i) put16(b, u[i]);
    put16(b, 0);
    g_free(u);
}
void putId(std::vector<uint8_t> &b, const char *id) {
    const std::size_t n = std::strlen(id);
    const bool stringId = !std::strcmp(id, "warp");
    put32(b, n == 4 && !stringId ? 0 : uint32_t(n));
    b.insert(b.end(), id, id + n);
}
void field(std::vector<uint8_t> &b, const char *key, const char *type) {
    putId(b, key);
    b.insert(b.end(), type, type + 4);
}
void enumerated(std::vector<uint8_t> &b, const char *key, const char *type, const char *value) {
    field(b, key, "enum");
    putId(b, type);
    putId(b, value);
}

// Faces as PSD names them.
const char *indexedName(const char *file, int index) {
    static std::map<std::string, std::string> cache;
    if (!file) return nullptr;
    const std::string key = std::string(file) + "\n" + std::to_string(index);
    if (auto found = cache.find(key); found != cache.end()) return found->second.empty() ? nullptr : found->second.c_str();
    FcPattern *pattern = FcPatternBuild(nullptr, FC_FILE, FcTypeString, file, FC_INDEX, FcTypeInteger, index, nullptr);
    FcObjectSet *objects = FcObjectSetBuild(FC_POSTSCRIPT_NAME, FC_VARIABLE, nullptr);
    FcFontSet *set = FcFontList(nullptr, pattern, objects);
    std::string name;
    for (int i = 0; set && i < set->nfont && name.empty(); ++i) {
        FcChar8 *value = nullptr;
        FcBool variable = FcFalse;
        FcPatternGetBool(set->fonts[i], FC_VARIABLE, 0, &variable);
        if (!variable && FcPatternGetString(set->fonts[i], FC_POSTSCRIPT_NAME, 0, &value) == FcResultMatch && value && *value)
            name = reinterpret_cast<const char *>(value);
    }
    if (set) FcFontSetDestroy(set);
    FcObjectSetDestroy(objects);
    FcPatternDestroy(pattern);
    const std::string &stored = cache[key] = name;
    return stored.empty() ? nullptr : stored.c_str();
}
const char *fontName(PangoFont *font) {
    FcPattern *pattern = font && PANGO_IS_FC_FONT(font) ? pango_fc_font_get_pattern(PANGO_FC_FONT(font)) : nullptr;
    FcChar8 *name = nullptr, *file = nullptr;
    int index = 0;
    if (pattern && FcPatternGetString(pattern, FC_POSTSCRIPT_NAME, 0, &name) == FcResultMatch && name && *name)
        return reinterpret_cast<const char *>(name);
    // A variable master: named by its default face.
    if (pattern && FcPatternGetString(pattern, FC_FILE, 0, &file) == FcResultMatch && FcPatternGetInteger(pattern, FC_INDEX, 0, &index) == FcResultMatch)
        return indexedName(reinterpret_cast<const char *>(file), index & 0xffff);
    return nullptr;
}
// A variable face as PSD names it: the default face's PostScript name at its default, a
// named instance's at its coordinates, else "<prefix>_<value><tag>_…" over every axis. coordinates:
// Txt2's 16.16 axis values. Empty for a static face.
std::string variableFace(PangoFont *font, const char *axes, std::string *coordinates) {
    if (!font || !PANGO_IS_FC_FONT(font)) return {};
    FcPattern *pattern = pango_fc_font_get_pattern(PANGO_FC_FONT(font));
    FcChar8 *file = nullptr;
    int index = 0;
    if (FcPatternGetString(pattern, FC_FILE, 0, &file) != FcResultMatch || !file) return {};
    FcPatternGetInteger(pattern, FC_INDEX, 0, &index);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    FT_Face face = pango_fc_font_lock_face(PANGO_FC_FONT(font));
    G_GNUC_END_IGNORE_DEPRECATIONS
    std::string result;
    FT_MM_Var *mm = nullptr;
    if (face && FT_HAS_MULTIPLE_MASTERS(face) && face->glyph && !FT_Get_MM_Var(face, &mm) && mm && mm->num_axis && mm->num_axis <= 16) {
        double coords[16];
        FT_UInt named = FT_UInt(index) >> 16;
        FcChar8 *own = nullptr;
        if (!named && FcPatternGetString(pattern, FC_POSTSCRIPT_NAME, 0, &own) == FcResultMatch && own)
            for (FT_UInt j = 0; j < mm->num_namedstyles && !named; ++j) {
                const char *n = indexedName(reinterpret_cast<const char *>(file), int(((j + 1) << 16) | (index & 0xffff)));
                if (n && !std::strcmp(n, reinterpret_cast<const char *>(own))) named = j + 1;
            }
        for (FT_UInt i = 0; i < mm->num_axis; ++i)
            coords[i] = (named && named <= mm->num_namedstyles ? mm->namedstyle[named - 1].coords[i] : mm->axis[i].def) / 65536.;
        for (const char *p = axes; p && *p;) {
            for (FT_UInt i = 0; i < mm->num_axis; ++i) {
                const FT_ULong t = mm->axis[i].tag;
                const char tag[5] = {char(t >> 24), char(t >> 16), char(t >> 8), char(t), 0};
                if (!std::strncmp(p, tag, 4) && p[4] == '=') {
                    const double v = g_ascii_strtod(p + 5, nullptr);
                    if (std::isfinite(v)) coords[i] = std::clamp(v, mm->axis[i].minimum / 65536., mm->axis[i].maximum / 65536.);
                }
            }
            p = std::strchr(p, ',');
            if (p) ++p;
        }
        *coordinates = "[ ";
        for (FT_UInt i = 0; i < mm->num_axis; ++i) *coordinates += std::to_string(std::lround(coords[i] * 65536.)) + " ";
        *coordinates += "]";
        bool isDefault = true;
        for (FT_UInt i = 0; i < mm->num_axis; ++i)
            if (std::lround(coords[i] * 65536.) != mm->axis[i].def) isDefault = false;
        if (isDefault)
            if (const char *n = indexedName(reinterpret_cast<const char *>(file), index & 0xffff)) result = n;
        for (FT_UInt j = 0; result.empty() && j < mm->num_namedstyles; ++j) {
            bool same = true;
            for (FT_UInt i = 0; i < mm->num_axis; ++i)
                if (std::lround(coords[i] * 65536.) != mm->namedstyle[j].coords[i]) same = false;
            if (same)
                if (const char *n = indexedName(reinterpret_cast<const char *>(file), int(((j + 1) << 16) | (index & 0xffff)))) result = n;
        }
        if (result.empty()) {
            std::string prefix;
            for (FT_UInt n = 0; n < FT_Get_Sfnt_Name_Count(face) && prefix.empty(); ++n) {
                FT_SfntName name;
                if (FT_Get_Sfnt_Name(face, n, &name) || name.name_id != 25) continue;
                if (name.platform_id == 3 || name.platform_id == 0) {
                    gchar *c = g_convert(reinterpret_cast<const char *>(name.string), gssize(name.string_len), "UTF-8", "UTF-16BE", nullptr, nullptr, nullptr);
                    if (c) prefix = c;
                    g_free(c);
                } else {
                    prefix.assign(reinterpret_cast<const char *>(name.string), name.string_len);
                }
            }
            if (prefix.empty()) {
                FcChar8 *family = nullptr;
                FcPatternGetString(pattern, FC_FAMILY, 0, &family);
                for (const char *c = family ? reinterpret_cast<const char *>(family) : ""; *c; ++c)
                    if (g_ascii_isalnum(*c)) prefix += *c;
            }
            std::string name = prefix;
            for (FT_UInt i = 0; i < mm->num_axis; ++i) {
                const FT_ULong t = mm->axis[i].tag;
                char value[G_ASCII_DTOSTR_BUF_SIZE];
                if (coords[i] == 0) std::strcpy(value, "0");
                else g_ascii_formatd(value, sizeof value, "%.3f", coords[i]);
                name += std::string("_") + value + char(t >> 24) + char(t >> 16) + char(t >> 8) + char(t);
            }
            if (!name.empty() && name.size() <= 127) result = name;
        }
    }
    if (mm) FT_Done_MM_Var(face->glyph->library, mm);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    if (face) pango_fc_font_unlock_face(PANGO_FC_FONT(font));
    G_GNUC_END_IGNORE_DEPRECATIONS
    return result;
}
// A face PSD type can name: scalable, not a colour font, scaled only along its axes.
bool staticFace(PangoFont *font) {
    if (!font || !PANGO_IS_FC_FONT(font)) return false;
    FcPattern *pattern = pango_fc_font_get_pattern(PANGO_FC_FONT(font));
    if (!pattern) return false;
    FcBool colour = FcFalse;
    FcPatternGetBool(pattern, FC_COLOR, 0, &colour);
    if (colour) return false;
    FcMatrix *matrix = nullptr;
    for (int i = 0; FcPatternGetMatrix(pattern, FC_MATRIX, i, &matrix) == FcResultMatch; ++i)
        if (!matrix || matrix->xy != 0 || matrix->yx != 0 || !(matrix->xx > 0) || !(matrix->yy > 0)) return false;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    FT_Face face = pango_fc_font_lock_face(PANGO_FC_FONT(font));
    const bool ok = face && FT_IS_SCALABLE(face) && !FT_HAS_COLOR(face);
    if (face) pango_fc_font_unlock_face(PANGO_FC_FONT(font));
    G_GNUC_END_IGNORE_DEPRECATIONS
    return ok;
}

// The variants PSD type can say: none, or small capitals (its FontCaps 1).
bool plainOrSmallCaps(const PangoFontDescription *desc) {
    const PangoVariant v = pango_font_description_get_variant(desc);
    return v == PANGO_VARIANT_NORMAL || v == PANGO_VARIANT_SMALL_CAPS;
}

// A run with the face its glyphs really use (fallback faces included) and its attributes.
struct Resolved {
    int begin = 0, end = 0;
    PangoFont *font = nullptr;
    PangoAttrIterator *attrs = nullptr;
    bool defaultOnly = false;   // the insertion style only: no characters of its own
};
struct Face {
    int begin, end;
    PangoFont *font;
    std::string name;
};
bool scalarBoundary(const char *plain, int size, int at) {
    return at >= 0 && at <= size && (at == size || ((static_cast<unsigned char>(plain[at]) & 0xc0) != 0x80));
}
class Runs {
public:
    std::vector<Resolved> runs;
    ~Runs() {
        for (Resolved &r : runs) {
            if (r.font) g_object_unref(r.font);
            if (r.attrs) pango_attr_iterator_destroy(r.attrs);
        }
    }
    bool add(PangoAttrIterator *attrs, PangoFont *font, int begin, int end, bool defaultOnly, unsigned *count) {
        if (!defaultOnly && ++*count > 4096) return false;
        runs.push_back({begin, end, PANGO_FONT(g_object_ref(font)), pango_attr_iterator_copy(attrs), defaultOnly});
        return true;
    }
};
// The runs of attributes, split where Pango fell back to another face for some characters
// (the old engine's psd_text_resolve_runs).
bool resolveRuns(PangoLayout *pango, PangoAttrList *attrs, const char *plain, int size, Runs &out) {
    std::vector<Face> faces;
    std::vector<unsigned char> clusters(std::size_t(size) + 1, 0);
    bool ok = true, fallback = false, safe = true;
    unsigned count = 0;
    PangoLayoutIter *shape = pango_layout_get_iter(pango);
    do {
        PangoLayoutRun *run = pango_layout_iter_get_run_readonly(shape);
        if (!run) continue;
        PangoItem *item = run->item;
        PangoFont *font = item ? item->analysis.font : nullptr;
        const char *name = fontName(font);
        if (faces.size() >= 4096 || !name || !item || item->offset < 0 || item->length <= 0 || item->offset > size ||
            item->length > size - item->offset || !run->glyphs || !scalarBoundary(plain, size, item->offset) ||
            !scalarBoundary(plain, size, item->offset + item->length)) {
            ok = false;
            break;
        }
        const int begin = item->offset, end = begin + item->length;
        clusters[std::size_t(begin)] = clusters[std::size_t(end)] = 1;
        if (item->analysis.level != 0 || item->analysis.gravity != PANGO_GRAVITY_SOUTH || run->glyphs->num_glyphs <= 0 || !staticFace(font)) safe = false;
        for (int g = 0; g < run->glyphs->num_glyphs; ++g) {
            const int offset = run->glyphs->log_clusters[g];
            if (offset < 0 || offset >= item->length || !scalarBoundary(plain, size, begin + offset)) { ok = false; break; }
            clusters[std::size_t(begin + offset)] = 1;
            if (run->glyphs->glyphs[g].glyph & PANGO_GLYPH_UNKNOWN_FLAG) safe = false;
        }
        if (!ok) break;
        faces.push_back({begin, end, font, name});
    } while (pango_layout_iter_next_run(shape));
    pango_layout_iter_free(shape);
    // Whether any attribute run's characters use another face than the one it asks for.
    PangoAttrIterator *it = pango_attr_list_get_iterator(attrs);
    do {
        int begin, end;
        pango_attr_iterator_range(it, &begin, &end);
        begin = std::min(begin, size);
        end = std::min(end, size);
        if (begin == end) continue;
        PangoFontDescription *desc = pango_font_description_copy(pango_layout_get_font_description(pango));
        pango_attr_iterator_get_font(it, desc, nullptr, nullptr);
        PangoFont *font = pango_context_load_font(pango_layout_get_context(pango), desc);
        const char *name = fontName(font);
        if (!name || !plainOrSmallCaps(desc) || !scalarBoundary(plain, size, begin) ||
            !scalarBoundary(plain, size, end))
            ok = false;
        for (const Face &f : faces)
            if (ok && f.begin < end && f.end > begin && f.name != name) fallback = true;
        if (font) g_object_unref(font);
        pango_font_description_free(desc);
    } while (ok && pango_attr_iterator_next(it));
    pango_attr_iterator_destroy(it);
    if (fallback) {
        std::sort(faces.begin(), faces.end(), [](const Face &a, const Face &b) { return a.begin != b.begin ? a.begin < b.begin : a.end < b.end; });
        int cursor = 0;
        for (const Face &f : faces) {
            if (f.begin < cursor || f.end <= f.begin) { ok = false; break; }
            for (; cursor < f.begin; ++cursor)
                if (plain[cursor] != '\n') ok = false;
            cursor = f.end;
        }
        for (; ok && cursor < size; ++cursor)
            if (plain[cursor] != '\n') ok = false;
        if (!safe || pango_layout_get_unknown_glyphs_count(pango) > 0) ok = false;
        for (const char *p = plain; ok && p < plain + size; p = g_utf8_next_char(p)) {
            const gunichar c = g_utf8_get_char(p);
            if (c == '\r' || c == 0x2028 || c == 0x2029) ok = false;
        }
    }
    it = pango_attr_list_get_iterator(attrs);
    std::size_t faceIndex = 0;
    do {
        if (!ok) break;
        int begin, end;
        pango_attr_iterator_range(it, &begin, &end);
        begin = std::min(begin, size);
        end = std::min(end, size);
        if (begin == end) continue;
        PangoFontDescription *desc = pango_font_description_copy(pango_layout_get_font_description(pango));
        pango_attr_iterator_get_font(it, desc, nullptr, nullptr);
        PangoFont *inherited = pango_context_load_font(pango_layout_get_context(pango), desc);
        const char *inheritedName = fontName(inherited);
        if (!inheritedName) ok = false;
        if (ok && !fallback) {
            ok = out.add(it, inherited, begin, end, false, &count);
        } else if (ok) {
            while (ok && begin < end) {
                while (faceIndex < faces.size() && faces[faceIndex].end <= begin) ++faceIndex;
                const Face *f = faceIndex < faces.size() ? &faces[faceIndex] : nullptr;
                const bool gap = !f || begin < f->begin;
                const int stop = std::min(end, gap ? (f ? f->begin : size) : f->end);
                PangoFont *actual = gap ? inherited : f->font;
                if (stop <= begin || (!gap && (!clusters[std::size_t(begin)] || !clusters[std::size_t(stop)]))) { ok = false; break; }
                for (int at = begin; gap && at < stop; ++at)
                    if (plain[at] != '\n') ok = false;
                if (gap && !staticFace(inherited)) ok = false;
                // A fallback at the start keeps the inherited face as the insertion style.
                if (ok && out.runs.empty() && std::strcmp(fontName(actual), inheritedName)) {
                    if (!staticFace(inherited)) ok = false;
                    else ok = out.add(it, inherited, begin, stop, true, &count);
                }
                if (ok) ok = out.add(it, actual, begin, stop, false, &count);
                begin = stop;
            }
        }
        if (inherited) g_object_unref(inherited);
        pango_font_description_free(desc);
    } while (ok && pango_attr_iterator_next(it));
    if (ok && !count && !size) {
        // An empty story still has its closing return and insertion style.
        PangoFontDescription *desc = pango_font_description_copy(pango_layout_get_font_description(pango));
        pango_attr_iterator_get_font(it, desc, nullptr, nullptr);
        PangoFont *font = pango_context_load_font(pango_layout_get_context(pango), desc);
        ok = font && fontName(font) && plainOrSmallCaps(desc);
        if (ok) ok = out.add(it, font, 0, 0, false, &count);
        if (font) g_object_unref(font);
        pango_font_description_free(desc);
    }
    pango_attr_iterator_destroy(it);
    return ok && count;
}

}  // namespace

// ---- The document's table --------------------------------------------------------------------

bool TypeTable::begin(const uint8_t *txt2, std::size_t size) {
    *this = TypeTable();
    if (!txt2 || !size) return true;
    std::size_t length = 0;
    char *repaired = oma_txt2_repair(txt2, size, &length);
    if (repaired) {
        m_original.assign(repaired, length);
        g_free(repaired);
    } else {
        m_original.assign(reinterpret_cast<const char *>(txt2), size);
    }
    int fractional = 0;
    if (!oma_txt2_read(reinterpret_cast<const unsigned char *>(m_original.data()), m_original.size(), m_insert, m_tableCount, &fractional)) {
        m_original.clear();
        return false;
    }
    m_fractional = fractional != 0;
    m_count = m_tableCount[4];
    m_fontCount = m_tableCount[0];
    return true;
}

const psd::EngineValue *TypeTable::originalStories() {
    if (!m_readStories) {
        m_readStories = true;
        m_stories = psd::parseEngineData(reinterpret_cast<const uint8_t *>(m_original.data()), m_original.size());
    }
    return m_stories.get();
}

void tableSettings(const uint8_t *txt2, std::size_t size, double proportions[5], int *glyphWidths) {
    static const double usual[5] = {.583, .333, .583, .333, .7};
    std::copy(usual, usual + 5, proportions);
    if (glyphWidths) *glyphWidths = 0;
    // The writer already knows the width policy and can skip parsing standard proportions.
    static const char own[] = "/3 .583 /4 .333 /5 .583 /6 .333 /7 .7 ";
    if (!txt2 || !size || (!glyphWidths && g_strstr_len(reinterpret_cast<const char *>(txt2), gssize(size), own))) return;
    const auto root = psd::parseEngineData(txt2, size);
    const psd::EngineValue *document = root && root->find("1") ? root->find("1")->find("0") : nullptr;
    if (glyphWidths && document) {
        const auto *fractional = document->find("8");
        if (fractional && fractional->kind == psd::EngineValue::Boolean) *glyphWidths = fractional->flag ? 2 : 1;
    }
    for (int i = 0; document && i < 5; ++i) {
        const char key[2] = {char('3' + i), 0};
        const double v = document->num(key, usual[i]);
        if (std::isfinite(v) && v >= 0 && v <= 100) proportions[i] = v;
    }
}

const TextContent *recordSettings(const DocumentState &state) {
    // A PSD may have TySh records but no Txt2. Give new layers and the
    // first generated table the settings already used by its type.
    const TextContent *record = nullptr;
    forEachLayer(state, [&](const Layer &layer) {
        if (!layer.text || !layer.psd || (record && !record->usualProportions())) return;
        if (!record || !layer.text->usualProportions())
            if (std::any_of(layer.psd->blocks.begin(), layer.psd->blocks.end(), [](const auto &b) { return b.key == "TySh"; }))
                record = layer.text.get();
    });
    return record;
}

void TypeTable::readValues() {
    if (m_valuesRead) return;
    m_valuesRead = true;
    if (!m_original.empty()) tableSettings(reinterpret_cast<const uint8_t *>(m_original.data()), m_original.size(), m_values);
}

bool TypeTable::admit(const double proportions[5]) {
    readValues();
    if (m_original.empty() && !m_valuesSet) {
        m_valuesSet = true;
        std::copy(proportions, proportions + 5, m_values);
        m_proportions.clear();
        return true;
    }
    for (int i = 0; i < 5; ++i)
        if (std::fabs(proportions[i] - m_values[i]) > .0015) return false;
    return true;
}

const std::string &TypeTable::proportions() {
    if (!m_proportions.empty()) return m_proportions;
    static const char *const names[5] = {"SuperscriptSize", "SuperscriptPosition", "SubscriptSize", "SubscriptPosition", "SmallCapSize"};
    readValues();
    for (int i = 0; i < 5; ++i) {
        m_proportions += std::string(" /") + names[i] + " ";
        number(m_proportions, m_values[i]);
    }
    return m_proportions;
}

bool TypeTable::commit(const Story &s) {
    std::size_t size = s.fonts.size() + s.frame.size() + s.editor.size() + 2 * (s.style.size() + s.paragraph.size()) + 4096 +
                       m_fonts.size() + m_frames.size() + m_editors.size() + m_styles.size() + m_paragraphs.size() + m_original.size();
    if (size > 64u * 1024 * 1024 || m_count >= 4096 || m_fontCount + s.fontCount > 65536 ||
        ((!m_original.empty() || m_generated) && m_fractional != s.fractional))
        return false;
    if (m_style.empty()) {
        m_style = s.style;
        m_paragraph = s.paragraph;
        if (m_original.empty()) m_fractional = s.fractional;
    }
    m_fonts += s.fonts;
    m_frames += s.frame;
    m_editors += s.editor;
    m_fontCount += s.fontCount;
    ++m_count;
    ++m_generated;
    if (!m_original.empty()) {
        m_styles += " << /0 << /0 ";
        literal(m_styles, "");
        m_styles += " /6 " + s.style + " >> >> ";
        m_paragraphs += " << /0 << /0 ";
        literal(m_paragraphs, "");
        // Complete features need no parent: /6 would name another paragraph resource.
        m_paragraphs += " /5 " + s.paragraph + " >> >> ";
    }
    return true;
}

// A new table's proportions (keys 3 to 7): the original as it writes them, or a story's.
static std::string documentProportions(const double values[5]) {
    static const double usual[5] = {.583, .333, .583, .333, .7};
    bool own = true;
    for (int i = 0; i < 5; ++i) own &= std::fabs(values[i] - usual[i]) <= .0015;
    if (own) return " /3 0.583 /4 0.333 /5 0.583 /6 0.333 /7 0.7";
    std::string s;
    for (int i = 0; i < 5; ++i) {
        s += " /" + std::to_string(3 + i) + " ";
        number(s, values[i]);
    }
    return s;
}

std::string TypeTable::finish() const {
    std::string s;
    if (!m_original.empty()) {
        if (!m_generated) return m_original;
        const char *entries[5] = {m_fonts.data(), m_styles.data(), m_paragraphs.data(), m_frames.data(), m_editors.data()};
        const std::size_t lengths[5] = {m_fonts.size(), m_styles.size(), m_paragraphs.size(), m_frames.size(), m_editors.size()};
        std::size_t length = 0;
        char *out = oma_txt2_extend(reinterpret_cast<const unsigned char *>(m_original.data()), m_original.size(), m_insert, m_tableCount,
                                    entries, lengths, &length);
        if (!out) return m_original;
        s.assign(out, length);
        g_free(out);
        return s;
    }
    if (!m_generated) return {};
    s = " /98 << /0 14 >> /0 << /1 << /0 [ " + m_fonts + " ] >> /5 << /0 [ << /0 << /0 ";
    literal(s, "");
    s += " /6 " + m_style + " >> >> ] /1 [ << /0 0 >> ] >> /6 << /0 [ << /0 << /0 ";
    literal(s, "");
    s += " /5 " + m_paragraph + " >> >> ] /1 [ << /0 0 >> ] >> /8 << /0 [ " + m_frames +
         " ] >> >> /1 << /0 << /1 0 /2 0" + documentProportions(m_values) + " /8 " + (m_fractional ? "true" : "false") +
         " >> /1 [ " + m_editors + " ] /2 " + m_style + " /3 " + m_paragraph + " >> ";
    // Txt2 is a token stream: its four-byte alignment is whitespace.
    while (s.size() % 4) s += ' ';
    return s;
}

// ---- A layer's record ------------------------------------------------------------------------

bool writeType(const TextContent &t, double xres, double yres, int x, int y, int width, int height, TypeTable &table,
               const std::function<bool(float *)> &colour, std::vector<uint8_t> *tysh, const std::vector<uint8_t> *sourceType) {
    if (!tysh || !(xres > 0) || xres != yres || t.layoutVersion != 1) return false;
    // Vertical type, or vertical type on a path: upright runs, written downwards.
    const bool vertical = t.vertical || (t.path && t.path->vertical);
    bool result = false;
    withLayout(t, xres, yres, [&](void *handle, const TextMeasure &m) {
        auto *pango = static_cast<PangoLayout *>(handle);
        const char *plain = pango_layout_get_text(pango);
        const int size = int(std::strlen(plain));
        // Cached pixels drawn for other settings must not get a newly calculated layout.
        if (size && (t.affine() || !t.boxFixed) && (m.width != width || m.height != height)) return false;
        if (!oma_text_first_baseline_supported(pango) || size > 4 * 1024 * 1024 || !g_utf8_validate(plain, -1, nullptr)) return false;
        // The runs as written: the layout draws script positions and small capitals through
        // other attributes and keeps these beside them.
        auto *written = static_cast<PangoAttrList *>(g_object_get_data(G_OBJECT(pango), "oma-source-attributes"));
        PangoAttrList *attrs = written ? written : oma_text_leading_attributes(pango);
        PangoAttrList *empty = attrs ? nullptr : pango_attr_list_new();
        Runs resolved;
        if (!resolveRuns(pango, attrs ? attrs : empty, plain, size, resolved)) {
            if (empty) pango_attr_list_unref(empty);
            return false;
        }
        if (empty) pango_attr_list_unref(empty);
        const unsigned textIndex = table.nextIndex(), fontBase = table.fontBase();
        const unsigned frameIndex = table.frameIndex(), styleIndex = table.styleIndex(), paragraphIndex = table.paragraphIndex();
        if (frameIndex >= 4096 || styleIndex >= 4096 || paragraphIndex >= 4096) return false;
        std::string content = plain;
        std::replace(content.begin(), content.end(), '\n', '\r');
        int paragraphCount = 1;
        for (char c : content) paragraphCount += c == '\r';
        std::vector<double> autoRatios(std::size_t(paragraphCount), -1);
        const std::string editor = content + "\r";
        std::string runs, lengths, globalRuns, globalStyle, defaultStyle;
        std::vector<std::string> fontNames, fontAxes;
        bool ok = true, styled = false;
        // The layer's own runs again, for manual pair values: its record keeps a value on the
        // character after the gap, so its runs are cut afresh when any run has one.
        struct OwnRun {
            std::string style;
            int begin, end, pair;
        };
        std::vector<OwnRun> ownRuns;
        bool paired = false;
        for (const Resolved &r : resolved.runs) {
            PangoFontDescription *desc = pango_font_description_copy(pango_layout_get_font_description(pango));
            GSList *extra = nullptr;
            pango_attr_iterator_get_font(r.attrs, desc, nullptr, &extra);
            gchar *axes = oma_text_variations_public(pango_font_description_get_variations(desc));
            // the reference editor’s FontCaps (1 small, 2 all) and FontBaseline (1 superscript, 2 subscript).
            int caps = 0, script = 0, scriptScale = 0;
            if (pango_font_description_get_variant(desc) == PANGO_VARIANT_SMALL_CAPS) caps = 1;
            else if (pango_font_description_get_variant(desc) != PANGO_VARIANT_NORMAL) ok = false;
            double hscale = 1, vscale = 1;
            oma_text_scale_parse(pango_font_description_get_variations(desc), &hscale, &vscale);
            // A manual pair value: the run is in manual mode, whatever else its tags say.
            const int pair = oma_text_pair_parse(pango_font_description_get_variations(desc));
            const int kernMode = pair ? 0 : oma_text_kern_parse(pango_font_description_get_variations(desc));
            paired |= pair != 0;
            // An outline and unfilled glyphs, as the reference editor’s StrokeFlag and FillFlag.
            OmaTextOutline edge;
            const bool edged = oma_text_outline_parse(pango_font_description_get_variations(desc), &edge);
            float edgeColour[4] = {float(edge.red), float(edge.green), float(edge.blue), 1.f};
            if (edged && edge.width > 0 && !colour(edgeColour)) ok = false;
            FcPattern *pattern = r.font && PANGO_IS_FC_FONT(r.font) ? pango_fc_font_get_pattern(PANGO_FC_FONT(r.font)) : nullptr;
            // A face that is not installed keeps its own name, not its temporary substitute's.
            const char *family = pango_font_description_get_family(desc);
            const Font *requested = family ? fontForDescription(family) : nullptr;
            const bool missing = requested && requested->missing;
            std::string coordinates;
            std::string psname = missing ? requested->psname : variableFace(r.font, axes, &coordinates);
            g_free(axes);
            if (psname.empty() && !missing && pattern)
                if (const char *n = fontName(r.font)) psname = n;
            if (psname.empty()) ok = false;
            std::size_t fontIndex = 0;
            if (ok) {
                while (fontIndex < fontNames.size() && fontNames[fontIndex] != psname) ++fontIndex;
                if (fontIndex == fontNames.size()) {
                    if (fontNames.size() >= 4096) ok = false;
                    else {
                        fontNames.push_back(psname);
                        fontAxes.push_back(coordinates);
                    }
                }
            }
            double px = pango_font_description_get_size(desc) / double(PANGO_SCALE);
            if (!pango_font_description_get_size_is_absolute(desc)) px *= yres / 72.;
            float rgba[4] = {float(t.colour[0]), float(t.colour[1]), float(t.colour[2]), 1.f};
            double tracking = t.letterSpacing, rise = 0, foregroundAlpha = -1, explicitLeading = -1, autoRatio = -1;
            bool underline = false, strike = false, foreground = false;
            for (GSList *a = extra; a; a = a->next) {
                auto *attr = static_cast<PangoAttribute *>(a->data);
                switch (attr->klass->type) {
                case PANGO_ATTR_FOREGROUND: {
                    const PangoColor c = reinterpret_cast<PangoAttrColor *>(attr)->color;
                    rgba[0] = c.red / 65535.f;
                    rgba[1] = c.green / 65535.f;
                    rgba[2] = c.blue / 65535.f;
                    foreground = true;
                    break;
                }
                case PANGO_ATTR_FOREGROUND_ALPHA: foregroundAlpha = reinterpret_cast<PangoAttrInt *>(attr)->value / 65535.; break;
                case PANGO_ATTR_LETTER_SPACING: tracking = reinterpret_cast<PangoAttrInt *>(attr)->value / double(PANGO_SCALE); break;
                case PANGO_ATTR_RISE: rise = reinterpret_cast<PangoAttrInt *>(attr)->value / double(PANGO_SCALE); break;
                case PANGO_ATTR_LINE_HEIGHT: autoRatio = reinterpret_cast<PangoAttrFloat *>(attr)->value; break;
                case PANGO_ATTR_ABSOLUTE_LINE_HEIGHT: explicitLeading = reinterpret_cast<PangoAttrInt *>(attr)->value / double(PANGO_SCALE); break;
                case PANGO_ATTR_UNDERLINE: {
                    const int v = reinterpret_cast<PangoAttrInt *>(attr)->value;
                    underline = v == PANGO_UNDERLINE_SINGLE;
                    if (v != PANGO_UNDERLINE_NONE && !underline) ok = false;
                    break;
                }
                case PANGO_ATTR_STRIKETHROUGH: strike = reinterpret_cast<PangoAttrInt *>(attr)->value; break;
                case PANGO_ATTR_FALLBACK: break;
                case PANGO_ATTR_ALLOW_BREAKS:
                case PANGO_ATTR_INSERT_HYPHENS:
                    // A saved character preset explicitly resets both options.
                    // Their true values are the same as an absent attribute.
                    // A non-default request still needs a PSD mapping.
                    if (!reinterpret_cast<PangoAttrInt *>(attr)->value) ok = false;
                    break;
                case PANGO_ATTR_TEXT_TRANSFORM: {
                    const int v = reinterpret_cast<PangoAttrInt *>(attr)->value;
                    if (v == PANGO_TEXT_TRANSFORM_UPPERCASE) caps = 2;
                    else if (v != PANGO_TEXT_TRANSFORM_NONE) ok = false;
                    break;
                }
                case PANGO_ATTR_BASELINE_SHIFT: {
                    const int v = reinterpret_cast<PangoAttrInt *>(attr)->value;
                    if (v == PANGO_BASELINE_SHIFT_SUPERSCRIPT) script = 1;
                    else if (v == PANGO_BASELINE_SHIFT_SUBSCRIPT) script = 2;
                    else if (v != PANGO_BASELINE_SHIFT_NONE) ok = false;
                    break;
                }
                case PANGO_ATTR_FONT_SCALE: {
                    const int v = reinterpret_cast<PangoAttrInt *>(attr)->value;
                    if (v == PANGO_FONT_SCALE_SUPERSCRIPT) scriptScale = 1;
                    else if (v == PANGO_FONT_SCALE_SUBSCRIPT) scriptScale = 2;
                    else if (v != PANGO_FONT_SCALE_NONE) ok = false;
                    break;
                }
                case PANGO_ATTR_FONT_FEATURES:
                    // An empty feature string changes nothing; others need a PSD mapping.
                    if (reinterpret_cast<PangoAttrFontFeatures *>(attr)->features[0]) ok = false;
                    break;
                default: ok = false; break;
                }
            }
            // A position always comes with its size: one without the other is not the reference editor’s.
            if (script != scriptScale) ok = false;
            styled |= caps || script;
            // PSD lays these out in its table's proportions: only type drawn in them is its.
            if ((caps || script) && !table.admit(t.proportions)) ok = false;
            // A foreground colour alone is opaque; an explicit alpha wins.
            rgba[3] = foregroundAlpha >= 0 ? float(foregroundAlpha) : foreground ? 1.f : rgba[3];
            // PSD resets run alpha to one when it reflows: such spans stay pixels.
            if (rgba[3] != 1) ok = false;
            if (!colour(rgba)) ok = false;
            if (!std::isfinite(px) || px <= 0) ok = false;
            for (float &c : rgba) {
                if (!std::isfinite(c) || c < -1e-5f || c > 1 + 1e-5f) ok = false;
                c = std::clamp(c, 0.f, 1.f);
            }
            FcBool synthetic = FcFalse;
            if (pattern) FcPatternGetBool(pattern, FC_EMBOLDEN, 0, &synthetic);
            std::string style = "<< /StyleSheetData << /Font " + std::to_string(fontIndex) + " /FontSize ";
            number(style, px);
            style += std::string(" /FauxBold ") + (synthetic ? "true" : "false") + " /FauxItalic false /Underline " + (underline ? "true" : "false") +
                     " /Strikethrough " + (strike ? "true" : "false") + " /AutoKerning true /Kerning 0 /Ligatures true";
            // Only where set, so type without them writes the bytes it always has.
            if (caps) style += " /FontCaps " + std::to_string(caps);
            if (script) style += " /FontBaseline " + std::to_string(script);
            // The layer's own record measures along and across the line: for vertical type its
            // two scales are the other way round from the glyph's (and from the text table's).
            style += " /HorizontalScale ";
            number(style, vertical ? vscale : hscale);
            style += " /VerticalScale ";
            number(style, vertical ? hscale : vscale);
            // Tracking is a whole number of thousandths of an em: a decimal reads as 16.16.
            const double trackingUnits = tracking / px * 1000.;
            const bool validTracking = std::isfinite(trackingUnits) && std::fabs(trackingUnits) <= 2147483647.0;
            if (!validTracking) ok = false;
            const long psdTracking = validTracking ? std::lround(trackingUnits) : 0;
            style += " /Tracking " + std::to_string(psdTracking) + " /BaselineShift ";
            number(style, rise);
            PangoFontMetrics *metrics = r.font ? pango_font_get_metrics(r.font, nullptr) : nullptr;
            double leading = metrics ? (pango_font_metrics_get_ascent(metrics) + pango_font_metrics_get_descent(metrics)) / double(PANGO_SCALE) : px * 1.2;
            if (metrics) pango_font_metrics_unref(metrics);
            const bool automatic = explicitLeading < 0 && autoRatio > 0 && t.lineSpacing == 0;
            if (automatic) {
                if (!std::isfinite(autoRatio) || autoRatio > 100) ok = false;
                int paragraph = 0;
                for (int c = 0; c < r.begin; ++c) paragraph += content[std::size_t(c)] == '\r';
                for (int c = r.begin; c < r.end; ++c) {
                    if (autoRatios[std::size_t(paragraph)] >= 0 && std::fabs(autoRatios[std::size_t(paragraph)] - autoRatio) > 1e-9) ok = false;
                    autoRatios[std::size_t(paragraph)] = autoRatio;
                    if (content[std::size_t(c)] == '\r') ++paragraph;
                }
                if (r.end == size && paragraph < paragraphCount) autoRatios[std::size_t(paragraph)] = autoRatio;
                leading = px * autoRatio;
            } else if (autoRatio > 0) {
                leading = px * autoRatio;
            }
            if (explicitLeading >= 0) leading = explicitLeading;
            if (!std::isfinite(leading) || leading < 0 || leading > 8192 || !std::isfinite(rise) || std::fabs(rise) > 8192) ok = false;
            std::size_t dashStart = 0, dashEnd = 0;
            std::string gs = "<< /0 " + std::to_string(fontBase + fontIndex) + " /1 ";
            number(gs, px);
            gs += std::string(" /2 ") + (synthetic ? "true" : "false") + " /3 false /4 " + (automatic ? "true" : "false") + " /5 ";
            number(gs, leading + t.lineSpacing);
            gs += " /6 ";
            number(gs, hscale);
            gs += " /7 ";
            number(gs, vscale);
            gs += " /8 " + std::to_string(psdTracking) + " /9 ";
            number(gs, rise);
            gs += " /11 " + std::to_string(kernMode < 0 ? 1 : kernMode);
            // The base sheet's own /12 and /13 give way once any run sets one (below).
            if (styled) gs += " /12 " + std::to_string(caps) + " /13 " + std::to_string(script);
            gs += std::string(" /15 ") + (strike ? "1" : "0") + " /16 " + (underline ? "1" : "0") + " /18 true /56 " +
                  (edged && edge.unfilled ? "false" : "true") + " /57 " + (edged && edge.width > 0 ? "true" : "false");
            if (edged && edge.width > 0) {
                gs += " /54 << /99 /SimplePaint /0 << /0 1 /1 [ 1.0 ";
                for (int c = 0; c < 3; ++c) {
                    number(gs, std::clamp(edgeColour[c], 0.f, 1.f));
                    gs += ' ';
                }
                gs += std::string("] >> >> /58 ") + (edge.under ? "false" : "true") + " /63 ";
                number(gs, edge.width);
                // Its line, where it is not the original solid mitred one.
                if (edge.cap) gs += " /61 " + std::to_string(edge.cap);
                if (edge.join) gs += " /62 " + std::to_string(edge.join);
                if (edge.miter > 0 && edge.miter != 4) {
                    gs += " /64 ";
                    number(gs, edge.miter);
                }
                if (edge.offset != 0) {
                    gs += " /65 ";
                    number(gs, edge.offset);
                }
                if (edge.count) {
                    dashStart = gs.size();
                    gs += " /66 [";
                    for (unsigned j = 0; j < edge.count; ++j) {
                        gs += ' ';
                        number(gs, edge.dashes[j]);
                    }
                    gs += " ]";
                    dashEnd = gs.size();
                }
            }
            gs += " /53 << /99 /SimplePaint /0 << /0 1 /1 [ ";
            number(gs, rgba[3]);
            gs += ' ';
            for (int c = 0; c < 3; ++c) {
                number(gs, rgba[c]);
                gs += ' ';
            }
            gs += "] >> >>";
            if (vertical) gs += " /35 1";   // upright: The reference reader uses this key
            gs += " >>";
            if (globalStyle.empty()) {
                std::string defaults = kCharacterDefaults;
                if (styled) {
                    const std::size_t at = defaults.find("/12 0 /13 0 ");
                    if (at == std::string::npos) ok = false;
                    else defaults.erase(at, 12);
                }
                // An outlined first run says these itself.
                if (edged && edge.width > 0)
                    for (const char *own : {"/54 << /99 /SimplePaint /0 << /0 1 /1 [ 1.0 0.0 0.0 0.0 ] >> >> ", "/58 true ", "/63 1.0 ",
                                            edge.cap ? "/61 0 " : "", edge.join ? "/62 0 " : "",
                                            edge.miter > 0 && edge.miter != 4 ? "/64 4.0 " : "", edge.offset != 0 ? "/65 0.0 " : ""}) {
                        if (!*own) continue;
                        const std::size_t at = defaults.find(own);
                        if (at == std::string::npos) ok = false;
                        else defaults.erase(at, std::strlen(own));
                    }
                // Keep patterns on the runs. Otherwise a solid run after a dashed
                // first run would inherit the pattern from the shared sheet.
                globalStyle = std::string("<< ") + defaults + gs.substr(3);
                if (dashEnd) globalStyle.erase(defaults.size() + dashStart, dashEnd - dashStart);
            }
            if (!r.defaultOnly) {
                globalRuns += " << /0 << /0 << /0 ";
                literal(globalRuns, "");
                globalRuns += " /5 " + std::to_string(styleIndex) + " /6 " + gs;
                // The single closing return goes to the last run.
                globalRuns += " >> >> /1 " + std::to_string(units(content.c_str() + r.begin, r.end - r.begin) + (r.end == size)) + " >>";
            }
            if (vertical) style += " /BaselineDirection " + std::to_string(OMA_VTYPE_BASELINE_UPRIGHT);
            style += std::string(" /AutoLeading ") + (automatic ? "true" : "false") + " /Leading ";
            number(style, leading + t.lineSpacing);
            if (edged) {
                style += std::string(" /FillFlag ") + (edge.unfilled ? "false" : "true") + " /StrokeFlag " + (edge.width > 0 ? "true" : "false");
                if (edge.width > 0) {
                    style += std::string(" /FillFirst ") + (edge.under ? "false" : "true") + " /OutlineWidth ";
                    number(style, edge.width);
                    style += " /StrokeColor << /Type 1 /Values [ 1.0";
                    for (int c = 0; c < 3; ++c) {
                        style += ' ';
                        number(style, std::clamp(edgeColour[c], 0.f, 1.f));
                    }
                    style += " ] >>";
                }
                style += " /FillColor << /Type 1 /Values [ ";
            } else
            style += " /FillFlag true /StrokeFlag false /FillColor << /Type 1 /Values [ ";
            number(style, rgba[3]);
            for (int c = 0; c < 3; ++c) {
                style += ' ';
                number(style, rgba[c]);
            }
            style += " ] >> >> >>";
            if (defaultStyle.empty()) defaultStyle = style;
            if (!r.defaultOnly) {
                runs += " << /StyleSheet " + style + " >>";
                lengths += " " + std::to_string(units(content.c_str() + r.begin, r.end - r.begin) + (r.end == size));
                ownRuns.push_back({style, r.begin, r.end, pair});
            }
            g_slist_free_full(extra, reinterpret_cast<GDestroyNotify>(pango_attribute_destroy));
            pango_font_description_free(desc);
        }
        if (!ok) return false;
        // Manual pair values, as PSD stores them. The text table lists them apart from the
        // style runs (the story's /8), a value on the character before its gap; the layer's own
        // record puts the value in the style of the character after it.
        std::string pairRuns;
        if (paired) {
            struct Unit {
                std::size_t run;
                int pair, before;
                bool start;   // a character's first UTF-16 unit
            };
            std::vector<Unit> all;
            int previous = 0;
            for (std::size_t i = 0; i < ownRuns.size(); ++i) {
                const OwnRun &o = ownRuns[i];
                for (const char *c = content.c_str() + o.begin; c < content.c_str() + o.end; c = g_utf8_next_char(c)) {
                    // A break ends its line: no gap follows it.
                    const int value = *c == '\r' ? 0 : o.pair;
                    const int width = g_utf8_get_char(c) > 0xffff ? 2 : 1;
                    for (int k = 0; k < width; ++k) all.push_back({i, value, previous, k == 0});
                    previous = value;
                }
            }
            if (ownRuns.empty()) return false;
            all.push_back({ownRuns.size() - 1, 0, previous, true});   // the closing return
            runs.clear();
            lengths.clear();
            const std::string automatic = " /AutoKerning true /Kerning 0";
            for (std::size_t u = 0; u < all.size();) {
                std::size_t n = 1;
                while (u + n < all.size() && all[u + n].run == all[u].run && all[u + n].before == all[u].before) ++n;
                std::string style = ownRuns[all[u].run].style;
                if (all[u].before) {
                    const std::size_t at = style.find(automatic);
                    if (at == std::string::npos) return false;
                    style.replace(at, automatic.size(), " /AutoKerning false /Kerning " + std::to_string(all[u].before));
                }
                runs += " << /StyleSheet " + style + " >>";
                lengths += " " + std::to_string(n);
                u += n;
            }
            pairRuns = " /8 << /0 [";
            for (std::size_t u = 0; u < all.size();) {
                std::size_t n = 1;
                // One entry for each character with a value, as The reference writer writes them.
                while (u + n < all.size() && (all[u].pair ? !all[u + n].start : !all[u + n].pair)) ++n;
                pairRuns += all[u].pair ? " << /0 << /0 " + std::to_string(all[u].pair) + " >> /1 " : " << /0 << >> /1 ";
                pairRuns += std::to_string(n) + " >>";
                u += n;
            }
            pairRuns += " ] >>";
        }
        // Paragraphs.
        const int justification = t.justify == Right ? 1 : t.justify == Centre ? 2 : t.justify == Fill ? 3 : 0;
        std::vector<std::string> localParagraphs, globalParagraphs;
        for (int i = 0; i < paragraphCount; ++i) {
            const double ratio = autoRatios[std::size_t(i)] > 0 ? autoRatios[std::size_t(i)] : 1.2;
            std::string local, global = "<< /0 " + std::to_string(justification) + " /1 ";
            number(global, t.indent);
            global += " /2 0.0 /3 0.0 /4 0.0 /5 0.0 /7 ";
            number(global, ratio);
            global += " /8 0 /9 false /17 [ 0.8 1.0 1.33 ] /18 [ 0.0 0.0 0.0 ] /19 [ 1.0 1.0 1.0 ] /21 false >>";
            local = "<< /ParagraphSheet << /DefaultStyleSheet 0 /Properties << /Justification " + std::to_string(justification) + " /FirstLineIndent ";
            number(local, t.indent);
            local += " /StartIndent 0.0 /EndIndent 0.0 /SpaceBefore 0.0 /SpaceAfter 0.0 /AutoHyphenate false /AutoLeading ";
            number(local, ratio);
            local += " /LeadingType 0 /EveryLineComposer false /WordSpacing [ 0.8 1.0 1.33 ] /LetterSpacing [ 0.0 0.0 0.0 ] /GlyphSpacing [ 1.0 1.0 1.0 ] >> >> /Adjustments << /Axis [ 1.0 0.0 1.0 ] /XY [ 0.0 0.0 ] >> >>";
            localParagraphs.push_back(local);
            globalParagraphs.push_back(global);
        }
        // Match the shaping context's advance rounding, not just the antialiasing.
        PangoContext *context = pango_layout_get_context(pango);
        const int justifyRounding = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(context), "oma-psd-justify-rounding"));
        bool fractional = justifyRounding ? justifyRounding == 2 : !pango_context_get_round_glyph_positions(context);
        // Path type is laid out along its path, not by this context's line metrics; PSD lays
        // it out again. It keeps the document's own policy.
        if (t.path && table.fractionalKnown()) fractional = table.fractional();
        const unsigned antialias = t.antialias ? 3 : 0;
        std::string engine = "<< /EngineDict << /Editor << /Text ";
        literal(engine, editor);
        engine += " >> /ParagraphRun << /DefaultRunData " + localParagraphs[0] + " /RunArray [ ";
        for (const std::string &p : localParagraphs) engine += p + " ";
        engine += " ] /RunLengthArray [ ";
        std::size_t last = 0;
        for (std::size_t i = 0; i < editor.size(); ++i)
            if (editor[i] == '\r') {
                engine += " " + std::to_string(units(editor.c_str() + last, int(i - last + 1)));
                last = i + 1;
            }
        engine += " ] /IsJoinable 1 >> /StyleRun << /DefaultRunData << /StyleSheet " +
                  (defaultStyle.empty() ? std::string("<< /StyleSheetData << >> >>") : defaultStyle) + " >> /RunArray [ " + runs +
                  " ] /RunLengthArray [ " + lengths + " ] /IsJoinable 2 >> /AntiAlias " + std::to_string(antialias) +
                  " /UseFractionalGlyphWidths " + (fractional ? "true" : "false") +
                  " /Rendered << /Version 1 /Shapes << /WritingDirection 0 /Children [ << ";
        // Type on a path: its cookie needs the anchor, so it goes in below.
        const std::string cookieMark = "\x01path cookie\x01";
        if (t.path) {
            engine += cookieMark + " >> ] >> >> >> ";
        } else {
        engine += std::string("/ShapeType ") + (t.boxFixed ? "1" : "0") +
                  " /Procession 0 /Lines << /WritingDirection 0 /Children [ ] >> /Cookie << /Photoshop << /ShapeType " + (t.boxFixed ? "1 " : "0 ");
        if (t.boxFixed) {
            engine += "/BoxBounds [ 0.0 0.0 ";
            number(engine, t.boxWidth);
            engine += ' ';
            number(engine, t.boxHeight);
            engine += " ] ";
        } else {
            engine += "/PointBase [ 0.0 0.0 ] ";
        }
        engine += std::string("/Base << /ShapeType ") + (t.boxFixed ? "1" : "0") +
                  " /TransformPoint0 [ 1.0 0.0 ] /TransformPoint1 [ 0.0 1.0 ] /TransformPoint2 [ 0.0 0.0 ] >> >> >> >> ] >> >> >> ";
        }
        std::string resources = "<< /KinsokuSet [ ] /MojiKumiSet [ ] /TheNormalStyleSheet 0 /TheNormalParagraphSheet 0 /ParagraphSheetSet [ << /DefaultStyleSheet 0 /Properties << >> >> ] /StyleSheetSet [ " +
                                (defaultStyle.empty() ? std::string("<< /StyleSheetData << >> >>") : defaultStyle) + " ] /FontSet [ ";
        for (const std::string &name : fontNames) {
            resources += "<< /Name ";
            literal(resources, name);
            resources += " /Script 0 /FontType 0 /Synthetic 0 >> ";
        }
        resources += " ]" + table.proportions() + " >>";
        engine += "/ResourceDict " + resources + " /DocumentResources " + resources + " >>";
        // Vertical type: its /Rendered shape writes and proceeds downwards.
        const bool onPath = bool(t.path);
        if (vertical && !withGString(engine, [&](GString *g) { return oma_vtype_engine_rendered(g) >= (onPath ? 1 : 3); })) return false;
        std::string retainedParagraph;
        if (sourceType && !vertical && !onPath && !t.warp && paragraphCount == 1 && fontNames.size() == 1 &&
            std::count_if(resolved.runs.begin(), resolved.runs.end(), [](const Resolved &r) { return !r.defaultOnly; }) == 1)
            if (const auto *original = table.originalStories())
                retainRetypedRuns(*sourceType, *original, t, content, fontNames[0], engine, retainedParagraph, globalRuns);
        if (engine.size() > 64u * 1024 * 1024) return false;

        // Where it sits: a point's anchor on its first baseline, a paragraph's frame origin.
        const double baseline = pango_layout_get_baseline(pango) / double(PANGO_SCALE) + oma_text_leading_offset(pango, 0);
        double tx = x + m.x, ty = y + m.y;
        OmaTextPointOrigin affineOrigin;
        if (t.positionedFrame()) {
            if (!oma_text_point_read(t.frameOrigin.c_str(), &affineOrigin) || !oma_text_point_target(&affineOrigin, x, y, &tx, &ty))
                return false;
        } else if (t.affine()) {
            if (!oma_text_affine_origin(t.frameOrigin.c_str(), &affineOrigin) || !oma_text_point_target(&affineOrigin, x, y, &tx, &ty))
                return false;
        } else if (!t.boxFixed) {
            tx = x + m.x + m.anchorX + m.phaseX;
            ty = y + m.y + m.baseline + m.phaseY;
            OmaTextPointOrigin origin;
            if (oma_text_point_read(t.frameOrigin.empty() ? nullptr : t.frameOrigin.c_str(), &origin) &&
                !oma_text_point_target(&origin, x, y, &tx, &ty))
                return false;
        }
        // Path type, as The reference editor saves it: the path in stored space (document space for an
        // untransformed layer), the frame matrix translate(-anchor), and the cookie's BoxBounds the
        // stored path's bounds.
        std::vector<double> stored;
        if (t.path) {
            stored = t.path->points;
            for (std::size_t i = 0; i < stored.size(); i += 2) {
                stored[i] += tx;
                stored[i + 1] += ty;
            }
            double l, tp, r, bt;
            oma_path_type_bbox(stored.data(), stored.size() / 8, &l, &tp, &r, &bt);
            std::string cookie;
            withGString(cookie, [&](GString *g) {
                oma_path_type_cookie_write(g, l, tp, r, bt);
                if (vertical) {   // vertical type on a path: /Procession 1, /WritingDirection 2
                    g_string_replace(g, "/Procession 0", "/Procession 1", 0);
                    g_string_replace(g, "/WritingDirection 0", "/WritingDirection 2", 0);
                }
                return true;
            });
            const std::size_t at = engine.find(cookieMark);
            if (at == std::string::npos) return false;
            engine.replace(at, cookieMark.size(), cookie);
        }
        std::vector<uint8_t> b;
        put16(b, 1);
        // the reference editor’s order: x' = xx x + yx y + tx, y' = xy x + yy y + ty.
        const bool affine = t.affine();
        for (double v : {affine ? t.transform[0] : 1.0, affine ? t.transform[2] : 0.0, affine ? t.transform[1] : 0.0,
                         affine ? t.transform[3] : 1.0, tx, ty})
            putDouble(b, v);
        put16(b, 50);
        put32(b, 16);
        putString(b, "");
        putId(b, "TxLr");
        put32(b, (fractional ? 6 : 5) + (t.path ? 2 : 0));
        field(b, "Txt ", "TEXT");
        putString(b, content);
        enumerated(b, "Ornt", "Ornt", vertical ? "Vrtc" : "Hrzn");
        enumerated(b, "AntA", "Annt", kAntialias[antialias]);
        if (t.path) {
            enumerated(b, "TxPT", "TxPT", "TxTo");
            enumerated(b, "TxPR", "TxPR", "TxCW");
        }
        // Without it PSD grids the type to whole pixels despite fractional widths.
        if (fractional) enumerated(b, "textGridding", "textGridding", "None");
        field(b, "TextIndex", "long");
        put32(b, textIndex);
        field(b, "EngineData", "tdta");
        put32(b, uint32_t(engine.size()));
        b.insert(b.end(), engine.begin(), engine.end());
        put16(b, 1);
        put32(b, 16);
        putString(b, "");
        putId(b, "warp");
        put32(b, 5);
        // Warped type keeps its warp, built over the bounds its words have now.
        const TextWarp *warp = t.warp.get();
        const char *style = warp ? oma_text_warp_style_id(OmaTextWarpStyle(warp->style)) : "warpNone";
        if (!style) return false;
        enumerated(b, "warpStyle", "warpStyle", style);
        const double values[3] = {warp ? warp->bend : 0, warp ? warp->hdist : 0, warp ? warp->vdist : 0};
        const char *const keys[3] = {"warpValue", "warpPerspective", "warpPerspectiveOther"};
        for (int k = 0; k < 3; ++k) {
            field(b, keys[k], "doub");
            putDouble(b, values[k]);
        }
        enumerated(b, "warpRotate", "Ornt", warp && warp->vertical ? "Vrtc" : "Hrzn");
        // The bounds are float32, whatever the old public table says.
        if (t.path) {
            for (int k = 0; k < 4; ++k) putFloat(b, 0);   // as The reference writer writes path type
        } else if (warp) {
            double bounds[4];
            if (!warpBounds(t, xres, yres, bounds)) return false;
            for (double v : bounds) putFloat(b, float(v));
        } else {
            putFloat(b, 0);
            putFloat(b, float(t.boxFixed ? 0 : -baseline));
            PangoRectangle logical;
            pango_layout_get_extents(pango, nullptr, &logical);
            putFloat(b, float(t.boxFixed ? t.boxWidth : affine ? logical.width / double(PANGO_SCALE) : width));
            putFloat(b, float(t.boxFixed ? t.boxHeight : (affine ? logical.height / double(PANGO_SCALE) : height) - baseline));
        }

        // The story's Txt2 entries.
        TypeTable::Story story;
        story.fractional = fractional;
        story.fontCount = unsigned(fontNames.size());
        for (std::size_t i = 0; i < fontNames.size(); ++i) {
            story.fonts += " << /0 << /99 /CoolTypeFont /0 << /0 ";
            literal(story.fonts, fontNames[i]);
            story.fonts += " /2 1";
            if (!fontAxes[i].empty()) story.fonts += " /4 " + fontAxes[i];
            story.fonts += " >> >> >>";
        }
        story.frame = " << /0 << ";
        if (t.boxFixed) {
            const double w = t.boxWidth, h = t.boxHeight;
            const double points[32] = {0, 0, 0, 0, w, 0, w, 0, w, 0, w, 0, w, h, w, h, w, h, w, h, 0, h, 0, h, 0, h, 0, h, 0, 0, 0, 0};
            story.frame += "/1 << /0 [ ";
            for (double p : points) {
                number(story.frame, p);
                story.frame += ' ';
            }
            story.frame += "] >> /2 << /0 1 /6 [ -2.0 -2.0 ] ";
            if (t.firstBaseline != -1) {
                story.frame += "/10 << /0 2 /1 ";
                number(story.frame, t.firstBaseline >= 0 ? t.firstBaseline : baseline);
                story.frame += " >> ";
            }
            story.frame += "/11 << /4 -2 /18 -2.0 /22 0.025 >> >> ";
        } else {
            story.frame += "/2 << /6 [ -1.0 -1.0 ] /11 << /4 -1 /18 -1.0 /22 0.025 >> >> ";
        }
        story.frame += ">> >>";
        // Vertical type: the frame's geometry says so (/1 2), which decides the direction on read.
        if (t.path) {
            const double matrix[6] = {1, 0, 0, 1, -tx, -ty};   // stored -> text space
            const TextPath &p = *t.path;
            bool ok = withGString(story.frame, [&](GString *g) {
                g_string_assign(g, " ");
                oma_path_type_frame_write(g, stored.data(), stored.size() / 8, matrix, p.t0, p.t1, p.flip, p.align);
                if (p.effect > 0) {   // PathTypeData /1: 1 skew, 2 3D ribbon, 3 stair step, 4 gravity
                    const std::string key = " /1 " + std::to_string(p.effect);
                    const char *data = std::strstr(g->str, " /11 <<");
                    if (data) g_string_insert(g, data - g->str + 7, key.c_str());
                    else if (g_str_has_suffix(g->str, " >> >> >>")) g_string_insert(g, gssize(g->len - 9), (" /11 <<" + key + " /22 0.025 >>").c_str());
                    else return false;
                }
                return true;
            });
            if (!ok) return false;
        }
        if (vertical && !withGString(story.frame, [](GString *g) { return bool(oma_vtype_txt2_frame(g)); })) return false;
        story.editor = " << /0 << /0 ";
        literal(story.editor, editor);
        story.editor += " /5 << /0 [ ";
        std::string paragraphLengths;
        last = 0;
        int paragraph = 0;
        for (std::size_t i = 0; i < editor.size(); ++i)
            if (editor[i] == '\r') {
                const int count = units(editor.c_str() + last, int(i - last + 1));
                last = i + 1;
                paragraphLengths += " << /0 << /1 1 >> /1 " + std::to_string(count) + " >>";
                if (!retainedParagraph.empty()) {
                    story.editor += retainedParagraph;
                    continue;
                }
                story.editor += " << /0 << /0 << /0 ";
                literal(story.editor, "");
                story.editor += " /5 ";
                const std::string &record = globalParagraphs[std::size_t(paragraph++)];
                if (table.fromDocument()) story.editor += std::string("<< ") + kParagraphDefaults + record.substr(3);
                else story.editor += record;
                story.editor += " /6 " + std::to_string(paragraphIndex) + " >> >> /1 " + std::to_string(count) + " >>";
            }
        story.editor += " ] >> /6 << /0 [ " + globalRuns + " ] >>" + pairRuns + " /10 " + (antialias == 3 ? std::string("<< >>") : "<< /0 " + std::to_string(antialias) + " >>") +
                        " >> /1 << /5 0 /0 [ << /0 " +
                        std::to_string(frameIndex) + " >> ] /1 << /0 [ " + paragraphLengths + " ] >> >> >>";
        story.style = globalStyle;
        story.paragraph = std::string("<< ") + kParagraphDefaults + globalParagraphs[0].substr(3);
        if (!table.commit(story)) return false;
        *tysh = std::move(b);
        result = true;
        return true;
    });
    return result;
}

}  // namespace oma::core::textlayer
