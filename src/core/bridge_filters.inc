// Filter sessions: one at a time, on one layer. A filter on a pixel layer (oma_filter_begin) or
// an edited Smart Filter shows live without a history step; a commit makes it one undo step and a
// cancel puts back exactly what was there. A pixel layer's filter works through the selection, at
// the session's opacity.

#include "../common/gaussian.h"

namespace bridge {

struct FilterSession {
    Document *document = nullptr;
    int layer = -1;
    int filter = -1;       // the Smart Filter being edited, in the reference editor’s list order; -1 none
    std::string op, title, classId;
    std::shared_ptr<const DocumentState> before;   // the document when the session opened
    Document::CompositeCheckpoint originalComposite;
    SmartFilterStackPtr nativePreview;
    std::shared_ptr<psd::Descriptor> settings;     // the filter's settings as edited
    std::vector<filters::Param> params;
    double opacity = 1;
    int blend = 0;
    int layerBlend = 0;    // an adjustment layer's blend mode when its settings opened
    bool changed = false;
    uint64_t previewTicket = 0;   // posted slider update for this session
    const filters::PixelOp *pixel = nullptr;      // a pixel layer's filter
    std::vector<double> values;                  // and its settings
    mutable std::vector<float> gaussianTile;     // reused only for this live pixel-filter session
    mutable bool gaussianSelectionKnown = false, gaussianUnselectedReady = false;
    mutable Rect gaussianSelection;
    mutable Surface gaussianUnselected;          // the old mixer's zero-coverage result, shared between updates
    std::shared_ptr<filters::AdjustmentEditor> adjustment;   // an adjustment layer's settings
    bool adjusting = false;
    bool onPixels = false;                            // the adjustment runs on a pixel layer's own pixels
    bool psClass = false;                             // a PSD filter (settings, params) on a pixel layer's pixels
    bool fade = false;                                // Edit > Fade of the last filter commit
    std::shared_ptr<const DocumentState> restore;    // what a Fade's cancel puts back
    filters::MenuContext menu;                        // the colours and seed a Filter menu filter draws with
    // A filter being added to a Smart Object's Smart Filters (the top of its list): its menu name
    // and the colours it is applied with (0..255), as PSD records them.
    bool adding = false;
    // The preview split: the original on the left (or top) of the line at position, canvas pixels.
    bool split = false, splitVertical = true;
    int splitAt = 0;
    std::string entryName;
    // A Smart Filter whose dialog edits a record (Levels, Curves...): the adjustment editor drives
    // it, and its settings are the record said as the reference editor’s.
    bool smartAdjust = false;
    double foreground[3] = {0, 0, 0}, background[3] = {255, 255, 255};
};

// Edit > Fade: the last pixel filter commit, which Fade can run again at another opacity and blend.
// It lasts while the document is exactly as that commit (or a Fade of it) left it.
struct FadeStash {
    Document *document = nullptr;
    int layer = -1;
    const filters::PixelOp *pixel = nullptr;
    std::string op, title;
    std::vector<double> values;
    bool adjusting = false;                           // or an adjustment, with its record
    filters::AdjustmentRecord record;
    std::shared_ptr<const psd::Descriptor> settings;  // or a PSD filter, with its settings
    double opacity = 1;
    int blend = 0;
    std::shared_ptr<const DocumentState> before, after;
    filters::MenuContext menu;
    std::vector<float> equalize;                      // Equalize's measured curve, for Fade to draw it again
};

inline FadeStash &fadeStash() {
    static FadeStash stash;
    return stash;
}

inline bool fadeAvailable() {
    const FadeStash &f = fadeStash();
    Document *d = doc();
    return (f.pixel || f.adjusting || f.settings) && f.document && f.document == d && f.after && d->snapshot() == f.after && f.before && d->undoCount() > 0 &&
           findLayer(*f.after, f.layer);
}

// The session works on a pixel layer's own pixels (a filter, an adjustment, a PSD filter).
inline bool onLayerPixels(const FilterSession &s) { return s.pixel || s.onPixels || s.psClass; }

// The Filter menu's operations that run as the original filter of that class, and its title.
// Some start from another setting than the reference editor’s default (Radial Blur's Zoom).
struct ClassOp { const char *op, *classId, *title, *preset = nullptr; double presetValue = 0; };
inline const ClassOp *classOp(const std::string &op) {
    static const ClassOp table[] = {
        {"gegl:box-blur", "boxblur", "Box Blur"}, {"oma:ps-box-blur", "boxblur", "Box Blur"},
        {"gegl:motion-blur-linear", "MtnB", "Motion Blur"}, {"oma:ps-motion-blur", "MtnB", "Motion Blur"},
        {"gegl:median-blur", "Mdn ", "Median"}, {"oma:ps-median", "Mdn ", "Median"},
        {"gegl:pixelize", "Msc ", "Mosaic"}, {"oma:ps-mosaic", "Msc ", "Mosaic"},
        {"oma:ps-crystallize", "Crst", "Crystallize"},
        {"oma:ps-smart-sharpen", "smartSharpen", "Smart Sharpen"},
        {"gegl:unsharp-mask", "UnsM", "Unsharp Mask"}, {"oma:ps-unsharp-mask", "UnsM", "Unsharp Mask"},
        {"gegl:emboss", "Embs", "Emboss"}, {"oma:ps-emboss", "Embs", "Emboss"},
        {"gegl:edge", "FndE", "Find Edges"}, {"oma:ps-find-edges", "FndE", "Find Edges"},
        {"gegl:high-pass", "HghP", "High Pass"}, {"oma:ps-high-pass", "HghP", "High Pass"},
        {"gegl:gaussian-blur-selective", "surfaceBlur", "Surface Blur"}, {"oma:ps-surface-blur", "surfaceBlur", "Surface Blur"},
        {"oma:ps-minimum", "Mnm ", "Minimum"}, {"oma:ps-maximum", "Mxm ", "Maximum"},
        {"oma:ps-dust-scratches", "DstS", "Dust & Scratches"}, {"oma:ps-offset", "Ofst", "Offset"},
        {"oma:ps-facet", "Fct ", "Facet"},
        {"gegl:lens-blur", "Bokh", "Lens Blur"}, {"oma:ps-lens-blur", "Bokh", "Lens Blur"},
        {"gegl:motion-blur-circular", "RdlB", "Radial Blur"}, {"oma:ps-radial-blur", "RdlB", "Radial Blur"},
        {"gegl:motion-blur-zoom", "RdlB", "Radial Blur", "method", 1},
        {"gegl:bilateral-filter", "SmrB", "Smart Blur"}, {"oma:ps-smart-blur", "SmrB", "Smart Blur"},
        {"gegl:polar-coordinates", "Plr ", "Polar Coordinates"}, {"oma:ps-polar-coordinates", "Plr ", "Polar Coordinates"},
        {"gegl:ripple", "Rple", "Ripple"}, {"oma:ps-ripple", "Rple", "Ripple"},
        {"gegl:spherize", "Sphr", "Spherize"}, {"oma:ps-spherize", "Sphr", "Spherize"},
        {"gegl:whirl-pinch", "Twrl", "Twirl"}, {"oma:ps-twirl", "Twrl", "Twirl"}, {"oma:ps-pinch", "Pnch", "Pinch"},
        {"gegl:waves", "Wave", "Wave"}, {"oma:ps-wave", "Wave", "Wave"},
        {"gegl:noise-rgb", "AdNs", "Add Noise"}, {"oma:ps-add-noise", "AdNs", "Add Noise"},
        {"gegl:noise-reduction", "denoise", "Reduce Noise"}, {"oma:ps-reduce-noise", "denoise", "Reduce Noise"},
        {"gegl:newsprint", "ClrH", "Color Halftone"}, {"oma:ps-color-halftone", "ClrH", "Color Halftone"},
        {"gegl:plasma", "Clds", "Clouds"}, {"oma:ps-clouds", "Clds", "Clouds"},
        {"gegl:lens-flare", "LnsF", "Lens Flare"}, {"oma:ps-lens-flare", "LnsF", "Lens Flare"},
        {"gegl:oilify", "oilPaint", "Oil Paint"}, {"oma:ps-oil-paint", "oilPaint", "Oil Paint"},
        {"gegl:wind", "Wnd ", "Wind"}, {"oma:ps-wind", "Wnd ", "Wind"},
        {"gegl:deinterlace", "Dntr", "De-Interlace"}, {"oma:ps-de-interlace", "Dntr", "De-Interlace"}};
    for (const ClassOp &c : table)
        if (op == c.op) return &c;
    return nullptr;
}

// A filterFX entry for a PSD filter's settings: its Fltr, or for the filters PSD keys
// by id alone (Find Edges, Facet), its filterID.
inline psd::Descriptor filterItem(const psd::Descriptor &settings) {
    psd::Descriptor item;
    item.classId = "filterFX";
    psd::DescriptorValue v;
    if (settings.classId == "FndE" || settings.classId == "Fct ") {
        const std::string &c = settings.classId;
        v.kind = psd::DescriptorValue::Integer;
        v.integer = int64_t(uint32_t(uint8_t(c[0])) << 24 | uint32_t(uint8_t(c[1])) << 16 | uint32_t(uint8_t(c[2])) << 8 | uint8_t(c[3]));
        v.number = double(v.integer);
        item.items.emplace_back("filterID", std::move(v));
    } else {
        v.kind = psd::DescriptorValue::Object;
        v.object = std::make_shared<psd::Descriptor>(settings);
        item.items.emplace_back("Fltr", std::move(v));
    }
    return item;
}

// The interface's blend index (the reference editor’s list, as styleedit names it) as a blend.
inline Blend sessionBlend(int index) {
    static const Blend modes[] = {Blend::Normal, Blend::Dissolve, Blend::Darken, Blend::Multiply, Blend::ColorBurn,
                                  Blend::LinearBurn, Blend::Lighten, Blend::Screen, Blend::ColorDodge, Blend::LinearDodge,
                                  Blend::Overlay, Blend::SoftLight, Blend::HardLight, Blend::VividLight, Blend::LinearLight,
                                  Blend::PinLight, Blend::HardMix, Blend::Difference, Blend::Exclusion, Blend::Subtract,
                                  Blend::Divide, Blend::Hue, Blend::Saturation, Blend::Color, Blend::Luminosity};
    return index >= 0 && index < int(std::size(modes)) ? modes[index] : Blend::Normal;
}

// Dissolve's choice for a pixel: the same pattern every time it is drawn.
inline float dissolveNoise(int x, int y) {
    uint32_t h = uint32_t(x) * 0x9E3779B1u ^ uint32_t(y) * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return float(h >> 8) / float(1u << 24);
}

inline FilterSession &filterSession() {
    static FilterSession session;
    return session;
}

inline void forgetDocumentFilters(const Document &d) {
    if (filterSession().document == &d) filterSession() = {};
    if (fadeStash().document == &d) fadeStash() = {};
}

inline bool hasFilterSession(const Document &d) {
    const FilterSession &s = filterSession();
    return s.document == &d && findLayer(d.state(), s.layer);
}

inline bool filterSessionLive() {
    Document *d = doc();
    return d && hasFilterSession(*d);
}

inline Document *filterOwner() {
    for (const auto &d : engine().documents)
        if (hasFilterSession(*d)) return d.get();
    return nullptr;
}

inline FilterSession &startFilterSession(Document *d, int layer) {
    FilterSession &s = filterSession();
    if (s.document) oma_filter_cancel();
    s.document = d;
    s.layer = layer;
    s.originalComposite = d->checkpointComposite();
    return s;
}

// The operation a PSD filter class runs as here (the old engine's names, which the
// interface's dialogs know).
inline const char *smartFilterOp(const std::string &classId) {
    static const std::pair<const char *, const char *> ops[] = {
        {"GsnB", "oma:ps-gaussian-blur"}, {"BanW", "oma:ps-black-white"}, {"ClrB", "oma:ps-color-balance"}, {"Crvs", "oma:ps-curves"},
        {"Lvls", "gimp:levels"}, {"HStr", "oma:ps-hue-saturation"}, {"BrgC", "oma:ps-brightness-contrast"}, {"Exps", "oma:ps-exposure"},
        {"vibrance", "oma:vibrance"}, {"ChnM", "oma:ps-channel-mixer"}, {"photoFilter", "oma:ps-photo-filter"},
        {"SlcC", "oma:ps-selective-color"}, {"Pstr", "oma:ps-posterize"}, {"Thrs", "oma:ps-threshold"}, {"Invr", "gegl:invert-gamma"},
        {"UnsM", "oma:ps-unsharp-mask"}, {"HghP", "oma:ps-high-pass"}, {"Mdn ", "oma:ps-median"}, {"MtnB", "oma:ps-motion-blur"},
        {"boxblur", "oma:ps-box-blur"}, {"Mnm ", "oma:ps-minimum"}, {"Mxm ", "oma:ps-maximum"}, {"DstS", "oma:ps-dust-scratches"},
        {"Msc ", "oma:ps-mosaic"}, {"Ofst", "oma:ps-offset"}, {"surfaceBlur", "oma:ps-surface-blur"},
        {"Crst", "oma:ps-crystallize"}, {"Dspl", "oma:ps-displace"}, {"AdNs", "oma:ps-add-noise"}, {"RdlB", "oma:ps-radial-blur"},
        {"smartSharpen", "oma:ps-smart-sharpen"}, {"Embs", "oma:ps-emboss"}, {"FndE", "oma:ps-find-edges"}, {"Fct ", "oma:ps-facet"}};
    for (const auto &[id, op] : ops)
        if (classId == id) return op;
    return "oma:ps-filter";
}

// The edited filter's stack as the session has it now: settings, opacity and blend.
inline SmartFilterStackPtr sessionStack(const FilterSession &s, const DocumentState &state) {
    const Layer *l = findLayer(state, s.layer);
    const SmartFilterStack *stack = s.nativePreview ? s.nativePreview.get() : filterStack(l);
    if (!stack) return nullptr;
    SmartFilterStackPtr next = s.settings ? smartfilters::withFilterSettings(*stack, s.filter, *s.settings)
                                          : std::make_shared<SmartFilterStack>(*stack);
    if (next) next = smartfilters::withFilterOpacity(*next, s.filter, s.opacity);
    const char *mode = se::blendIdAt(s.blend);
    if (next && mode) next = smartfilters::withFilterBlend(*next, s.filter, mode);
    return next;
}

// The Smart Object's stack with the filter being added on top: its settings, opacity and blend.
// An object with no filters takes a new stack over what it shows now, its mask the selection (as
// PSD makes it) or none.
inline SmartFilterStackPtr addingStack(const FilterSession &s, const DocumentState &state) {
    const Layer *l = findLayer(state, s.layer);
    if (!l || !l->smart || !s.settings) return nullptr;
    SmartFilterStackPtr base = l->smart->filters;
    if (!base) {
        const int w = l->pixels.width(), h = l->pixels.height();
        auto unfiltered = std::make_shared<std::vector<float>>(std::size_t(std::max(w, 0)) * std::size_t(std::max(h, 0)) * 4);
        if (!unfiltered->empty()) l->pixels.read({0, 0, w, h}, unfiltered->data());
        std::shared_ptr<std::vector<float>> mask;
        const Rect canvas{0, 0, state.width, state.height};
        if (state.selection && !canvas.empty()) {
            const Coverage coverage = readSelection(state.selection, canvas);
            mask = std::make_shared<std::vector<float>>(std::size_t(canvas.w) * std::size_t(canvas.h));
            for (int y = 0; y < canvas.h; ++y)
                for (int x = 0; x < canvas.w; ++x) (*mask)[std::size_t(y) * std::size_t(canvas.w) + std::size_t(x)] = coverage.at(x, y);
        }
        base = smartfilters::newStack(std::move(unfiltered), {l->x, l->y, w, h}, mask, canvas, !mask);
    }
    const psd::Descriptor entry = smartfilters::filterEntry(*s.settings, s.entryName, s.foreground, s.background);
    SmartFilterStackPtr next = smartfilters::withFilterAdded(*base, entry);
    const int index = next ? int(smartfilters::entries(*next).size()) - 1 : -1;
    if (next && s.opacity < 1) next = smartfilters::withFilterOpacity(*next, index, s.opacity);
    const char *mode = se::blendIdAt(s.blend);
    if (next && s.blend && mode) next = smartfilters::withFilterBlend(*next, index, mode);
    return next;
}

// The document's context for an adjustment: depth, grey, profile, and the record's CgEd.
inline AdjustmentContext adjustmentContext(const DocumentState &state, const filters::AdjustmentRecord &record) {
    AdjustmentContext context;
    context.depth = state.psd ? psdDepth(state) : 32;
    context.gray = state.psd && (state.psd->mode == oma::psd::kGrayscale || state.psd->mode == oma::psd::kDuotone);
    const std::vector<uint8_t> &icc = state.encoding->profile();
    context.icc = icc.empty() ? nullptr : icc.data();
    context.iccSize = icc.size();
    context.contentGenerator = record.generator.empty() ? nullptr : record.generator.data();
    context.contentGeneratorSize = record.generator.size();
    return context;
}

// The adjustment its record draws in this document: on the numbers it stores, as an opened
// file's adjustments are (a document made here saves as 32-bit linear light).
inline AdjustmentPtr adjustmentFor(const DocumentState &state, const filters::AdjustmentRecord &record) {
    return makeAdjustment(record.key.c_str(), record.data.data(), record.data.size(), adjustmentContext(state, record));
}

// Puts record on the adjustment layer: its kept blocks and what it draws.
inline bool putAdjustment(DocumentState &state, int id, const filters::AdjustmentRecord &record) {
    AdjustmentPtr made = adjustmentFor(state, record);
    if (!made) return false;
    return editLayer(state, id, [&](Layer &l) {
        auto source = l.psd ? std::make_shared<PsdLayerSource>(*l.psd) : std::make_shared<PsdLayerSource>();
        bool placed = false, generator = false;
        for (auto &b : source->blocks) {
            if (isAdjustmentKey(b.key.c_str()) && !placed) {
                b = {record.key, record.data};
                placed = true;
            } else if (b.key == "CgEd" && !record.generator.empty()) {
                b.data = record.generator;
                generator = true;
            }
        }
        if (!placed) source->blocks.push_back({record.key, record.data});
        if (!generator && !record.generator.empty()) source->blocks.push_back({"CgEd", record.generator});
        l.psd = std::move(source);
        l.adjustment = std::move(made);
        l.isAdjustment = true;
    });
}

// The pixel layer with the session's filter run: through the selection, at its opacity. False,
// with a reason, when the filter cannot run.
// Committing a filter on pixels: it runs in bands with its progress, and may be stopped.
inline bool &committingPixels() {
    static bool on = false;
    return on;
}
inline bool &pixelsCancelled() {
    static bool on = false;
    return on;
}
// Each pixel from itself alone: such a filter can run in bands.
inline bool pointwiseOp(const filters::PixelOp *op) {
    static const char *const ops[] = {"gegl:invert-linear", "gegl:invert-gamma", "gegl:value-invert", "gimp:brightness-contrast",
                                      "gegl:brightness-contrast", "gegl:exposure", "oma:light", "oma:grain"};
    return op && std::any_of(std::begin(ops), std::end(ops), [&](const char *name) { return !std::strcmp(op->op, name); });
}
}  // namespace
extern "C" {
unsigned oma_core_progress_begin(const char *text, int cancellable);
void oma_core_progress_step(double fraction);
void oma_core_progress_end(unsigned token);
}
namespace bridge {
// Runs over rgba (rows of width w) in bands, a step of progress each; false when stopped.
inline bool inBands(std::vector<float> &rgba, int w, int h, const std::function<bool(float *, std::size_t)> &band) {
    constexpr int rows = 64;
    for (int y = 0; y < h; y += rows) {
        if (committingPixels()) {
            oma_core_progress_step(double(y) / std::max(h, 1));
            if (oma_progress_cancelled()) {
                pixelsCancelled() = true;
                return false;
            }
        }
        const int n = std::min(rows, h - y);
        if (!band(rgba.data() + std::size_t(y) * std::size_t(w) * 4, std::size_t(w) * std::size_t(n))) return false;
    }
    return true;
}

inline bool replaceFilteredPixels(DocumentState &state, int id, const Rect &rect, Surface pixels) {
    return editLayer(state, id, [&](Layer &layer) {
        layer.pixels = std::move(pixels);
        layer.x = rect.x;
        layer.y = rect.y;
        // Rasterized type: the reference editor’s type record no longer describes the layer.
        if (layer.text) {
            layer.text.reset();
            if (layer.psd) {
                auto source = std::make_shared<PsdLayerSource>(*layer.psd);
                source->blocks.erase(std::remove_if(source->blocks.begin(), source->blocks.end(),
                                                    [](const PsdLayerSource::Block &b) { return b.key == "TySh" || b.key == "omTx"; }),
                                     source->blocks.end());
                layer.psd = std::move(source);
            }
        }
    });
}

inline void mixFilterPixel(float *f, const float *u, float t, bool lockAlpha) {
    const float a = lockAlpha ? u[3] : u[3] * (1.f - t) + f[3] * t;
    for (int c = 0; c < 3; ++c) {
        const float mixed = u[3] * (1.f - t) * u[c] + f[3] * t * f[c], weight = u[3] * (1.f - t) + f[3] * t;
        f[c] = weight > 0.f ? mixed / weight : 0.f;
    }
    f[3] = a;
}

// Zero selection coverage still passes through the old mixer's premultiplied
// arithmetic. Keep its rounding and transparent RGB, once per session; sharing
// these tiles also lets the projection retain everything outside the selection.
inline const Surface &unselectedGaussian(const FilterSession &s, const Layer &layer) {
    if (!s.gaussianUnselectedReady) {
        s.gaussianUnselected = layer.pixels;
        const int columns = layer.pixels.columns();
        oma::eachRow(columns * layer.pixels.rows(), [&](int job) {
            const Rect part = layer.pixels.tileRect(job % columns, job / columns);
            std::vector<float> original(std::size_t(part.w) * part.h * 4), mixed(original.size());
            layer.pixels.read(part, original.data());
            for (std::size_t i = 0; i < original.size(); i += 4)
                mixFilterPixel(mixed.data() + i, original.data() + i, 0.f, false);
            if (std::memcmp(original.data(), mixed.data(), mixed.size() * sizeof(float)))
                s.gaussianUnselected.writeUnshared(part, mixed.data());
        });
        s.gaussianUnselectedReady = true;
    }
    return s.gaussianUnselected;
}

inline Surface selectedGaussianResult(const FilterSession &s, const Layer &layer, const Rect &rect, const Surface &filtered) {
    Surface result = unselectedGaussian(s, layer);
    const Rect local{rect.x - layer.x, rect.y - layer.y, rect.w, rect.h};
    const int columns = result.columns();
    oma::eachRow(columns * result.rows(), [&](int job) {
        const Rect part = result.tileRect(job % columns, job / columns).intersected(local);
        if (part.empty()) return;
        std::vector<float> pixels(std::size_t(part.w) * part.h * 4);
        filtered.read({part.x - local.x, part.y - local.y, part.w, part.h}, pixels.data());
        result.writeUnshared(part, pixels.data());
    });
    return result;
}

// The device already produced private output tiles. Mix Normal previews in
// place, keeping the original values and mask in small blocks beside them.
// Even zero-coverage pixels use the serial filter path's arithmetic.
inline Surface mixDevicePreview(Surface filtered, const Rect &rect, const Layer &layer,
                                const SelectionPtr &selection, float opacity, bool lockAlpha) {
    const int columns = filtered.columns();
    oma::eachRow(columns * filtered.rows(), [&](int job) {
        const Rect part = filtered.tileRect(job % columns, job / columns);
        const Rect area{rect.x + part.x, rect.y + part.y, part.w, part.h};
        const std::size_t count = std::size_t(part.w) * part.h;
        std::vector<float> u(count * 4), coverage;
        layer.pixels.read({area.x - layer.x, area.y - layer.y, part.w, part.h}, u.data());
        if (selection) {
            coverage.resize(count * 4);
            selection->read(area, coverage.data());
        }
        const TilePin pin = filtered.writableTile(job % columns, job / columns);
        for (int y = 0; y < part.h; ++y)
            for (int x = 0; x < part.w; ++x) {
                const std::size_t i = std::size_t(y) * part.w + x;
                mixFilterPixel(pin.samples() + (std::size_t(y) * kTileSize + x) * 4, u.data() + i * 4,
                               opacity * (selection ? coverage[i * 4] : 1.f), lockAlpha);
            }
    });
    return filtered;
}

// Optional per-update timing. Device work includes its staging copies; hook
// time identifies the part inside the runtime. No clock reads when disabled.
struct BlurTrace {
    using Clock = std::chrono::steady_clock;
    bool enabled, gpu = false;
    int width, height, selected, calls = 0;
    double sigma;
    Clock::time_point start{}, last{};
    double deviceMs = 0, hookMs = 0, readMs = 0, cpuMs = 0, mixMs = 0, writeMs = 0;
    BlurTrace(bool gaussian, int w, int h, double value, bool selection)
        : enabled(gaussian && std::getenv("OMA_TRACE_BLUR")), width(w), height(h), selected(selection), sigma(value) {
        if (enabled) start = last = Clock::now();
    }
    double since(Clock::time_point t) const {
        return enabled ? std::chrono::duration<double, std::milli>(Clock::now() - t).count() : 0;
    }
    void lap(double &ms) {
        if (enabled) { const auto now = Clock::now(); ms += std::chrono::duration<double, std::milli>(now - last).count(); last = now; }
    }
    ~BlurTrace() {
        if (enabled) std::fprintf(stderr,
            "blur-core: sigma=%.3f size=%dx%d selected=%d route=%s calls=%d device=%.3f hook=%.3f read=%.3f cpu=%.3f mix=%.3f write=%.3f total=%.3f ms\n",
            sigma, width, height, selected, gpu ? "gpu" : "cpu", calls, deviceMs, hookMs, readMs, cpuMs, mixMs, writeMs, since(start));
    }
};

inline bool filterPixels(DocumentState &state, const FilterSession &s, std::string *why) {
    const Layer *l = findLayer(state, s.layer);
    if (!l || (!s.pixel && !(s.onPixels && s.adjustment) && !(s.psClass && s.settings))) return false;
    const Rect layerRect{l->x, l->y, l->pixels.width(), l->pixels.height()};
    const Rect canvas{0, 0, state.width, state.height};
    Rect rect = layerRect;
    const ColourEncoding &encoding = *state.encoding;
    const bool lockAlpha = inheritedLocks(state, s.layer) & kLockAlpha;
    const bool gaussian = s.pixel && s.op == "gegl:gaussian-blur";
    BlurTrace trace(gaussian, layerRect.w, layerRect.h, gaussian ? s.values[0] : 0, state.selection != nullptr);
    Rect selected;
    bool cropped = gaussian && state.selection && s.values[2] != 0 && sessionBlend(s.blend) == Blend::Normal;
    if (cropped) {
        if (!s.gaussianSelectionKnown) {
            s.gaussianSelection = selectionBounds(state.selection);
            s.gaussianSelectionKnown = true;
        }
        selected = s.gaussianSelection.intersected(layerRect);
        cropped = !selected.empty() && !(selected == layerRect);
    }
    trace.lap(trace.readMs);
    std::optional<filters::GaussianWorkload> workload;
    filters::GaussianWarmup warmup;
    BlurTrace::Clock::time_point started{};
    bool requestedDevice = false, device = false;
    const auto publish = [&](const Rect &area, Surface pixels) {
        if (cropped) {
            Surface result = selectedGaussianResult(s, *l, area, pixels);
            trace.lap(trace.writeMs);
            pixels = std::move(result);
        }
        const bool ok = replaceFilteredPixels(state, s.layer, cropped ? layerRect : area, std::move(pixels));
        if (ok && workload) {
            const double ms = std::chrono::duration<double, std::milli>(BlurTrace::Clock::now() - started).count();
            engine().blurCosts.record(*workload, requestedDevice, device, ms, warmup.finishOnCpu);
            if (trace.enabled && warmup.remainingTiles)
                std::fprintf(stderr, "blur-warmup: cpu_ms=%.3f second_tile_ms=%.3f remaining=%lld finish=%s\n",
                             warmup.cpuMs, warmup.secondTileMs, static_cast<long long>(warmup.remainingTiles), warmup.finishOnCpu ? "cpu" : "gpu");
            if (trace.enabled) std::fprintf(stderr, "blur-admission: kernel=%dx%d tile=%dx%d requested=%s used=%s elapsed=%.3f ms\n",
                workload->radiusX, workload->radiusY, workload->tileWidth, workload->tileHeight,
                requestedDevice ? "gpu" : "cpu", device ? "gpu" : "cpu", ms);
        }
        return ok;
    };
    // The linear Gaussian produces straight RGB with black at zero coverage.
    // At full normal opacity it can replace the surface directly.
    const bool replace = gaussian && encoding.isLinear() && s.opacity == 1 && !state.selection &&
                         !lockAlpha && sessionBlend(s.blend) == Blend::Normal;
    Surface filtered;
    if (gaussian) {
        Engine &e = engine();
        e.blurWidth = e.blurHeight = 0;
        if (e.blurEnabled && e.blurHook) {
            filtered = l->pixels;
            device = filters::tryGaussianDevice(filtered, rect, encoding, s.values[0], s.values[1], s.values[2] != 0,
                [&](float *p, int width, int height, double sx, double sy) {
                    e.blurWidth = width;
                    e.blurHeight = height;
                    const auto started = trace.enabled ? BlurTrace::Clock::now() : BlurTrace::Clock::time_point{};
                    const bool accepted = e.blurHook(p, width, height, sx, sy, 0, 0, e.blurUser) == 0;
                    if (trace.enabled) { ++trace.calls; trace.hookMs += trace.since(started); }
                    return accepted;
                }, [&](int width, int height, int &tw, int &th) {
                    const int decision = e.blurPlanHook ? e.blurPlanHook(width, height, &tw, &th, e.blurPlanUser) : 0;
                    e.blurWidth = tw;
                    e.blurHeight = th;
                    if (!e.adaptiveBlurPlan || decision != OMA_GPU_BLUR_COMPARE) return decision == 0;
                    workload = filters::GaussianWorkload{
                        layerRect.w, layerRect.h, width, height, cropped ? selected.w : width, cropped ? selected.h : height,
                        tw, th, oma::gaussian::radius(s.values[0]), oma::gaussian::radius(s.values[1]), s.blend,
                        s.values[2] != 0, encoding.isLinear(), replace, bool(state.selection), lockAlpha};
                    requestedDevice = e.blurCosts.useDevice(*workload);
                    if (requestedDevice) warmup.cpuMs = e.blurCosts.deviceWarmupBudget(*workload);
                    started = BlurTrace::Clock::now();
                    return requestedDevice;
                }, &s.gaussianTile, cropped ? &selected : nullptr, &warmup);
        }
        trace.gpu = device;
        trace.lap(trace.deviceMs);
        e.blurAccepted = device;
        if (replace) {
            if (!device) {
                filters::GaussianSurfaceTimes times;
                filtered = filters::gaussianBlurSurface(l->pixels, rect, s.values[0], s.values[1],
                                                        s.values[2] != 0, trace.enabled ? &times : nullptr);
                trace.lap(trace.cpuMs);
                if (trace.enabled)
                    std::fprintf(stderr, "blur-cpu-surface: horizontal_ms=%.3f vertical_ms=%.3f\n",
                                 times.horizontalMs, times.verticalMs);
            }
            return publish(rect, std::move(filtered));
        }
        if (device && sessionBlend(s.blend) == Blend::Normal) {
            Surface mixed = mixDevicePreview(std::move(filtered), rect, *l, state.selection, float(s.opacity), lockAlpha);
            // This stage includes the block reads and writes as well as mixing.
            trace.lap(trace.mixMs);
            return publish(rect, std::move(mixed));
        }
    }
    // CPU fallback uses the same neighbourhood, including the layer edge when
    // the selection reaches it. The rest of the layer is retained on publication.
    if (cropped && !device) {
        const int mx = oma::gaussian::radius(s.values[0]), my = oma::gaussian::radius(s.values[1]);
        rect = Rect{selected.x - mx, selected.y - my, selected.w + 2 * mx, selected.h + 2 * my}.intersected(layerRect);
    }
    const Rect input = device ? layerRect : rect;
    const int w = input.w, h = input.h;
    std::vector<float> rgba(std::size_t(w) * h * 4);
    if (w > 0 && h > 0) l->pixels.read({input.x - l->x, input.y - l->y, w, h}, rgba.data());
    std::vector<float> original;
    if (!replace) original = rgba;
    trace.lap(trace.readMs);
    if (device) {
        rgba.resize(std::size_t(rect.w) * rect.h * 4);
        filtered.read({0, 0, rect.w, rect.h}, rgba.data());
        trace.lap(trace.readMs);
    } else if (s.pixel && pointwiseOp(s.pixel) && h > 0) {
        // Each pixel alone: in bands, so a long one shows its progress and can be stopped.
        const int depth = state.psd ? psdDepth(state) : 32;
        if (!inBands(rgba, w, h, [&](float *p, std::size_t n) {
                std::vector<float> part(p, p + n * 4);
                if (!s.pixel->encoded) encoding.toLinear(part.data(), n);
                const auto firstRow = (p-rgba.data())/(4*w);
                Rect r{rect.x, rect.y+int(firstRow), w, int(n / std::size_t(w))};
                if (!s.pixel->run(s.values, part, r, canvas, depth, why)) return false;
                if (!s.pixel->encoded) encoding.fromLinear(part.data(), n);
                std::copy(part.begin(), part.end(), p);
                return true;
            }))
            return false;
    } else if (s.pixel) {
        if (!s.pixel->encoded) encoding.toLinear(rgba.data(), rgba.size() / 4);
        const int depth = state.psd ? psdDepth(state) : 32;
        if (!s.pixel->run(s.values, rgba, rect, canvas, depth, why)) return false;
        if (!s.pixel->encoded) encoding.fromLinear(rgba.data(), rgba.size() / 4);
    } else if (s.psClass) {
        // the reference editor’s filter, as a Smart Filter of that class draws it, on the encoded values.
        const int depth = state.psd ? psdDepth(state) : 32;
        if (filters::menuFilter(s.settings->classId)) {
            filters::MenuContext menu = s.menu;
            menu.frame = editArea(state);
            if (!filters::runMenuFilter(*s.settings, rgba, rect, canvas, depth, menu, why)) return false;
        } else if (!filters::runSmart2(filterItem(*s.settings), rgba, rect, canvas, depth, why)) {
            return false;
        }
    } else {
        // An adjustment, as an adjustment layer would draw it, on the document's encoded values.
        AdjustmentPtr adjustment = adjustmentFor(state, s.adjustment->record());
        if (!adjustment) {
            if (why) *why = "These settings cannot be drawn.";
            return false;
        }
        if (!inBands(rgba, std::max(w, 1), h, [&](float *p, std::size_t n) {
                adjustment->apply(p, n);
                return true;
            }))
            return false;
    }
    trace.lap(trace.cpuMs);
    // What the filter does, mixed in through the selection at the session's opacity.
    const Rect mixArea = cropped ? selected : rect;
    if (!replace) {
        const bool selected = state.selection != nullptr;
        const Coverage coverage = selected ? readSelection(state.selection, mixArea) : Coverage();
        const Blend mode = sessionBlend(s.blend);
        const int firstRow = mixArea.y - rect.y, lastRow = firstRow + mixArea.h;
        const auto mixRows = [&](int first, int last) {
            for (int y = first; y < last; ++y)
                for (int x = mixArea.x - rect.x; x < mixArea.x - rect.x + mixArea.w; ++x) {
                    float *f = &rgba[(std::size_t(y) * rect.w + x) * 4];
                    float u[4] = {0, 0, 0, 0};
                    const int ox = rect.x + x - input.x, oy = rect.y + y - input.y;
                    if (ox >= 0 && oy >= 0 && ox < w && oy < h) std::copy_n(&original[(std::size_t(oy) * w + ox) * 4], 4, u);
                    float t = float(s.opacity) * (selected ? coverage.at(rect.x + x, rect.y + y) : 1.f);
                    if (mode == Blend::Dissolve) {
                        t = dissolveNoise(rect.x + x, rect.y + y) < t ? 1.f : 0.f;
                    } else if (mode != Blend::Normal && u[3] > 0.f) {
                        // The filtered colour blended over the pixel it came from, where there was one.
                        float b[3];
                        blendColour(mode, u, f, b);
                        for (int c = 0; c < 3; ++c) f[c] = u[3] * b[c] + (1.f - u[3]) * f[c];
                    }
                    mixFilterPixel(f, u, t, lockAlpha);
                }
        };
        if (gaussian && mode == Blend::Normal && std::size_t(mixArea.w) * mixArea.h >= 65536) {
            // Each row writes separate pixels. Batch narrow rows so scheduling
            // does not cost more than the mixture itself.
            const int rowsPerJob = std::max(1, 4096 / std::max(mixArea.w, 1));
            const int jobs = (mixArea.h + rowsPerJob - 1) / rowsPerJob;
            oma::eachRow(jobs, [&](int job) {
                const int first = firstRow + job * rowsPerJob;
                mixRows(first, std::min(lastRow, first + rowsPerJob));
            });
        } else {
            mixRows(firstRow, lastRow);
        }
    }
    trace.lap(trace.mixMs);
    Surface pixels(mixArea.w, mixArea.h);
    if (!mixArea.empty())
        pixels.write({0, 0, mixArea.w, mixArea.h},
                     rgba.data() + (std::size_t(mixArea.y - rect.y) * rect.w + mixArea.x - rect.x) * 4,
                     std::size_t(rect.w) * 4);
    trace.lap(trace.writeMs);
    return publish(mixArea, std::move(pixels));
}

// The document as the session would leave it.
inline bool sessionState(const FilterSession &s, DocumentState &state, std::string *why) {
    if (onLayerPixels(s)) return filterPixels(state, s, why);
    if (s.smartAdjust) {
        FilterSession now = s;
        now.settings = s.adjustment ? filters::recordFilterSettings(s.adjustment->record()) : nullptr;
        if (!now.settings) {
            if (why) *why = "These settings cannot be drawn.";
            return false;
        }
        SmartFilterStackPtr next = now.adding ? addingStack(now, state) : sessionStack(now, state);
        return next && restack(state, s.layer, next, why);
    }
    if (s.adjusting) {
        if (s.adjustment && !putAdjustment(state, s.layer, s.adjustment->record())) {
            if (why) *why = "These settings cannot be drawn.";
            return false;
        }
        // Its opacity and blend mode, when the Blending row changed them (Pass Through stays).
        if (const Layer *own = findLayer(state, s.layer); own && (s.blend != s.layerBlend || s.opacity != own->opacity))
            editLayer(state, s.layer, [&](Layer &layer) {
                layer.opacity = s.opacity;
                if (s.blend != s.layerBlend) {
                    layer.blend = kBlendOrder[s.blend];
                    layer.passThrough = false;
                }
            });
        return true;
    }
    SmartFilterStackPtr next = s.adding ? addingStack(s, state) : sessionStack(s, state);
    return next && restack(state, s.layer, next, why);
}

// Shows the session's settings on the canvas, without a history step.
inline int drawSessionPreview(FilterSession &s) {
    s.previewTicket = 0;
    DocumentState state = *s.before;
    std::string why;
    if (!sessionState(s, state, &why)) {
        if (!why.empty()) refuse(why);
        return 1;
    }
    if (s.split) {
        // The layer's own pixels as they were on the original side, as the preview shows them there.
        const Layer *was = findLayer(*s.before, s.layer);
        editLayer(state, s.layer, [&](Layer &now) {
            if (!was || now.pixels.width() <= 0 || now.pixels.height() <= 0) return;
            const Rect box = now.bounds().united(was->bounds());
            Surface out(box.w, box.h);
            std::vector<float> a(std::size_t(box.w) * 4), b(a.size()), row(a.size());
            for (int y = 0; y < box.h; ++y) {
                std::fill(a.begin(), a.end(), 0.f);
                std::fill(b.begin(), b.end(), 0.f);
                const int cy = box.y + y;
                const auto readFrom = [&](const Layer &l, std::vector<float> &into) {
                    const Rect line = Rect{box.x, cy, box.w, 1}.intersected(l.bounds());
                    if (line.empty()) return;
                    l.pixels.read({line.x - l.x, cy - l.y, line.w, 1}, into.data() + std::size_t(line.x - box.x) * 4);
                };
                readFrom(now, a);
                readFrom(*was, b);
                for (int x = 0; x < box.w; ++x) {
                    const bool original = s.splitVertical ? box.x + x < s.splitAt : cy < s.splitAt;
                    std::copy_n((original ? b : a).data() + std::size_t(x) * 4, 4, row.data() + std::size_t(x) * 4);
                }
                out.write({0, y, box.w, 1}, row.data());
            }
            now.pixels = std::move(out);
            now.x = box.x;
            now.y = box.y;
        });
    }
    s.document->replaceQuietly(std::move(state));
    s.changed = true;
    if (s.document == doc()) {
        if (onLayerPixels(s)) notify();
        else notifyWhole();
    }
    return 0;
}

inline int previewSession() {
    FilterSession &s = filterSession();
    return filterSessionLive() && s.before ? drawSessionPreview(s) : 1;
}

// A Filter menu filter on a Smart Object: added to its Smart Filters, and shown
// live until the session commits (one step) or cancels. 0 begun, 1 refused.
inline int beginSmartFilter(Document *d, int id, const Layer &l, const char *op, const filters::PixelOp *pixel, const ClassOp *layerEffect,
                     const filters::AdjustmentRecord &record, std::shared_ptr<filters::AdjustmentEditor> editor, const char *undo_desc) {
    // Gaussian Blur runs as the original, and the adjustments whose Smart Filter settings are
    // their dialog's numbers as theirs (Image > Adjustments on a Smart Object, as PSD 27).
    static const ClassOp kinds[] = {
        {"gegl:gaussian-blur", "GsnB", "Gaussian Blur"}, {"oma:ps-gaussian-blur", "GsnB", "Gaussian Blur"},
        {"oma:ps-brightness-contrast", "BrgC", "Brightness/Contrast"}, {"gegl:brightness-contrast", "BrgC", "Brightness/Contrast"},
        {"gimp:brightness-contrast", "BrgC", "Brightness/Contrast"}, {"oma:ps-exposure", "Exps", "Exposure"},
        {"gegl:exposure", "Exps", "Exposure"}, {"gegl:saturation", "vibrance", "Vibrance"}, {"oma:vibrance", "vibrance", "Vibrance"},
        {"gegl:mono-mixer", "BanW", "Black & White"}, {"oma:ps-black-white", "BanW", "Black & White"},
        {"oma:ps-posterize", "Pstr", "Posterize"}, {"gimp:posterize", "Pstr", "Posterize"}, {"oma:ps-threshold", "Thrs", "Threshold"},
        {"gimp:threshold", "Thrs", "Threshold"}, {"gegl:invert-gamma", "Invr", "Invert"}};
    const std::string name = op;
    const ClassOp *c = layerEffect;
    for (const ClassOp &k : kinds)
        if (!c && name == k.op) c = &k;
    // Levels, Curves, Hue/Saturation, Channel Mixer, Photo Filter and Selective Color: their own
    // dialog's record, kept as the reference editor’s settings.
    const char *recordTitle = nullptr;
    const char *recordClass = !c && editor ? filters::recordFilterClass(record.key, &recordTitle) : nullptr;
    ClassOp fromRecord{op, recordClass, recordTitle};
    if (recordClass) c = &fromRecord;
    if (!c) {
        refuse(pixel ? "This filter cannot be added as a Smart Filter yet."
                     : "This adjustment cannot be added as a Smart Filter yet. Use an adjustment layer above the Smart Object.");
        return 1;
    }
    if (l.locks & kLockAll) return 1;
    const DocumentState &state = d->state();
    if (state.psd && state.psd->mode != oma::psd::kRGB) {
        refuse("Smart Filters can be added in RGB documents only, for now.");
        return 1;
    }
    const SmartFilterStack *stack = filterStack(&l);
    if (stack && (!drawable(*stack) || !stack->unfiltered)) {
        refuse("Another filter on this Smart Object cannot be drawn here, so no filter can be added to it.");
        return 1;
    }
    if (oma_layer_mask_get_edit(id)) {
        refuse("Filters on a layer mask are not available yet.");
        return 1;
    }
    auto settings = recordClass ? filters::recordFilterSettings(record) : std::make_shared<psd::Descriptor>();
    if (!settings) return 1;
    settings->classId = c->classId;
    if (!recordClass) {
        // PSD uses the filter title as the settings class name.
        const std::string title = c->title;
        settings->className.assign(title.begin(), title.end());
        settings->className.push_back(0);
        settings->classNameRead = true;
    }
    std::vector<filters::Param> params = recordClass ? std::vector<filters::Param>{} : filters::paramsFor(c->classId);
    for (const auto &p : params)
        filters::writeParam(*settings, p, c->preset && std::string(p.name) == c->preset ? c->presetValue : p.fallback);
    // Add Noise keeps its seed (FlRs, as The reference writer writes it), so each one added is its own noise and
    // every redraw of it the same.
    if (std::string(c->classId) == "AdNs") {
        static uint32_t seeds = 0;
        psd::DescriptorValue seed;
        seed.kind = psd::DescriptorValue::Integer;
        seed.integer = int64_t(0x5eed0001U + seeds++);
        seed.number = double(seed.integer);
        settings->items.emplace_back("FlRs", std::move(seed));
    }
    // Exposure's settings start with their preset kind, as the reference editor’s do.
    if (std::string(c->classId) == "Exps") {
        psd::DescriptorValue kind;
        kind.kind = psd::DescriptorValue::Enum;
        kind.unit = "presetKindType";
        kind.text = "presetKindCustom";
        settings->items.insert(settings->items.begin(), {"presetKind", std::move(kind)});
    }
    double fg[3], bg[3];
    for (int k = 0; k < 3; ++k) {
        fg[k] = std::clamp(engine().foreground[k], 0.0, 1.0) * 255;
        bg[k] = std::clamp(engine().background[k], 0.0, 1.0) * 255;
    }
    if (!smartfilters::drawsEntry(smartfilters::filterEntry(*settings, c->title, fg, bg), stack ? stack->folder : std::string())) {
        refuse(std::string(c->title) + " cannot be added as a Smart Filter yet.");
        return 1;
    }
    FilterSession &s = startFilterSession(d, id);
    // Named as the Smart Filter it makes, as an existing one is named when edited.
    const char *named = smartFilterOp(c->classId);
    s.op = std::strcmp(named, "oma:ps-filter") ? named : op;
    s.title = undo_desc && *undo_desc ? undo_desc : c->title;
    s.classId = c->classId;
    s.before = d->snapshot();
    s.settings = std::move(settings);
    s.params = std::move(params);
    s.adding = true;
    s.entryName = c->title;
    if (recordClass) {
        s.adjustment = std::move(editor);
        s.adjusting = s.smartAdjust = true;
    }
    std::copy_n(fg, 3, s.foreground);
    std::copy_n(bg, 3, s.background);
    if (previewSession()) {
        s = {};
        return 1;
    }
    return 0;
}

}  // namespace

