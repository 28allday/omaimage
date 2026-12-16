// The two endpoint colours offered by the Gradient Overlay and Gradient Fill dialogs.
namespace bridge {
struct GradientPreset {
    const char *name;
    double start[3], end[3];
};
constexpr GradientPreset gradientPresets[] = {
    {"Black, White", {0, 0, 0},          {1, 1, 1}},
    {"White, Black", {1, 1, 1},          {0, 0, 0}},
    {"Sky",          {0.2, 0.5, 0.9},    {0.7, 0.9, 1}},
    {"Sunrise",      {0.9, 0.4, 0.1},    {1, 0.9, 0.4}},
    {"Ember",        {0.5, 0, 0.2},      {1, 0.6, 0}},
    {"Steel",        {0.2, 0.22, 0.27},  {0.75, 0.8, 0.85}},
};
}

int oma_gradient_preset_count(void);
#if BRIDGE_HERE
int oma_gradient_preset_count(void) { return int(std::size(gradientPresets)); }
#endif
const char *oma_gradient_preset_name(int i);
#if BRIDGE_HERE
const char *oma_gradient_preset_name(int i) {
    return i >= 0 && i < oma_gradient_preset_count() ? gradientPresets[i].name : "";
}
#endif
int oma_style_apply_gradient_preset(int i);
#if BRIDGE_HERE
int oma_style_apply_gradient_preset(int i) {
    if (i < 0 || i >= oma_gradient_preset_count()) return 1;
    const GradientPreset &preset = gradientPresets[i];
    return sessionEdit([&](psd::Descriptor &style, double *) {
        const int row = styleSession().instance(se::kGradientOverlay);
        return se::present(style, se::kGradientOverlay,row) &&
               setStyleSwatch(style, se::kGradientOverlay, 0, preset.start, row) &&
               setStyleSwatch(style, se::kGradientOverlay, 1, preset.end, row);
    });
}
#endif
namespace bridge {
constexpr const char *stylePresetNames[] = {"Drop Shadow", "Outline", "Outline & Shadow", "Emboss", "Outer Glow", "Neon"};

inline void buildStylePreset(psd::Descriptor &style, int preset) {
    const double black[] = {0, 0, 0}, white[] = {1, 1, 1};
    const double cyan[] = {0, 1, 1}, warm[] = {1, 1, .6};
    auto stroke = [&](int size, int position, const double *colour) {
        se::setEnabled(style, se::kStroke, true);
        se::set(style, se::kStroke, "size", size, nullptr);
        se::set(style, se::kStroke, "position", position, nullptr);
        setStyleSwatch(style, se::kStroke, 0, colour);
    };
    auto glow = [&](double grow, double opacity, const double *colour) {
        se::setEnabled(style, se::kOuterGlow, true);
        // The original preset used a 5 px blur plus a hard band of this width.
        se::set(style, se::kOuterGlow, "radius", 5, nullptr);
        se::set(style, se::kOuterGlow, "grow-radius", grow, nullptr);
        se::set(style, se::kOuterGlow, "opacity", opacity, nullptr);
        setStyleSwatch(style, se::kOuterGlow, 0, colour);
    };
    switch (preset) {
    case 0: se::setEnabled(style, se::kDropShadow, true); break;
    case 1: stroke(3, 0, black); break;
    case 2:
        stroke(4, 0, white);
        se::setEnabled(style, se::kDropShadow, true);
        break;
    case 3:
        se::setEnabled(style, se::kBevel, true);
        se::set(style, se::kBevel, "size", 6, nullptr);
        se::set(style, se::kBevel, "depth", 120, nullptr);
        break;
    case 4: glow(4, .85, warm); break;
    case 5:
        glow(6, 1, cyan);
        stroke(2, 2, cyan);
        break;
    }
}
}  // namespace bridge

int oma_style_preset_count(void);
#if BRIDGE_HERE
int oma_style_preset_count(void) { return int(std::size(stylePresetNames)); }
#endif
const char *oma_style_preset_name(int preset);
#if BRIDGE_HERE
const char *oma_style_preset_name(int preset) {
    return preset >= 0 && preset < oma_style_preset_count() ? stylePresetNames[preset] : "";
}
#endif
int oma_style_apply_preset(int id, int preset);
#if BRIDGE_HERE
int oma_style_apply_preset(int id, int preset) {
    Document *d = doc();
    if (!d || !styleable(layerById(id)) || sessionLive() || preset < 0 || preset >= oma_style_preset_count()) return -1;
    auto style = se::read(nullptr);
    buildStylePreset(*style, preset);
    DocumentState next = d->state();
    putEffects(next, id, style.get());
    d->commit("Layer Style Preset", std::move(next));
    notifyWhole();
    return oma_style_count(id);
}
#endif

int oma_style_save_preset(int id, const char *name);
#if BRIDGE_HERE
int oma_style_save_preset(int id, const char *name) {
    if (!name || !*name) return -1;
    const Layer *layer = layerById(id);
    if (!layer) return -1;
    const int count = oma_style_count(id);
    if (!count) return 0;
    return stylepresets::save(name, doc()->state(), *se::read(layer->effects.get())) ? count : -1;
}
#endif
int oma_user_preset_count(void);
#if BRIDGE_HERE
int oma_user_preset_count(void) { return int(stylepresets::names().size()); }
#endif
const char *oma_user_preset_name(int i);
#if BRIDGE_HERE
const char *oma_user_preset_name(int i) {
    const auto names = stylepresets::names();
    static thread_local std::string name;
    name = i >= 0 && size_t(i) < names.size() ? names[i] : "";
    return name.c_str();
}
#endif
int oma_style_apply_user_preset(int id, int i);
#if BRIDGE_HERE
int oma_style_apply_user_preset(int id, int i) {
    Document *d = doc();
    if (!d || !styleable(layerById(id)) || sessionLive()) return -1;
    DocumentState next = d->state();
    int patternIndex = -1;
    auto style = stylepresets::load(i, next, patternIndex);
    if (!style) return -1;
    if (patternIndex >= 0 && !setPresetPattern(next, *style, patternIndex)) return -1;
    putEffects(next, id, style.get());
    d->commit("Layer Style Preset", std::move(next));
    notifyWhole();
    return oma_style_count(id);
}
#endif
int oma_style_delete_user_preset(int i);
#if BRIDGE_HERE
int oma_style_delete_user_preset(int i) { return stylepresets::erase(i) ? 0 : -1; }
#endif
