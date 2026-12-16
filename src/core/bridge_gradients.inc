// The gradient library: stock gradients and the user's own in the profile's gradients folder
// (the .ggr format, and SVG gradients, which edits save as .ggr copies), the Gradients panel's editor,
// and the gradient the Gradient tool draws with. Included after bridge_library.inc.

#include "gradients.h"

namespace oma::core {
using GradientEntryPtr = std::shared_ptr<const Resource<Gradient>>;
}  // namespace oma::core

namespace bridge {

template <>
struct Traits<Gradient> {
    static constexpr const char *folder = "gradients", *noun = "gradient";
    static constexpr const char *unreadable = "That file holds no gradients OmaImage can read (.ggr or SVG).";
    static const std::string &name(const Gradient &g) { return g.name; }
    static void rename(Gradient &g, const std::string &name) { g.name = name; }
    static std::vector<Gradient> read(const fs::path &path) {
        const std::string ext = lowerExtension(path);
        std::string bytes;
        if ((ext != ".ggr" && ext != ".svg") || !readWhole(path, &bytes, 64ull << 20)) return {};
        if (ext == ".svg") return readSvgGradients(bytes, path.stem().string());
        Gradient g;
        return readGgr(bytes, &g) && g.valid() ? std::vector<Gradient>{g} : std::vector<Gradient>{};
    }
    static std::string write(const Gradient &g) { return g.valid() ? writeGgr(g) : std::string(); }
    static const char *extension(const Gradient &) { return ".ggr"; }
    static bool sameKind(const Gradient &, const Gradient &) { return true; }
    static std::vector<Gradient> stock() { return stockGradients(); }
};

inline Library<Gradient> g_gradients;

struct GradientToolSettings {
    int type = 0;          // 0 linear, 1 radial
    bool library = false;  // the panel's gradient, else foreground to background
};
inline GradientToolSettings g_gradientTool;

// The gradient the Gradient tool draws with.
inline Gradient toolGradient() {
    if (g_gradientTool.library)
        if (const GradientEntryPtr current = g_gradients.get().current) return current->data;
    Gradient fgbg = newGradient("Foreground to Background");
    fgbg.segments[0].leftSource = SourceForeground;
    fgbg.segments[0].rightSource = SourceBackground;
    return fgbg;
}

// A strip of the gradient, as linear sRGB with straight alpha, sampled at x / (w - 1).
inline int gradientStripLinear(const Gradient &g, int w, int h, float *dest) {
    if (!dest || w < 2 || w > 4096 || h < 1 || h > 512 || g.segments.empty()) return 1;
    const Engine &e = engine();
    for (int x = 0; x < w; ++x) {
        double rgba[4];
        gradientColour(g, double(x) / (w - 1), e.foreground, e.background, rgba);
        float *d = dest + std::size_t(x) * 4;
        for (int k = 0; k < 3; ++k) d[k] = srgbDecode(float(rgba[k]));
        d[3] = float(std::clamp(rgba[3], 0.0, 1.0));
    }
    for (int y = 1; y < h; ++y) std::copy_n(dest, std::size_t(w) * 4, dest + std::size_t(y) * w * 4);
    return 0;
}

}  // namespace

// A private gradient the Gradients panel edits.
struct OmaGradientEditor {
    Gradient gradient;
    GradientEntryPtr source;
};

