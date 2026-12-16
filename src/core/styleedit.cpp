#include "styleedit.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oma::core::styleedit {

using psd::Descriptor;
using psd::DescriptorValue;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct KindKeys { const char *name, *single, *multi; };
const KindKeys kKeys[kCount] = {
    {"Drop Shadow", "DrSh", "dropShadowMulti"}, {"Outer Glow", "OrGl", nullptr}, {"Stroke", "FrFX", "frameFXMulti"},
    {"Bevel & Emboss", "ebbl", nullptr}, {"Inner Shadow", "IrSh", "innerShadowMulti"}, {"Inner Glow", "IrGl", nullptr},
    {"Color Overlay", "SoFi", "solidFillMulti"}, {"Gradient Overlay", "GrFl", "gradientFillMulti"}, {"Satin", "ChFX", nullptr},
    {"Pattern Overlay", "patternFill", nullptr}};

// The dialog's blend index (bridge.cpp kBlendOrder) as the style's BlnM names.
const char *const kBlendNames[] = {"Nrml", "Dslv", "Drkn", "Mltp", "CBrn", "linearBurn", "Lghn", "Scrn", "CDdg", "linearDodge", "Ovrl",
                                   "SftL", "HrdL", "vividLight", "linearLight", "pinLight", "hardMix", "Dfrn", "Xclu", "blendSubtraction",
                                   "blendDivide", "H   ", "Strt", "Clr ", "Lmns"};
// Newer files' string ids for the same modes, read as their index.
const char *const kBlendAliases[] = {"normal", "dissolve", "darken", "multiply", "colorBurn", "linearBurn", "lighten", "screen",
                                     "colorDodge", "linearDodge", "overlay", "softLight", "hardLight", "vividLight", "linearLight",
                                     "pinLight", "hardMix", "difference", "exclusion", "blendSubtraction", "blendDivide", "hue",
                                     "saturation", "color", "luminosity"};

DescriptorValue *find(Descriptor &d, const char *key) {
    for (auto &item : d.items)
        if (item.first == key) return &item.second;
    return nullptr;
}

void put(Descriptor &d, const char *key, DescriptorValue v) {
    if (DescriptorValue *old = find(d, key)) {
        v.longKey = old->longKey;
        *old = std::move(v);
        return;
    }
    d.items.emplace_back(key, std::move(v));
}

DescriptorValue unit(const char *u, double v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Unit;
    out.unit = u;
    out.number = v;
    out.type = "UntF";
    return out;
}
DescriptorValue number(double v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Double;
    out.number = v;
    out.type = "doub";
    return out;
}
DescriptorValue flag(bool v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Boolean;
    out.flag = v;
    out.type = "bool";
    return out;
}
DescriptorValue enumerated(const char *type, const char *value) {
    DescriptorValue out;
    out.kind = DescriptorValue::Enum;
    out.unit = type;
    out.text = value;
    out.type = "enum";
    return out;
}
DescriptorValue object(Descriptor d) {
    DescriptorValue out;
    out.kind = DescriptorValue::Object;
    out.object = std::make_shared<Descriptor>(std::move(d));
    out.type = "Objc";
    return out;
}
Descriptor rgb(double r, double g, double b) {
    Descriptor c;
    c.classId = "RGBC";
    put(c, "Rd  ", number(std::clamp(r, 0.0, 1.0) * 255));
    put(c, "Grn ", number(std::clamp(g, 0.0, 1.0) * 255));
    put(c, "Bl  ", number(std::clamp(b, 0.0, 1.0) * 255));
    return c;
}
Descriptor point(double h, double v) {
    Descriptor p;
    p.classId = "Pnt ";
    put(p, "Hrzn", unit("#Prc", h));
    put(p, "Vrtc", unit("#Prc", v));
    return p;
}

// the reference editor’s two-stop gradient between a and b, colours 0..1.
Descriptor gradient(const double a[3], const double b[3]) {
    Descriptor g;
    g.classId = "Grdn";
    DescriptorValue name;
    name.kind = DescriptorValue::Text;
    name.text = "Custom";
    name.type = "TEXT";
    put(g, "Nm  ", name);
    put(g, "GrdF", enumerated("GrdF", "CstS"));
    put(g, "Intr", number(4096));
    DescriptorValue colours, opacities;
    colours.kind = opacities.kind = DescriptorValue::List;
    colours.type = opacities.type = "VlLs";
    for (int i = 0; i < 2; ++i) {
        Descriptor stop;
        stop.classId = "Clrt";
        const double *c = i ? b : a;
        put(stop, "Clr ", object(rgb(c[0], c[1], c[2])));
        put(stop, "Type", enumerated("Clry", "UsrS"));
        DescriptorValue location;
        location.kind = DescriptorValue::Integer;
        location.integer = i ? 4096 : 0;
        location.number = double(location.integer);
        location.type = "long";
        put(stop, "Lctn", location);
        DescriptorValue mid = location;
        mid.integer = 50;
        mid.number = 50;
        put(stop, "Mdpn", mid);
        colours.list.push_back(object(stop));
        Descriptor transparency;
        transparency.classId = "TrnS";
        put(transparency, "Opct", unit("#Prc", 100));
        put(transparency, "Lctn", location);
        put(transparency, "Mdpn", mid);
        opacities.list.push_back(object(transparency));
    }
    put(g, "Clrs", colours);
    put(g, "Trns", opacities);
    return g;
}