// A filter on the selected pixel layer: 0 begun, 1 no layer it can run on, 2 no such filter.
int oma_filter_begin(const char *op, const char *undo_desc);
#if BRIDGE_HERE
int oma_filter_begin(const char *op, const char *undo_desc) {
    Document *d = doc();
    const int id = oma_layer_selected_id();
    const Layer *l = layerById(id);
    if (!d || !l || !op) return 1;
    const filters::PixelOp *pixel = filters::pixelOp(op);
    filters::AdjustmentRecord record;
    std::shared_ptr<filters::AdjustmentEditor> editor;
    const ClassOp *layerEffect = pixel ? nullptr : classOp(op);
    if (!pixel && !layerEffect) {
        // Image > Adjustments on the layer's pixels: the reference editor’s adjustment, with its settings.
        if (!filters::defaultAdjustment(op, &record) || !(editor = filters::editAdjustment(record))) return 2;
    }
    if (inheritedLocks(d->state(), id) & kLockPixels) return 1;
    // A Smart Object takes it as a Smart Filter.
    if (l->smart && !l->isGroup) return beginSmartFilter(d, id, *l, op, pixel, layerEffect, record, editor, undo_desc);
    // Type takes a filter as pixels: committing one rasterizes the layer (PSD asks first).
    if (l->isGroup || l->isAdjustment || l->smart) return 1;
    // A fill layer is drawn from its record: it is rasterized or made a Smart Object first.
    if (hasBlock(*l, {"SoCo", "GdFl", "PtFl"})) {
        refuse("Rasterize the fill layer, or convert it to a Smart Object, before filtering it.");
        return 1;
    }
    if (oma_layer_mask_get_edit(id)) {
        refuse("Filters on a layer mask are not available yet.");
        return 1;
    }
    FilterSession &s = startFilterSession(d, id);
    s.pixel = pixel;
    s.op = op;
    s.before = d->snapshot();
    if (pixel) {
        s.title = undo_desc && *undo_desc ? undo_desc : pixel->title;
        for (const auto &p : pixel->params) s.values.push_back(p.fallback);
    } else if (layerEffect) {
        // the reference editor’s defaults for the class.
        s.title = undo_desc && *undo_desc ? undo_desc : layerEffect->title;
        s.psClass = true;
        s.classId = layerEffect->classId;
        s.settings = std::make_shared<psd::Descriptor>();
        s.settings->classId = layerEffect->classId;
        s.params = filters::paramsFor(layerEffect->classId);
        for (const auto &p : s.params)
            filters::writeParam(*s.settings, p, layerEffect->preset && std::string(p.name) == layerEffect->preset ? layerEffect->presetValue : p.fallback);
        // Clouds draws in the foreground and background colours; the random filters take a new seed.
        static uint32_t seeds = 0;
        s.menu.seed = 0x5eed0001U + seeds++;
        const Colour fg = documentColour(d->state(), engine().foreground), bg = documentColour(d->state(), engine().background);
        for (int c = 0; c < 3; ++c) {
            s.menu.foreground[c] = fg[c];
            s.menu.background[c] = bg[c];
        }
    } else {
        s.title = undo_desc && *undo_desc ? undo_desc : filters::adjustmentTitle(record.key);
        s.adjusting = s.onPixels = true;
        s.classId = record.key;
        s.adjustment = std::move(editor);
    }
    previewSession();
    return 0;
}
#endif

