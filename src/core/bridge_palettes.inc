// The Swatches panel's palettes: stock palettes, read only, and the user's own in the profile's
// palettes folder (the .gpl format), each edit saved to its file at once. Included after
// bridge_library.inc.

#include "palettes.h"

namespace oma::core {
using PaletteEntryPtr = std::shared_ptr<const Resource<Palette>>;
}  // namespace oma::core

namespace bridge {

template <>
struct Traits<Palette> {
    static constexpr const char *folder = "palettes", *noun = "palette";
    static constexpr const char *unreadable = "That file is not a palette OmaImage can read (.gpl).";
    static const std::string &name(const Palette &p) { return p.name; }
    static void rename(Palette &p, const std::string &name) { p.name = name; }
    static std::vector<Palette> read(const fs::path &path) {
        std::string bytes;
        Palette p;
        if (lowerExtension(path) != ".gpl" || !readWhole(path, &bytes, 16ull << 20) || !readGpl(bytes, &p)) return {};
        return {p};
    }
    static std::string write(const Palette &p) { return writeGpl(p); }
    static const char *extension(const Palette &) { return ".gpl"; }
    static bool sameKind(const Palette &, const Palette &) { return true; }
    static std::vector<Palette> stock() { return stockPalettes(); }
};

inline Library<Palette> g_palettes;

// A palette the user can change: their own .gpl in the palettes folder.
inline bool paletteWritable(int p) {
    const PaletteEntryPtr entry = g_palettes.at(p);
    return entry && g_palettes.deletable(p) && lowerExtension(entry->file) == ".gpl";
}

// A swatch's name: one line of UTF-8, at most 255 bytes; "Untitled" when there is none.
inline std::string swatchName(const char *name) {
    std::string s = name ? name : "";
    std::replace(s.begin(), s.end(), '\n', ' ');
    std::replace(s.begin(), s.end(), '\r', ' ');
    std::replace(s.begin(), s.end(), '\t', ' ');
    if (!validUtf8Name(s)) s.clear();
    if (s.size() > 255) {
        s.resize(255);
        while (!s.empty() && (uint8_t(s.back()) & 0xc0) == 0x80) s.pop_back();
        if (!s.empty() && uint8_t(s.back()) >= 0xc0) s.pop_back();
    }
    const auto first = s.find_first_not_of(' ');
    s = first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(' ') - first + 1);
    return s.empty() ? "Untitled" : s;
}

// Writes a changed palette over its file and puts it in the library in place of the old one.
inline bool storePalette(int p, Palette next) {
    if (!paletteWritable(p)) return false;
    const PaletteEntryPtr old = g_palettes.at(p);
    auto saved = std::make_shared<Resource<Palette>>();
    saved->data = std::move(next);
    saved->file = old->file;
    if (!writeAtomically(saved->file, writeGpl(saved->data))) {
        refuse("Could not save the swatches. Check that the palettes folder is writable and try again.");
        return false;
    }
    g_palettes.entries[std::size_t(p)] = saved;
    if (g_palettes.current == old) g_palettes.current = saved;
    return true;
}

// The palette as a grid of its colours, in its own columns where it names them, fitted to the
// size asked for; linear sRGB, opaque.
inline int paletteThumbnailLinear(const Palette &p, int maxW, int maxH, float *dest, int *outW, int *outH) {
    const int n = int(p.swatches.size());
    if (!dest || maxW < 1 || maxH < 1 || n < 1) return 1;
    const int columns = std::clamp(p.columns > 0 ? p.columns : int(std::ceil(std::sqrt(double(n)))), 1, n);
    const int rows = (n + columns - 1) / columns;
    const int cell = std::max(1, std::min(maxW / columns, maxH / rows));
    const int w = std::min(maxW, cell * columns), h = std::min(maxH, cell * rows);
    std::fill(dest, dest + std::size_t(w) * h * 4, 0.f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int i = (y / cell) * columns + x / cell;
            if (i >= n) continue;
            float *d = dest + (std::size_t(y) * w + std::size_t(x)) * 4;
            for (int k = 0; k < 3; ++k) d[k] = srgbDecode(float(p.swatches[std::size_t(i)].rgb[k]));
            d[3] = 1;
        }
    if (outW) *outW = w;
    if (outH) *outH = h;
    return 0;
}

}  // namespace