// Defaults for newly added effects in OmaImage's layer style dialog.
Descriptor defaults(int kind) {
    Descriptor e;
    e.classId = kKeys[kind].single;
    put(e, "enab", flag(false));
    put(e, "present", flag(true));
    put(e, "showInDialog", flag(true));
    switch (kind) {
    case kDropShadow:
    case kInnerShadow:
        put(e, "Md  ", enumerated("BlnM", kind == kDropShadow ? "Nrml" : "Mltp"));
        put(e, "Clr ", object(rgb(0, 0, 0)));
        put(e, "Opct", unit("#Prc", 75));
        put(e, "uglg", flag(true));
        put(e, "lagl", unit("#Ang", 120));
        put(e, "Dstn", unit("#Pxl", 5));
        put(e, "Ckmt", unit("#Pxl", 0));
        put(e, "blur", unit("#Pxl", 5));
        put(e, "Nose", unit("#Prc", 0));
        put(e, "AntA", flag(false));
        if (kind == kDropShadow) put(e, "layerConceals", flag(false));
        break;
    case kOuterGlow:
    case kInnerGlow:
        put(e, "Md  ", enumerated("BlnM", "Scrn"));
        put(e, "Clr ", object(rgb(1, 1, 190.0 / 255)));
        put(e, "Opct", unit("#Prc", 75));
        put(e, "GlwT", enumerated("BETE", "SfBL"));
        put(e, "Ckmt", unit("#Pxl", 0));
        put(e, "blur", unit("#Pxl", 5));
        put(e, "Nose", unit("#Prc", 0));
        put(e, "ShdN", unit("#Prc", 0));
        put(e, "AntA", flag(false));
        put(e, "Inpr", unit("#Prc", 50));
        if (kind == kInnerGlow) put(e, "glwS", enumerated("IGSr", "SrcE"));
        break;
    case kStroke:
        put(e, "Styl", enumerated("FStl", "OutF"));
        put(e, "PntT", enumerated("FrFl", "SClr"));
        put(e, "Md  ", enumerated("BlnM", "Nrml"));
        put(e, "Opct", unit("#Prc", 100));
        put(e, "Sz  ", unit("#Pxl", 3));
        put(e, "Clr ", object(rgb(1, 0, 0)));
        put(e, "overprint", flag(false));
        break;
    case kBevel:
        put(e, "hglM", enumerated("BlnM", "Scrn"));
        put(e, "hglC", object(rgb(1, 1, 1)));
        put(e, "hglO", unit("#Prc", 50));
        put(e, "sdwM", enumerated("BlnM", "Mltp"));
        put(e, "sdwC", object(rgb(0, 0, 0)));
        put(e, "sdwO", unit("#Prc", 50));
        put(e, "bvlT", enumerated("bvlT", "SfBL"));
        put(e, "bvlS", enumerated("BESl", "InrB"));
        put(e, "uglg", flag(true));
        put(e, "lagl", unit("#Ang", 120));
        put(e, "Lald", unit("#Ang", 30));
        put(e, "srgR", unit("#Prc", 100));
        put(e, "blur", unit("#Pxl", 5));
        put(e, "bvlD", enumerated("BESs", "In  "));
        put(e, "Sftn", unit("#Pxl", 0));
        break;
    case kColorOverlay:
        put(e, "Md  ", enumerated("BlnM", "Nrml"));
        put(e, "Opct", unit("#Prc", 100));
        put(e, "Clr ", object(rgb(1, 0, 0)));
        break;
    case kGradientOverlay: {
        put(e, "Md  ", enumerated("BlnM", "Nrml"));
        put(e, "Opct", unit("#Prc", 100));
        const double black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
        put(e, "Grad", object(gradient(black, white)));
        put(e, "Angl", unit("#Ang", 90));
        put(e, "Type", enumerated("GrdT", "Lnr "));
        put(e, "Rvrs", flag(false));
        put(e, "Dthr", flag(false));
        put(e, "Algn", flag(true));
        put(e, "Scl ", unit("#Prc", 100));
        put(e, "Ofst", object(point(0, 0)));
        break;
    }
    case kSatin:
        put(e, "Md  ", enumerated("BlnM", "Mltp"));
        put(e, "Clr ", object(rgb(0, 0, 0)));
        put(e, "AntA", flag(true));
        put(e, "Invr", flag(true));
        put(e, "Opct", unit("#Prc", 50));
        put(e, "lagl", unit("#Ang", 19));
        put(e, "Dstn", unit("#Pxl", 11));
        put(e, "blur", unit("#Pxl", 14));
        break;
    case kPatternOverlay:
        put(e, "Md  ", enumerated("BlnM", "Nrml"));
        put(e, "Opct", unit("#Prc", 100));
        put(e, "Scl ", unit("#Prc", 100));
        put(e, "Algn", flag(true));
        put(e, "phase", object(point(0, 0)));
        break;
    }
    return e;
}

