#include "smartfilters.h"
#include "psd/psd-filter-mask-byte.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <glib.h>

#include "adjust/adjust.h"
#include "filters/psadjust.h"
#include "filters/params.h"
#include "filters/psblurtables.h"
#include "filters/psmenu.h"
#include "filters/pssmart.h"
#include "psd/descriptor.h"
#include "styleedit.h"
#include "blend.h"
#include "layerstyle.h"
#include "style/style_internal.h"

namespace oma::core {

namespace {

using psd::Descriptor;
using psd::DescriptorValue;

// ---- the descriptor ----

std::shared_ptr<Descriptor> deepCopy(const Descriptor &d);

DescriptorValue deepCopy(const DescriptorValue &v) {
    DescriptorValue out = v;
    if (v.object) out.object = deepCopy(*v.object);
    for (auto &item : out.list) item = deepCopy(item);
    return out;
}

std::shared_ptr<Descriptor> deepCopy(const Descriptor &d) {
    auto out = std::make_shared<Descriptor>(d);
    for (auto &[key, value] : out->items) value = deepCopy(value);
    return out;
}

DescriptorValue *findMutable(Descriptor &d, const char *key) {
    for (auto &[k, v] : d.items)
        if (k == key) return &v;
    return nullptr;
}

std::vector<DescriptorValue> *filterList(Descriptor &fx) {
    DescriptorValue *v = findMutable(fx, "filterFXList");
    return v && v->kind == DescriptorValue::List ? &v->list : nullptr;
}

const Descriptor *filterAt(const Descriptor &fx, std::size_t i) {
    const auto *list = fx.list("filterFXList");
    if (!list || i >= list->size()) return nullptr;
    const DescriptorValue &v = (*list)[i];
    return v.kind == DescriptorValue::Object ? v.object.get() : nullptr;
}

void setBoolean(Descriptor &d, const char *key, bool value) {
    if (DescriptorValue *v = findMutable(d, key)) {
        v->kind = DescriptorValue::Boolean;
        v->flag = value;
        return;
    }
    DescriptorValue v;
    v.kind = DescriptorValue::Boolean;
    v.flag = value;
    d.items.emplace_back(key, std::move(v));
}

// A copy of the stack with its descriptor ready to change, or null when there is none.
std::shared_ptr<SmartFilterStack> editable(const SmartFilterStack &stack, std::shared_ptr<Descriptor> *fx) {
    if (!stack.fx) return nullptr;
    auto next = std::make_shared<SmartFilterStack>(stack);
    *fx = deepCopy(*stack.fx);
    next->fx = *fx;
    next->edited = true;
    return next;
}

std::string menuName(std::string name) {
    while (!name.empty() && (name.back() == '\0' || name.back() == '.' || name.back() == ' ')) name.pop_back();
    // "…" (U+2026) as UTF-8
    if (name.size() >= 3 && !name.compare(name.size() - 3, 3, "\xe2\x80\xa6")) name.resize(name.size() - 3);
    // the reference editor’s menu names mark a shortcut letter with an ampersand (Brightness/&Contrast) and
    // write a real one twice (Dust && Scratches); one between spaces is itself (Black & White).
    std::string shown;
    for (std::size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '&' && i + 1 < name.size() && name[i + 1] == '&') {
            shown += '&';
            ++i;
        } else if (name[i] != '&' || i + 1 >= name.size() || name[i + 1] == ' ') {
            shown += name[i];
        }
    }
    return shown;
}

// Keep using the old noise and radial kernels for previously saved omSF
// records. A new settings digest selects the revised rendering on reopen.
bool revisedKernel(const std::string &id) { return id == "AdNs" || id == "RdlB"; }

uint32_t settingsDigest(const Descriptor &settings, bool legacy = false) {
    uint32_t h = !legacy && revisedKernel(settings.classId) ? 0x4f4d4132U : 2166136261U;
    for (char c : settings.classId) h = (h ^ uint8_t(c)) * 16777619U;
    for (uint8_t b : psd::writeDescriptor(settings)) h = (h ^ b) * 16777619U;
    return h;
}

bool recorded(const SmartFilterStack &stack, const Descriptor &settings, bool legacy = false) {
    if (stack.drawnHere.empty()) return false;
    const uint32_t digest = settingsDigest(settings, legacy);
    return std::find(stack.drawnHere.begin(), stack.drawnHere.end(), digest) != stack.drawnHere.end();
}

void recordRender(SmartFilterStack &stack, const Descriptor &settings) {
    const auto &id = settings.classId;
    if (!filters::menuFilter(id) && id != "smartSharpen" && id != "Dspl") return;
    const uint32_t digest = settingsDigest(settings);
    if (std::find(stack.drawnHere.begin(), stack.drawnHere.end(), digest) == stack.drawnHere.end())
        stack.drawnHere.push_back(digest);
}

// Only the variants with a known descriptor can opt in. In particular never
// interpret an unknown enum or a nested blur centre as the default.
bool previewable(const Descriptor &item, const std::string &folder) {
    const auto *settings = item.child("Fltr");
    if (!settings) return false;
    const auto &id = settings->classId;
    if (id != "Crst" && id != "AdNs" && id != "RdlB" && id != "smartSharpen" && id != "Dspl") return false;
    const auto &params = filters::paramsFor(id);
    for (const auto &[key, v] : settings->items) {
        if (id == "AdNs" && key == "FlRs" && v.kind == DescriptorValue::Integer) continue;
        if (id == "Dspl" && (key == "DspD" || key == "DspF" || key == "EmbF")) continue;
        auto p = std::find_if(params.begin(), params.end(), [&](const auto &p) { return key == p.key; });
        if (p == params.end()) return false;
        if (p->type == filters::kEnum) {
            if (v.kind != DescriptorValue::Enum || std::find(p->values.begin(), p->values.end(), v.text) == p->values.end()) return false;
        } else if (p->type == filters::kBool) {
            if (v.kind != DescriptorValue::Boolean) return false;
        } else {
            if (v.kind != DescriptorValue::Integer && v.kind != DescriptorValue::Double && v.kind != DescriptorValue::Unit) return false;
            const double value = settings->number(key.c_str(), p->minimum - 1);
            if (value < p->minimum || value > p->maximum) return false;
        }
    }
    if (id == "Crst") return settings->find("ClSz");
    if (id == "AdNs") return settings->find("Nose") && settings->find("Dstr");
    if (id == "RdlB") return settings->find("Amnt") && settings->find("BlrM") && settings->find("BlrQ");
    if (id == "Dspl" && !settings->find("DspD")) return false;
    return filters::smart2Supports(item, folder, true);
}

// stack: where the item is (null for one about to be added here).
bool renderableItem(const Descriptor &item, const std::string &id, const std::string &folder, const SmartFilterStack *stack) {
    if (id == "GsnB" || id == "BanW") return item.child("Fltr") != nullptr;
    // The Filter menu's other filters draw only after creation or explicit acceptance here.
    if (filters::menuFilter(id)) {
        const Descriptor *settings = item.child("Fltr");
        if (!settings) return false;
        return !stack || recorded(*stack, *settings) || (revisedKernel(id) && recorded(*stack, *settings, true));
    }
    if (id == "smartSharpen" || id == "Dspl") {
        if (filters::smart2Supports(item, folder)) return true;
        const auto *settings = item.child("Fltr");
        return settings && (!stack || recorded(*stack, *settings)) && filters::smart2Supports(item, folder, true);
    }
    return filters::smart2Supports(item, folder) || filters::adjustmentSupports(item);
}

// The colour a filter entry was added with (FrgC, BckC: RGB 0..255), as encoded values.
void entryColour(const Descriptor &item, const char *key, const float fallback[3], float out[3]) {
    const Descriptor *c = item.child(key);
    const bool rgb = c && c->classId == "RGBC";
    out[0] = rgb ? float(std::clamp(c->number("Rd  ", fallback[0] * 255) / 255, 0.0, 1.0)) : fallback[0];
    out[1] = rgb ? float(std::clamp(c->number("Grn ", fallback[1] * 255) / 255, 0.0, 1.0)) : fallback[1];
    out[2] = rgb ? float(std::clamp(c->number("Bl  ", fallback[2] * 255) / 255, 0.0, 1.0)) : fallback[2];
}

// A random filter's seed: the one its settings keep (FlRs, as the reference editor’s Add Noise does), else one
// made from the settings themselves, so that every redraw of the stack is the same.
uint32_t entrySeed(const Descriptor &settings) {
    for (const auto &[key, value] : settings.items)
        if (key == "FlRs" && value.kind == DescriptorValue::Integer) return uint32_t(value.integer);
    uint32_t h = 2166136261U;
    for (uint8_t b : psd::writeDescriptor(settings)) h = (h ^ b) * 16777619U;
    return h;
}

// ---- pixels ----

struct Image {
    Rect rect;
    std::vector<float> rgba;   // unassociated encoded values
};

void premultiply(std::vector<float> &rgba) {
    for (std::size_t i = 0; i < rgba.size(); i += 4)
        for (int c = 0; c < 3; ++c) rgba[i + std::size_t(c)] *= rgba[i + 3];
}

// As babl's unassociation: no colour without alpha.
void unpremultiply(std::vector<float> &rgba) {
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        const float a = rgba[i + 3];
        for (int c = 0; c < 3; ++c) rgba[i + std::size_t(c)] = a > 0.f ? rgba[i + std::size_t(c)] / std::max(a, 1.f / 65536) : 0.f;
    }
}