int oma_filter_apply_now(const char *op, const char *undo_desc);
#if BRIDGE_HERE
int oma_filter_apply_now(const char *op, const char *undo_desc) {
    const int begun = oma_filter_begin(op, undo_desc);
    return begun ? begun : oma_filter_commit();
}
#endif

namespace bridge {
inline int editExistingFilter(int id, int i, bool native) {
    if (!doc() || (inheritedLocks(doc()->state(), id) & kLockPixels)) return 1;
    const FilterRow row = filterRow(id, i);
    if (native && (row.filter < 0 || !doc() || oma_filter_active())) return 1;
    if (row.adjustment) {
        filters::AdjustmentRecord record;
        if (!adjustmentRecord(*layerById(id), &record)) return 1;
        FilterSession &s = startFilterSession(doc(), id);
        s.adjusting = true;
        s.op = filters::adjustmentOp(record.key);
        s.title = filters::adjustmentTitle(record.key);
        s.classId = record.key;
        s.before = s.document->snapshot();
        s.adjustment = filters::editAdjustment(record);
        // The Blending row edits the layer's own opacity and blend mode.
        const Layer *layer = layerById(id);
        s.opacity = layer->opacity;
        s.blend = oma_layer_get_blend_index(id);
        s.layerBlend = s.blend;
        return 0;
    }
    if (row.filter < 0) return 1;
    const SmartFilterStack *stack = filterStack(layerById(id));
    SmartFilterStackPtr preview;
    if (native) {
        preview = smartfilters::previewStack(*stack, row.filter);
        if (!preview) return 1;
        stack = preview.get();
    }
    const auto list = smartfilters::entries(*stack);
    const auto &entry = list[std::size_t(row.filter)];
    if (!entry.renderable) {
        refuse("The original filter settings are preserved. Use an editor that supports this filter to change them.");
        return 1;
    }
    if (!drawable(*stack)) {
        refuse("Another filter on this Smart Object cannot be drawn here, so its filters cannot be redrawn.");
        return 1;
    }
    auto settings = smartfilters::filterSettings(*stack, row.filter);
    FilterSession &s = startFilterSession(doc(), id);
    s.filter = row.filter;
    s.op = smartFilterOp(entry.classId);
    s.title = entry.name;
    s.classId = entry.classId;
    s.before = s.document->snapshot();
    s.nativePreview = std::move(preview);
    s.settings = std::move(settings);
    filters::AdjustmentRecord record;
    if (s.settings && filters::filterSettingsRecord(*s.settings, &record) &&
        (s.adjustment = filters::editAdjustment(record))) {
        s.adjusting = s.smartAdjust = true;
    } else if (s.settings) {
        s.params = filters::paramsFor(entry.classId);
    }
    s.opacity = entry.opacity;
    s.blend = se::blendIndexOf(entry.blend);
    if (native && previewSession()) {
        oma_filter_cancel();
        return 1;
    }
    return 0;
}
}
int oma_layer_filter_edit(int id, int i);
#if BRIDGE_HERE
int oma_layer_filter_edit(int id, int i) { return editExistingFilter(id, i, false); }
#endif
int oma_layer_filter_edit_native(int id, int i);
#if BRIDGE_HERE
int oma_layer_filter_edit_native(int id, int i) { return editExistingFilter(id, i, true); }
#endif
int oma_filter_native_preview(void);
#if BRIDGE_HERE
int oma_filter_native_preview(void) { return filterSessionLive() && filterSession().nativePreview; }
#endif