const Descriptor *effect(const Descriptor &root, int kind, int instance = 0) {
    if (kind < 0 || kind >= kCount) return nullptr;
    if (kKeys[kind].multi)
        if (const auto *list = root.list(kKeys[kind].multi); list && !list->empty())
            return std::size_t(instance) < list->size() ? (*list)[instance].object.get() : nullptr;
    return instance == 0 ? root.child(kKeys[kind].single) : nullptr;
}

Descriptor *effect(Descriptor &root, int kind, bool create, int instance = 0) {
    if (kind < 0 || kind >= kCount) return nullptr;
    if (kKeys[kind].multi)
        if (DescriptorValue *list = find(root, kKeys[kind].multi); list && !list->list.empty()) {
            if (std::size_t(instance) >= list->list.size() || !list->list[instance].object) return nullptr;
            auto &e = list->list[instance].object;
            e = std::make_shared<Descriptor>(*e);
            return e.get();
        }
    if (instance != 0) return nullptr;
    if (DescriptorValue *single = find(root, kKeys[kind].single); single && single->kind == DescriptorValue::Object && single->object) {
        single->object = std::make_shared<Descriptor>(*single->object);
        return single->object.get();
    }
    if (!create) return nullptr;
    put(root, kKeys[kind].single, object(defaults(kind)));
    return find(root, kKeys[kind].single)->object.get();
}

double numberOf(const Descriptor &e, const char *key, double fallback) { return e.number(key, fallback); }

// Reads from the effect, else from its defaults.
double valueOf(const Descriptor *e, int kind, const char *key, double fallback) {
    if (e && e->find(key)) return numberOf(*e, key, fallback);
    return numberOf(defaults(kind), key, fallback);
}
bool flagOf(const Descriptor *e, int kind, const char *key) {
    if (e && e->find(key)) return e->boolean(key);
    return defaults(kind).boolean(key);
}
std::string enumOf(const Descriptor *e, int kind, const char *key) {
    if (e && e->find(key)) return e->enumValue(key);
    return defaults(kind).enumValue(key);
}

int blendIndex(const std::string &name) {
    for (int i = 0; i < int(std::size(kBlendNames)); ++i)
        if (name == kBlendNames[i] || name == kBlendAliases[i]) return i;
    return 0;
}

// The shadow's light: its own angle, or the document's when it uses the global light.
double angleOf(const Descriptor *e, int kind, double globalAngle) {
    return flagOf(e, kind, "uglg") ? globalAngle : valueOf(e, kind, "lagl", 120);
}

bool hasShadowGeometry(int kind) { return kind == kDropShadow || kind == kInnerShadow; }

}  // namespace

const char *name(int kind) { return kind >= 0 && kind < kCount ? kKeys[kind].name : ""; }

std::shared_ptr<Descriptor> read(const std::vector<uint8_t> *block) {
    if (block && block->size() > 8)
        if (auto d = psd::parseDescriptor(block->data() + 8, block->size() - 8)) return d;
    auto d = std::make_shared<Descriptor>();
    d->classId = "null";
    put(*d, "Scl ", unit("#Prc", 100));
    put(*d, "masterFXSwitch", flag(true));
    return d;
}