extern "C" {

void oma_gradient_set_type(int t);
#if BRIDGE_HERE
void oma_gradient_set_type(int t) { g_gradientTool.type = t ? 1 : 0; }
#endif
int oma_gradient_get_type(void);
#if BRIDGE_HERE
int oma_gradient_get_type(void) { return g_gradientTool.type; }
#endif
void oma_gradient_set_library(int on);
#if BRIDGE_HERE
void oma_gradient_set_library(int on) { g_gradientTool.library = on != 0; }
#endif
int oma_gradient_get_library(void);
#if BRIDGE_HERE
int oma_gradient_get_library(void) { return g_gradientTool.library; }
#endif

OmaGradientEditor *oma_gradient_editor_new(int i);
#if BRIDGE_HERE
OmaGradientEditor *oma_gradient_editor_new(int i) {
    const GradientEntryPtr source = i == -1 ? nullptr : g_gradients.at(i);
    if (i != -1 && !source) return nullptr;
    auto *e = new OmaGradientEditor;
    e->gradient = source ? source->data : newGradient("Custom Gradient");
    e->source = source;
    return e;
}
#endif
void oma_gradient_editor_free(OmaGradientEditor *e);
#if BRIDGE_HERE
void oma_gradient_editor_free(OmaGradientEditor *e) { delete e; }
#endif
int oma_gradient_editor_can_update(OmaGradientEditor *e);
#if BRIDGE_HERE
int oma_gradient_editor_can_update(OmaGradientEditor *e) { return e && g_gradients.canUpdate(e->source, e->gradient); }
#endif
int oma_gradient_editor_count(OmaGradientEditor *e);
#if BRIDGE_HERE
int oma_gradient_editor_count(OmaGradientEditor *e) { return e ? int(e->gradient.segments.size()) + 1 : 0; }
#endif
// A stop: where it is, the colours arriving and leaving (as painted), and the segment it starts.
int oma_gradient_editor_get(OmaGradientEditor *e, int i, OmaGradientStop *spec);
#if BRIDGE_HERE
int oma_gradient_editor_get(OmaGradientEditor *e, int i, OmaGradientStop *spec) {
    if (!e || !spec || i < 0 || i >= oma_gradient_editor_count(e)) return 1;
    const auto &segments = e->gradient.segments;
    const GradientSegment *right = i < int(segments.size()) ? &segments[std::size_t(i)] : nullptr;
    const GradientSegment *left = i > 0 ? &segments[std::size_t(i) - 1] : nullptr;
    const Engine &en = engine();
    if (left) segmentColour(*left, true, en.foreground, en.background, spec->left_rgba);
    else segmentColour(*right, false, en.foreground, en.background, spec->left_rgba);
    if (right) segmentColour(*right, false, en.foreground, en.background, spec->right_rgba);
    else segmentColour(*left, true, en.foreground, en.background, spec->right_rgba);
    spec->position = right ? right->left : 1.0;
    spec->left_source = left ? left->rightSource : right->leftSource;
    spec->right_source = right ? right->leftSource : left->rightSource;
    spec->blend = right ? right->blend : 0;
    spec->coloring = right ? right->colouring : 0;
    spec->midpoint = right && right->right > right->left ? (right->middle - right->left) / (right->right - right->left) : 0.5;
    return 0;
}
#endif
int oma_gradient_editor_move(OmaGradientEditor *e, int i, double position);
#if BRIDGE_HERE
int oma_gradient_editor_move(OmaGradientEditor *e, int i, double position) {
    return e && gradientMoveStop(e->gradient, i, position) ? 0 : 1;
}
#endif
int oma_gradient_editor_color(OmaGradientEditor *e, int i, int side, const double rgba[4], int opacityOnly);
#if BRIDGE_HERE
int oma_gradient_editor_color(OmaGradientEditor *e, int i, int side, const double rgba[4], int opacityOnly) {
    const Engine &en = engine();
    return e && gradientSetColour(e->gradient, i, side, rgba, opacityOnly != 0, en.foreground, en.background) ? 0 : 1;
}
#endif
int oma_gradient_editor_add(OmaGradientEditor *e, double position);
#if BRIDGE_HERE
int oma_gradient_editor_add(OmaGradientEditor *e, double position) {
    const Engine &en = engine();
    return e ? gradientAddStop(e->gradient, position, en.foreground, en.background) : -1;
}
#endif
int oma_gradient_editor_remove(OmaGradientEditor *e, int i);
#if BRIDGE_HERE
int oma_gradient_editor_remove(OmaGradientEditor *e, int i) { return e && gradientRemoveStop(e->gradient, i) ? 0 : 1; }
#endif
int oma_gradient_editor_transition(OmaGradientEditor *e, int i, int blend, int coloring, double midpoint);
#if BRIDGE_HERE
int oma_gradient_editor_transition(OmaGradientEditor *e, int i, int blend, int coloring, double midpoint) {
    return e && gradientSetTransition(e->gradient, i, blend, coloring, midpoint) ? 0 : 1;
}
#endif
// Premultiplied BGRA in sRGB bytes, each column the gradient at x / (width - 1).
int oma_gradient_editor_preview(OmaGradientEditor *e, int width, int height, unsigned char *dest);
#if BRIDGE_HERE
int oma_gradient_editor_preview(OmaGradientEditor *e, int width, int height, unsigned char *dest) {
    if (!e || !dest || width < 2 || width > 4096 || height < 1 || height > 512) return 1;
    const Engine &en = engine();
    for (int x = 0; x < width; ++x) {
        double rgba[4];
        gradientColour(e->gradient, double(x) / (width - 1), en.foreground, en.background, rgba);
        const double a = std::clamp(rgba[3], 0.0, 1.0);
        for (int k = 0; k < 3; ++k) dest[4 * x + 2 - k] = (unsigned char)std::lround(std::clamp(rgba[k], 0.0, 1.0) * a * 255);
        dest[4 * x + 3] = (unsigned char)std::lround(a * 255);
    }
    for (int y = 1; y < height; ++y) std::copy_n(dest, std::size_t(width) * 4, dest + std::size_t(y) * width * 4);
    return 0;
}
#endif
int oma_gradient_editor_preview_linear(OmaGradientEditor *e, int width, int height, float *dest);
#if BRIDGE_HERE
int oma_gradient_editor_preview_linear(OmaGradientEditor *e, int width, int height, float *dest) {
    return e ? gradientStripLinear(e->gradient, width, height, dest) : 1;
}
#endif
// Saving chooses the gradient and gives it to the Gradient tool.
int oma_gradient_editor_save(OmaGradientEditor *e, const char *name, int asCopy, char *message, int size);
#if BRIDGE_HERE
int oma_gradient_editor_save(OmaGradientEditor *e, const char *name, int asCopy, char *message, int size) {
    if (!e) {
        say(message, size, "There is no gradient to save.");
        return -1;
    }
    const GradientEntryPtr saved = g_gradients.save(e->gradient, e->source, asCopy != 0, name, message, size);
    if (!saved) return -1;
    g_gradients.current = saved;
    g_gradientTool.library = true;
    return g_gradients.index(saved);
}
#endif
int oma_gradient_editor_checkpoint(OmaGradientEditor *e, const char *path, char *message, int size);
#if BRIDGE_HERE
int oma_gradient_editor_checkpoint(OmaGradientEditor *e, const char *path, char *message, int size) {
    say(message, size, "");
    if (!e || !path || path[0] != '/' || lowerExtension(path) != ".ggr") {
        say(message, size, "Choose a new native file for this resource snapshot.");
        return 1;
    }
    Gradient copy = e->gradient;
    if (copy.name.empty()) copy.name = "Recovery draft";
    if (!writeExclusive(path, writeGgr(copy))) {
        say(message, size, "The resource snapshot could not be written.");
        return 1;
    }
    return 0;
}
#endif
OmaGradientEditor *oma_gradient_editor_restore(const char *path, char *message, int size);
#if BRIDGE_HERE
OmaGradientEditor *oma_gradient_editor_restore(const char *path, char *message, int size) {
    say(message, size, "");
    std::string bytes;
    Gradient g;
    if (!readSnapshot(path, {".ggr"}, &bytes) || !readGgr(bytes, &g) || !g.valid()) {
        say(message, size, "The resource snapshot is incomplete, too large or invalid.");
        return nullptr;
    }
    auto *e = new OmaGradientEditor;
    e->gradient = std::move(g);
    return e;
}
#endif

}  // extern "C"