int oma_filter_cancel(void);
#if BRIDGE_HERE
int oma_filter_cancel(void) {
    FilterSession &s = filterSession();
    Document *owner = filterOwner();
    if (!owner) {
        s = {};
        return 1;
    }
    const bool pixels = onLayerPixels(s);
    if (s.fade || s.changed) owner->restoreQuietly(s.fade ? s.restore : s.before);
    owner->restoreComposite(std::move(s.originalComposite));
    s = {};
    if (owner == doc()) {
        if (pixels) notify();
        else notifyWhole();
    }
    return 0;
}
#endif

// One undo step. An edited Smart Filter stays one; a pixel layer's filter becomes part of its
// pixels (this engine keeps no filters on pixel layers).
int oma_filter_commit_mode(int non_destructive);
#if BRIDGE_HERE
int oma_filter_commit_mode(int non_destructive) {
    (void) non_destructive;
    FilterSession &s = filterSession();
    if (!filterSessionLive() || !s.before) return 1;
    if (inheritedLocks(s.document->state(), s.layer) & kLockPixels) return 1;
    const auto before = s.before;
    // Apply draws the latest values itself. Its progress handler can run posted UI events.
    s.previewTicket = 0;
    DocumentState state = *s.before;
    std::string why;
    // On pixels it runs with its progress, and Cancel puts the layer back as it was.
    const bool onPixels = onLayerPixels(s) && !s.fade;
    const bool stoppable = onPixels && ((s.pixel && pointwiseOp(s.pixel)) || (s.onPixels && s.adjustment));
    const unsigned progress = onPixels ? oma_core_progress_begin(("Applying " + s.title).c_str(), stoppable ? 1 : 0) : 0;
    committingPixels() = onPixels;
    pixelsCancelled() = false;
    const bool drawn = sessionState(s, state, &why);
    committingPixels() = false;
    if (onPixels) oma_core_progress_end(progress);
    if (!filterSessionLive() || s.before != before ||
        (inheritedLocks(s.document->state(), s.layer) & kLockPixels)) return 1;
    if (pixelsCancelled()) {
        pixelsCancelled() = false;
        oma_filter_cancel();
        return 1;
    }
    if (!drawn) {
        if (!why.empty()) refuse(why);
        return 1;
    }
    Document *d = s.document;
    if (s.fade) {
        // The Fade takes the filter's place in the history: one step from what was there before it.
        d->restoreQuietly(s.restore);
        if (!d->undo() || d->snapshot() != s.before) {
            refuse("The filter can no longer be faded.");
            fadeStash() = {};
            s = {};
            notifyWhole();
            return 1;
        }
        d->commit("Fade " + s.title, std::move(state));
    } else {
        d->restoreQuietly(s.before);
        d->commit(onLayerPixels(s) || s.adding ? s.title : s.adjusting && !s.smartAdjust ? "Edit adjustment" : "Edit filter", std::move(state));
    }
    if (onLayerPixels(s)) {
        FadeStash &f = fadeStash();
        std::vector<float> curve = s.fade && s.op == "oma:equalize" ? std::move(f.equalize) : std::vector<float>{};
        f = {d, s.layer, s.pixel, s.op, s.title, s.values, s.onPixels, s.onPixels ? s.adjustment->record() : filters::AdjustmentRecord{},
             s.psClass ? std::make_shared<const psd::Descriptor>(*s.settings) : nullptr, s.opacity, s.blend, s.before, d->snapshot(), s.menu,
             std::move(curve)};
    }
    s = {};
    notifyWhole();
    return 0;
}
#endif