std::vector<uint8_t> write(const Descriptor &style) {
    std::vector<uint8_t> out = {0, 0, 0, 0, 0, 0, 0, 16};
    // An edited style keeps the effects it has; the reference editor’s placeholders for effects never added
    // (present: false) do not go back with it.
    // A Multi list holding one effect goes back as that effect alone, as The reference writer writes a style
    // with one of a kind; an emptied list goes.
    Descriptor kept;
    kept.classId = style.classId;
    kept.className = style.className;
    kept.longClassId = style.longClassId;
    kept.classNameRead = style.classNameRead;
    for (const auto &item : style.items) {
        const auto &value = item.second;
        if (value.object && !value.object->boolean("present", true)) continue;
        int multi = -1;
        for (int k = 0; k < kCount; ++k)
            if (kKeys[k].multi && item.first == kKeys[k].multi) multi = k;
        if (multi >= 0 && value.kind == psd::DescriptorValue::List) {
            std::vector<psd::DescriptorValue> present;
            for (const auto &e : value.list)
                if (!e.object || e.object->boolean("present", true)) present.push_back(e);
            if (present.empty()) continue;
            if (present.size() == 1 && present.front().object) {
                kept.items.emplace_back(kKeys[multi].single, present.front());
                continue;
            }
            psd::DescriptorValue list = value;
            list.list = std::move(present);
            kept.items.emplace_back(item.first, std::move(list));
            continue;
        }
        kept.items.push_back(item);
    }
    // the reference editor’s count of the effects that change the layer: the enabled ones kept.
    int modifying = 0;
    for (const auto &item : kept.items) {
        if (item.second.object && item.second.object->boolean("enab")) ++modifying;
        if (item.second.kind == psd::DescriptorValue::List)
            for (const auto &e : item.second.list) modifying += e.object && e.object->boolean("enab") ? 1 : 0;
    }
    for (auto &item : kept.items)
        if (item.first == "numModifyingFX") {
            item.second.integer = modifying;
            item.second.number = modifying;
        }
    const std::vector<uint8_t> body = psd::writeDescriptor(kept);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// PSD keeps placeholders for effects never added, marked present: false.
std::vector<Instance> instances(const Descriptor &style) {
    std::vector<Instance> result;
    for (int kind = 0; kind < kCount; ++kind) {
        const auto *list = kKeys[kind].multi ? style.list(kKeys[kind].multi) : nullptr;
        const int count = list && !list->empty() ? int(list->size()) : 1;
        for (int i = 0; i < count; ++i)
            if (const auto *e = effect(style, kind, i); e && e->boolean("present", true)) result.push_back({kind, i});
    }
    return result;
}
bool present(const Descriptor &style, int kind, int instance) {
    const Descriptor *e = effect(style, kind, instance);
    return e && e->boolean("present", true);
}
bool enabled(const Descriptor &style, int kind, int instance) {
    const Descriptor *e = effect(style, kind, instance);
    return e && e->boolean("present", true) && e->boolean("enab");
}
void setEnabled(Descriptor &style, int kind, bool on, int instance) {
    Descriptor *e = effect(style, kind, on, instance);
    if (!e) return;
    // Adding an effect the layer never had starts from the reference editor’s defaults, not the placeholder's
    // leftovers; an effect that was only switched off keeps its settings.
    if (on && !e->boolean("present", true)) *e = defaults(kind);
    put(*e, "enab", flag(on));
    if (on) put(*e, "present", flag(true));
}
bool syncGlobalLight(Descriptor &style, double angle, double altitude) {
    bool changed = false;
    for (const auto &row : instances(style)) {
        if (!hasShadowGeometry(row.kind) && row.kind != kBevel) continue;
        const Descriptor *entry = effect(static_cast<const Descriptor &>(style), row.kind, row.index);
        if (!entry || !entry->boolean("enab") || !entry->boolean("uglg")) continue;
        const bool rotate = std::abs(std::remainder(entry->number("lagl", 120) - angle, 360.)) > 1e-9;
        const bool tilt = row.kind == kBevel && entry->number("Lald", 30) != altitude;
        if (rotate || tilt) {
            Descriptor *edited = effect(style, row.kind, false, row.index);
            if (rotate) put(*edited, "lagl", unit("#Ang", std::remainder(angle, 360.)));
            if (tilt) put(*edited, "Lald", unit("#Ang", altitude));
            changed = true;
        }
    }
    return changed;
}
bool visible(const Descriptor &style) { return style.boolean("masterFXSwitch", true); }
void setVisible(Descriptor &style, bool on) { put(style, "masterFXSwitch", flag(on)); }

void remove(Descriptor &style, int kind, int instance) {
    if (kind < 0 || kind >= kCount) return;
    if (kKeys[kind].multi)
        if (auto *list = find(style, kKeys[kind].multi); list && list->list.size() > 1) {
            if (std::size_t(instance) < list->list.size()) list->list.erase(list->list.begin() + instance);
            return;
        }
    style.items.erase(std::remove_if(style.items.begin(), style.items.end(),
                                     [&](const auto &item) {
                                         return item.first == kKeys[kind].single || (kKeys[kind].multi && item.first == kKeys[kind].multi);
                                     }),
                      style.items.end());
}

void reset(Descriptor &style, int kind, int instance) {
    Descriptor *e = effect(style, kind, false, instance);
    if (!e) return;
    const bool on = e->boolean("enab");
    *e = defaults(kind);
    put(*e, "enab", flag(on));
}

std::vector<int> kinds(const Descriptor &style) {
    std::vector<int> out;
    for (int k = 0; k < kCount; ++k)
        if (enabled(style, k)) out.push_back(k);
    return out;
}

bool get(const Descriptor &style, int kind, const std::string &prop, double globalAngle, double *value, int instance) {
    if (kind < 0 || kind >= kCount || !value) return false;
    const Descriptor *e = effect(style, kind, instance);
    const char *p = prop.c_str();
    if (prop == "fx-blend") { *value = blendIndex(enumOf(e, kind, "Md  ")); return true; }
    // Shadows and glows: "opacity" is the effect's own; their "fx-opacity" (a filter opacity on
    // top in the old engine) has no PSD counterpart and stays 1. Elsewhere "fx-opacity" is it.
    const bool ownOpacity = hasShadowGeometry(kind) || kind == kOuterGlow || kind == kInnerGlow;
    if (prop == "opacity" && ownOpacity) { *value = valueOf(e, kind, "Opct", 100) / 100; return true; }
    if (prop == "fx-opacity") { *value = ownOpacity ? 1.0 : valueOf(e, kind, "Opct", 100) / 100; return true; }
    if (prop == "use-global-light" && (hasShadowGeometry(kind) || kind == kBevel)) { *value = flagOf(e, kind, "uglg"); return true; }
    // Layer Knocks Out Drop Shadow.
    if (prop == "knockout" && kind == kDropShadow) { *value = flagOf(e, kind, "layerConceals"); return true; }
    if (hasShadowGeometry(kind) || kind == kOuterGlow) {
        if (prop == "x" || prop == "y" || prop == "light-angle") {
            if (kind == kOuterGlow) { *value = 0; return prop != "light-angle"; }
            const double a = angleOf(e, kind, globalAngle) * kPi / 180, d = valueOf(e, kind, "Dstn", 5);
            *value = prop == "x" ? -d * std::cos(a) : prop == "y" ? d * std::sin(a) : angleOf(e, kind, globalAngle);
            return true;
        }
    }
    if (hasShadowGeometry(kind) || kind == kOuterGlow || kind == kInnerGlow) {
        if (prop == "radius" || prop == "grow-radius") {
            const double size = valueOf(e, kind, "blur", 5);
            const double grow = size * std::clamp(valueOf(e, kind, "Ckmt", 0), 0., 100.) / 100;
            *value = prop == "radius" ? size - grow : grow;
            return true;
        }
        if (prop == "noise") { *value = valueOf(e, kind, "Nose", 0); return true; }
    }
    if (kind == kOuterGlow || kind == kInnerGlow) {
        if (prop == "range") { *value = valueOf(e, kind, "Inpr", 50) / 100; return true; }
        if (prop == "jitter") { *value = valueOf(e, kind, "ShdN", 0); return true; }
        if (prop == "technique") { *value = enumOf(e, kind, "GlwT") == "PrBL" ? 1 : 0; return true; }
        if (prop == "source" && kind == kInnerGlow) { *value = enumOf(e, kind, "glwS") == "SrcC" ? 1 : 0; return true; }
    }
    if (kind == kStroke) {
        if (prop == "size") { *value = valueOf(e, kind, "Sz  ", 3); return true; }
        if (prop == "position") {
            const std::string s = enumOf(e, kind, "Styl");
            *value = s == "InsF" ? 1 : s == "CtrF" ? 2 : 0;
            return true;
        }
        if (prop == "pattern-fill") { *value = enumOf(e, kind, "PntT") == "Ptrn"; return true; }
        if (e && e->enumValue("PntT") == "Ptrn") {
            if (prop == "pattern-scale") { *value = e->number("Scl ", 100); return true; }
            if (prop == "pattern-angle") { *value = e->number("Angl", 0); return true; }
            if (prop == "pattern-linked") { *value = e->boolean("Lnkd", true); return true; }
            if (prop == "pattern-offset-x" || prop == "pattern-offset-y") {
                const Descriptor *phase = e->child("phase");
                *value = phase ? phase->number(prop == "pattern-offset-x" ? "Hrzn" : "Vrtc", 0) : 0;
                return true;
            }
        }
        if (prop == "gradient-smoothness") {
            const Descriptor *grad = e ? e->child("Grad") : nullptr;
            *value = std::clamp(grad ? grad->number("Intr", 4096) / 4096 : 1.0, 0.0, 1.0);
            return true;
        }
    }
    if (kind == kBevel) {
        if (prop == "size") { *value = valueOf(e, kind, "blur", 5); return true; }
        if (prop == "depth") { *value = valueOf(e, kind, "srgR", 100); return true; }
        if (prop == "angle") { *value = angleOf(e, kind, globalAngle); return true; }
        if (prop == "altitude") { *value = valueOf(e, kind, "Lald", 30); return true; }
        if (prop == "highlight") { *value = valueOf(e, kind, "hglO", 50) / 100; return true; }
        if (prop == "shadow") { *value = valueOf(e, kind, "sdwO", 50) / 100; return true; }
        if (prop == "down") { *value = enumOf(e, kind, "bvlD") == "Out " ? 1 : 0; return true; }
    }
    if (kind == kGradientOverlay) {
        if (prop == "style") {
            static const char *const types[] = {"Lnr ", "Rdl ", "Angl", "Rflc", "Dmnd"};
            const std::string t = enumOf(e, kind, "Type");
            *value = 0;
            for (int i = 0; i < 5; ++i) if (t == types[i]) *value = i;
            return true;
        }
        if (prop == "angle") { *value = valueOf(e, kind, "Angl", 90); return true; }
        if (prop == "scale") { *value = valueOf(e, kind, "Scl ", 100); return true; }
        if (prop == "reverse") { *value = flagOf(e, kind, "Rvrs"); return true; }
        if (prop == "align") { *value = flagOf(e, kind, "Algn"); return true; }
        if (prop == "smoothness") {
            // The gradient's own Smoothness, 0..4096 in the record.
            const Descriptor *grad = e ? e->child("Grad") : nullptr;
            *value = std::clamp(grad ? grad->number("Intr", 4096) / 4096 : 1.0, 0.0, 1.0);
            return true;
        }
    }
    if (kind == kSatin) {
        if (prop == "angle") { *value = valueOf(e, kind, "lagl", 19); return true; }
        if (prop == "distance") { *value = valueOf(e, kind, "Dstn", 11); return true; }
        if (prop == "size") { *value = valueOf(e, kind, "blur", 14); return true; }
        if (prop == "invert") { *value = flagOf(e, kind, "Invr"); return true; }
    }
    if ((kind == kGradientOverlay || kind == kPatternOverlay) && (prop == "offset-x" || prop == "offset-y")) {
        const Descriptor *offset = e ? e->child(kind == kGradientOverlay ? "Ofst" : "phase") : nullptr;
        *value = offset ? offset->number(prop == "offset-x" ? "Hrzn" : "Vrtc", 0) : 0;
        return true;
    }
    if (kind == kPatternOverlay) {
        if (prop == "scale") { *value = valueOf(e, kind, "Scl ", 100); return true; }
    }
    (void) p;
    return false;
}

bool setOffset(Descriptor &style, int kind, double angle, double distance, double *globalAngle, int instance) {
    if (!hasShadowGeometry(kind)) return false;
    Descriptor *e = effect(style, kind, true, instance);
    if (!e) return false;
    put(*e, "lagl", unit("#Ang", std::remainder(angle, 360.0)));
    put(*e, "Dstn", unit("#Pxl", std::max(distance, 0.0)));
    // The document's light keeps the angle as given, less whole turns, as its file holds it.
    if (globalAngle && e->boolean("uglg")) *globalAngle = std::fmod(angle, 360.0);
    return true;
}

bool setGradientPosition(Descriptor &gradient, double x, double y) {
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 100 || std::abs(y) > 100) return false;
    const Descriptor *was = gradient.child("Ofst");
    Descriptor position = was ? *was : point(0, 0);
    put(position, "Hrzn", unit("#Prc", x));
    put(position, "Vrtc", unit("#Prc", y));
    put(gradient, "Ofst", object(std::move(position)));
    return true;
}

