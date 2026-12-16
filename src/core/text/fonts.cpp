// The font catalogue. Ported from GIMP's font factory (app/text/gimpfontfactory.c and
// gimpfont.c): Copyright (C) 2003 Michael Natterer and Sven Neumann; GPL-3 or later.
#include "fonts.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>

#include <fontconfig/fontconfig.h>
#include <glib.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-fontmap.h>

#include "../sha256.h"

namespace oma::core::textlayer {
namespace {

std::recursive_mutex g_lock;
std::vector<Font> g_fonts;
bool g_loaded = false;
std::deque<Font> g_missing;   // never shrinks: text layers and history keep their names

std::string escape(const std::string &s) {
    gchar *e = g_markup_escape_text(s.c_str(), -1);
    std::string out = e;
    g_free(e);
    return out;
}
std::string str(FcPattern *p, const char *object) {
    FcChar8 *v = nullptr;
    return FcPatternGetString(p, object, 0, &v) == FcResultMatch && v && g_utf8_validate(reinterpret_cast<char *>(v), -1, nullptr)
               ? std::string(reinterpret_cast<char *>(v)) : std::string();
}
int integer(FcPattern *p, const char *object) {
    int v = -1;
    return FcPatternGetInteger(p, object, 0, &v) == FcResultMatch ? v : -1;
}

// Pango reaches only SFNT fonts through HarfBuzz: TrueType, OpenType and their collections.
bool sfnt(const std::string &file) {
    unsigned char b[4] = {};
    const int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool read4 = read(fd, b, 4) == 4;
    close(fd);
    if (!read4) return false;
    return (b[0] == 0 && b[1] == 1 && b[2] == 0 && b[3] == 0) || !std::memcmp(b, "typ1", 4) || !std::memcmp(b, "true", 4) ||
           !std::memcmp(b, "OTTO", 4) || !std::memcmp(b, "ttcf", 4);
}

// A generic family (Sans-serif …) as legacy lists it, resolved through Pango to a real face.
void addAlias(std::vector<Font> &out, PangoContext *context, const char *family, bool bold, bool italic) {
    PangoFontDescription *desc = pango_font_description_new();
    pango_font_description_set_family(desc, family);
    pango_font_description_set_style(desc, italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
    pango_font_description_set_variant(desc, PANGO_VARIANT_NORMAL);
    pango_font_description_set_weight(desc, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_stretch(desc, PANGO_STRETCH_NORMAL);
    Font f;
    gchar *name = pango_font_description_to_string(desc);
    f.name = f.lookup = name;
    g_free(name);
    f.family = family;
    f.internal = true;
    if (PangoFont *font = pango_context_load_font(context, desc)) {
        if (PANGO_IS_FC_FONT(font)) {
            FcPattern *p = pango_fc_font_get_pattern(PANGO_FC_FONT(font));
            f.file = str(p, FC_FILE);
            f.fullname = str(p, FC_FULLNAME);
            f.psname = str(p, FC_POSTSCRIPT_NAME);
            f.style = str(p, FC_STYLE);
            f.weight = integer(p, FC_WEIGHT);
            f.width = integer(p, FC_WIDTH);
            f.index = std::max(0, integer(p, FC_INDEX));
            f.slant = integer(p, FC_SLANT);
            f.version = integer(p, FC_FONTVERSION);
        }
        g_object_unref(font);
    }
    pango_font_description_free(desc);
    out.push_back(std::move(f));
}

void load() {
    std::vector<Font> faces;
    FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_POSTSCRIPT_NAME, FC_FULLNAME, FC_FILE, FC_WEIGHT, FC_SLANT,
                                       FC_WIDTH, FC_INDEX, FC_FONTVERSION, nullptr);
    FcPattern *pattern = FcPatternCreate();
    FcFontSet *set = os && pattern ? FcFontList(nullptr, pattern, os) : nullptr;
    if (pattern) FcPatternDestroy(pattern);
    if (os) FcObjectSetDestroy(os);
    // Each face's alias, and its bold, italic and bold italic variants, as legacy writes them: the
    // variants keep a synthetic style reachable when markup asks for it.
    std::string xml = "<fontconfig>", plain, bold, italic, both;
    for (int i = 0; set && i < set->nfont; ++i) {
        FcPattern *p = set->fonts[i];
        Font f;
        f.file = str(p, FC_FILE);
        f.fullname = str(p, FC_FULLNAME);
        f.family = str(p, FC_FAMILY);
        if (f.file.empty() || f.fullname.empty() || f.family.empty() || !sfnt(f.file)) continue;
        f.psname = str(p, FC_POSTSCRIPT_NAME);
        f.style = str(p, FC_STYLE);
        f.weight = integer(p, FC_WEIGHT);
        f.width = integer(p, FC_WIDTH);
        f.index = integer(p, FC_INDEX);
        f.slant = integer(p, FC_SLANT);
        f.version = integer(p, FC_FONTVERSION);
        // Stable across reloads: an alias never moves to another face under a live layer.
        const std::string identity = f.file + "\n" + std::to_string(f.index);
        f.lookup = "omafont" + sha256Hex(identity.data(), identity.size());
        f.name = f.style.empty() ? f.fullname : f.family + " " + f.style;
        const std::string test = "<test name=\"family\"><string>" + f.lookup + "</string></test>";
        const std::string fullname = escape(f.fullname), family = escape(f.family);
        plain += "<match>" + test + "<edit name=\"fullname\" mode=\"assign\" binding=\"strong\"><string>" + fullname +
                 "</string></edit><edit name=\"family\" mode=\"assign\" binding=\"strong\"><string>" + family +
                 "</string></edit><edit name=\"file\" mode=\"assign\" binding=\"strong\"><string>" + escape(f.file) +
                 "</string></edit>";
        // Skia: Pango then sees every face of the family as Bold (legacy issue 14659).
        if (!f.psname.empty() && f.family != "Skia")
            plain += "<edit name=\"postscriptname\" mode=\"assign\" binding=\"strong\"><string>" + escape(f.psname) + "</string></edit>";
        if (!f.style.empty()) plain += "<edit name=\"style\" mode=\"assign\" binding=\"strong\"><string>" + escape(f.style) + "</string></edit>";
        std::string b = "<match>" + test + "<test name=\"weight\" compare=\"eq\"><const>bold</const></test>";
        std::string it = "<match>" + test + "<test name=\"slant\" compare=\"eq\"><const>italic</const></test>";
        std::string bi = "<match>" + test + "<test name=\"weight\" compare=\"eq\"><const>bold</const></test>"
                         "<test name=\"slant\" compare=\"eq\"><const>italic</const></test>";
        const std::string assignFamily = "<edit name=\"family\" mode=\"assign\" binding=\"strong\"><string>" + family + "</string></edit>";
        const std::string prependFull = "<edit name=\"family\" mode=\"prepend\" binding=\"strong\"><string>" + fullname + "</string></edit>";
        b += assignFamily + prependFull + "<edit name=\"weight\" mode=\"assign\" binding=\"strong\"><const>bold</const></edit>";
        it += assignFamily + prependFull;
        bi += assignFamily + prependFull + "<edit name=\"weight\" mode=\"assign\" binding=\"strong\"><const>bold</const></edit>";
        if (f.weight != -1) {
            const std::string w = "<edit name=\"weight\" mode=\"prepend\" binding=\"strong\"><int>" + std::to_string(f.weight) + "</int></edit>";
            plain += w;
            it += w;
        }
        if (f.width != -1) {
            const std::string w = "<edit name=\"width\" mode=\"assign\" binding=\"strong\"><int>" + std::to_string(f.width) + "</int></edit>";
            plain += w;
            b += w;
            it += w;
            bi += w;
        }
        it += "<edit name=\"slant\" mode=\"assign\" binding=\"strong\"><const>italic</const></edit>";
        bi += "<edit name=\"slant\" mode=\"assign\" binding=\"strong\"><const>italic</const></edit>";
        if (f.slant != -1) {
            const std::string s = "<edit name=\"slant\" mode=\"prepend\" binding=\"strong\"><int>" + std::to_string(f.slant) + "</int></edit>";
            plain += s;
            b += s;
        }
        if (f.version != -1) {
            const std::string v = "<edit name=\"fontversion\" mode=\"assign\" binding=\"strong\"><int>" + std::to_string(f.version) + "</int></edit>";
            plain += v;
            b += v;
            it += v;
            bi += v;
        }
        if (f.index != -1) plain += "<edit name=\"index\" mode=\"assign\" binding=\"strong\"><int>" + std::to_string(f.index) + "</int></edit>";
        f.index = std::max(f.index, 0);
        plain += "</match>";
        bold += b + "</match>";
        italic += it + "</match>";
        both += bi + "</match>";
        faces.push_back(std::move(f));
    }
    if (set) FcFontSetDestroy(set);
    xml += both + italic + bold + plain + "</fontconfig>";
    FcConfigParseAndLoadFromMemory(FcConfigGetCurrent(), reinterpret_cast<const FcChar8 *>(xml.c_str()), FcTrue);

    // Generic aliases first, as legacy lists its internal fonts, then the faces by name.
    std::vector<Font> out;
    PangoFontMap *map = pango_cairo_font_map_new_for_font_type(CAIRO_FONT_TYPE_FT);
    if (map) {
        pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(map), FcConfigGetCurrent());
        PangoContext *context = pango_font_map_create_context(map);
        for (const char *family : {"Sans-serif", "Serif", "Monospace"})
            for (int k = 0; k < 4; ++k) addAlias(out, context, family, k & 1, k & 2);
        g_object_unref(context);
        g_object_unref(map);
    }
    std::stable_sort(faces.begin(), faces.end(), [](const Font &a, const Font &b) {
        gchar *ka = g_utf8_collate_key(a.name.c_str(), -1), *kb = g_utf8_collate_key(b.name.c_str(), -1);
        const bool less = std::strcmp(ka, kb) < 0;
        g_free(ka);
        g_free(kb);
        return less;
    });
    // Names are unique, as in the legacy engine’s data lists: a repeat becomes "Name #2".
    std::map<std::string, int> seen;
    for (const Font &f : out) seen[f.name] = 1;
    for (Font &f : faces) {
        const int n = ++seen[f.name];
        if (n > 1) f.name += " #" + std::to_string(n);
        out.push_back(std::move(f));
    }
    g_fonts = std::move(out);
    g_loaded = true;
}

void ensure() {
    if (!g_loaded) load();
}

}  // namespace

const std::vector<Font> &fonts() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    ensure();
    return g_fonts;
}