// ---- Edit > Fade ----

int oma_fade_available(void);
#if BRIDGE_HERE
int oma_fade_available(void) { return !filterSessionLive() && fadeAvailable() ? 1 : 0; }
#endif
const char *oma_fade_title(void);
#if BRIDGE_HERE
const char *oma_fade_title(void) { return oma_fade_available() ? fadeStash().title.c_str() : ""; }
#endif
int oma_fade_active(void);
#if BRIDGE_HERE
int oma_fade_active(void) { return filterSessionLive() && filterSession().fade ? 1 : 0; }
#endif

// Opens the last filter commit as a session at its own opacity and blend: changing them shows the
// filter faded over the pixels it ran on; commit replaces the filter's step, cancel leaves it.
int oma_fade_begin(void);
#if BRIDGE_HERE
int oma_fade_begin(void) {
    if (!oma_fade_available()) return 1;
    const FadeStash &f = fadeStash();
    FilterSession &s = startFilterSession(f.document, f.layer);
    // Equalize draws from the curve it measured, which is cleared once it has run.
    if (f.op == "oma:equalize") filters::setEqualizeCurve(f.equalize);
    s.pixel = f.pixel;
    s.op = f.op;
    s.title = f.title;
    s.values = f.values;
    if (f.adjusting) {
        s.adjustment = filters::editAdjustment(f.record);
        if (!s.adjustment) {
            s = {};
            return 1;
        }
        s.adjusting = s.onPixels = true;
        s.classId = f.record.key;
    } else if (f.settings) {
        s.psClass = true;
        s.classId = f.settings->classId;
        s.settings = std::make_shared<psd::Descriptor>(*f.settings);
        s.params = filters::paramsFor(s.classId);
        s.menu = f.menu;
    }
    s.opacity = f.opacity;
    s.blend = f.blend;
    s.before = f.before;
    s.restore = f.after;
    s.fade = true;
    return 0;
}
#endif
int oma_filter_commit(void);
#if BRIDGE_HERE
int oma_filter_commit(void) { return oma_filter_commit_mode(0); }
#endif