// Change the tile on this effect, including one Stroke in a repeated stack.
// Preserve an imported tile's transform when replacing it.
bool setPatternReference(Descriptor &style, int kind, const Descriptor &pattern, int instance) {
    if (kind != kStroke && kind != kPatternOverlay) return false;
    Descriptor *e = effect(style, kind, true, instance);
    if (!e) return false;
    if (kind == kStroke && e->enumValue("PntT") != "Ptrn") {
        put(*e, "PntT", enumerated("FrFl", "Ptrn"));
        put(*e, "Scl ", unit("#Prc", 100));
        put(*e, "Lnkd", flag(true));
        put(*e, "Angl", unit("#Ang", 0));
        put(*e, "phase", object(point(0, 0)));
    }
    put(*e, "Ptrn", object(pattern));
    return true;
}

bool set(Descriptor &style, int kind, const std::string &prop, double value, double *globalAngle, int instance) {
    if (kind < 0 || kind >= kCount) return false;
    double check = 0;
    if (!get(style, kind, prop, globalAngle ? *globalAngle : 120, &check, instance)) return false;
    Descriptor *e = effect(style, kind, true, instance);
    if (!e) return false;
    if (prop == "fx-blend") {
        const int i = std::clamp(int(std::lround(value)), 0, int(std::size(kBlendNames)) - 1);
        put(*e, "Md  ", enumerated("BlnM", kBlendNames[i]));
        return true;
    }
    if (prop == "fx-opacity" && (hasShadowGeometry(kind) || kind == kOuterGlow || kind == kInnerGlow)) return std::fabs(value - 1) < 1e-9;
    if (prop == "opacity" || prop == "fx-opacity") { put(*e, "Opct", unit("#Prc", std::clamp(value, 0.0, 1.0) * 100)); return true; }
    if (prop == "use-global-light") { put(*e, "uglg", flag(value != 0)); return true; }
    if (prop == "knockout") { put(*e, "layerConceals", flag(value != 0)); return true; }
    if (hasShadowGeometry(kind) && (prop == "x" || prop == "y" || prop == "light-angle")) {
        double angle = 0, x = 0, y = 0;
        const double g = globalAngle ? *globalAngle : 120;
        get(style, kind, "x", g, &x, instance);
        get(style, kind, "y", g, &y, instance);
        get(style, kind, "light-angle", g, &angle, instance);
        if (prop == "light-angle") return setOffset(style, kind, value, std::hypot(x, y), globalAngle, instance);
        if (prop == "x") x = value; else y = value;
        const double distance = std::hypot(x, y);
        return setOffset(style, kind, distance > 1e-9 ? std::atan2(y, -x) * 180 / kPi : angle, distance, globalAngle, instance);
    }
    if (kind == kOuterGlow && (prop == "x" || prop == "y")) return true;
    if (prop == "radius" || prop == "grow-radius") {
        // Both dialog controls are pixels. PSD stores their sum as Size
        // and the hard part as a percentage of that size.
        const double oldSize = e->number("blur", 5);
        const double oldGrow = oldSize * std::clamp(e->number("Ckmt", 0), 0., 100.) / 100;
        const double grow = prop == "grow-radius" ? std::max(0., value) : oldGrow;
        const double radius = prop == "radius" ? std::max(0., value) : oldSize - oldGrow;
        const double size = radius + grow;
        put(*e, "blur", unit("#Pxl", size));
        put(*e, "Ckmt", unit("#Pxl", size ? 100 * grow / size : 0));
        return true;
    }
    if (prop == "size" && (kind == kBevel || kind == kSatin)) { put(*e, "blur", unit("#Pxl", std::max(value, 0.0))); return true; }
    if (prop == "noise") { put(*e, "Nose", unit("#Prc", std::clamp(value, 0.0, 100.0))); return true; }
    if (prop == "range") { put(*e, "Inpr", unit("#Prc", std::clamp(value, 0.01, 1.0) * 100)); return true; }
    if (prop == "jitter") { put(*e, "ShdN", unit("#Prc", std::clamp(value, 0.0, 100.0))); return true; }
    if (prop == "technique") { put(*e, "GlwT", enumerated("BETE", value != 0 ? "PrBL" : "SfBL")); return true; }
    if (prop == "source") { put(*e, "glwS", enumerated("IGSr", value != 0 ? "SrcC" : "SrcE")); return true; }
    if (kind == kStroke && prop == "size") { put(*e, "Sz  ", unit("#Pxl", std::clamp(value, 1.0, 250.0))); return true; }
    if (prop == "position") {
        static const char *const styles[] = {"OutF", "InsF", "CtrF"};
        put(*e, "Styl", enumerated("FStl", styles[std::clamp(int(std::lround(value)), 0, 2)]));
        return true;
    }
    if (prop == "pattern-fill") return check == value;   // the pattern picker supplies the actual tile
    if (prop == "pattern-scale") { put(*e, "Scl ", unit("#Prc", std::clamp(value, 1., 1000.))); return true; }
    if (prop == "pattern-angle") { put(*e, "Angl", unit("#Ang", std::remainder(value, 360.))); return true; }
    if (prop == "pattern-linked") { put(*e, "Lnkd", flag(value != 0)); return true; }
    if (prop == "pattern-offset-x" || prop == "pattern-offset-y") {
        const Descriptor *was = e->child("phase");
        Descriptor phase = was ? *was : point(0, 0);
        put(phase, prop == "pattern-offset-x" ? "Hrzn" : "Vrtc", unit("#Prc", value));
        put(*e, "phase", object(std::move(phase)));
        return true;
    }
    if (prop == "depth") { put(*e, "srgR", unit("#Prc", std::clamp(value, 1.0, 1000.0))); return true; }
    if (kind == kBevel && prop == "angle") {
        put(*e, "lagl", unit("#Ang", std::remainder(value, 360.0)));
        if (globalAngle && e->boolean("uglg")) *globalAngle = std::fmod(value, 360.0);
        return true;
    }
    if (prop == "altitude") { put(*e, "Lald", unit("#Ang", std::clamp(value, 0.0, 90.0))); return true; }
    if (prop == "highlight") { put(*e, "hglO", unit("#Prc", std::clamp(value, 0.0, 1.0) * 100)); return true; }
    if (prop == "shadow") { put(*e, "sdwO", unit("#Prc", std::clamp(value, 0.0, 1.0) * 100)); return true; }
    if (prop == "down") { put(*e, "bvlD", enumerated("BESs", value != 0 ? "Out " : "In  ")); return true; }
    if (prop == "style") {
        static const char *const types[] = {"Lnr ", "Rdl ", "Angl", "Rflc", "Dmnd"};
        put(*e, "Type", enumerated("GrdT", types[std::clamp(int(std::lround(value)), 0, 4)]));
        return true;
    }
    if ((kind == kGradientOverlay && prop == "smoothness") || (kind == kStroke && prop == "gradient-smoothness")) {
        if (kind == kStroke && !e->child("Grad")) return false;   // only a gradient Stroke has one
        Descriptor grad;
        if (const Descriptor *had = e->child("Grad")) grad = *had;
        else {
            static const double black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
            grad = gradient(black, white);
        }
        put(grad, "Intr", number(std::clamp(value, 0.0, 1.0) * 4096));
        put(*e, "Grad", object(grad));
        return true;
    }
    if (kind == kGradientOverlay && prop == "angle") { put(*e, "Angl", unit("#Ang", std::remainder(value, 360.0))); return true; }
    if (prop == "scale") { put(*e, "Scl ", unit("#Prc", std::clamp(value, kind == kGradientOverlay ? 10.0 : 1.0, 1000.0))); return true; }
    if (prop == "reverse") { put(*e, "Rvrs", flag(value != 0)); return true; }
    if (prop == "align") { put(*e, "Algn", flag(value != 0)); return true; }
    if (kind == kSatin && prop == "angle") { put(*e, "lagl", unit("#Ang", std::remainder(value, 360.0))); return true; }
    if (prop == "distance") { put(*e, "Dstn", unit("#Pxl", std::clamp(value, 0.0, 250.0))); return true; }
    if (prop == "invert") { put(*e, "Invr", flag(value != 0)); return true; }
    if (prop == "offset-x" || prop == "offset-y") {
        if (kind == kGradientOverlay) {
            const Descriptor *p = e->child("Ofst");
            return setGradientPosition(*e, prop == "offset-x" ? value : p ? p->number("Hrzn", 0) : 0,
                                       prop == "offset-y" ? value : p ? p->number("Vrtc", 0) : 0);
        }
        Descriptor phase = e->child("phase") ? *e->child("phase") : point(0, 0);
        put(phase, prop == "offset-x" ? "Hrzn" : "Vrtc", unit("#Prc", value));
        put(*e, "phase", object(phase));
        return true;
    }
    return false;
}

