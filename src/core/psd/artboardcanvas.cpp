#include "artboardcanvas.h"
#include "descriptor.h"
#include "../sha256.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oma::core::boards {

using psd::Descriptor;
using Value = psd::DescriptorValue;
using Bytes = std::vector<uint8_t>;

static const Bytes *block(const DocumentState &state, const char *key) {
    if (state.psd)
        for (const auto &g : state.psd->globals)
            if (g.key == key) return &g.data;
    return nullptr;
}

static auto descriptor(const DocumentState &state) {
    const Bytes *b = block(state, "artd");
    return b && b->size() > 4 ? psd::parseDescriptor(b->data() + 4, b->size() - 4) : nullptr;
}

Settings settings(const DocumentState &state) {
    const auto d = descriptor(state);
    if (!d) return {};
    return {d->boolean("autoNestEnabled", true), d->boolean("autoExpandEnabled", true), d->boolean("shrinkwrapOnSaveEnabled", true)};
}

Rect extent(const Layer &layer) {
    if (layer.artboard) return layer.artboard->rect;
    Rect area = layer.bounds();
    for (const auto &child : layer.children)
        if (!child->derived) area = area.united(extent(*child));
    return area;
}

static Value integer(int v) {
    Value x;
    x.kind = Value::Integer;
    x.integer = v;
    return x;
}
static Value number(double v) {
    Value x;
    x.kind = Value::Double;
    x.number = v;
    return x;
}
static Value object(const char *type, std::vector<std::pair<std::string, Value>> items) {
    Value x;
    x.kind = Value::Object;
    x.object = std::make_shared<Descriptor>();
    x.object->classId = type;
    x.object->items = std::move(items);
    return x;
}