int oma_filter_active(void);
#if BRIDGE_HERE
int oma_filter_active(void) { return filterSessionLive() ? 1 : 0; }
#endif
int oma_filter_editing(void);
#if BRIDGE_HERE
int oma_filter_editing(void) {
    const FilterSession &s = filterSession();
    return filterSessionLive() && (s.filter >= 0 || (s.adjusting && !s.onPixels && !s.adding)) ? 1 : 0;
}
#endif
namespace bridge {
inline std::shared_ptr<const DocumentState> pendingFilterStart(const Document &d) {
    const FilterSession &s = filterSession();
    return hasFilterSession(d) ? (s.fade ? s.restore : s.before) : nullptr;
}
inline std::shared_ptr<const DocumentState> newFilterPreviewStart(int id) {
    const FilterSession &s = filterSession();
    if (!filterSessionLive() || s.layer != id || !s.adding || !s.before) return nullptr;
    return s.before;
}
}  // namespace
// A recovered session's operation as sessions now name it: older builds wrote the GPU node's.
const char *oma_filter_canonical_op(const char *op);
#if BRIDGE_HERE
const char *oma_filter_canonical_op(const char *op) {
    if (op && !std::strcmp(op, "oma:gpu-gaussian-blur")) return "gegl:gaussian-blur";
    return op ? op : "";
}
#endif
int oma_filter_set_split(int on, int vertical, int position);
#if BRIDGE_HERE
int oma_filter_set_split(int on, int vertical, int position) {
    FilterSession &s = filterSession();
    if (!filterSessionLive()) return 1;
    s.split = on != 0;
    s.splitVertical = vertical != 0;
    s.splitAt = position;
    previewSession();
    return 0;
}
#endif
const char *oma_filter_op(void);
#if BRIDGE_HERE
const char *oma_filter_op(void) { return filterSessionLive() ? filterSession().op.c_str() : ""; }
#endif
const char *oma_filter_title(void);
#if BRIDGE_HERE
const char *oma_filter_title(void) { return filterSessionLive() ? filterSession().title.c_str() : ""; }
#endif
int oma_filter_existing_index(int *layer_id);
#if BRIDGE_HERE
int oma_filter_existing_index(int *layer_id) {
    if (!oma_filter_editing()) return -1;
    const FilterSession &s = filterSession();
    if (layer_id) *layer_id = s.layer;
    if (s.adjusting && !s.smartAdjust) return 0;
    const int n = int(smartfilters::entries(*filterStack(layerById(s.layer))).size());
    return oma_style_count(s.layer) + 1 + (n - 1 - s.filter);
}
#endif

// ---- the session's settings ----

int oma_filter_prop_count(void);
#if BRIDGE_HERE
int oma_filter_prop_count(void) {
    if (!filterSessionLive()) return 0;
    const FilterSession &s = filterSession();
    if (s.adjusting) return s.adjustment ? int(s.adjustment->params().size()) : 0;
    return s.pixel ? int(s.pixel->params.size()) : int(s.params.size());
}
#endif

namespace bridge {
inline const filters::Param *sessionParam(int i) {
    const FilterSession &s = filterSession();
    if (!filterSessionLive() || i < 0) return nullptr;
    if (s.adjusting) return s.adjustment && i < int(s.adjustment->params().size()) ? &s.adjustment->params()[std::size_t(i)] : nullptr;
    if (s.pixel) return i < int(s.pixel->params.size()) ? &s.pixel->params[std::size_t(i)] : nullptr;
    return i < int(s.params.size()) && s.settings ? &s.params[std::size_t(i)] : nullptr;
}
inline double sessionValue(int i) {
    const FilterSession &s = filterSession();
    if (s.adjusting) return s.adjustment->get(i);
    return s.pixel ? s.values[std::size_t(i)] : filters::readParam(*s.settings, s.params[std::size_t(i)]);
}
}  // namespace

int oma_filter_prop_info(int i, const char **name, const char **label, int *type, double *min, double *max, double *value, int *n_choices);
#if BRIDGE_HERE
int oma_filter_prop_info(int i, const char **name, const char **label, int *type, double *min, double *max, double *value, int *n_choices) {
    const filters::Param *p = sessionParam(i);
    if (!p) return 1;
    if (name) *name = p->name;
    if (label) *label = p->label;
    if (type) *type = p->type;
    if (min) *min = p->minimum;
    if (max) *max = p->maximum;
    if (value) *value = sessionValue(i);
    if (n_choices) *n_choices = int(p->choices.size());
    return 0;
}
#endif

const char *oma_filter_prop_choice(int i, int k);
#if BRIDGE_HERE
const char *oma_filter_prop_choice(int i, int k) {
    const filters::Param *p = sessionParam(i);
    return p && k >= 0 && k < int(p->choices.size()) ? p->choices[std::size_t(k)] : nullptr;
}
#endif

int oma_filter_prop_set(int i, double value);
#if BRIDGE_HERE
int oma_filter_prop_set(int i, double value) {
    return oma_filter_prop_set_live(i, value, nullptr);
}
#endif

int oma_filter_prop_set_live(int i, double value, uint64_t *ticket);
#if BRIDGE_HERE
int oma_filter_prop_set_live(int i, double value, uint64_t *ticket) {
    if (ticket) *ticket = 0;
    const filters::Param *p = sessionParam(i);
    if (!p || !std::isfinite(value)) return 1;
    FilterSession &s = filterSession();
    if (s.adjusting) {
        s.adjustment->set(i, value);
    } else if (s.pixel) {
        double v = std::clamp(value, p->minimum, p->maximum);
        if (p->type == filters::kInt || p->type == filters::kEnum || p->type == filters::kBool) v = std::round(v);
        double &current = s.values[std::size_t(i)];
        // Each radius can move independently or several times before the canvas draws.
        if (ticket && s.op == "gegl:gaussian-blur" && i < 2) {
            if (current == v) return 0;
            current = v;
            if (!s.previewTicket) {
                static uint64_t serial = 0;
                s.previewTicket = *ticket = ++serial;
            }
            return 0;
        }
        current = v;
    } else {
        filters::writeParam(*s.settings, *p, value);
    }
    return previewSession();
}
#endif

void oma_filter_preview_flush(uint64_t ticket);
#if BRIDGE_HERE
void oma_filter_preview_flush(uint64_t ticket) {
    FilterSession &s = filterSession();
    if (!ticket || ticket != s.previewTicket) return;
    // A tab may have closed or lost focus between the move and its posted draw.
    if (filterOwner()) drawSessionPreview(s);
    else s = {};
}
#endif

// A colour setting (an RGB colour in its descriptor), 0..1.
int oma_filter_prop_get_color(int i, double *r, double *g, double *b, double *a);
#if BRIDGE_HERE
int oma_filter_prop_get_color(int i, double *r, double *g, double *b, double *a) {
    const filters::Param *p = sessionParam(i);
    FilterSession &s = filterSession();
    if (!p || p->type != filters::kColour || !s.settings) return 1;
    const psd::Descriptor *c = s.settings->child(p->key);
    if (r) *r = c ? c->number("Rd  ") / 255.0 : 0;
    if (g) *g = c ? c->number("Grn ") / 255.0 : 0;
    if (b) *b = c ? c->number("Bl  ") / 255.0 : 0;
    if (a) *a = 1;
    return 0;
}
#endif
int oma_filter_prop_set_color(int i, double r, double g, double b, double);
#if BRIDGE_HERE
int oma_filter_prop_set_color(int i, double r, double g, double b, double) {
    const filters::Param *p = sessionParam(i);
    FilterSession &s = filterSession();
    if (!p || p->type != filters::kColour || !s.settings || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) return 1;
    psd::Descriptor rgb;
    rgb.classId = "RGBC";
    rgb.items.emplace_back("Rd  ", numberValue(std::clamp(r, 0.0, 1.0) * 255));
    rgb.items.emplace_back("Grn ", numberValue(std::clamp(g, 0.0, 1.0) * 255));
    rgb.items.emplace_back("Bl  ", numberValue(std::clamp(b, 0.0, 1.0) * 255));
    putItem(*s.settings, p->key, objectValue(rgb));
    return previewSession();
}
#endif
int oma_filter_prop_reset(void);
#if BRIDGE_HERE
int oma_filter_prop_reset(void) {
    FilterSession &s = filterSession();
    if (!filterSessionLive()) return 1;
    filters::AdjustmentRecord fresh;
    std::unique_ptr<filters::AdjustmentEditor> defaults;
    if ((s.onPixels || s.smartAdjust) && filters::defaultAdjustment(s.op, &fresh) && (defaults = filters::editAdjustment(fresh))) {
        // Back to the reference editor’s defaults on every channel, on the channel the dialog shows.
        defaults->set(0, s.adjustment->get(0));
        s.adjustment = std::move(defaults);
    } else if (s.adjusting && s.adjustment) {
        for (std::size_t i = 0; i < s.adjustment->params().size(); ++i) s.adjustment->set(int(i), s.adjustment->params()[i].fallback);
    } else if (s.pixel) {
        for (std::size_t i = 0; i < s.pixel->params.size(); ++i) s.values[i] = s.pixel->params[i].fallback;
    } else if (s.settings) {
        for (const auto &p : s.params) filters::writeParam(*s.settings, p, p.fallback);
    } else {
        return 1;
    }
    return previewSession();
}
#endif