bool colour(const Descriptor &style, int kind, int which, double out[3], int instance) {
    if (kind < 0 || kind >= kCount || !out) return false;
    const Descriptor *e = effect(style, kind, instance);
    const Descriptor fallback = defaults(kind);
    if (!e) e = &fallback;
    const Descriptor *c = nullptr;
    if (kind == kGradientOverlay) {
        const Descriptor *grad = e->child("Grad");
        const auto *stops = grad ? grad->list("Clrs") : nullptr;
        if (!stops || stops->empty()) {
            const double v = which ? 1.0 : 0.0;
            out[0] = out[1] = out[2] = v;
            return true;
        }
        const DescriptorValue &stop = which ? stops->back() : stops->front();
        c = stop.object ? stop.object->child("Clr ") : nullptr;
    } else if (which == 0 && kind != kBevel) {
        c = e->child("Clr ");   // a Bevel's two colours are not the dialog's
    }
    if (!c) return false;
    if (c->classId == "Grsc") {
        std::fill_n(out, 3, std::clamp(1.0 - c->number("Gry ") / 100.0, 0.0, 1.0));
        return true;
    }
    out[0] = c->number("Rd  ", 0) / 255;
    out[1] = c->number("Grn ", 0) / 255;
    out[2] = c->number("Bl  ", 0) / 255;
    return true;
}