// Keep all other settings and key forms when updating an imported descriptor.
static Bytes layout(Descriptor *source, int count, int dx, int dy) {
    Descriptor made;
    if (!source) {
        made.classId = "null";
        Value on;
        on.kind = Value::Boolean;
        on.flag = true;
        const auto point = [] { return object("Pnt ", {{"Hrzn", number(0)}, {"Vrtc", number(0)}}); };
        made.items = {{"Cnt ", integer(count)}, {"autoExpandOffset", point()}, {"origin", point()},
                      {"autoExpandEnabled", on}, {"autoNestEnabled", on}, {"autoPositionEnabled", on}, {"shrinkwrapOnSaveEnabled", on},
                      {"docDefaultNewArtboardBackgroundColor", object("RGBC", {{"Rd  ", integer(255)}, {"Grn ", integer(255)}, {"Bl  ", integer(255)}})},
                      {"docDefaultNewArtboardBackgroundType", integer(1)}};
        source = &made;
    }
    for (auto &[key, val] : source->items) {
        if (key == "Cnt ") val.integer = count;
        if ((key == "autoExpandOffset" || key == "origin") && val.object)
            for (auto &[axis, n] : val.object->items) {
                if (axis == "Hrzn") n.number += dx;
                if (axis == "Vrtc") n.number += dy;
            }
    }
    Bytes out{0, 0, 0, 16};
    const Bytes data = psd::writeDescriptor(*source);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

// Canvas-relative effects, normalized paths and saved channels must keep the
// original coordinate system until they too can be rebased without resampling.
static bool canFit(const DocumentState &state) {
    if (state.comps || !state.channels.empty() || !state.paths.empty() || !state.guides.empty() ||
        (state.psd && state.psd->mode != 3)) return false;
    bool safe = true;
    forEachLayer(state, [&](const Layer &l) {
        if (l.text || l.smart || l.isAdjustment || l.adjustment || l.style || l.effects || l.frameStroke ||
            l.alphaIsShape || l.gradientPixels || l.comps || l.isBackground || (l.mask && l.mask->fromVector) ||
            (l.secondMask && l.secondMask->fromVector) || l.blend == Blend::Dissolve) safe = false;
        if (l.psd)
            for (const auto &b : l.psd->blocks)
                if (b.key == "vmsk" || b.key == "vsms" || b.key == "SoCo" || b.key == "GdFl" || b.key == "PtFl") safe = false;
    });
    return safe;
}

static void shift(std::vector<LayerPtr> &layers, int dx, int dy) {
    if (!dx && !dy) return;
    for (auto &p : layers) {
        auto l = std::make_shared<Layer>(*p);
        if (!l->bounds().empty()) {
            l->x += dx;
            l->y += dy;
        }
        if (l->artboard) {
            auto a = std::make_shared<Artboard>(*l->artboard);
            a->rect.x += dx;
            a->rect.y += dy;
            l->artboard = a;
        }
        for (MaskPtr *slot : {&l->mask, &l->secondMask}) {
            if (!*slot) continue;
            auto m = std::make_shared<LayerMask>(**slot);
            m->x += dx;
            m->y += dy;
            *slot = m;
        }
        shift(l->children, dx, dy);
        p = l;
    }
}

static bool bounded(int w, int h, int limit) {
    return w > 0 && h > 0 && w <= limit && h <= limit && uint64_t(w) * h <= 268435456;
}

// If a boundary no longer crosses a child, lift that child above the
// artboard. Use the base of a clipping chain and keep the entire unit together.
void unnest(DocumentState &state, int id) {
    auto it = std::find_if(state.layers.begin(), state.layers.end(), [id](const auto &l) { return l->id == id; });
    if (it == state.layers.end() || !(*it)->artboard) return;
    auto group = std::make_shared<Layer>(**it);
    const auto &children = (*it)->children;
    group->children.clear();
    std::vector<LayerPtr> lifted;
    for (std::size_t first = 0; first < children.size();) {
        std::size_t base = first;
        while (base + 1 < children.size() && children[base]->clipped) ++base;
        const Rect bounds = extent(*children[base]);
        bool outside = !bounds.empty() && bounds.intersected(group->artboard->rect).empty();
        for (std::size_t i = first; i <= base; ++i)
            if (children[i]->derived || (children[i]->locks & (kLockAll | kLockPosition))) outside = false;
        auto &list = outside ? lifted : group->children;
        list.insert(list.end(), children.begin() + first, children.begin() + base + 1);
        first = base + 1;
    }
    if (lifted.empty()) return;
    *it = group;
    state.layers.insert(it, lifted.begin(), lifted.end());
}

// Expand independently at each crossed edge, in whole canvas increments.
// A full increment of overflow still needs room beyond its far edge.
// When the entire layout crosses the far edge, drop unused leading spans.
bool fitCanvas(DocumentState &state, int &dx, int &dy) {
    dx = dy = 0;
    if (!canFit(state)) return true;
    Rect area;
    for (const auto &l : state.layers) area = area.united(extent(*l));
    if (area.empty() || state.width < 1 || state.height < 1) return true;
    const auto fit = [](int start, int size, int length, int &offset) -> int {
        const auto extra = [length](int64_t n) { return n > 0 ? (n / length + 1) * length : int64_t(0); };
        const int64_t leading = start >= length ? -int64_t(start / length) * length : extra(-int64_t(start));
        const int64_t trailing = extra(int64_t(start) + size - length);
        const int64_t result = length + leading + trailing;
        if (result > 100000 || std::abs(leading) > 300000) return 0;
        offset = int(leading);
        return int(result);
    };
    const int w = fit(area.x, area.w, state.width, dx);
    const int h = fit(area.y, area.h, state.height, dy);
    if (w == state.width && h == state.height && !dx && !dy) return true;
    if (!bounded(w, h, 100000) || std::abs(int64_t(state.artboardOffsetX) + dx) > 300000 ||
        std::abs(int64_t(state.artboardOffsetY) + dy) > 300000) return false;
    state.width = w;
    state.height = h;
    state.artboardOffsetX += dx;
    state.artboardOffsetY += dy;
    shift(state.layers, dx, dy);
    return true;
}

// Tie the working view to the saved canvas and board rectangles. An external
// resize or a stale/corrupt marker must never cause an unrelated reframe.
static std::string fingerprint(const DocumentState &state, const Bytes &record) {
    std::string s(record.begin(), record.begin() + 20);
    const auto add = [&](int v) { s += ',' + std::to_string(v); };
    add(state.width);
    add(state.height);
    for (const auto &l : state.layers)
        if (l->artboard) {
            const auto &r = l->artboard->rect;
            add(r.x); add(r.y); add(r.w); add(r.h);
        }
    return sha256Hex(s.data(), s.size());
}

SavedCanvas prepare(DocumentState &copy, bool working, bool big) {
    SavedCanvas result;
    const int count = int(std::count_if(copy.layers.begin(), copy.layers.end(), [](const auto &l) { return bool(l->artboard); }));
    if (!count) return result;
    const auto d = descriptor(copy);
    if (!d && block(copy, "artd")) return result;
    const bool fit = copy.artboardLayoutEdited && (!d || d->boolean("autoExpandEnabled", true));
    if (!fit && (!d || d->number("Cnt ") == count)) return result;
    Rect bounds;
    if (fit)
        for (const auto &l : copy.layers) bounds = bounds.united(extent(*l));
    int dx = 0, dy = 0;
    if (fit && (!d || d->boolean("shrinkwrapOnSaveEnabled", true)) && canFit(copy) &&
        bounded(copy.width, copy.height, 300000) && bounded(bounds.w, bounds.h, big ? 300000 : 30000) &&
        std::abs(int64_t(bounds.x)) <= 300000 && std::abs(int64_t(bounds.y)) <= 300000 &&
        !(bounds == Rect{0, 0, copy.width, copy.height})) {
        dx = -bounds.x;
        dy = -bounds.y;
        const int w = copy.width, h = copy.height;
        shift(copy.layers, dx, dy);
        copy.width = bounds.w;
        copy.height = bounds.h;
        if (working) {
            Bytes &view = result.workspace;
            view = {'A','B','0','1'};
            for (int v : {w, h, bounds.x, bounds.y})
                for (int i = 3; i >= 0; --i) view.push_back(uint8_t(uint32_t(v) >> (8 * i)));
            const auto hash = fingerprint(copy, view);
            view.insert(view.end(), hash.begin(), hash.end());
        }
    }
    result.descriptor = layout(d.get(), count, copy.artboardOffsetX + dx, copy.artboardOffsetY + dy);
    return result;
}

void restore(DocumentState &state) {
    const Bytes *b = block(state, "omAB");
    if (!b) return;
    const auto d = descriptor(state);
    if (!d || b->size() != 84 || std::memcmp(b->data(), "AB01", 4) ||
        fingerprint(state, *b) != std::string(b->begin() + 20, b->end()) || !canFit(state)) return;
    const auto field = [&](int i) {
        const auto *p = b->data() + i;
        return int32_t(uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]);
    };
    const int w = field(4), h = field(8), dx = field(12), dy = field(16);
    if (!bounded(w, h, 300000) || std::abs(int64_t(dx)) > 300000 || std::abs(int64_t(dy)) > 300000) return;
    const int count = int(std::count_if(state.layers.begin(), state.layers.end(), [](const auto &l) { return bool(l->artboard); }));
    if (!count) return;
    shift(state.layers, dx, dy);
    state.width = w;
    state.height = h;
    state.artboardOffsetX = dx;
    state.artboardOffsetY = dy;
    state.artboardLayoutEdited = true;
}

} // namespace oma::core::boards