double oma_filter_get_opacity(void);
#if BRIDGE_HERE
double oma_filter_get_opacity(void) { return filterSessionLive() ? filterSession().opacity : 1; }
#endif
int oma_filter_set_opacity(double opacity);
#if BRIDGE_HERE
int oma_filter_set_opacity(double opacity) {
    if (!filterSessionLive()) return 1;
    filterSession().opacity = std::clamp(opacity, 0.0, 1.0);
    return previewSession();
}
#endif
int oma_filter_get_blend_index(void);
#if BRIDGE_HERE
int oma_filter_get_blend_index(void) { return filterSessionLive() ? filterSession().blend : 0; }
#endif
int oma_filter_set_blend_index(int i);
#if BRIDGE_HERE
int oma_filter_set_blend_index(int i) {
    if (!filterSessionLive() || !se::blendIdAt(i)) return 1;
    filterSession().blend = i;
    return previewSession();
}
#endif

// A new adjustment layer above the selected one, with a mask that shows it everywhere or where the
// selection is: one step "New Adjustment Layer". Its id, or -1.
int oma_adjustment_layer_new(const char *operation, const char *name);
#if BRIDGE_HERE
int oma_adjustment_layer_new(const char *operation, const char *name) {
    Document *d = doc();
    if (!d || !operation || filterSessionLive()) return -1;
    filters::AdjustmentRecord record;
    if (!filters::defaultAdjustment(operation, &record)) {
        refuse("This adjustment is not available as an adjustment layer.");
        return -1;
    }
    DocumentState next = d->state();
    AdjustmentPtr made = adjustmentFor(next, record);
    if (!made) return -1;
    auto layer = std::make_shared<Layer>();
    layer->id = engine().nextItemId++;
    layer->name = name && *name ? name : filters::adjustmentTitle(record.key);
    layer->isAdjustment = true;
    layer->adjustment = std::move(made);
    auto source = std::make_shared<PsdLayerSource>();
    source->blocks.push_back({record.key, record.data});
    if (!record.generator.empty()) source->blocks.push_back({"CgEd", record.generator});
    for (int16_t channel : {int16_t(-1), int16_t(0), int16_t(1), int16_t(2)}) source->channels.push_back({channel, {0, 0}});
    layer->psd = std::move(source);
    // The mask: white, or the selection.
    auto mask = std::make_shared<LayerMask>();
    mask->pixels = Surface(next.width, next.height);
    if (next.selection) {
        const Coverage coverage = readSelection(next.selection, {0, 0, next.width, next.height});
        std::vector<float> rgba(coverage.values.size() * 4);
        for (std::size_t i = 0; i < coverage.values.size(); ++i) std::fill_n(&rgba[i * 4], 4, coverage.values[i]);
        mask->pixels.write({0, 0, next.width, next.height}, rgba.data());
        mask->outside = 0.f;
    } else {
        mask->pixels.fill({0, 0, next.width, next.height}, Colour{1, 1, 1, 1});
    }
    layer->mask = std::move(mask);
    int parent = -1, index = 0;
    if (!next.selected.empty() && ownerList(next, next.selected.front(), &index)) parent = parentOf(next, next.selected.front());
    const int id = layer->id;
    insertLayer(next, layer, parent, index);
    next.selected = {id};
    d->commit("New Adjustment Layer", std::move(next));
    notify();
    return id;
}
#endif

// ---- the reference editor’s integer grid, the channel, and the Levels and Curves editors ----

int oma_filter_prop_code_grid(int i, int *minimum, int *maximum, int *divisor);
#if BRIDGE_HERE
int oma_filter_prop_code_grid(int i, int *minimum, int *maximum, int *divisor) {
    const FilterSession &s = filterSession();
    int low = 0, high = 0, unit = 1;
    if (!filterSessionLive() || !s.adjusting || !s.adjustment || !s.adjustment->codeGrid(i, &low, &high, &unit)) return 1;
    if (minimum) *minimum = low;
    if (maximum) *maximum = high;
    if (divisor) *divisor = unit;
    return 0;
}
#endif

int oma_filter_prop_set_code(int i, double code);
#if BRIDGE_HERE
int oma_filter_prop_set_code(int i, double code) {
    FilterSession &s = filterSession();
    int low = 0, high = 0, unit = 1;
    if (!std::isfinite(code) || !filterSessionLive() || !s.adjusting || !s.adjustment || !s.adjustment->codeGrid(i, &low, &high, &unit)) return 1;
    s.adjustment->set(i, std::clamp(std::round(code), double(low), double(high)) / unit);
    return previewSession();
}
#endif

int oma_filter_channel(void);
#if BRIDGE_HERE
int oma_filter_channel(void) {
    const FilterSession &s = filterSession();
    return filterSessionLive() && s.adjusting && s.adjustment ? s.adjustment->channel() : 0;
}
#endif

int oma_levels_available(void);
#if BRIDGE_HERE
int oma_levels_available(void) {
    const FilterSession &s = filterSession();
    return filterSessionLive() && s.adjusting && (s.classId == "levl" || s.classId == "Lvls") && s.adjustment ? 1 : 0;
}
#endif

namespace bridge {
inline filters::CurvesEditor *sessionCurves() {
    FilterSession &s = filterSession();
    return filterSessionLive() && s.adjusting ? dynamic_cast<filters::CurvesEditor *>(s.adjustment.get()) : nullptr;
}
}  // namespace

int oma_curve_available(void);
#if BRIDGE_HERE
int oma_curve_available(void) { return sessionCurves() ? 1 : 0; }
#endif
int oma_curve_point_count(void);
#if BRIDGE_HERE
int oma_curve_point_count(void) {
    filters::CurvesEditor *c = sessionCurves();
    return c ? c->count() : 0;
}
#endif
int oma_curve_point_get(int i, double *x, double *y);
#if BRIDGE_HERE
int oma_curve_point_get(int i, double *x, double *y) {
    filters::CurvesEditor *c = sessionCurves();
    double px = 0, py = 0;
    if (!c || !c->point(i, &px, &py)) return 1;
    if (x) *x = px;
    if (y) *y = py;
    return 0;
}
#endif
int oma_curve_point_add(double x, double y);
#if BRIDGE_HERE
int oma_curve_point_add(double x, double y) {
    filters::CurvesEditor *c = sessionCurves();
    const int i = c ? c->add(x, y) : -1;
    if (i >= 0) previewSession();
    return i;
}
#endif
int oma_curve_point_set(int i, double x, double y);
#if BRIDGE_HERE
int oma_curve_point_set(int i, double x, double y) {
    filters::CurvesEditor *c = sessionCurves();
    return c && c->move(i, x, y) ? previewSession() : 1;
}
#endif
int oma_curve_point_delete(int i);
#if BRIDGE_HERE
int oma_curve_point_delete(int i) {
    filters::CurvesEditor *c = sessionCurves();
    return c && c->remove(i) ? previewSession() : 1;
}
#endif
int oma_curve_set_points(const double *xy, int n);
#if BRIDGE_HERE
int oma_curve_set_points(const double *xy, int n) {
    filters::CurvesEditor *c = sessionCurves();
    return c && c->replace(xy, n) ? previewSession() : 1;
}
#endif
// The same on the reference editor’s 0..255 codes.
int oma_curve_point_add_code(double input, double output);
#if BRIDGE_HERE
int oma_curve_point_add_code(double input, double output) { return oma_curve_point_add(input / 255, output / 255); }
#endif
int oma_curve_point_set_code(int i, double input, double output);
#if BRIDGE_HERE
int oma_curve_point_set_code(int i, double input, double output) { return oma_curve_point_set(i, input / 255, output / 255); }
#endif
int oma_curve_set_code_points(const double *codes, int n);
#if BRIDGE_HERE
int oma_curve_set_code_points(const double *codes, int n) {
    if (!codes || n < 0) return 1;
    std::vector<double> xy(codes, codes + 2 * std::size_t(n));
    for (double &v : xy) v /= 255;
    return oma_curve_set_points(xy.data(), n);
}
#endif
int oma_curve_point_closest(double x, double y, double max_distance);
#if BRIDGE_HERE
int oma_curve_point_closest(double x, double y, double max_distance) {
    filters::CurvesEditor *c = sessionCurves();
    return c ? c->closest(x, y, max_distance) : -1;
}
#endif
double oma_curve_map(double x);
#if BRIDGE_HERE
double oma_curve_map(double x) {
    filters::CurvesEditor *c = sessionCurves();
    return c ? c->map(x) : x;
}
#endif
// Smooth (points) or the pencil's map (1), as the reference editor’s Curves dialog.
int oma_curve_get_type(void);
#if BRIDGE_HERE
int oma_curve_get_type(void) {
    const filters::CurvesEditor *c = sessionCurves();
    return c ? (c->mapped() ? 1 : 0) : -1;
}
#endif
int oma_curve_set_type(int free_mode);
#if BRIDGE_HERE
int oma_curve_set_type(int free_mode) {
    filters::CurvesEditor *c = sessionCurves();
    if (!c) return 1;
    c->setMapped(free_mode != 0);
    return previewSession();
}
#endif
// The pencil: a stroke drawn into the channel's map (the reference editor’s arbitrary map, kept in the record).
int oma_curve_draw(double x1, double y1, double x2, double y2);
#if BRIDGE_HERE
int oma_curve_draw(double x1, double y1, double x2, double y2) {
    filters::CurvesEditor *c = sessionCurves();
    if (!c || !c->draw(x1, y1, x2, y2)) return 1;
    return previewSession();
}
#endif

// ---- Auto and the pickers ----