bool setColour(Descriptor &style, int kind, int which, const double in[3], int instance) {
    if (kind < 0 || kind >= kCount || !in) return false;
    Descriptor *e = effect(style, kind, true, instance);
    if (!e) return false;
    if (kind == kGradientOverlay) {
        // Endpoint swatches edit the existing ramp, including gradients imported from PSD.
        // The nested descriptor objects are shared with the previous document state.
        const Descriptor *existing = e->child("Grad");
        static const double black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
        Descriptor grad = existing ? *existing : gradient(black, white);
        DescriptorValue *stops = find(grad, "Clrs");
        if (!stops || stops->kind != DescriptorValue::List || stops->list.size() < 2) {
            // A noise gradient has no editable stop list. Selecting a swatch starts a custom
            // ramp, keeping the other swatch (also when the original has just one stop).
            double other[3] = {};
            colour(style, kind, which ? 0 : 1, other, instance);
            put(*e, "Grad", object(which ? gradient(other, in) : gradient(in, other)));
            return true;
        }
        auto &endpoint = which ? stops->list.back() : stops->list.front();
        if (!endpoint.object) return false;
        endpoint.object = std::make_shared<Descriptor>(*endpoint.object);
        put(*endpoint.object, "Clr ", object(rgb(in[0], in[1], in[2])));
        put(*endpoint.object, "Type", enumerated("Clry", "UsrS"));
        put(*e, "Grad", object(std::move(grad)));
        return true;
    }
    if (which != 0 || kind == kBevel || !e->find("Clr ")) return false;
    put(*e, "Clr ", object(rgb(in[0], in[1], in[2])));
    return true;
}