// The image's pixels over rect: transparent outside its own.
std::vector<float> over(const Image &image, const Rect &rect) {
    std::vector<float> out(std::size_t(rect.w) * rect.h * 4, 0.f);
    const Rect common = image.rect.intersected(rect);
    for (int y = common.y; y < common.y + common.h; ++y)
        std::memcpy(&out[(std::size_t(y - rect.y) * rect.w + std::size_t(common.x - rect.x)) * 4],
                    &image.rgba[(std::size_t(y - image.rect.y) * image.rect.w + std::size_t(common.x - image.rect.x)) * 4],
                    std::size_t(common.w) * 4 * sizeof(float));
    return out;
}

// Mixes from (t = 0) and to (t = 1) as the legacy engine’s Replace does, on associated values.
// A Smart Filter's blend mode, by the descriptor id its Blending Options keep; false when unknown.
bool filterBlend(const std::string &id, Blend &mode) {
    Descriptor d;
    DescriptorValue v;
    v.kind = DescriptorValue::Enum;
    v.unit = "BlnM";
    v.text = id;
    d.items.emplace_back("Md  ", v);
    mode = style::readBlend(d, "Md  ", Blend::Normal);
    return mode != Blend::Normal || id == "Nrml" || id == "normal";
}

void mix(const float *from, const float *to, float t, float *out) {
    const float a = from[3] * (1.f - t) + to[3] * t;
    for (int c = 0; c < 3; ++c) out[c] = a > 0.f ? (from[c] * from[3] * (1.f - t) + to[c] * to[3] * t) / a : 0.f;
    out[3] = a;
}

}  // namespace