extern "C" {

int oma_palette_entry_count(int p);
#if BRIDGE_HERE
int oma_palette_entry_count(int p) {
    const PaletteEntryPtr entry = g_palettes.at(p);
    return entry ? int(entry->data.swatches.size()) : 0;
}
#endif

int oma_palette_entry(int p, int i, double *r, double *g, double *b, const char **name);
#if BRIDGE_HERE
int oma_palette_entry(int p, int i, double *r, double *g, double *b, const char **name) {
    const PaletteEntryPtr entry = g_palettes.at(p);
    if (!entry || i < 0 || i >= int(entry->data.swatches.size())) return 1;
    const Swatch &w = entry->data.swatches[std::size_t(i)];
    if (r) *r = w.rgb[0];
    if (g) *g = w.rgb[1];
    if (b) *b = w.rgb[2];
    if (name) *name = w.name.c_str();
    return 0;
}
#endif

int oma_palette_writable(int p);
#if BRIDGE_HERE
int oma_palette_writable(int p) { return paletteWritable(p); }
#endif

int oma_palette_add(int p, double r, double g, double b, const char *name);
#if BRIDGE_HERE
int oma_palette_add(int p, double r, double g, double b, const char *name) {
    if (!paletteWritable(p)) return -1;
    Palette next = g_palettes.at(p)->data;
    if (next.swatches.size() >= 65536) {
        refuse("This palette is full.");
        return -1;
    }
    Swatch w;
    w.rgb[0] = swatchValue(r);
    w.rgb[1] = swatchValue(g);
    w.rgb[2] = swatchValue(b);
    w.name = swatchName(name);
    next.swatches.push_back(std::move(w));
    const int index = int(next.swatches.size()) - 1;
    return storePalette(p, std::move(next)) ? index : -1;
}
#endif

int oma_palette_remove(int p, int i);
#if BRIDGE_HERE
int oma_palette_remove(int p, int i) {
    if (!paletteWritable(p) || i < 0 || i >= oma_palette_entry_count(p)) return 1;
    Palette next = g_palettes.at(p)->data;
    next.swatches.erase(next.swatches.begin() + i);
    return storePalette(p, std::move(next)) ? 0 : 1;
}
#endif

int oma_palette_set_entry(int p, int i, double r, double g, double b, const char *name);
#if BRIDGE_HERE
int oma_palette_set_entry(int p, int i, double r, double g, double b, const char *name) {
    if (!paletteWritable(p) || i < 0 || i >= oma_palette_entry_count(p)) return 1;
    Palette next = g_palettes.at(p)->data;
    Swatch &w = next.swatches[std::size_t(i)];
    w.rgb[0] = swatchValue(r);
    w.rgb[1] = swatchValue(g);
    w.rgb[2] = swatchValue(b);
    w.name = swatchName(name);
    return storePalette(p, std::move(next)) ? 0 : 1;
}
#endif

// A new, empty palette in the user's folder, under the name or, when that is taken, the name and
// the next free number. Its index once the library is sorted.
int oma_palette_new(const char *name);
#if BRIDGE_HERE
int oma_palette_new(const char *name) {
    const std::string base = name && *name ? swatchName(name) : "My Swatches";
    std::string label = base;
    g_palettes.get();
    for (int n = 2;; ++n) {
        bool taken = false;
        for (const PaletteEntryPtr &e : g_palettes.entries) taken = taken || e->data.name == label;
        if (!taken) break;
        label = base + " #" + std::to_string(n);
    }
    Palette fresh;
    fresh.name = label;
    char message[512];
    const PaletteEntryPtr saved = g_palettes.save(fresh, nullptr, true, label.c_str(), message, int(sizeof message));
    if (!saved) {
        refuse(message);
        return -1;
    }
    return g_palettes.index(saved);
}
#endif

}  // extern "C"
