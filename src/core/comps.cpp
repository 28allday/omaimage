#include "comps.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

#include "psd/descriptor.h"

namespace oma::core {

using psd::Descriptor;
using psd::DescriptorValue;

namespace {

// ---- descriptor values ----

DescriptorValue *find(Descriptor &d, const char *key) {
    for (auto &item : d.items)
        if (item.first == key) return &item.second;
    return nullptr;
}
void put(Descriptor &d, const char *key, DescriptorValue v) {
    if (DescriptorValue *old = find(d, key)) *old = std::move(v);
    else d.items.emplace_back(key, std::move(v));
}
DescriptorValue integer(int64_t v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Integer;
    out.integer = v;
    out.number = double(v);
    out.type = "long";
    return out;
}
DescriptorValue real(double v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Double;
    out.number = v;
    out.type = "doub";
    return out;
}
DescriptorValue percent(double v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Unit;
    out.unit = "#Prc";
    out.number = v;
    out.type = "UntF";
    return out;
}
DescriptorValue flag(bool v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Boolean;
    out.flag = v;
    out.type = "bool";
    return out;
}
DescriptorValue text(const std::string &v) {
    DescriptorValue out;
    out.kind = DescriptorValue::Text;
    out.text = v;
    out.type = "TEXT";
    return out;
}
DescriptorValue enumerated(const char *type, const std::string &value) {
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
DescriptorValue list(std::vector<DescriptorValue> items) {
    DescriptorValue out;
    out.kind = DescriptorValue::List;
    out.list = std::move(items);
    out.type = "VlLs";
    return out;
}
Descriptor point(DescriptorValue h, DescriptorValue v) {
    Descriptor p;
    p.classId = "null";
    put(p, "Hrzn", std::move(h));
    put(p, "Vrtc", std::move(v));
    return p;
}

// ---- blend modes as comps name them ----

struct ModeName { const char *name; Blend mode; };
const ModeName kModes[] = {
    {"normal", Blend::Normal}, {"dissolve", Blend::Dissolve}, {"darken", Blend::Darken}, {"multiply", Blend::Multiply},
    {"colorBurn", Blend::ColorBurn}, {"linearBurn", Blend::LinearBurn}, {"darkerColor", Blend::DarkerColor},
    {"lighten", Blend::Lighten}, {"screen", Blend::Screen}, {"colorDodge", Blend::ColorDodge}, {"linearDodge", Blend::LinearDodge},
    {"lighterColor", Blend::LighterColor}, {"overlay", Blend::Overlay}, {"softLight", Blend::SoftLight}, {"hardLight", Blend::HardLight},
    {"vividLight", Blend::VividLight}, {"linearLight", Blend::LinearLight}, {"pinLight", Blend::PinLight}, {"hardMix", Blend::HardMix},
    {"difference", Blend::Difference}, {"exclusion", Blend::Exclusion}, {"blendSubtraction", Blend::Subtract},
    {"blendDivide", Blend::Divide}, {"hue", Blend::Hue}, {"saturation", Blend::Saturation}, {"color", Blend::Color},
    {"luminosity", Blend::Luminosity},
    // The four-character ids older files use.
    {"Nrml", Blend::Normal}, {"Dslv", Blend::Dissolve}, {"Drkn", Blend::Darken}, {"Mltp", Blend::Multiply}, {"CBrn", Blend::ColorBurn},
    {"Lghn", Blend::Lighten}, {"Scrn", Blend::Screen}, {"CDdg", Blend::ColorDodge}, {"Ovrl", Blend::Overlay}, {"SftL", Blend::SoftLight},
    {"HrdL", Blend::HardLight}, {"Dfrn", Blend::Difference}, {"Xclu", Blend::Exclusion}, {"H   ", Blend::Hue}, {"Strt", Blend::Saturation},
    {"Clr ", Blend::Color}, {"Lmns", Blend::Luminosity}};

bool modeFromName(const std::string &name, Blend *mode, bool *pass) {
    if (name == "passThrough") { *pass = true; return true; }
    for (const auto &m : kModes)
        if (name == m.name) { *mode = m.mode; *pass = false; return true; }
    return false;
}
const char *nameOfMode(Blend mode) {
    for (const auto &m : kModes)
        if (m.mode == mode) return m.name;
    return "normal";
}

// PSD recalls percentages into byte-valued opacity and Fill.
double fromPercent(double p) { return std::lround(std::clamp(p, 0.0, 100.0) * 255.0 / 100.0) / 255.0; }

// The pixel mask: the one that is neither a vector's render nor drawn from another record.
MaskPtr *pixelMaskSlot(Layer &layer) {
    if (layer.mask && !layer.mask->fromVector && !layer.mask->derived) return &layer.mask;
    if (layer.secondMask && !layer.secondMask->fromVector && !layer.secondMask->derived) return &layer.secondMask;
    return nullptr;
}
const LayerMask *pixelMask(const Layer &layer) {
    if (layer.mask && !layer.mask->fromVector && !layer.mask->derived) return layer.mask.get();
    if (layer.secondMask && !layer.secondMask->fromVector && !layer.secondMask->derived) return layer.secondMask.get();
    return nullptr;
}

bool sameEffects(const std::shared_ptr<const std::vector<uint8_t>> &a, const std::shared_ptr<const std::vector<uint8_t>> &b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return *a == *b;
}

// Every layer that takes part in comps, depth first: not those drawn from another record.
void forEachCompLayer(const std::vector<LayerPtr> &list, const std::function<void(const Layer &)> &visit) {
    for (const auto &l : list) {
        if (l->derived) continue;
        visit(*l);
        forEachCompLayer(l->children, visit);
    }
}

std::vector<LayerCompList::Baseline> baselineOf(const DocumentState &state) {
    std::vector<LayerCompList::Baseline> out;
    forEachCompLayer(state.layers, [&](const Layer &l) { out.push_back({l.id, captureLayer(l), l.pixels}); });
    return out;
}

// Rewrites every layer, children first, through edit. Layers edit returns false for stay shared.
void rewriteLayers(std::vector<LayerPtr> &list, const std::function<bool(Layer &)> &edit) {
    for (LayerPtr &entry : list) {
        auto copy = std::make_shared<Layer>(*entry);
        rewriteLayers(copy->children, edit);
        const bool childrenChanged = copy->children != entry->children;
        if (edit(*copy) || childrenChanged) entry = std::move(copy);
    }
}

std::shared_ptr<LayerCompList> mutableList(DocumentState &state) {
    auto list = state.comps ? std::make_shared<LayerCompList>(*state.comps) : std::make_shared<LayerCompList>();
    state.comps = list;
    return list;
}

// Puts the current settings of every layer under id.
void captureAll(DocumentState &state, uint32_t id) {
    rewriteLayers(state.layers, [&](Layer &l) {
        if (l.derived) return false;
        auto states = l.comps ? std::make_shared<LayerCompStates>(*l.comps) : std::make_shared<LayerCompStates>();
        states->states[id] = captureLayer(l);
        l.comps = std::move(states);
        return true;
    });
}

const LayerComp *findComp(const LayerCompList &list, uint32_t id) {
    for (const auto &c : list.comps)
        if (c.id == id) return &c;
    return nullptr;
}

bool fail(std::string *error, const char *why) {
    if (error) *error = why;
    return false;
}

void jsonString(std::string &out, const std::string &s) {
    out += '"';
    for (const unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out += buffer;
        } else out += char(c);
    }
    out += '"';
}

}  // namespace

bool sameCompState(const CompState &a, const CompState &b) {
    return a.visible == b.visible && a.x == b.x && a.y == b.y && a.opacity == b.opacity && a.fill == b.fill && a.blend == b.blend &&
           a.passThrough == b.passThrough && a.maskHidesEffects == b.maskHidesEffects && sameEffects(a.effects, b.effects) &&
           a.hasMask == b.hasMask && a.maskEnabled == b.maskEnabled && a.maskLinked == b.maskLinked && a.maskX == b.maskX &&
           a.maskY == b.maskY;
}

CompState captureLayer(const Layer &layer) {
    CompState s;
    s.visible = layer.visible;
    if (!layer.isGroup) {
        s.x = layer.x;
        s.y = layer.y;
    }
    s.opacity = layer.opacity;
    s.fill = layer.fill;
    s.blend = layer.blend;
    s.passThrough = layer.isGroup && layer.passThrough;
    s.effects = layer.effects;
    if (const LayerMask *m = pixelMask(layer)) {
        s.hasMask = true;
        s.maskEnabled = !m->disabled;
        s.maskLinked = m->linked;
        s.maskX = m->x;
        s.maskY = m->y;
        s.maskHidesEffects = m->hidesEffects;
    }
    return s;
}

// ---- reading ----

bool readCompList(const Descriptor &resource, LayerCompList &out) {
    const auto *rows = resource.list("list");
    if (!rows) return false;
    for (const auto &row : *rows) {
        if (!row.object) return false;
        const Descriptor &d = *row.object;
        LayerComp c;
        const DescriptorValue *id = d.find("compID");
        if (!id || (id->kind != DescriptorValue::Integer && id->kind != DescriptorValue::LargeInteger)) return false;
        c.id = uint32_t(id->integer);
        c.captured = uint32_t(d.number("capturedInfo", kCompAll));
        c.name = d.text("Nm  ");
        c.comment = d.text("comment");
        if (!c.id || findComp(out, c.id)) return false;
        out.comps.push_back(std::move(c));
    }
    if (const DescriptorValue *last = resource.find("lastAppliedComp"); last && last->kind == DescriptorValue::Integer)
        out.lastApplied = uint32_t(last->integer);
    return true;
}

bool readLayerComps(const Descriptor &cmls, int left, int top, int maskLeft, int maskTop, bool group, LayerCompStates &out) {
    const auto *rows = cmls.list("layerSettings");
    if (!rows) return false;
    if (const Descriptor *ref = cmls.child("origFXRefPoint")) {
        out.fxRefX = ref->number("Hrzn", 0);
        out.fxRefY = ref->number("Vrtc", 0);
    }
    // Each row inherits the ones before it.
    CompState carry;
    double ox = 0, oy = 0, mox = 0, moy = 0, opacity = 100, fill = 100;
    for (const auto &row : *rows)
        if (row.object && row.object->child("imageMask")) carry.hasMask = true;
    for (const auto &row : *rows) {
        if (!row.object) return false;
        const Descriptor &d = *row.object;
        if (const DescriptorValue *v = d.find("enab")) carry.visible = v->flag;
        if (const Descriptor *o = d.child("Ofst")) {
            ox = o->number("Hrzn", ox);
            oy = o->number("Vrtc", oy);
        }
        if (const Descriptor *b = d.child("blendOptions")) {
            opacity = b->number("Opct", opacity);
            fill = b->number("fillOpacity", fill);
            if (const DescriptorValue *v = b->find("layerMaskAsGlobalMask")) carry.maskHidesEffects = v->flag;
            const std::string mode = b->enumValue("Md  ");
            if (!mode.empty() && !modeFromName(mode, &carry.blend, &carry.passThrough)) return false;
        }
        if (const DescriptorValue *fx = d.find("Lefx"); fx && fx->kind == DescriptorValue::Object && fx->object) {
            if (fx->object->items.empty()) carry.effects = nullptr;
            else {
                std::vector<uint8_t> block = {0, 0, 0, 0, 0, 0, 0, 16};
                const std::vector<uint8_t> body = psd::writeDescriptor(*fx->object);
                block.insert(block.end(), body.begin(), body.end());
                carry.effects = std::make_shared<const std::vector<uint8_t>>(std::move(block));
            }
        }
        if (const Descriptor *m = d.child("imageMask")) {
            if (const DescriptorValue *v = m->find("enab")) carry.maskEnabled = v->flag;
            if (const DescriptorValue *v = m->find("Lnkd")) carry.maskLinked = v->flag;
            if (const Descriptor *o = m->child("Ofst")) {
                mox = o->number("Hrzn", mox);
                moy = o->number("Vrtc", moy);
            }
        }
        if (!std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(mox) || !std::isfinite(moy)) return false;
        CompState s = carry;
        s.opacity = fromPercent(opacity);
        s.fill = fromPercent(fill);
        s.x = int(std::lround(group ? ox : left + ox));
        s.y = int(std::lround(group ? oy : top + oy));
        s.maskX = int(std::lround(maskLeft + mox));
        s.maskY = int(std::lround(maskTop + moy));
        const auto *ids = d.list("compList");
        if (!ids) return false;
        for (const auto &id : *ids) {
            if (id.kind != DescriptorValue::Integer) return false;
            out.states[uint32_t(id.integer)] = s;
        }
    }
    return true;
}

// ---- writing ----

std::vector<uint8_t> writeCompList(const LayerCompList &comps) {
    Descriptor root;
    root.classId = "null";
    std::vector<DescriptorValue> rows;
    for (const auto &c : comps.comps) {
        Descriptor row;
        row.classId = "Comp";
        put(row, "Nm  ", text(c.name));
        if (!c.comment.empty()) put(row, "comment", text(c.comment));
        put(row, "compID", integer(c.id));
        put(row, "capturedInfo", integer(c.captured));
        DescriptorValue v = object(std::move(row));
        rows.push_back(std::move(v));
    }
    put(root, "list", list(std::move(rows)));
    if (comps.lastApplied >= 0) put(root, "lastAppliedComp", integer(comps.lastApplied));
    std::vector<uint8_t> out = {0, 0, 0, 16};
    const auto body = psd::writeDescriptor(root);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<uint8_t> writeLayerComps(const LayerCompStates &states, uint32_t layerId, int left, int top, int maskLeft, int maskTop,
                                     bool group) {
    Descriptor root;
    root.classId = "null";
    put(root, "origFXRefPoint", object(point(real(states.fxRefX), real(states.fxRefY))));
    put(root, "LyrI", integer(layerId));
    std::vector<DescriptorValue> rows;
    // Comps first, the Last Document State last, as The reference writer writes them; every row whole.
    std::vector<uint32_t> order;
    for (const auto &[id, s] : states.states)
        if (id) order.push_back(id);
    if (states.states.count(0)) order.push_back(0);
    for (uint32_t id : order) {
        const CompState &s = states.states.at(id);
        Descriptor row;
        row.classId = "null";
        put(row, "enab", flag(s.visible));
        put(row, "Ofst", object(point(integer(group ? s.x : s.x - left), integer(group ? s.y : s.y - top))));
        Descriptor blend;
        blend.classId = "null";
        put(blend, "Opct", percent(s.opacity * 100));
        put(blend, "fillOpacity", percent(s.fill * 100));
        put(blend, "layerMaskAsGlobalMask", flag(s.maskHidesEffects));
        put(blend, "Md  ", enumerated("BlnM", s.passThrough ? "passThrough" : nameOfMode(s.blend)));
        put(row, "blendOptions", object(std::move(blend)));
        Descriptor effects;
        effects.classId = "null";
        if (s.effects && s.effects->size() > 8)
            if (auto parsed = psd::parseDescriptor(s.effects->data() + 8, s.effects->size() - 8)) effects = *parsed;
        put(row, "Lefx", object(std::move(effects)));
        if (s.hasMask) {
            Descriptor mask;
            mask.classId = "null";
            put(mask, "enab", flag(s.maskEnabled));
            put(mask, "Lnkd", flag(s.maskLinked));
            put(mask, "Ofst", object(point(integer(s.maskX - maskLeft), integer(s.maskY - maskTop))));
            put(row, "imageMask", object(std::move(mask)));
        }
        put(row, "compList", list({integer(id)}));
        rows.push_back(object(std::move(row)));
    }
    put(root, "layerSettings", list(std::move(rows)));
    std::vector<uint8_t> out = {0, 0, 0, 16};
    const auto body = psd::writeDescriptor(root);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// ---- actions ----

bool compsPending(const DocumentState &state) {
    if (!state.comps) return false;
    const auto &before = state.comps->baseline;
    const auto now = baselineOf(state);
    if (before.size() != now.size()) return true;
    for (std::size_t i = 0; i < now.size(); ++i)
        if (before[i].id != now[i].id || !sameCompState(before[i].state, now[i].state) || !before[i].pixels.sharesAllTiles(now[i].pixels))
            return true;
    return false;
}

void settleLastState(DocumentState &state) {
    if (!state.comps) return;
    captureAll(state, 0);
    auto list = mutableList(state);
    list->lastApplied = -1;
    list->baseline = baselineOf(state);
}

void markCompBaseline(DocumentState &state) {
    if (!state.comps) return;
    mutableList(state)->baseline = baselineOf(state);
}

bool applyComp(DocumentState &state, uint32_t id, bool restoreLast, std::string *error) {
    if (!state.comps) return fail(error, "This document has no layer comps.");
    uint32_t flags = kCompAll;
    if (restoreLast) id = 0;
    else {
        const LayerComp *comp = findComp(*state.comps, id);
        if (!comp || !id) return fail(error, "The requested layer comp no longer exists.");
        flags = comp->captured;
    }
    if (flags & ~kCompAll) return fail(error, "This layer comp captures settings the editor cannot yet recall.");
    DocumentState next = state;
    if (compsPending(next)) {
        settleLastState(next);
        // Pending edits already are the Last Document State.
        if (restoreLast) flags = 0;
    }
    bool complete = true;
    forEachCompLayer(next.layers, [&](const Layer &l) { complete = complete && l.comps && l.comps->states.count(id); });
    if (!complete) return fail(error, "A layer has no settings for this comp. It was added after the comp was made.");
    if (flags)
        rewriteLayers(next.layers, [&](Layer &l) {
            if (l.derived) return false;
            const CompState &s = l.comps->states.at(id);
            MaskPtr *slot = pixelMaskSlot(l);
            std::shared_ptr<LayerMask> mask = slot ? std::make_shared<LayerMask>(**slot) : nullptr;
            if (flags & kCompVisibility) {
                l.visible = s.visible;
                if (mask && s.hasMask) {
                    mask->disabled = !s.maskEnabled;
                    mask->linked = s.maskLinked;
                }
            }
            if (flags & kCompPosition) {
                // Each child has its own absolute target. Translating a group
                // here would move its children twice, but its pixel mask still
                // has a separate position in imageMask.Ofst.
                const int dx = l.isGroup ? 0 : s.x - l.x, dy = l.isGroup ? 0 : s.y - l.y;
                // Everything that goes with a moved layer goes with it here too: its path, a
                // Smart Object's placement and filter cache, a frame's stroke, a vector mask's
                // render. The pixel mask is placed below, from the comp's own record.
                if (dx || dy) translateLayer(l, dx, dy);
                if (mask) {
                    if (s.hasMask) {
                        mask->x = s.maskX;
                        mask->y = s.maskY;
                    } else if (mask->linked) {
                        mask->x += dx;
                        mask->y += dy;
                    }
                }
            }
            if (flags & kCompAppearance) {
                l.opacity = s.opacity;
                l.fill = s.fill;
                if (l.isGroup) l.passThrough = s.passThrough;
                l.blend = s.blend;
                if (mask) mask->hidesEffects = s.maskHidesEffects;
                if (!sameEffects(l.effects, s.effects)) l.effects = s.effects;
            }
            if (mask) *slot = std::move(mask);
            return true;
        });
    auto list = mutableList(next);
    list->lastApplied = restoreLast ? -1 : int64_t(id);
    list->baseline = baselineOf(next);
    state = std::move(next);
    return true;
}

bool createComp(DocumentState &state, const std::string &name, const std::string &comment, uint32_t captured, uint32_t *id,
                std::string *error) {
    if (name.empty()) return fail(error, "A layer comp needs a name.");
    if (!(captured & kCompAll) || (captured & ~kCompAll)) return fail(error, "Choose what the layer comp captures.");
    DocumentState next = state;
    const bool fresh = !next.comps;
    if (fresh) next.comps = std::make_shared<LayerCompList>();
    if (fresh || compsPending(next)) settleLastState(next);
    // A new id: past every comp's and every layer's.
    uint32_t newId = 1;
    for (const auto &c : next.comps->comps) newId = std::max(newId, c.id + 1);
    forEachCompLayer(next.layers, [&](const Layer &l) {
        if (l.comps)
            for (const auto &[known, s] : l.comps->states) newId = std::max(newId, known + 1);
    });
    if (!newId) return fail(error, "No layer comp identity is free.");
    captureAll(next, newId);
    auto list = mutableList(next);
    list->comps.push_back({newId, captured, name, comment});
    list->lastApplied = newId;
    list->baseline = baselineOf(next);
    if (id) *id = newId;
    state = std::move(next);
    return true;
}

bool updateComp(DocumentState &state, uint32_t id, std::string *error) {
    if (!state.comps || !id || !findComp(*state.comps, id)) return fail(error, "The requested layer comp no longer exists.");
    DocumentState next = state;
    if (compsPending(next)) settleLastState(next);
    captureAll(next, id);
    auto list = mutableList(next);
    list->lastApplied = id;
    list->baseline = baselineOf(next);
    state = std::move(next);
    return true;
}

bool editComp(DocumentState &state, uint32_t id, const std::string &name, const std::string &comment, std::string *error) {
    if (!state.comps || !id || !findComp(*state.comps, id)) return fail(error, "The requested layer comp no longer exists.");
    if (name.empty()) return fail(error, "A layer comp needs a name.");
    auto list = mutableList(state);
    for (auto &c : list->comps)
        if (c.id == id) {
            c.name = name;
            c.comment = comment;
        }
    return true;
}

bool removeComp(DocumentState &state, uint32_t id, std::string *error) {
    if (!state.comps || !id || !findComp(*state.comps, id)) return fail(error, "The requested layer comp no longer exists.");
    DocumentState next = state;
    auto list = mutableList(next);
    list->comps.erase(std::remove_if(list->comps.begin(), list->comps.end(), [&](const LayerComp &c) { return c.id == id; }),
                      list->comps.end());
    if (list->lastApplied == int64_t(id)) list->lastApplied = -1;
    rewriteLayers(next.layers, [&](Layer &l) {
        if (!l.comps || !l.comps->states.count(id)) return false;
        auto states = std::make_shared<LayerCompStates>(*l.comps);
        states->states.erase(id);
        l.comps = std::move(states);
        return true;
    });
    // The baseline holds settings, not comp records: it stays as it was, pending or not.
    state = std::move(next);
    return true;
}

std::string compsJson(const DocumentState &state) {
    std::string out = "{\"comps\":[";
    if (state.comps)
        for (std::size_t i = 0; i < state.comps->comps.size(); ++i) {
            const LayerComp &c = state.comps->comps[i];
            if (i) out += ',';
            out += "{\"id\":" + std::to_string(c.id) + ",\"name\":";
            jsonString(out, c.name);
            out += ",\"comment\":";
            jsonString(out, c.comment);
            out += ",\"captured\":" + std::to_string(c.captured) + "}";
        }
    const int64_t last = state.comps && !compsPending(state) ? state.comps->lastApplied : -1;
    out += "],\"lastApplied\":" + std::to_string(last) + ",\"hasLastState\":" + (state.comps ? "true" : "false") + "}";
    return out;
}

}  // namespace oma::core