// Gaussian Blur

namespace filters {

namespace {

// A pass's weights: a direct symmetric kernel (denom 0), or an extended box with a fractional
// endpoint. Returns its reach.
int axisKernel(double radius, int pass, double weights[32], double &edge, double &denom) {
    denom = 0;
    edge = 0;
    if (radius <= 2.0) {
        if (pass) { weights[0] = 1; return 0; }
        return measuredBlurKernel(radius, weights);
    }
    if (radius <= 5.0) {
        int radii[7];
        measuredBlurBoxes(radius, radii);
        const int n = radii[pass];
        if (!n) { weights[0] = 1; return 0; }
        edge = 1;
        denom = 2 * n + 1;
        return n;
    }
    if (pass >= 5) { weights[0] = 1; return 0; }
    const double variance = radius * radius / 5;
    const int n = std::max(0, int(std::floor((std::sqrt(12 * variance + 1) - 1) / 2)));
    edge = (variance * (2 * n + 1) - double(n) * (n + 1) * (2 * n + 1) / 3) / (2 * (double(n + 1) * (n + 1) - variance));
    edge = std::clamp(edge, 0.0, 1.0);
    denom = 2 * n + 1 + 2 * edge;
    return n + 1;
}

bool contains(const Rect &outer, const Rect &inner) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}

// One pass along one axis. Reads past the input's edge repeat it (GEGL's clamp), or are
// transparent when the input must first grow to the canvas.
void axisPass(std::vector<float> &buffer, Rect &rect, double radius, bool vertical, int pass, bool integer, const Rect *canvas) {
    double weights[32], edge, denom;
    const int reach = axisKernel(radius, pass, weights, edge, denom);
    Rect out = rect;
    if (canvas && !out.empty()) out = out.united(*canvas);
    // The bounds: intermediate passes keep a margin, the last active one gives it back.
    if (radius > 2 && !out.empty()) {
        int final = 4, prior = 4 * reach;
        if (radius <= 5) {
            int radii[7];
            final = measuredBlurBoxes(radius, radii) - 1;
            prior = 0;
            for (int i = 0; i < final; ++i) prior += radii[i];
        }
        const int margin = pass == final ? -prior : reach;
        if (vertical) { out.y -= margin; out.h += 2 * margin; }
        else { out.x -= margin; out.w += 2 * margin; }
    }
    if (out.empty()) {
        buffer.clear();
        rect = out;
        return;
    }
    const bool padding = canvas && !contains(rect, *canvas);
    // GEGL copies an identity pass with its edge repeated.
    const bool zeros = padding && reach;
    auto at = [&](int x, int y, int c) -> float {
        if (zeros && (x < rect.x || y < rect.y || x >= rect.x + rect.w || y >= rect.y + rect.h)) return 0.f;
        x = std::clamp(x, rect.x, rect.x + rect.w - 1);
        y = std::clamp(y, rect.y, rect.y + rect.h - 1);
        return buffer[(std::size_t(y - rect.y) * rect.w + std::size_t(x - rect.x)) * 4 + std::size_t(c)];
    };
    std::vector<float> dest(std::size_t(out.w) * out.h * 4);
    if (!reach) {
        for (int y = 0; y < out.h; ++y)
            for (int x = 0; x < out.w; ++x)
                for (int c = 0; c < 4; ++c) dest[(std::size_t(y) * out.w + x) * 4 + std::size_t(c)] = at(out.x + x, out.y + y, c);
        buffer = std::move(dest);
        rect = out;
        return;
    }
    const bool bytes = integer && radius <= 5;
    int final = 0;
    if (radius > 2 && radius <= 5) {
        int radii[7];
        final = measuredBlurBoxes(radius, radii) - 1;
    }
    const int lines = vertical ? out.w : out.h, length = vertical ? out.h : out.w;
    std::vector<double> src(std::size_t(length + 2 * reach));
    for (int line = 0; line < lines; ++line)
        for (int c = 0; c < 4; ++c) {
            // The line's samples, reach before and after (an 8-bit document's start as codes).
            for (int k = 0; k < length + 2 * reach; ++k) {
                const int along = (vertical ? out.y : out.x) + k - reach;
                float v = vertical ? at(out.x + line, along, c) : at(along, out.y + line, c);
                if (bytes) {
                    const double value = std::clamp(double(v) * 255.0, 0.0, 255.0);
                    src[std::size_t(k)] = (radius <= 2 || !vertical) ? std::floor(value + .5) : value;
                } else {
                    src[std::size_t(k)] = v;
                }
            }
            double sum = 0;
            if (denom)
                for (int k = 1; k < 2 * reach; ++k) sum += src[std::size_t(k)];
            for (int x = 0; x < length; ++x) {
                double value;
                if (denom) {
                    value = (sum + edge * (src[std::size_t(x)] + src[std::size_t(x + 2 * reach)])) / denom;
                    sum += src[std::size_t(x + 2 * reach)] - src[std::size_t(x + 1)];
                } else {
                    const std::size_t centre = std::size_t(x + reach);
                    value = weights[0] * src[centre];
                    for (int k = 1; k <= reach; ++k) value += weights[k] * (src[centre - std::size_t(k)] + src[centre + std::size_t(k)]);
                }
                const std::size_t index = vertical ? std::size_t(x) * out.w + line : std::size_t(line) * out.w + x;
                dest[index * 4 + std::size_t(c)] = float(value);
            }
        }
    const std::size_t count = std::size_t(out.w) * out.h;
    if (bytes && radius > 2 && !vertical) {
        for (float &v : dest) v /= 255;
    } else if (bytes) {
        for (std::size_t i = 0; i < count; ++i) {
            float *p = &dest[i * 4];
            const double alpha = std::clamp(std::floor(double(p[3]) + .5), 0.0, 255.0);
            for (int c = 0; c < 3; ++c) {
                const double value = std::clamp(std::floor(double(p[c]) + .5), 0.0, 255.0);
                p[c] = float(vertical && pass == final
                                 ? (alpha > 0 ? std::clamp(std::floor(value * 255 / alpha + .5), 0.0, 255.0) * alpha / (255 * 255) : 0)
                                 : value / 255);
            }
            p[3] = float(alpha / 255);
        }
    }
    // A premultiplied transparent pixel has no colour.
    for (std::size_t i = 0; i < count; ++i)
        if (dest[i * 4 + 3] <= 0) std::fill_n(&dest[i * 4], 4, 0.f);
    buffer = std::move(dest);
    rect = out;
}

}  // namespace