bool setGradientStops(Descriptor &style, int kind, const std::vector<ColourStop> &colours,
                      const std::vector<OpacityStop> &opacities) {
    if ((kind != kGradientOverlay && kind != kStroke) || colours.empty()) return false;
    Descriptor *e = effect(style, kind, true);
    if (!e) return false;
    Descriptor grad;
    if (const Descriptor *had = e->child("Grad")) grad = *had;
    else if (kind == kStroke) return false;   // a colour or pattern Stroke has no gradient to edit
    else {
        static const double black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
        grad = gradient(black, white);
    }
    const auto integer = [](double v) {
        DescriptorValue value;
        value.kind = DescriptorValue::Integer;
        value.integer = int32_t(std::lround(v));
        value.number = double(value.integer);
        value.type = "long";
        return value;
    };
    DescriptorValue colourList, opacityList;
    colourList.kind = opacityList.kind = DescriptorValue::List;
    colourList.type = opacityList.type = "VlLs";
    for (const ColourStop &c : colours) {
        Descriptor stop;
        stop.classId = "Clrt";
        put(stop, "Clr ", object(rgb(c.r, c.g, c.b)));
        put(stop, "Type", enumerated("Clry", "UsrS"));
        put(stop, "Lctn", integer(std::clamp(c.location, 0.0, 1.0) * 4096));
        put(stop, "Mdpn", integer(std::clamp(c.midpoint, 0.05, 0.95) * 100));
        colourList.list.push_back(object(stop));
    }
    std::vector<OpacityStop> alpha = opacities;
    if (alpha.empty()) alpha = {{0, 1, .5}, {1, 1, .5}};
    for (const OpacityStop &o : alpha) {
        Descriptor stop;
        stop.classId = "TrnS";
        put(stop, "Opct", unit("#Prc", std::clamp(o.opacity, 0.0, 1.0) * 100));
        put(stop, "Lctn", integer(std::clamp(o.location, 0.0, 1.0) * 4096));
        put(stop, "Mdpn", integer(std::clamp(o.midpoint, 0.05, 0.95) * 100));
        opacityList.list.push_back(object(stop));
    }
    put(grad, "Clrs", colourList);
    put(grad, "Trns", opacityList);
    put(*e, "Grad", object(grad));
    return true;
}

int blendIndexOf(const std::string &id) { return blendIndex(id); }
const char *blendIdAt(int index) { return index >= 0 && index < int(std::size(kBlendNames)) ? kBlendNames[index] : nullptr; }

}  // namespace oma::core::styleedit
