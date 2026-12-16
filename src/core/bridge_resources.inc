// The Brushes, Patterns, Gradients and Swatches panels' libraries, kinds 0 to 3. Included after
// the four libraries.

namespace bridge {

// What a library does, whichever kind it holds.
template <class T>
inline int resourceIndexAfterImport(Library<T> &library, const char *path, const std::function<void(const std::shared_ptr<const Resource<T>> &)> &choose) {
    const auto added = library.import(path);
    if (!added) return -1;
    choose(added);
    return library.index(added);
}

}  // namespace

extern "C" {

int oma_res_count(int kind);
#if BRIDGE_HERE
int oma_res_count(int kind) {
    switch (kind) {
    case 0: return g_brushes.count();
    case 1: return g_patterns.count();
    case 2: return g_gradients.count();
    case 3: return g_palettes.count();
    default: return 0;
    }
}
#endif
const char *oma_res_name(int kind, int i);
#if BRIDGE_HERE
const char *oma_res_name(int kind, int i) {
    switch (kind) {
    case 0: return brushAt(i) ? brushAt(i)->data.name.c_str() : nullptr;
    case 1: return oma_pattern_name(i);
    case 2: return g_gradients.at(i) ? g_gradients.at(i)->data.name.c_str() : nullptr;
    case 3: return g_palettes.at(i) ? g_palettes.at(i)->data.name.c_str() : nullptr;
    default: return nullptr;
    }
}
#endif
int oma_res_current(int kind);
#if BRIDGE_HERE
int oma_res_current(int kind) {
    switch (kind) {
    case 0: return g_brushes.index(g_brushes.get().current);
    case 1: return g_patterns.index(g_patterns.get().current);
    case 2: return g_gradients.index(g_gradients.get().current);
    case 3: return g_palettes.index(g_palettes.get().current);
    default: return -1;
    }
}
#endif
// Choosing a brush brings its size, spacing and hardness; choosing a gradient gives it to the
// Gradient tool.
int oma_res_select(int kind, int i);
#if BRIDGE_HERE
int oma_res_select(int kind, int i) {
    switch (kind) {
    case 0:
        if (!brushAt(i)) return 1;
        selectBrush(brushAt(i));
        return 0;
    case 1:
        if (!g_patterns.at(i)) return 1;
        g_patterns.current = g_patterns.at(i);
        return 0;
    case 2:
        if (!g_gradients.at(i)) return 1;
        g_gradients.current = g_gradients.at(i);
        g_gradientTool.library = true;
        return 0;
    case 3:
        if (!g_palettes.at(i)) return 1;
        g_palettes.current = g_palettes.at(i);
        return 0;
    default: return 1;
    }
}
#endif
int oma_res_deletable(int kind, int i);
#if BRIDGE_HERE
int oma_res_deletable(int kind, int i) {
    switch (kind) {
    case 0: return g_brushes.deletable(i);
    case 1: return g_patterns.deletable(i);
    case 2: return g_gradients.deletable(i);
    case 3: return g_palettes.deletable(i);
    default: return 0;
    }
}
#endif
// Deleting removes the file, and with it everything the file held (a PSD set holds several).
int oma_res_delete(int kind, int i);
#if BRIDGE_HERE
int oma_res_delete(int kind, int i) {
    switch (kind) {
    case 0: return g_brushes.remove(i);
    case 1: return g_patterns.remove(i);
    case 2: return g_gradients.remove(i);
    case 3: return g_palettes.remove(i);
    default: return 1;
    }
}
#endif
// A copy goes into the library's folder, so it is there next time; what it holds first is chosen.
int oma_res_import(int kind, const char *path);
#if BRIDGE_HERE
int oma_res_import(int kind, const char *path) {
    switch (kind) {
    case 0: return resourceIndexAfterImport<Brush>(g_brushes, path, [](const BrushEntryPtr &e) { selectBrush(e); });
    case 1: return resourceIndexAfterImport<Pattern>(g_patterns, path, [](const PatternEntryPtr &e) { g_patterns.current = e; });
    case 2:
        return resourceIndexAfterImport<Gradient>(g_gradients, path, [](const GradientEntryPtr &e) {
            g_gradients.current = e;
            g_gradientTool.library = true;
        });
    case 3: return resourceIndexAfterImport<Palette>(g_palettes, path, [](const PaletteEntryPtr &e) { g_palettes.current = e; });
    default: return -1;
    }
}
#endif
// Premultiplied BGRA in sRGB bytes: a brush's coverage in black (a colour tip in its colours), a
// pattern's tile, a gradient's strip, a palette's grid of colours.
int oma_res_thumbnail(int kind, int i, int maxW, int maxH, unsigned char *dest, int *outW, int *outH);
#if BRIDGE_HERE
int oma_res_thumbnail(int kind, int i, int maxW, int maxH, unsigned char *dest, int *outW, int *outH) {
    if (!dest || !outW || !outH || maxW < 1 || maxH < 1) return 1;
    if (kind == 0) {
        const BrushEntryPtr entry = brushAt(i);
        if (!entry) return 1;
        const BrushBitmap face = brushFace(entry->data);
        if (!face.valid()) return 1;
        tipThumbnail(face, true, maxW, maxH, dest, outW, outH);
        return 0;
    }
    std::vector<float> linear(std::size_t(maxW) * maxH * 4);
    int w = 0, h = 0;
    if (oma_res_thumbnail_linear(kind, i, maxW, maxH, linear.data(), &w, &h)) return 1;
    for (std::size_t p = 0; p < std::size_t(w) * h; ++p) {
        const float a = std::clamp(linear[p * 4 + 3], 0.f, 1.f);
        for (int k = 0; k < 3; ++k) dest[p * 4 + 2 - std::size_t(k)] = (unsigned char)std::lround(srgbEncode(std::clamp(linear[p * 4 + std::size_t(k)], 0.f, 1.f)) * a * 255);
        dest[p * 4 + 3] = (unsigned char)std::lround(a * 255);
    }
    *outW = w;
    *outH = h;
    return 0;
}
#endif
// Linear sRGB with straight alpha, for the interface's colour pipeline. Brush coverage is data, not
// colour, and has no linear thumbnail.
int oma_res_thumbnail_linear(int kind, int i, int maxW, int maxH, float *dest, int *outW, int *outH);
#if BRIDGE_HERE
int oma_res_thumbnail_linear(int kind, int i, int maxW, int maxH, float *dest, int *outW, int *outH) {
    if (kind == 1) {
        const PatternEntryPtr entry = g_patterns.at(i);
        return entry ? patternThumbnailLinear(entry->data, maxW, maxH, dest, outW, outH) : 1;
    }
    if (kind == 2) {
        const GradientEntryPtr entry = g_gradients.at(i);
        if (!entry || gradientStripLinear(entry->data, maxW, maxH, dest)) return 1;
        if (outW) *outW = maxW;
        if (outH) *outH = maxH;
        return 0;
    }
    if (kind == 3) {
        const PaletteEntryPtr entry = g_palettes.at(i);
        return entry ? paletteThumbnailLinear(entry->data, maxW, maxH, dest, outW, outH) : 1;
    }
    return 1;
}
#endif

}  // extern "C"