void gaussianBlur(std::vector<float> &premultiplied, Rect &rect, const Rect &canvas, double radius, bool bytes) {
    radius = std::clamp(radius, 0.0, 1000.0);
    for (int i = 0; i < 14; ++i) axisPass(premultiplied, rect, radius, i % 2, i / 2, bytes, i ? nullptr : &canvas);
}

}  // namespace filters

// ---- the stack ----

namespace smartfilters {

bool restoreMissingNames(Descriptor &fx) {
    auto *list = filterList(fx);
    if (!list) return false;
    bool changed = false;
    for (auto &entry : *list) {
        if (!entry.object) continue;
        DescriptorValue *name = findMutable(*entry.object, "Nm  ");
        const Descriptor *settings = entry.object->child("Fltr");
        if (!name || name->kind != DescriptorValue::Text || !name->text.empty() || !settings || settings->className.empty()) continue;
        char *title = g_utf16_to_utf8(settings->className.data(), settings->className.size(), nullptr, nullptr, nullptr);
        if (title && *title) {
            name->text = title;
            if (entry.object->boolean("hasoptions", true) && !g_str_has_suffix(title, "...") && !g_str_has_suffix(title, "…"))
                name->text += "...";
            name->units.clear();
            changed = true;
        }
        g_free(title);
    }
    return changed;
}

std::vector<Entry> entries(const SmartFilterStack &stack) {
    std::vector<Entry> out;
    if (!stack.fx) return out;
    const auto *list = stack.fx->list("filterFXList");
    for (std::size_t i = 0; list && i < list->size(); ++i) {
        const Descriptor *item = filterAt(*stack.fx, i);
        Entry e;
        if (item) {
            const Descriptor *filter = item->child("Fltr");
            // A filter with no settings (Invert) is known by its filterID.
            e.classId = filter ? filter->classId : item->number("filterID") == double(0x496E7672) ? "Invr" : std::string();
            e.name = menuName(item->text("Nm  "));
            e.enabled = item->boolean("enab", true);
            const Descriptor *blend = item->child("blendOptions");
            e.opacity = std::clamp((blend ? blend->number("Opct", 100) : 100) / 100, 0.0, 1.0);
            // Newer files name the modes in words ("normal"): read as the four-character ids.
            const std::string mode = blend ? blend->enumValue("Md  ") : std::string();
            const int index = styleedit::blendIndexOf(mode);
            e.blend = mode.empty() || mode == "normal" ? "Nrml" : index ? styleedit::blendIdAt(index) : mode;
            Blend drawnBlend = Blend::Normal;
            e.renderable = renderableItem(*item, e.classId, stack.folder, &stack) && filterBlend(e.blend, drawnBlend);
        }
        if (e.name.empty()) e.name = "PSD filter";
        out.push_back(std::move(e));
    }
    return out;
}

bool stackEnabled(const SmartFilterStack &stack) { return stack.fx && stack.fx->boolean("enab", true); }

SmartFilterStackPtr previewStack(const SmartFilterStack &stack, int index) {
    if (!stack.unfiltered || !stackEnabled(stack)) return nullptr;
    const auto list = entries(stack);
    if (index < 0 || std::size_t(index) >= list.size() || list[index].renderable) return nullptr;
    auto next = std::make_shared<SmartFilterStack>(stack);
    for (std::size_t i = 0; i < list.size(); ++i) {
        if ((!list[i].enabled && i != std::size_t(index)) || list[i].renderable) continue;
        const auto *item = filterAt(*stack.fx, i);
        if (!item || !previewable(*item, stack.folder)) return nullptr;
        recordRender(*next, *item->child("Fltr"));
    }
    next->filtered = Surface();
    // Show a hidden target in the preview too. Cancel restores visibility.
    return list[index].enabled ? next : withFilterEnabled(*next, index, true);
}
bool maskEnabled(const SmartFilterStack &stack) { return stack.fx && stack.fx->boolean("filterMaskEnable", true); }
bool maskLinked(const SmartFilterStack &stack) { return stack.fx && stack.fx->boolean("filterMaskLinked", true); }
bool maskExtendsWhite(const SmartFilterStack &stack) { return stack.fx && stack.fx->boolean("filterMaskExtendWithWhite", true); }

namespace {

template <class Change> SmartFilterStackPtr withFilter(const SmartFilterStack &stack, int index, Change change) {
    std::shared_ptr<Descriptor> fx;
    auto next = editable(stack, &fx);
    if (!next) return nullptr;
    auto *list = filterList(*fx);
    if (!list || index < 0 || std::size_t(index) >= list->size() || !(*list)[std::size_t(index)].object) return nullptr;
    if (!change(*(*list)[std::size_t(index)].object)) return nullptr;
    next->filtered = Surface();
    return next;
}

template <class Change> SmartFilterStackPtr withStack(const SmartFilterStack &stack, Change change) {
    std::shared_ptr<Descriptor> fx;
    auto next = editable(stack, &fx);
    if (!next) return nullptr;
    change(*fx);
    next->filtered = Surface();
    return next;
}

Descriptor &blendOptions(Descriptor &item) {
    DescriptorValue *v = findMutable(item, "blendOptions");
    if (!v || v->kind != DescriptorValue::Object || !v->object) {
        DescriptorValue made;
        made.kind = DescriptorValue::Object;
        made.object = std::make_shared<Descriptor>();
        made.object->classId = "blendOptions";
        item.items.emplace_back("blendOptions", std::move(made));
        v = &item.items.back().second;
    }
    return *v->object;
}

}  // namespace

SmartFilterStackPtr withFilterEnabled(const SmartFilterStack &stack, int index, bool enabled) {
    return withFilter(stack, index, [&](Descriptor &item) { setBoolean(item, "enab", enabled); return true; });
}
SmartFilterStackPtr withStackEnabled(const SmartFilterStack &stack, bool enabled) {
    return withStack(stack, [&](Descriptor &fx) { setBoolean(fx, "enab", enabled); });
}
SmartFilterStackPtr withMaskEnabled(const SmartFilterStack &stack, bool enabled) {
    return withStack(stack, [&](Descriptor &fx) { setBoolean(fx, "filterMaskEnable", enabled); });
}
SmartFilterStackPtr withMaskLinked(const SmartFilterStack &stack, bool linked) {
    return withStack(stack, [&](Descriptor &fx) { setBoolean(fx, "filterMaskLinked", linked); });
}
SmartFilterStackPtr withFilterRemoved(const SmartFilterStack &stack, int index) {
    std::shared_ptr<Descriptor> fx;
    auto next = editable(stack, &fx);
    auto *list = next ? filterList(*fx) : nullptr;
    if (!list || index < 0 || std::size_t(index) >= list->size()) return nullptr;
    list->erase(list->begin() + index);
    next->filtered = Surface();
    return next;
}
SmartFilterStackPtr withFilterOpacity(const SmartFilterStack &stack, int index, double opacity) {
    return withFilter(stack, index, [&](Descriptor &item) {
        Descriptor &blend = blendOptions(item);
        DescriptorValue *v = findMutable(blend, "Opct");
        if (!v) {
            DescriptorValue made;
            made.kind = DescriptorValue::Unit;
            made.unit = "#Prc";
            blend.items.emplace_back("Opct", std::move(made));
            v = &blend.items.back().second;
        }
        v->number = std::clamp(opacity, 0.0, 1.0) * 100;
        return true;
    });
}
SmartFilterStackPtr withFilterBlend(const SmartFilterStack &stack, int index, const std::string &mode) {
    return withFilter(stack, index, [&](Descriptor &item) {
        Descriptor &blend = blendOptions(item);
        DescriptorValue *v = findMutable(blend, "Md  ");
        if (!v) {
            DescriptorValue made;
            made.kind = DescriptorValue::Enum;
            made.type = "enum";
            made.unit = "BlnM";
            blend.items.emplace_back("Md  ", std::move(made));
            v = &blend.items.back().second;
        }
        v->kind = DescriptorValue::Enum;
        v->text = mode;
        return true;
    });
}
SmartFilterStackPtr withFilterMoved(const SmartFilterStack &stack, int from, int to) {
    std::shared_ptr<Descriptor> fx;
    auto next = editable(stack, &fx);
    auto *list = next ? filterList(*fx) : nullptr;
    if (!list || from < 0 || to < 0 || std::size_t(from) >= list->size() || std::size_t(to) >= list->size()) return nullptr;
    DescriptorValue moved = std::move((*list)[std::size_t(from)]);
    list->erase(list->begin() + from);
    list->insert(list->begin() + to, std::move(moved));
    next->filtered = Surface();
    return next;
}

namespace {

DescriptorValue booleanValue(bool flag) {
    DescriptorValue v;
    v.kind = DescriptorValue::Boolean;
    v.flag = flag;
    return v;
}
DescriptorValue objectValue(std::shared_ptr<Descriptor> object) {
    DescriptorValue v;
    v.kind = DescriptorValue::Object;
    v.object = std::move(object);
    return v;
}
DescriptorValue colourValue(const double rgb[3]) {
    auto c = std::make_shared<Descriptor>();
    c->classId = "RGBC";
    const char *keys[] = {"Rd  ", "Grn ", "Bl  "};
    for (int i = 0; i < 3; ++i) {
        DescriptorValue v;
        v.kind = DescriptorValue::Double;
        v.number = std::clamp(rgb[i], 0.0, 255.0);
        c->items.emplace_back(keys[i], std::move(v));
    }
    return objectValue(std::move(c));
}

// The filterID PSD stores: a four-character class as its code, the newer filters by number.
bool filterId(const std::string &classId, int64_t *id) {
    static const std::pair<const char *, int64_t> numbered[] = {
        {"boxblur", 855}, {"smartSharpen", 862}, {"surfaceBlur", 866}, {"vibrance", 9}, {"photoFilter", 10}};
    for (const auto &[name, value] : numbered)
        if (classId == name) {
            *id = value;
            return true;
        }
    if (classId.size() != 4) return false;
    *id = int64_t(uint32_t(uint8_t(classId[0])) << 24 | uint32_t(uint8_t(classId[1])) << 16 | uint32_t(uint8_t(classId[2])) << 8 |
                  uint8_t(classId[3]));
    return true;
}

}  // namespace

SmartFilterStackPtr newStack(std::shared_ptr<const std::vector<float>> unfiltered, const Rect &rect,
                             std::shared_ptr<const std::vector<float>> mask, const Rect &maskRect, bool extendWhite) {
    auto fx = std::make_shared<Descriptor>();
    fx->classId = "filterFXStyle";
    fx->items.emplace_back("enab", booleanValue(true));
    fx->items.emplace_back("validAtPosition", booleanValue(true));
    fx->items.emplace_back("filterMaskEnable", booleanValue(true));
    fx->items.emplace_back("filterMaskLinked", booleanValue(true));
    fx->items.emplace_back("filterMaskExtendWithWhite", booleanValue(extendWhite));
    DescriptorValue list;
    list.kind = DescriptorValue::List;
    fx->items.emplace_back("filterFXList", std::move(list));
    auto stack = std::make_shared<SmartFilterStack>();
    stack->fx = std::move(fx);
    stack->edited = true;
    stack->cacheEdited = true;
    stack->unfiltered = std::move(unfiltered);
    stack->unfilteredRect = rect;
    stack->mask = std::move(mask);
    stack->maskRect = stack->mask ? maskRect : Rect{};
    return stack;
}

Descriptor filterEntry(const Descriptor &settings, const std::string &title, const double foreground[3], const double background[3]) {
    // Find Edges, Facet and Invert have no settings: PSD keys them by id alone.
    const std::string &cls = settings.classId;
    const bool options = cls != "FndE" && cls != "Fct " && cls != "Invr";
    Descriptor item;
    item.classId = "filterFX";
    DescriptorValue name;
    name.kind = DescriptorValue::Text;
    // PSD filter names that differ from their menu titles.
    static const std::pair<const char *, const char *> stored[] = {
        {"DstS", "Dust && Scratches..."}, {"BrgC", "Brightness/&Contrast..."}, {"vibrance", "Color and vibrance..."}};
    for (const auto &[id, text] : stored)
        if (cls == id) name.text = text;
    if (name.text.empty()) name.text = title + (options ? "..." : "");
    item.items.emplace_back("Nm  ", std::move(name));
    auto blend = std::make_shared<Descriptor>();
    blend->classId = "blendOptions";
    DescriptorValue opacity;
    opacity.kind = DescriptorValue::Unit;
    opacity.unit = "#Prc";
    opacity.number = 100;
    blend->items.emplace_back("Opct", std::move(opacity));
    DescriptorValue mode;
    mode.kind = DescriptorValue::Enum;
    mode.unit = "BlnM";
    mode.text = "normal";
    blend->items.emplace_back("Md  ", std::move(mode));
    item.items.emplace_back("blendOptions", objectValue(std::move(blend)));
    item.items.emplace_back("enab", booleanValue(true));
    item.items.emplace_back("hasoptions", booleanValue(options));
    item.items.emplace_back("FrgC", colourValue(foreground));
    item.items.emplace_back("BckC", colourValue(background));
    if (options) item.items.emplace_back("Fltr", objectValue(deepCopy(settings)));
    int64_t id = 0;
    if (filterId(settings.classId, &id)) {
        DescriptorValue v;
        v.kind = DescriptorValue::Integer;
        v.integer = id;
        v.number = double(id);
        item.items.emplace_back("filterID", std::move(v));
    }
    return item;
}

SmartFilterStackPtr withFilterAdded(const SmartFilterStack &stack, const Descriptor &entry) {
    std::shared_ptr<Descriptor> fx;
    auto next = editable(stack, &fx);
    auto *list = next ? filterList(*fx) : nullptr;
    if (!list) return nullptr;
    list->push_back(objectValue(deepCopy(entry)));
    if (const Descriptor *settings = entry.child("Fltr")) recordRender(*next, *settings);
    next->filtered = Surface();
    return next;
}

bool drawsEntry(const Descriptor &entry, const std::string &folder) {
    const Descriptor *filter = entry.child("Fltr");
    const std::string id = filter ? filter->classId : std::string();
    return renderableItem(entry, id, folder, nullptr);
}

std::vector<uint8_t> drawnHereBlock(const SmartFilterStack &stack) {
    if (stack.drawnHere.empty()) return {};
    std::string text = "omSF 1\n";
    char line[16];
    for (uint32_t digest : stack.drawnHere) {
        std::snprintf(line, sizeof line, "%08x\n", digest);
        text += line;
    }
    return std::vector<uint8_t>(text.begin(), text.end());
}

void readDrawnHereBlock(SmartFilterStack &stack, const uint8_t *data, std::size_t size) {
    const std::string text(reinterpret_cast<const char *>(data), size);
    if (text.rfind("omSF 1\n", 0) != 0) return;
    std::size_t at = 7;
    while (at + 9 <= text.size()) {
        const std::string hex = text.substr(at, 8);
        if (hex.find_first_not_of("0123456789abcdef") != std::string::npos || text[at + 8] != '\n') break;
        stack.drawnHere.push_back(uint32_t(std::stoul(hex, nullptr, 16)));
        at += 9;
    }
}

SmartFilterStackPtr withMask(const SmartFilterStack &stack, std::shared_ptr<const std::vector<float>> mask, const Rect &rect) {
    auto next = std::make_shared<SmartFilterStack>(stack);
    next->mask = std::move(mask);
    next->maskRect = next->mask ? rect : Rect{};
    next->cacheEdited = true;
    next->filtered = Surface();
    return next;
}

SmartFilterStackPtr withFilterSettings(const SmartFilterStack &stack, int index, const Descriptor &settings) {
    auto next = withFilter(stack, index, [&](Descriptor &item) {
        DescriptorValue *v = findMutable(item, "Fltr");
        if (!v || v->kind != DescriptorValue::Object) return false;
        v->object = deepCopy(settings);
        return true;
    });
    // A Filter menu filter edited here is drawn here from now on.
    if (next && (filters::menuFilter(settings.classId) || settings.classId == "smartSharpen" || settings.classId == "Dspl")) {
        auto own = std::make_shared<SmartFilterStack>(*next);
        if (!revisedKernel(settings.classId) || !recorded(stack, settings, true)) recordRender(*own, settings);
        next = std::move(own);
    }
    return next;
}

std::shared_ptr<Descriptor> filterSettings(const SmartFilterStack &stack, int index) {
    const Descriptor *item = stack.fx && index >= 0 ? filterAt(*stack.fx, std::size_t(index)) : nullptr;
    const Descriptor *settings = item ? item->child("Fltr") : nullptr;
    return settings ? deepCopy(*settings) : nullptr;
}

bool render(const SmartFilterStack &stack, const Rect &canvas, const AdjustmentContext &document, Surface *pixels, int *x, int *y,
            Surface *unmasked, std::string *why) {
    const int depth = document.depth;
    auto fail = [&](const char *reason) {
        if (why) *why = reason;
        return false;
    };
    if (!stack.fx) return fail("The Smart Object has no Smart Filters.");
    if (!stack.unfiltered || stack.unfilteredRect.empty()) return fail("This Smart Object's unfiltered pixels are not in the file.");
    const Image unfiltered{stack.unfilteredRect, *stack.unfiltered};
    const bool on = stackEnabled(stack);
    const auto list = entries(stack);
    const bool bytes = depth == 8;
    Image filtered = unfiltered;
    for (std::size_t i = 0; on && i < list.size(); ++i) {
        const Entry &e = list[i];
        if (!e.enabled) continue;
        if (!e.renderable) return fail("A Smart Filter on this object cannot be drawn yet.");
        const Descriptor &item = *filterAt(*stack.fx, i);
        const Descriptor *filter = item.child("Fltr");
        Image next;
        if (e.classId == "GsnB") {
            next = filtered;
            premultiply(next.rgba);
            filters::gaussianBlur(next.rgba, next.rect, canvas, filter->number("Rds ", 1), bytes);
            unpremultiply(next.rgba);
        } else if (e.classId == "BanW") {
            const AdjustmentPtr bw = adjust::makeBlackWhite(*filter, document, true);
            if (!bw) return fail("A Smart Filter's settings are damaged.");
            next = filtered;
            bw->apply(next.rgba.data(), next.rgba.size() / 4);
        } else if (filters::menuFilter(e.classId)) {
            // Laid out over the canvas, as on a pixel layer with nothing selected (a selection
            // became the filter mask), in the colours and seed the filter was added with.
            filters::MenuContext context;
            context.frame = canvas.empty() ? filtered.rect : canvas;
            const float black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
            entryColour(item, "FrgC", black, context.foreground);
            entryColour(item, "BckC", white, context.background);
            context.seed = entrySeed(*filter);
            context.legacy = revisedKernel(e.classId) && !recorded(stack, *filter);
            if (e.classId == "AdNs" && !context.legacy && !filter->find("FlRs")) context.seed = 0x5eed0001U;
            next = filtered;
            if (!filters::runMenuFilter(*filter, next.rgba, next.rect, canvas, depth, context, why)) return false;
        } else if (filters::adjustmentSupports(item)) {
            const AdjustmentPtr adjustment = filters::makeAdjustmentFilter(item, document, filtered.rgba.data(), filtered.rgba.size() / 4);
            if (!adjustment) return fail("A Smart Filter's settings are damaged.");
            next = filtered;
            adjustment->apply(next.rgba.data(), next.rgba.size() / 4);
        } else {
            next = filtered;
            if (!filters::runSmart2(item, next.rgba, next.rect, canvas, depth, why, stack.folder)) return false;
        }
        // Its Blending Options: its result over what it filtered, in its mode (the layers' own
        // formula; Dissolve's pixels chosen by the reference editor’s noise at its opacity), at its opacity.
        Blend mode = Blend::Normal;
        filterBlend(e.blend, mode);
        if (e.opacity < 1 || mode != Blend::Normal) {
            const Rect r = next.rect.united(filtered.rect);
            const std::vector<float> from = over(filtered, r), to = over(next, r);
            next.rect = r;
            next.rgba.assign(from.size(), 0.f);
            const int opacityByte = std::clamp(int(std::floor(float(e.opacity) * 255.f + .5f)), 0, 255);
            for (std::size_t p = 0; p < from.size(); p += 4) {
                float top[4] = {to[p], to[p + 1], to[p + 2], to[p + 3]};
                if (mode == Blend::Dissolve) {
                    const int x = r.x + int((p / 4) % std::size_t(r.w)), y = r.y + int((p / 4) / std::size_t(r.w));
                    const bool shows = opacityByte > 0 && psdNoiseByte(x + 181, y + 43) <= opacityByte;
                    std::copy_n(shows ? top : &from[p], 4, &next.rgba[p]);
                    continue;
                }
                if (mode != Blend::Normal && from[p + 3] > 0.f) {
                    float blended[3];
                    blendColour(mode, &from[p], top, blended);
                    // Where the image below is partly clear, the filter's own colour shows through.
                    for (int c = 0; c < 3; ++c) top[c] = blended[c] * from[p + 3] + top[c] * (1.f - from[p + 3]);
                }
                mix(&from[p], top, float(e.opacity), &next.rgba[p]);
            }
        }
        filtered = std::move(next);
    }
    // What is kept: the filters' result within the canvas.
    const Rect area = filtered.rect.united(unfiltered.rect).intersected(canvas);
    if (area.empty()) {
        *pixels = Surface();
        if (unmasked) *unmasked = Surface();
        *x = *y = 0;
        return true;
    }
    std::vector<float> top = over(filtered, area), bottom = over(unfiltered, area), out(top.size());
    if (bytes)
        for (float &v : top) v = std::floor(std::clamp(v, 0.f, 1.f) * 255.f + .5f) / 255.f;
    // The shared mask between the unfiltered render (0) and the filters (1).
    const bool masked = on && maskEnabled(stack) && stack.mask;
    const bool white = maskExtendsWhite(stack);
    const Rect &m = stack.maskRect;
    for (int row = 0; row < area.h; ++row)
        for (int col = 0; col < area.w; ++col) {
            const std::size_t i = (std::size_t(row) * area.w + col) * 4;
            float t = 1.f;
            if (masked) {
                const int mx = area.x + col - m.x, my = area.y + row - m.y;
                t = mx >= 0 && my >= 0 && mx < m.w && my < m.h ? (*stack.mask)[std::size_t(my) * m.w + mx] : white ? 1.f : 0.f;
            }
            if (bytes && masked) oma_psd_filter_mask_byte(&bottom[i], &top[i], t, &out[i]);
            else mix(&bottom[i], &top[i], t, &out[i]);
        }
    *pixels = Surface(area.w, area.h);
    pixels->write({0, 0, area.w, area.h}, out.data());
    if (unmasked) {
        *unmasked = Surface(area.w, area.h);
        unmasked->write({0, 0, area.w, area.h}, top.data());
    }
    *x = area.x;
    *y = area.y;
    return true;
}

}  // namespace smartfilters

}  // namespace oma::core