namespace bridge {

// What the session's adjustment works on, as encoded unassociated RGBA over the canvas rect it
// covers: a pixel layer's own pixels (inside the selection, when there is one), or for an
// adjustment layer the image under it as shown. Pixels without alpha are left out of samples.
inline bool sessionInput(const FilterSession &s, std::vector<float> &rgba, Rect &rect) {
    if (!s.before) return false;
    const DocumentState &state = *s.before;
    const Layer *l = findLayer(state, s.layer);
    if (!l) return false;
    if (s.onPixels || s.smartAdjust) {
        rect = {l->x, l->y, l->pixels.width(), l->pixels.height()};
        rgba.assign(std::size_t(std::max(rect.w, 0)) * std::max(rect.h, 0) * 4, 0.f);
        if (!rect.empty()) l->pixels.read({0, 0, rect.w, rect.h}, rgba.data());
        if (state.selection) {
            const Coverage coverage = readSelection(state.selection, rect);
            for (int y = 0; y < rect.h; ++y)
                for (int x = 0; x < rect.w; ++x)
                    if (coverage.at(rect.x + x, rect.y + y) <= 0.f) rgba[(std::size_t(y) * rect.w + x) * 4 + 3] = 0.f;
        }
        return true;
    }
    // An adjustment layer's input: the image below it, so it and everything stacked above it hidden.
    DocumentState under = state;
    if (!editLayer(under, s.layer, [](Layer &layer) { layer.visible = false; })) return false;
    for (int id = s.layer; id >= 0; id = parentOf(state, id)) {
        int index = 0;
        const std::vector<LayerPtr> *list = ownerList(state, id, &index);
        if (!list) break;
        for (int i = 0; i < index; ++i) editLayer(under, (*list)[std::size_t(i)]->id, [](Layer &layer) { layer.visible = false; });
    }
    rect = {0, 0, state.width, state.height};
    Surface shown(state.width, state.height);
    compositeInto(under, rect, shown);
    rgba.assign(std::size_t(rect.w) * rect.h * 4, 0.f);
    shown.read(rect, rgba.data());
    return true;
}

// One sample of the input at a canvas point: false outside it or where it is clear.
inline bool sessionSample(const FilterSession &s, int x, int y, float out[3]) {
    std::vector<float> rgba;
    Rect rect;
    if (!sessionInput(s, rgba, rect) || x < rect.x || y < rect.y || x >= rect.x + rect.w || y >= rect.y + rect.h) return false;
    const float *p = &rgba[(std::size_t(y - rect.y) * rect.w + std::size_t(x - rect.x)) * 4];
    if (p[3] <= 0.f) return false;
    for (int c = 0; c < 3; ++c) out[c] = std::clamp(p[c], 0.f, 1.f);
    return true;
}

// the reference editor’s Auto per channel: each of red, green and blue stretched so 0.1% of its samples clip
// at either end. Codes 0..255; false with no samples.
inline bool autoRange(const FilterSession &s, int low[3], int high[3]) {
    std::vector<float> rgba;
    Rect rect;
    if (!sessionInput(s, rgba, rect)) return false;
    double counts[3][256] = {};
    double total = 0;
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        if (rgba[i + 3] <= 0.f) continue;
        for (int c = 0; c < 3; ++c) counts[c][int(std::lround(std::clamp(rgba[i + std::size_t(c)], 0.f, 1.f) * 255))] += 1;
        total += 1;
    }
    if (total <= 0) return false;
    const double clip = total * 0.001;
    for (int c = 0; c < 3; ++c) {
        double seen = 0;
        int lo = 0, hi = 255;
        while (lo < 255 && (seen += counts[c][lo]) <= clip) ++lo;
        seen = 0;
        while (hi > 0 && (seen += counts[c][hi]) <= clip) --hi;
        if (hi - lo < 2) {   // a flat channel: nothing to stretch
            lo = 0;
            hi = 255;
        }
        low[c] = lo;
        high[c] = hi;
    }
    return true;
}

inline filters::AdjustmentEditor *sessionLevels() {
    FilterSession &s = filterSession();
    return oma_levels_available() ? s.adjustment.get() : nullptr;
}

}  // namespace

int oma_levels_auto(void);
#if BRIDGE_HERE
int oma_levels_auto(void) {
    filters::AdjustmentEditor *levels = sessionLevels();
    int low[3], high[3];
    if (!levels || !autoRange(filterSession(), low, high)) return 1;
    // Levels' settings: 0 channel, 1 input black, 2 input white, 3 gamma, 4-5 output black, white.
    const double shown = levels->get(0);
    for (int c = 0; c < 3; ++c) {
        levels->set(0, c + 1);
        levels->set(1, low[c] / 255.0);
        levels->set(2, high[c] / 255.0);
        levels->set(3, 1);
    }
    levels->set(0, shown);
    return previewSession();
}
#endif

// The black, grey or white point from the image: black and white make the sampled colour's channels
// the input black or white of each colour channel; grey bends each colour channel's gamma so the
// sample comes out neutral at its own average.
int oma_levels_pick(int which, int x, int y);
#if BRIDGE_HERE
int oma_levels_pick(int which, int x, int y) {
    filters::AdjustmentEditor *levels = sessionLevels();
    float sample[3];
    if (!levels || which < 0 || which > 2 || !sessionSample(filterSession(), x, y, sample)) return 1;
    const double shown = levels->get(0);
    const double target = (sample[0] + sample[1] + sample[2]) / 3;
    for (int c = 0; c < 3; ++c) {
        levels->set(0, c + 1);
        const double v = sample[c];
        if (which == 0) {
            levels->set(1, std::min(v, levels->get(2) - 2 / 255.0));
        } else if (which == 2) {
            levels->set(2, std::max(v, levels->get(1) + 2 / 255.0));
        } else {
            const double lo = levels->get(1), hi = levels->get(2);
            const double n = std::clamp((v - lo) / std::max(hi - lo, 1e-6), 1e-4, 1 - 1e-4);
            const double t = std::clamp(target, 1e-4, 1 - 1e-4);
            levels->set(3, std::clamp(std::log(n) / std::log(t), 0.1, 9.99));
        }
    }
    levels->set(0, shown);
    return previewSession();
}
#endif

int oma_curve_auto(void);
#if BRIDGE_HERE
int oma_curve_auto(void) {
    filters::CurvesEditor *curves = sessionCurves();
    int low[3], high[3];
    if (!curves || !autoRange(filterSession(), low, high)) return 1;
    const double shown = curves->get(0);
    for (int c = 0; c < 3; ++c) {
        curves->set(0, c + 1);
        const double xy[4] = {low[c] / 255.0, 0, high[c] / 255.0, 1};
        curves->replace(xy, 2);
    }
    curves->set(0, shown);
    return previewSession();
}
#endif

// A point on the curve at the sampled value (the largest channel on the composite curve), so the
// picture stays as it is until the point moves. A point already there is reused. Its index, or -1.
int oma_curve_pick(int x, int y, double *value);
#if BRIDGE_HERE
int oma_curve_pick(int x, int y, double *value) {
    filters::CurvesEditor *curves = sessionCurves();
    float sample[3];
    if (!curves || !sessionSample(filterSession(), x, y, sample)) return -1;
    const int channel = int(curves->get(0));
    const double v = channel == 0 ? std::max({sample[0], sample[1], sample[2]}) : sample[channel - 1];
    if (value) *value = v;
    const double code = std::round(v * 255) / 255;
    for (int i = 0; i < curves->count(); ++i) {
        double px = 0, py = 0;
        if (curves->point(i, &px, &py) && std::fabs(px - code) < 0.5 / 255) return i;
    }
    const int i = curves->add(code, curves->map(code));
    if (i >= 0) previewSession();
    return i;
}
#endif

// Image > Auto Contrast: the selected layer's red, green and blue stretched together, so 0.1% of
// all their samples clip at either end and the colours keep their balance. One undo step.
// Equalize, as PSD describes it: the darkest value becomes black, the brightest white, and
// the levels between spread evenly, by one histogram of the colour channels together (the same
// curve for each, so colours keep their balance). With a selection, the selected area is measured
// and changed (the reference editor’s "Equalize Selected Area Only"). 2: the layer is not plain pixels.
int oma_equalize(void);
#if BRIDGE_HERE
int oma_equalize(void) {
    Document *d = doc();
    if (!d || filterSessionLive()) return 1;
    const DocumentState &st = d->state();
    const Layer *l = st.selected.size() == 1 ? findLayer(st, st.selected.front()) : nullptr;
    if (!l || l->isGroup) return 1;
    if (l->isAdjustment || l->text || l->smart || fillKindOf(l) || l->alphaIsShape) return 2;
    const int w = l->pixels.width(), h = l->pixels.height();
    if (w <= 0 || h <= 0) return 1;
    constexpr int kBins = 4096;
    std::vector<double> histogram(kBins, 0.0);
    std::vector<float> row(std::size_t(w) * 4);
    for (int y = 0; y < h; ++y) {
        l->pixels.read({0, y, w, 1}, row.data());
        for (int x = 0; x < w; ++x) {
            const float *p = &row[std::size_t(x) * 4];
            const double weight = p[3] * (st.selection ? selectionValue(st.selection, l->x + x, l->y + y) : 1.f);
            if (!(weight > 0)) continue;
            for (int c = 0; c < 3; ++c)
                if (std::isfinite(p[c])) histogram[std::size_t(std::clamp(int(std::clamp(double(p[c]), 0.0, 1.0) * (kBins - 1) + .5), 0, kBins - 1))] += weight;
        }
    }
    int lo = 0, hi = kBins - 1;
    while (lo < kBins && histogram[std::size_t(lo)] <= 0) ++lo;
    while (hi > lo && histogram[std::size_t(hi)] <= 0) --hi;
    if (lo >= kBins) return 1;   // nothing to measure
    double total = 0;
    for (double v : histogram) total += v;
    std::vector<float> curve(kBins);
    const double base = histogram[std::size_t(lo)], span = total - base;
    double below = 0;
    for (int b = 0; b < kBins; ++b) {
        below += histogram[std::size_t(b)];
        curve[std::size_t(b)] = b < lo ? 0.f : b >= hi ? 1.f : span > 0 ? float(std::clamp((below - base) / span, 0.0, 1.0)) : 1.f;
    }
    filters::setEqualizeCurve(curve);
    struct Clear { ~Clear() { filters::setEqualizeCurve({}); } } clear;
    if (oma_filter_begin("oma:equalize", "Equalize") != 0) return 1;
    if (oma_filter_commit() != 0) return 1;
    if (fadeStash().op == "oma:equalize") fadeStash().equalize = std::move(curve);   // Fade draws it again
    return 0;
}
#endif

int oma_auto_contrast(void);
#if BRIDGE_HERE
int oma_auto_contrast(void) {
    if (filterSessionLive()) return 1;
    if (oma_filter_begin("gimp:levels", "Auto Contrast") != 0) return 1;
    FilterSession &s = filterSession();
    int low[3], high[3];
    if (!sessionLevels() || !autoRange(s, low, high)) {
        oma_filter_cancel();
        return 1;
    }
    const int lo = std::min({low[0], low[1], low[2]}), hi = std::max({high[0], high[1], high[2]});
    filters::AdjustmentEditor *levels = sessionLevels();
    levels->set(0, 0);
    levels->set(1, lo / 255.0);
    levels->set(2, std::max(hi, lo + 2) / 255.0);
    if (previewSession() != 0) {
        oma_filter_cancel();
        return 1;
    }
    return oma_filter_commit();
}
#endif

// The session's input histogram: its layer's own pixels, or for an adjustment layer the image
// below it (what it adjusts). channel < 0: the session's channel.
int oma_filter_histogram(int channel, double *out, int n_out);
#if BRIDGE_HERE
int oma_filter_histogram(int channel, double *out, int n_out) {
    if (!filterSessionLive()) return 1;
    const FilterSession &s = filterSession();
    if (channel < 0) channel = oma_filter_channel();
    if (!s.adjusting || s.onPixels) return oma_doc_histogram(0, channel, out, n_out);
    // An adjustment layer's: the image below it.
    std::vector<float> rgba;
    Rect rect;
    if (!out || n_out <= 0 || !sessionInput(s, rgba, rect)) return 1;
    Surface input(rect.w, rect.h);
    if (!rect.empty()) input.write({0, 0, rect.w, rect.h}, rgba.data());
    std::vector<double> bins(1024, 0.0);
    double total = 0;
    binSurface(input, *s.before->encoding, channel, bins, total);
    std::fill(out, out + n_out, 0.0);
    for (int i = 0; i < 1024; ++i) out[(long long)i * n_out / 1024] += bins[std::size_t(i)];
    const double top = *std::max_element(out, out + n_out);
    if (top > 0) for (int i = 0; i < n_out; ++i) out[i] /= top;
    return 0;
}
#endif