void refreshFonts() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    FcConfigBuildFonts(FcConfigGetCurrent());
    FcInitBringUptoDate();
    load();
}

const Font &standardFont() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    ensure();
    static Font fallback = [] { Font f; f.name = f.lookup = f.family = "Sans-serif"; f.internal = true; return f; }();
    return g_fonts.empty() ? fallback : g_fonts.front();
}

const Font *findFont(const std::string &key) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    ensure();
    if (key.empty()) return nullptr;
    for (const Font &f : g_fonts)
        if (f.name == key) return &f;
    for (const Font &f : g_fonts)
        if (f.lookup == key) return &f;
    for (const Font &f : g_missing)
        if (f.lookup == key || f.name == key) return &f;
    return nullptr;
}

const Font &missingFont(const std::string &fullname, const std::string &family, const std::string &style,
                        const std::string &psname) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const std::string key = fullname + "\037" + family + "\037" + style + "\037" + psname;
    const std::string lookup = "omamissing" + sha256Hex(key.data(), key.size());
    for (const Font &f : g_missing)
        if (f.lookup == lookup) return f;
    Font f;
    f.fullname = fullname;
    f.family = family;
    f.style = style;
    f.psname = psname;
    f.name = !fullname.empty() ? fullname : (family.empty() ? std::string("Missing font") : family) + (style.empty() ? "" : " " + style);
    f.lookup = lookup;
    f.missing = true;
    g_missing.push_back(std::move(f));
    return g_missing.back();
}

const Font &fontForPostScript(const std::string &psname) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    ensure();
    const Font *alias = nullptr;
    for (const Font &f : g_fonts) {
        if (f.psname != psname) continue;
        if (!f.internal) return f;
        if (!alias) alias = &f;
    }
    if (alias) return *alias;
    return missingFont(psname, psname, "", psname);
}

const Font *fontForDescription(const std::string &description) {
    if (const Font *f = findFont(description)) return f;
    PangoFontDescription *desc = pango_font_description_from_string(description.c_str());
    const char *family = desc ? pango_font_description_get_family(desc) : nullptr;
    const Font *found = family ? findFont(family) : nullptr;
    if (desc) pango_font_description_free(desc);
    return found;
}

}  // namespace oma::core::textlayer
