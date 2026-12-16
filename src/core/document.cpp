#include "../common/parallel.h"
#include "document.h"
#include "openwork.h"
#include "psd/psd-shadow-byte.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

namespace oma::core {

static const Layer *findIn(const std::vector<LayerPtr> &list, int id) {
    for (const auto &layer : list) {
        if (layer->id == id) return layer.get();
        if (const Layer *found = findIn(layer->children, id)) return found;
    }
    return nullptr;
}

const Layer *findLayer(const DocumentState &state, int id) { return findIn(state.layers, id); }

static bool editIn(std::vector<LayerPtr> &list, int id, const std::function<void(Layer &)> &edit) {
    for (auto &layer : list) {
        if (layer->id == id) {
            auto copy = std::make_shared<Layer>(*layer);
            edit(*copy);
            layer = std::move(copy);
            return true;
        }
        if (findIn(layer->children, id)) {
            auto copy = std::make_shared<Layer>(*layer);
            const bool done = editIn(copy->children, id, edit);
            layer = std::move(copy);
            return done;
        }
    }
    return false;
}

void translateLayer(Layer &layer, int dx, int dy) {
    layer.x += dx;
    layer.y += dy;
    layer.fxRefX += dx;
    layer.fxRefY += dy;
    layer.pathX += dx;
    layer.pathY += dy;
    if (layer.frameStroke) {
        auto stroke = std::make_shared<Layer>(*layer.frameStroke);
        stroke->x += dx;
        stroke->y += dy;
        layer.frameStroke = std::move(stroke);
    }
    // A Smart Object's placement moves with it.
    if (layer.smart) {
        auto moved = std::make_shared<SmartPlacement>(*layer.smart);
        for (double *quad : {moved->quad, moved->nonAffine})
            for (int i = 0; i < 8; i += 2) {
                quad[i] += dx;
                quad[i + 1] += dy;
            }
        // Its Smart Filters' render and result go with it; the shared mask only when it is linked.
        if (moved->filters) {
            auto stack = std::make_shared<SmartFilterStack>(*moved->filters);
            stack->unfilteredRect.x += dx;
            stack->unfilteredRect.y += dy;
            stack->filteredX += dx;
            stack->filteredY += dy;
            if (stack->mask && smartfilters::maskLinked(*stack)) {
                stack->maskRect.x += dx;
                stack->maskRect.y += dy;
            }
            stack->cacheEdited = true;
            moved->filters = std::move(stack);
        }
        layer.smart = std::move(moved);
    }
    // An artboard's bounds go with it, and so does the mask drawn from them.
    if (layer.artboard) {
        auto moved = std::make_shared<Artboard>(*layer.artboard);
        moved->rect.x += dx;
        moved->rect.y += dy;
        layer.artboard = std::move(moved);
    }
    for (MaskPtr *slot : {&layer.mask, &layer.secondMask})
        if (*slot && ((*slot)->derived || (*slot)->linked || (*slot)->fromVector)) {
            auto moved = std::make_shared<LayerMask>(**slot);
            moved->x += dx;
            moved->y += dy;
            *slot = std::move(moved);
        }
    for (auto &child : layer.children) {
        auto copy = std::make_shared<Layer>(*child);
        translateLayer(*copy, dx, dy);
        child = std::move(copy);
    }
}

void rebuildArtboard(Layer &group, const std::function<int()> &next) {
    if (!group.artboard) return;
    const Artboard &board = *group.artboard;
    const Rect r = board.rect;
    // The background is the bottom child; a group's children are listed top first.
    int backgroundId = -1;
    for (auto it = group.children.begin(); it != group.children.end();)
        if ((*it)->derived) {
            backgroundId = (*it)->id;
            it = group.children.erase(it);
        } else {
            ++it;
        }
    if (board.background != 3 && r.w > 0 && r.h > 0) {
        Colour colour{1, 1, 1, 1};
        if (board.background == 2) colour = {0, 0, 0, 1};
        if (board.background == 4) colour = {float(board.red), float(board.green), float(board.blue), 1.f};
        auto background = std::make_shared<Layer>();
        background->id = backgroundId >= 0 ? backgroundId : next();
        background->name = "Background";
        background->x = r.x;
        background->y = r.y;
        background->pixels = Surface(r.w, r.h);
        background->pixels.fill({0, 0, r.w, r.h}, colour);
        background->derived = true;
        group.children.push_back(std::move(background));
    }
    auto bounds = std::make_shared<LayerMask>();
    bounds->x = r.x;
    bounds->y = r.y;
    bounds->outside = 0.f;
    bounds->pixels = Surface(r.w, r.h);
    bounds->pixels.fill({0, 0, r.w, r.h}, {1, 1, 1, 1});
    bounds->derived = true;
    if (group.mask && group.mask->derived) group.mask = std::move(bounds);
    else if (group.secondMask && group.secondMask->derived) group.secondMask = std::move(bounds);
    else (group.mask ? group.secondMask : group.mask) = std::move(bounds);
}

bool editLayer(DocumentState &state, int id, const std::function<void(Layer &)> &edit) {
    return editIn(state.layers, id, edit);
}

static LayerPtr detachFrom(std::vector<LayerPtr> &list, int id) {
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i]->id == id) {
            LayerPtr found = list[i];
            list.erase(list.begin() + std::ptrdiff_t(i));
            return found;
        }
        if (findIn(list[i]->children, id)) {
            auto copy = std::make_shared<Layer>(*list[i]);
            LayerPtr found = detachFrom(copy->children, id);
            list[i] = std::move(copy);
            return found;
        }
    }
    return nullptr;
}

LayerPtr detachLayer(DocumentState &state, int id) { return detachFrom(state.layers, id); }

bool insertLayer(DocumentState &state, LayerPtr layer, int parent, int index) {
    // An artboard's background stays the bottom child, under everything put into it.
    auto place = [&](std::vector<LayerPtr> &list) {
        const int derived = int(std::count_if(list.begin(), list.end(), [](const LayerPtr &l) { return l->derived; }));
        const int at = std::clamp(index, 0, int(list.size()) - derived);
        if (at > 0 && at < int(list.size()) && list[std::size_t(at - 1)]->clipped && !layer->clipped && !layer->derived) {
            auto joined = std::make_shared<Layer>(*layer);
            joined->clipped = true;
            layer = std::move(joined);
        }
        list.insert(list.begin() + at, std::move(layer));
    };
    if (parent < 0) {
        place(state.layers);
        return true;
    }
    const Layer *group = findLayer(state, parent);
    if (!group || !group->isGroup) return false;
    return editLayer(state, parent, [&](Layer &g) { place(g.children); });
}

static bool pathIn(const std::vector<LayerPtr> &list, int id, std::vector<int> &path) {
    for (std::size_t i = 0; i < list.size(); ++i) {
        path.push_back(int(i));
        if (list[i]->id == id || pathIn(list[i]->children, id, path)) return true;
        path.pop_back();
    }
    return false;
}

std::vector<int> layerPath(const DocumentState &state, int id) {
    std::vector<int> path;
    pathIn(state.layers, id, path);
    return path;
}

bool isDescendant(const Layer &ancestor, int id) { return findIn(ancestor.children, id) != nullptr; }

static void walk(const std::vector<LayerPtr> &list, const std::function<void(const Layer &)> &visit) {
    for (const auto &layer : list) {
        visit(*layer);
        walk(layer->children, visit);
    }
}

void forEachLayer(const DocumentState &state, const std::function<void(const Layer &)> &visit) {
    walk(state.layers, visit);
}

// With the reference editor’s Transparency Shapes Layer off, the knockout extends past
// the paint bounds. Only the layer masks and opacity limit its coverage.
static bool knocksOutCanvas(const Layer &layer) {
    return layer.knockout && layer.psd && std::any_of(layer.psd->blocks.begin(), layer.psd->blocks.end(),
        [](const auto &b) { return b.key == "tsly" && !b.data.empty() && b.data[0] == 0; });
}

// Everything the layer draws: its pixels, its children and its effects.
// An adjustment changes whatever lies below it: its reach is the canvas (everywhere).
static Rect reach(const Layer &layer, const Rect &everywhere) {
    if (layer.isAdjustment || layer.adjustment || knocksOutCanvas(layer)) return everywhere;
    Rect area = layer.bounds();
    if (layer.frameStroke) area = area.united(layer.frameStroke->bounds());
    for (const auto &child : layer.children) area = area.united(reach(*child, everywhere));
    if (layer.style)
        for (const EffectImage &e : layer.style->effects) area = area.united({e.x, e.y, e.image.width(), e.image.height()});
    return area;
}

static bool drawsTheSame(const Layer &a, const Layer &b) {
    return a.visible == b.visible && a.opacity == b.opacity && a.fill == b.fill && a.blend == b.blend && a.clipped == b.clipped &&
           a.blendClipped == b.blendClipped && a.interiorAsGroup == b.interiorAsGroup && a.alphaIsShape == b.alphaIsShape && a.effects == b.effects && a.textGamma == b.textGamma && a.maskShown == b.maskShown && a.effectShape == b.effectShape && a.mask == b.mask && a.secondMask == b.secondMask && a.adjustment == b.adjustment && a.style == b.style && a.knockout == b.knockout && knocksOutCanvas(a) == knocksOutCanvas(b) && a.restrictedChannels == b.restrictedChannels && a.blendRanges == b.blendRanges &&
           a.frameStroke == b.frameStroke && a.passThrough == b.passThrough && a.x == b.x && a.y == b.y && a.isGroup == b.isGroup;
}

static Rect changedPixels(const Layer &a, const Layer &b) {
    if (a.pixels.width() != b.pixels.width() || a.pixels.height() != b.pixels.height())
        return a.bounds().united(b.bounds());
    Rect area;
    for (int row = 0; row < a.pixels.rows(); ++row)
        for (int column = 0; column < a.pixels.columns(); ++column)
            if (!a.pixels.sharesTile(b.pixels, column, row)) {
                Rect t = a.pixels.tileRect(column, row);
                t.x += a.x;
                t.y += a.y;
                area = area.united(t);
            }
    return area;
}

static Rect changedLists(const std::vector<LayerPtr> &a, const std::vector<LayerPtr> &b, const Rect &everywhere) {
    Rect area;
    bool sameOrder = a.size() == b.size();
    for (std::size_t i = 0; sameOrder && i < a.size(); ++i) sameOrder = a[i]->id == b[i]->id;
    if (!sameOrder) {
        for (const auto &l : a) area = area.united(reach(*l, everywhere));
        for (const auto &l : b) area = area.united(reach(*l, everywhere));
        return area;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) continue;
        if (!drawsTheSame(*a[i], *b[i])) {
            area = area.united(reach(*a[i], everywhere)).united(reach(*b[i], everywhere));
        } else {
            area = area.united(changedPixels(*a[i], *b[i])).united(changedLists(a[i]->children, b[i]->children, everywhere));
        }
    }
    return area;
}

Rect changedRect(const DocumentState &before, const DocumentState &after) {
    if (before.width != after.width || before.height != after.height)
        return Rect{0, 0, before.width, before.height}.united({0, 0, after.width, after.height});
    return changedLists(before.layers, after.layers, {0, 0, after.width, after.height});
}

Document::Document(int id, int width, int height, double resolution)
    : m_id(id), m_composite(width, height), m_stale{0, 0, width, height} {
    auto initial = std::make_shared<DocumentState>();
    initial->width = width;
    initial->height = height;
    initial->xResolution = initial->yResolution = resolution;
    m_state = std::move(initial);
}

static StyleRedraw g_styleRedraw = nullptr;
void setStyleRedraw(StyleRedraw redraw) { g_styleRedraw = redraw; }
static FillRedraw g_fillRedraw = nullptr;
void setFillRedraw(FillRedraw redraw) { g_fillRedraw = redraw; }

// Effects follow their layer's content. A layer whose pixels, masks, fill, blend or children
// changed has its effects drawn again; one that only moved has them moved with it. Effects
// replaced without being drawn are drawn. A layer whose style was itself replaced was drawn by
// whoever replaced it. Children come before their group.
static bool refreshStyles(const DocumentState &before, DocumentState &next, std::vector<LayerPtr> &list) {
    bool any = false;
    for (LayerPtr &entry : list) {
        const Layer *old = findLayer(before, entry->id);
        if (old == entry.get()) continue;   // the same layer, untouched
        std::shared_ptr<Layer> copy;
        if (!entry->children.empty()) {
            std::vector<LayerPtr> children = entry->children;
            if (refreshStyles(before, next, children)) {
                copy = std::make_shared<Layer>(*entry);
                copy->children = std::move(children);
            }
        }
        // A fill layer that moved is drawn again over the canvas, where its shape now is.
        if (old && g_fillRedraw && (entry->x != old->x || entry->y != old->y) && entry->psd == old->psd &&
            entry->pixels.sharesAllTiles(old->pixels)) {
            auto moved = std::make_shared<Layer>(copy ? *copy : *entry);
            if (g_fillRedraw(next, *moved)) copy = std::move(moved);
        }
        const Layer &now = copy ? *copy : *entry;
        // Effects replaced without drawing them (a comp recall): drawn now, or gone.
        if (old && now.style == old->style && now.effects != old->effects) {
            if (!copy) copy = std::make_shared<Layer>(*entry);
            if (!copy->effects) copy->style = nullptr;
            else if (g_styleRedraw) copy->style = g_styleRedraw(next, *copy);
        } else if (now.effects && old && now.style == old->style && now.effects == old->effects) {
            const bool content = !now.pixels.sharesAllTiles(old->pixels) || now.mask != old->mask || now.secondMask != old->secondMask ||
                                 now.fill != old->fill || now.blend != old->blend || now.passThrough != old->passThrough ||
                                 now.effectShape != old->effectShape || now.children != old->children;
            const bool moved = now.x != old->x || now.y != old->y;
            if (content || moved) {
                if (!copy) copy = std::make_shared<Layer>(*entry);
                if (!content && now.style && !now.style->canvasAligned) {
                    auto shifted = std::make_shared<RenderedStyle>(*now.style);
                    for (EffectImage &e : shifted->effects) {
                        e.x += now.x - old->x;
                        e.y += now.y - old->y;
                    }
                    if (auto &stroke = shifted->centeredTextStroke) {
                        stroke->x += now.x - old->x;
                        stroke->y += now.y - old->y;
                    }
                    copy->style = std::move(shifted);
                } else if (g_styleRedraw) {
                    copy->style = g_styleRedraw(next, *copy);
                }
            }
        }
        if (copy) {
            entry = std::move(copy);
            any = true;
        }
    }
    return any;
}
static void refreshStyles(const DocumentState &before, DocumentState &next) {
    refreshStyles(before, next, next.layers);
}

void Document::changed(const DocumentState &before, const DocumentState &after) {
    m_revision = ++m_nextRevision;
    ++m_changes;
    const Rect area = changedRect(before, after).intersected(
        Rect{0, 0, std::max(before.width, after.width), std::max(before.height, after.height)});
    if (before.width != after.width || before.height != after.height) m_composite = Surface(after.width, after.height);
    m_stale = m_stale.united(area);
    m_dirty = m_dirty.united(area);
    // Shown channels tint the view, not the composite: a change to them repaints without compositing.
    auto shown = [](const DocumentState &s) {
        std::vector<const SavedChannel *> list;
        for (const auto &c : s.channels)
            if (c->visible) list.push_back(c.get());
        return list;
    };
    if (shown(before) != shown(after)) m_dirty = m_dirty.united({0, 0, after.width, after.height});
}

void Document::commit(const std::string &name, DocumentState next) {
    auto before = m_state;
    refreshStyles(*before, next);
    // Open as Layers can spend longer blending the stack than decoding it.
    // Render the candidate into private, copy-on-write tiles while the old
    // state and its undo history are still intact and available for paint.
    const bool imported = OpenWork::importingLayers();
    Surface prepared;
    if (imported) {
        const Rect whole{0, 0, next.width, next.height};
        const bool same = before->width == next.width && before->height == next.height;
        prepared = same ? m_composite : Surface(next.width, next.height);
        const Rect dirty = same ? m_stale.united(changedRect(*before, next)).intersected(whole) : whole;
        if (!dirty.empty()) OpenWork::run(OpenWork::Composing, [&] { compositeInto(next, dirty, prepared); });
    }
    m_state = std::make_shared<const DocumentState>(std::move(next));
    m_mergeName.clear();
    if (m_actionDepth == 0) {
        m_undo.push_back({name, before, m_revision});
        m_redo.clear();
        limitHistory(m_historyLimit);
    }
    changed(*before, *m_state);
    if (imported) {
        m_composite = std::move(prepared);
        m_stale = {};
        m_projection.invalidateMirror();
    }
}

void Document::restoreQuietly(std::shared_ptr<const DocumentState> state) {
    if (!state || state == m_state) return;
    auto before = m_state;
    m_state = std::move(state);
    Rect area = changedRect(*before, *m_state);
    m_stale = m_stale.united(area);
    m_dirty = m_dirty.united(area);
}

void Document::setAllGroupsExpanded(bool expanded) {
    if (expanded) collapsedGroups.clear();
    else forEachLayer(state(), [&](const Layer &layer) {
        if (layer.isGroup) collapsedGroups.insert(layer.id);
    });
}

void Document::replaceQuietly(DocumentState next) {
    auto before = m_state;
    refreshStyles(*before, next);
    m_state = std::make_shared<const DocumentState>(std::move(next));
    Rect area = changedRect(*before, *m_state);
    m_stale = m_stale.united(area);
    m_dirty = m_dirty.united(area);
}

static bool checkpointFits(const Surface &pixels) {
    const std::size_t limit = std::min(std::size_t(128) * 1024 * 1024, tileBudget() / 4);
    const std::size_t tiles = limit / (kTileSamples * sizeof(float));
    return pixels.columns() > 0 && pixels.rows() > 0 &&
           std::size_t(pixels.columns()) <= tiles / std::size_t(pixels.rows());
}

Document::CompositeCheckpoint Document::checkpointComposite() const {
    CompositeCheckpoint checkpoint;
    if (m_stale.empty() && checkpointFits(m_composite)) {
        checkpoint.pixels = m_composite;
        checkpoint.state = m_state;
        checkpoint.owner = this;
    }
    return checkpoint;
}

bool Document::restoreComposite(CompositeCheckpoint checkpoint) {
    if (checkpoint.owner != this || checkpoint.state.lock() != m_state ||
        checkpoint.pixels.width() != m_state->width || checkpoint.pixels.height() != m_state->height ||
        !checkpointFits(checkpoint.pixels)) return false;
    const bool pixelsChanged = !m_composite.sharesAllTiles(checkpoint.pixels);
    m_composite = std::move(checkpoint.pixels);
    m_stale = {};
    if (pixelsChanged) m_projection.invalidateMirror();
    return true;
}

void Document::commitMerged(const std::string &name, DocumentState next, const std::string &key) {
    const std::string &merge = key.empty() ? name : key;
    if (m_actionDepth == 0 && !m_undo.empty() && m_mergeName == merge) {
        auto before = m_state;
        refreshStyles(*before, next);
        m_state = std::make_shared<const DocumentState>(std::move(next));
        changed(*before, *m_state);
        return;
    }
    commit(name, std::move(next));
    m_mergeName = merge;
}

void Document::commitBeside(const std::string &name, const std::function<void(DocumentState &)> &edit, const std::string &key) {
    if (m_actionDepth == 0) {
        DocumentState next = *m_state;
        edit(next);
        if (key.empty()) commit(name, std::move(next));
        else commitMerged(name, std::move(next), key);
        return;
    }
    const std::string &merge = key.empty() ? name : key;
    DocumentState start = *m_actionStart;
    edit(start);
    refreshStyles(*m_actionStart, start);
    // A slider dragged meanwhile: one step, from where it began.
    if (key.empty() || m_besideName != merge || m_undo.empty()) {
        m_undo.push_back({name, m_actionStart, m_actionStartRevision});
        m_redo.clear();
        limitHistory(m_historyLimit);
    }
    m_besideName = merge;
    m_actionStart = std::make_shared<const DocumentState>(std::move(start));
    m_actionStartRevision = ++m_nextRevision;
    // The same edit beside each action begun inside this one, so cancelling one keeps it.
    for (auto &[nested, revision] : m_nestedStarts) {
        DocumentState with = *nested;
        edit(with);
        refreshStyles(*nested, with);
        nested = std::make_shared<const DocumentState>(std::move(with));
    }
    DocumentState next = *m_state;
    edit(next);
    auto before = m_state;
    refreshStyles(*before, next);
    m_state = std::make_shared<const DocumentState>(std::move(next));
    changed(*before, *m_state);
}

bool Document::beginAction(const std::string &name) {
    if (m_actionDepth++ == 0) {
        m_actionName = name;
        m_actionStart = m_state;
        m_actionStartRevision = m_revision;
    } else {
        m_nestedStarts.push_back({m_state, m_revision});   // where a cancel of this one returns to
    }
    return true;
}

bool Document::endAction(bool cancel) {
    if (m_actionDepth == 0) return false;
    if (--m_actionDepth > 0) {
        // An action inside another: cancelled, it takes back its own edits and the outer one goes on.
        auto [start, revision] = std::move(m_nestedStarts.back());
        m_nestedStarts.pop_back();
        if (cancel && start != m_state) {
            auto now = m_state;
            m_state = std::move(start);
            changed(*now, *m_state);
            m_revision = revision;
        }
        return true;
    }
    m_besideName.clear();
    m_mergeName.clear();   // a merge key set inside the action does not outlive it
    auto start = std::move(m_actionStart);
    if (cancel) {
        auto now = m_state;
        m_state = start;
        changed(*now, *m_state);
        m_revision = m_actionStartRevision;   // the state it started from, so as saved as it was
    } else if (start != m_state) {
        m_undo.push_back({m_actionName, start, m_actionStartRevision});
        m_redo.clear();
        limitHistory(m_historyLimit);
    } else {
        m_revision = m_actionStartRevision;   // nothing came of it
    }
    return true;
}

bool Document::undo() {
    if (m_undo.empty() || m_actionDepth) return false;
    HistoryEntry entry = std::move(m_undo.back());
    m_undo.pop_back();
    auto now = m_state;
    m_redo.push_back({entry.name, now, m_revision});
    m_state = entry.before;
    m_mergeName.clear();
    changed(*now, *m_state);
    m_revision = entry.revision;
    return true;
}

bool Document::redo() {
    if (m_redo.empty() || m_actionDepth) return false;
    HistoryEntry entry = std::move(m_redo.back());
    m_redo.pop_back();
    auto now = m_state;
    m_undo.push_back({entry.name, now, m_revision});
    limitHistory(m_historyLimit);
    m_state = entry.before;
    m_mergeName.clear();
    changed(*now, *m_state);
    m_revision = entry.revision;
    return true;
}

void Document::limitHistory(int states) {
    m_historyLimit = std::max(states, 0);
    if (int(m_undo.size()) > m_historyLimit)
        m_undo.erase(m_undo.begin(), m_undo.end() - m_historyLimit);
    // Count both stacks. Keep the nearest undo steps first, then the
    // reachable redo steps (next redo is at the back).
    const auto remaining = m_historyLimit - int(m_undo.size());
    if (int(m_redo.size()) > remaining)
        m_redo.erase(m_redo.begin(), m_redo.end() - remaining);
}

void Document::invalidate(const Rect &rect) {
    m_stale = m_stale.united(rect);
    m_dirty = m_dirty.united(rect);
}

void Document::invalidateAll() { invalidate({0, 0, m_state->width, m_state->height}); }

Rect Document::takeDirty() {
    Rect area = m_dirty;
    m_dirty = {};
    return area;
}

const Surface &Document::composite() {
    if (!m_stale.empty()) {
        m_projection.compose(*m_state, m_stale, m_composite);
        m_stale = {};
    }
    return m_composite;
}

// One buffer of a rect, unassociated RGBA.
struct Area {
    Rect rect;
    float *pixels;
    float *at(int x, int y) const { return pixels + (std::size_t(y - rect.y) * rect.w + std::size_t(x - rect.x)) * 4; }
};

// An integer document's levels while this thread composites it: every layer's result, in groups
// too, is rounded to them, as PSD holds each step in the document's depth. 0 = float.
static thread_local int t_levels = 0;

// Eight modes take a partial source by weighting its colour inside the equation (a Fill, or an
// effect's opacity), not by mixing the result. Opacity always mixes: see compositing below.
static inline bool weightsColour(Blend mode) {
    switch (mode) {
    case Blend::ColorDodge: case Blend::ColorBurn: case Blend::LinearDodge: case Blend::LinearBurn:
    case Blend::Difference: case Blend::LinearLight: case Blend::VividLight: case Blend::HardMix: return true;
    default: return false;
    }
}

static bool weightsEffectColour(const EffectImage &effect) {
    // A solid 16-bit Difference Stroke mixes the full Difference result by
    // opacity. The 8-bit Stroke takes that opacity inside the equation.
    return weightsColour(effect.blend) &&
           !(effect.solidStrokeOpacity >= 0.f && effect.blend == Blend::Difference && t_levels == 32768);
}

static inline float weightedChannel(Blend mode, float b, float s, float f) {
    using blendmath::clamp01;
    switch (mode) {
    case Blend::ColorDodge: { const float d = 1.f - f * s; return d <= 0.f ? (b > 0.f ? 1.f : 0.f) : std::min(b / d, 1.f); }
    case Blend::ColorBurn: { const float d = 1.f - f * (1.f - s); return d <= 0.f ? (b < 1.f ? 0.f : 1.f) : 1.f - std::min((1.f - b) / d, 1.f); }
    case Blend::LinearDodge: return clamp01(b + f * s);
    case Blend::LinearBurn: return std::max(b + f * (s - 1.f), 0.f);
    case Blend::Difference: return std::fabs(b - f * s);
    case Blend::LinearLight: return clamp01(b + f * (2.f * s - 1.f));
    case Blend::VividLight: {
        const float d = 1.f - f * std::fabs(2.f * s - 1.f);
        return s <= .5f ? (d <= 0.f ? 0.f : 1.f - std::min((1.f - b) / d, 1.f)) : (d <= 0.f ? 1.f : std::min(b / d, 1.f));
    }
    case Blend::HardMix: return f >= 1.f ? (b + s >= 1.f ? 1.f : 0.f) : clamp01((b + f * s - f) / (1.f - f));
    default: return b;
    }
}

// Coverage unites: a source of coverage a over a pixel, in one blend mode. weight is the share the
// eight weighted modes take inside their equation (a layer's Fill); coverage mixes the rest.
template<bool normal = false>
static inline void unitePixel(float *d, const float *s, float a, Blend mode, float weight = 1.f) {
    if (a <= 0.f) return;
    const float ab = d[3], behind = ab * (1.f - a), result = a + behind;
    if (ab <= 0.f) {
        std::copy_n(s, 3, d);
    } else if (normal || mode == Blend::Normal || mode == Blend::Dissolve) {
        for (int c = 0; c < 3; ++c) d[c] = (s[c] * a + d[c] * behind) / result;
    } else if (weight < 1.f && weightsColour(mode)) {
        for (int c = 0; c < 3; ++c) {
            const float mixed = weightedChannel(mode, d[c], s[c], weight);
            d[c] = (((1.f - ab) * s[c] + ab * mixed) * a + d[c] * behind) / result;
        }
    } else {
        float mixed[3];
        blendColour(mode, d, s, mixed, t_levels != 32768);
        for (int c = 0; c < 3; ++c) d[c] = (((1.f - ab) * s[c] + ab * mixed[c]) * a + d[c] * behind) / result;
    }
    d[3] = result;
}

// An interior effect on the layer's own pixels: of a pixel the share k is the effect's. Normal
// replaces that share of the paint; another mode keeps the alpha and blends over it.
static inline void effectOnPixel(float *d, const float *s, float a, float shape, float knock, Blend mode) {
    // A mask-defined stroke can replace paint even where the gradient itself is transparent.
    // Its explicit knockout already gives the share to replace, independently of paint alpha.
    if (shape <= 0.f && knock < 0.f) return;
    const float k = knock >= 0.f ? knock : std::min(a / shape, 1.f), ab = d[3];
    if (k <= 0.f && a <= 0.f) return;
    if (mode == Blend::Normal || mode == Blend::Dissolve || ab <= 0.f || knock >= 0.f) {
        const float behind = ab * (1.f - k), result = a + behind;
        if (result > 0.f) for (int c = 0; c < 3; ++c) d[c] = (s[c] * a + d[c] * behind) / result;
        d[3] = result;
        return;
    }
    const float missing = std::max(shape - ab, 0.f) * k, result = ab + missing;
    float mixed[3];
    if (k < 1.f && weightsColour(mode)) {
        for (int c = 0; c < 3; ++c) mixed[c] = weightedChannel(mode, d[c], s[c], k);
    } else {
        blendColour(mode, d, s, mixed, t_levels != 32768);
        for (int c = 0; c < 3; ++c) mixed[c] = d[c] + (mixed[c] - d[c]) * k;
    }
    for (int c = 0; c < 3; ++c) d[c] = (mixed[c] * ab + s[c] * missing) / result;
    d[3] = result;
}

static inline bool dissolvePasses(int x, int y, float share, int dx, int dy) {
    const int value = std::clamp(int(std::floor(share * 255.f + .5f)), 0, 255);
    return share > 0.f && psdNoiseByte(x + dx, y + dy) <= value;
}
static inline bool dissolveShows(int x, int y, float opacity) { return dissolvePasses(x, y, opacity, 181, 43); }
static inline bool dissolveCovers(int x, int y, float coverage) { return dissolvePasses(x, y, coverage, 37, 193); }
static inline bool dissolveFills(int x, int y, float fill) { return dissolvePasses(x, y, fill, 0, 0); }

// Source over backdrop in one blend mode. A pixel nothing covers stays 0.
static void compositeOnto(const Area &dst, const float *src, Blend mode, float opacity, float weight = 1.f) {
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h;
    // Resolve the ordinary mode once. Its small union can inline without
    // carrying every blend equation through each pixel of a live preview.
    if (mode == Blend::Normal) {
        for (std::size_t i = 0; i < count; ++i)
            unitePixel<true>(dst.pixels + i * 4, src + i * 4, src[i * 4 + 3] * opacity, mode);
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const float *s = src + i * 4;
        float a = s[3] * opacity;
        if (mode == Blend::Dissolve) {
            // Opacity determines which pixels show. Visible pixels keep their own
            // coverage.
            const int x = dst.rect.x + int(i % std::size_t(dst.rect.w)), y = dst.rect.y + int(i / std::size_t(dst.rect.w));
            a = dissolveShows(x, y, opacity) ? s[3] : 0.f;
        }
        unitePixel(dst.pixels + i * 4, s, a, mode, weight);
    }
}

// Fades a finished buffer back towards what it was: t of the buffer, 1-t of from.
// Fades what dst holds back towards from, keeping t of it; per pixel when shares is given.
static void mixTowards(const Area &dst, const float *from, float t, const float *shares = nullptr) {
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h * 4;
    for (std::size_t p = 0; p < count; p += 4) {
        float *d = dst.pixels + p;
        if (shares) t = shares[p / 4];
        const float a0 = from[p + 3], a1 = d[3], a = a0 + (a1 - a0) * t;
        if (a > 0.f) for (int c = 0; c < 3; ++c) d[c] = (from[p + c] * a0 * (1.f - t) + d[c] * a1 * t) / a;
        d[3] = a;
    }
}

// Multiplies alpha by a mask over the area.
static void applyMask(const LayerMask &mask, const Area &area, std::vector<float> &row, bool byteCoverage = false) {
    if (mask.disabled) return;
    const Rect bounds{mask.x, mask.y, mask.pixels.width(), mask.pixels.height()};
    row.resize(std::size_t(area.rect.w) * 4);
    for (int y = area.rect.y; y < area.rect.y + area.rect.h; ++y) {
        float *line = area.at(area.rect.x, y);
        const Rect part = Rect{area.rect.x, y, area.rect.w, 1}.intersected(bounds);
        if (!part.empty()) mask.pixels.read({part.x - mask.x, y - mask.y, part.w, 1}, row.data());
        for (int x = 0; x < area.rect.w; ++x) {
            const int ix = area.rect.x + x;
            float value = mask.outside;
            if (!part.empty() && ix >= part.x && ix < part.x + part.w) value = row[std::size_t(ix - part.x) * 4];
            if (mask.density != 1.f) value = 1.f - mask.density * (1.f - value);   // full density: the sample exactly
            if (byteCoverage) value = std::round(value * 255.f) / 255.f;
            float &alpha = line[std::size_t(x) * 4 + 3];
            alpha *= value;
            if (byteCoverage) alpha = std::round(alpha * 255.f) / 255.f;
        }
    }
}

// What a knockout reveals: the start of the enclosing group, and the Background.
struct Knockouts {
    const float *start = nullptr;      // null means transparent
    const float *background = nullptr; // null means transparent
    bool passAll = false;              // every group passes through: a styled Pass Through's blended colour
};

// The document's encoding while this thread composites it (type blends in its own light).
static thread_local const ColourEncoding *t_encoding = nullptr;

static void fadeText(const Area &dst, const float *from, float t) {
    constexpr float kGamma = 1.45f;
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h;
    for (std::size_t i = 0; i < count; ++i) {
        float *d = dst.pixels + i * 4;
        const float *b = from + i * 4;
        const float a0 = b[3], a1 = d[3], a = a0 + (a1 - a0) * t;
        if (a <= 0.f) { d[3] = 0.f; continue; }
        const float weight = a1 * t / a;
        for (int c = 0; c < 3; ++c) {
            const float x = std::pow(std::max(t_encoding->toLight(b[c], c), 0.f), 1.f / kGamma);
            const float y = std::pow(std::max(t_encoding->toLight(d[c], c), 0.f), 1.f / kGamma);
            d[c] = t_encoding->fromLight(std::pow(x * (1.f - weight) + y * weight, kGamma), c);
        }
        d[3] = a;
    }
}

static void compositeText(const Area &dst, const float *src, float opacity) {
    constexpr float kGamma = 1.45f;
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h;
    for (std::size_t i = 0; i < count; ++i) {
        const float *s = src + i * 4;
        float *d = dst.pixels + i * 4;
        const float sa = s[3] * opacity;
        if (sa <= 0.f) continue;
        const float ba = d[3], alpha = sa + ba * (1.f - sa), weight = alpha > 0.f ? sa / alpha : 0.f;
        for (int c = 0; c < 3; ++c) {
            const float x = std::pow(std::max(t_encoding->toLight(d[c], c), 0.f), 1.f / kGamma);
            const float y = std::pow(std::max(t_encoding->toLight(s[c], c), 0.f), 1.f / kGamma);
            d[c] = t_encoding->fromLight(std::pow(x * (1.f - weight) + y * weight, kGamma), c);
        }
        d[3] = alpha;
    }
}

// The low three bits mark extended-range RGB channels from weighted Stroke modes.
static constexpr uint8_t keepStrokeRGB = 1u << 4;

static void roundToLevels(const Area &dst, int levels, bool keepCoverage = false, const uint8_t *roundingFlags = nullptr) {
    const float l = float(levels);
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h * 4;
    for (std::size_t p = 0; p < count; p += 4) {
        const uint8_t flags = roundingFlags ? roundingFlags[p / 4] : 0;
        for (int c = (flags & keepStrokeRGB) ? 3 : 0; c < (keepCoverage ? 3 : 4); ++c) {
            const float v = dst.pixels[p + c];
            dst.pixels[p + c] = std::nearbyint((flags & (1 << c) ? v : std::clamp(v, 0.f, 1.f)) * l) / l;
        }
    }
}

static void drawList(const std::vector<LayerPtr> &list, const Area &dst, Knockouts knockouts, bool keepCoverage = false);

// the reference editor’s split Blend If sliders: grey and colour conditions multiply, in encoded values.
static inline float blendIfRamp(float v, const uint8_t *r) {
    if (t_levels == 255) {
        const int value = int(std::lround(std::clamp(v, 0.f, 1.f) * 255.f));
        if (value < r[0] || value > r[3]) return 0.f;
        int low = 255, high = 255;
        if (r[1] > r[0] && value < r[1]) low = 255 * (value - r[0] + 1) / (r[1] - r[0] + 1);
        if (r[3] > r[2] && value > r[2]) high = 255 * (r[3] - value + 1) / (r[3] - r[2] + 1);
        return float(std::min(low, high)) / 255.f;
    }
    v = std::clamp(v * 255.f, 0.f, 255.f);
    const float low = r[1] > r[0] ? std::clamp((v - r[0]) / float(r[1] - r[0]), 0.f, 1.f) : float(v >= r[0]);
    const float high = r[3] > r[2] ? std::clamp((r[3] - v) / float(r[3] - r[2]), 0.f, 1.f) : float(v <= r[3]);
    return std::min(low, high);
}

// Blend If's grey: in an 8-bit document the integer weights The reference editor uses, rounded.
static inline float blendIfGrey(const float *p) {
    if (t_levels == 255) {
        int b[3];
        for (int c = 0; c < 3; ++c) b[c] = int(std::lround(std::clamp(p[c], 0.f, 1.f) * 255.f));
        return float((30 * b[0] + 59 * b[1] + 11 * b[2] + 50) / 100) / 255.f;
    }
    return .3f * p[0] + .59f * p[1] + .11f * p[2];
}

static void applyBlendIf(const std::vector<uint8_t> &ranges, float *source, const float *underlying, std::size_t pixels) {
    const std::size_t channels = std::min<std::size_t>(ranges.size() / 8, 4);
    for (std::size_t i = 0; i < pixels; ++i) {
        const float *s = source + i * 4, *d = underlying + i * 4;
        float sourceCoverage = 1.f, underlyingCoverage = 1.f;
        for (std::size_t c = 0; c < channels; ++c) {
            const float sv = c ? s[c - 1] : blendIfGrey(s);
            const float dv = c ? d[c - 1] : blendIfGrey(d);
            sourceCoverage *= blendIfRamp(sv, ranges.data() + c * 8);
            underlyingCoverage *= blendIfRamp(dv, ranges.data() + c * 8 + 4);
        }
        // The transparent part of the backdrop cannot hide the source.
        source[i * 4 + 3] *= sourceCoverage * (1.f - d[3] + d[3] * underlyingCoverage);
    }
}

// Blend If's two conditions separately, per pixel: This Layer's and Underlying Layer's coverage, the
// latter already allowing for a transparent backdrop.
static void blendIfCoverages(const std::vector<uint8_t> &ranges, const float *source, const float *underlying, std::size_t pixels,
                             std::vector<float> &own, std::vector<float> &under) {
    const std::size_t channels = std::min<std::size_t>(ranges.size() / 8, 4);
    own.assign(pixels, 1.f);
    under.assign(pixels, 1.f);
    for (std::size_t i = 0; i < pixels; ++i) {
        const float *s = source + i * 4, *d = underlying + i * 4;
        for (std::size_t c = 0; c < channels; ++c) {
            const float sv = c ? s[c - 1] : blendIfGrey(s);
            const float dv = c ? d[c - 1] : blendIfGrey(d);
            own[i] *= blendIfRamp(sv, ranges.data() + c * 8);
            under[i] *= blendIfRamp(dv, ranges.data() + c * 8 + 4);
        }
        under[i] = 1.f - d[3] + d[3] * under[i];
    }
}

// The layer's own unassociated colour and coverage: pixels or isolated children, and masks.
// Fill is optional because a knockout needs the shape without it. Opacity is never in here.
static void renderSource(const Layer &layer, const Area &out, bool applyFill = true, bool vectorMasks = true, bool rasterMasks = true) {
    const std::size_t count = std::size_t(out.rect.w) * out.rect.h * 4;
    if (layer.isGroup) {
        std::fill(out.pixels, out.pixels + count, 0.f);
        drawList(layer.children, out, {});
    } else {
        const Rect part = out.rect.intersected(layer.bounds());
        if (part.empty()) {
            std::fill(out.pixels, out.pixels + count, 0.f);
            return;
        }
        // Surface::read clears the uncovered margins and pins each source
        // tile once for the whole rectangle, rather than once per scanline.
        layer.pixels.read({out.rect.x - layer.x, out.rect.y - layer.y, out.rect.w, out.rect.h}, out.pixels);
    }
    if (applyFill && layer.fill < 1.0) {
        const float fill = float(layer.fill);
        for (std::size_t i = 3; i < count; i += 4) out.pixels[i] *= fill;
    }
    std::vector<float> row;
    for (const auto &mask : {layer.mask, layer.secondMask})
        if (mask && (mask->fromVector ? vectorMasks : rasterMasks)) applyMask(*mask, out, row);
}

void projectionSource(const Layer &layer, const Rect &rect, float *pixels) {
    renderSource(layer, {rect, pixels}, false);
}

static bool dissolveGradient(const Layer &layer) {
    if (!layer.psd || !layer.pixels.sharesAllTiles(layer.gradientPixels ? *layer.gradientPixels : layer.psd->pixels)) return false;
    return std::any_of(layer.psd->blocks.begin(), layer.psd->blocks.end(), [](const auto &b) { return b.key == "GdFl"; });
}

static void dissolveSource(const Layer &layer, const Area &own, bool clippedBase = false, bool includeFill = true, bool includeOpacity = true,
                           std::vector<float> *geometry = nullptr) {
    const std::size_t count = std::size_t(own.rect.w) * own.rect.h * 4;
    float *source = own.pixels;
    if (geometry) geometry->assign(count / 4, 0.f);
    const bool gradient = dissolveGradient(layer);
    renderSource(layer, own, false, false, !layer.alphaIsShape && !gradient);
    std::vector<float> maskPixels, effectMasks, row;
    if (layer.alphaIsShape || gradient) {
        for (const auto &mask : {layer.mask, layer.secondMask}) {
            if (!mask || mask->fromVector) continue;
            if (maskPixels.empty()) maskPixels.assign(count, 1.f);
            applyMask(*mask, {own.rect, maskPixels.data()}, row);
            if (gradient && !mask->hidesEffects) {
                if (effectMasks.empty()) effectMasks.assign(count, 1.f);
                applyMask(*mask, {own.rect, effectMasks.data()}, row);
            }
        }
    }
    const float opacity = includeOpacity ? float(layer.opacity) : 1.f, fill = float(layer.fill);
    for (std::size_t p = 0, i = 0; p < count; p += 4, ++i) {
        const float a = source[p + 3];
        const int x = own.rect.x + int(i % std::size_t(own.rect.w)), y = own.rect.y + int(i / std::size_t(own.rect.w));
        if (a <= 0.f && (!gradient || x < layer.x || y < layer.y || x >= layer.x + layer.pixels.width() || y >= layer.y + layer.pixels.height())) continue;
        float edge = layer.alphaIsShape ? a : 1.f;
        if (gradient && layer.alphaIsShape && layer.effectShape) {
            const std::size_t at = std::size_t(y - layer.y) * layer.pixels.width() + x - layer.x;
            const float masked = at < layer.effectShape->size() ? (*layer.effectShape)[at] : 0.f;
            const float m = effectMasks.empty() ? 1.f : effectMasks[p + 3];
            edge = m > 0.f ? std::clamp(masked / m, 0.f, 1.f) : 0.f;
        }
        const float paintFill = gradient && edge > 0.f ? std::clamp(a / edge, 0.f, 1.f) * (includeFill ? fill : 1.f) : fill;
        const float coverage = layer.alphaIsShape || gradient ? (maskPixels.empty() ? 1.f : maskPixels[p + 3]) : a;
        if (geometry) (*geometry)[i] = dissolveCovers(x, y, coverage) ? edge : 0.f;
        // A group at full Fill reads its own opacity field.
        const bool shows = layer.isGroup && !clippedBase && fill >= 1.f ? dissolvePasses(x, y, opacity * coverage, 97, 179)
                            : dissolveShows(x, y, opacity) && (!(includeFill || gradient) || dissolveFills(x, y, paintFill)) && dissolveCovers(x, y, coverage);
        source[p + 3] = shows ? edge : 0.f;
    }
    if (layer.mask && layer.mask->fromVector) applyMask(*layer.mask, own, row);
    if (layer.secondMask && layer.secondMask->fromVector) applyMask(*layer.secondMask, own, row);
    if (geometry) {
        std::vector<float> vectorMasks;
        for (const auto &mask : {layer.mask, layer.secondMask}) {
            if (!mask || !mask->fromVector) continue;
            if (vectorMasks.empty()) vectorMasks.assign(count, 1.f);
            applyMask(*mask, {own.rect, vectorMasks.data()}, row);
        }
        if (!vectorMasks.empty()) for (std::size_t i = 0; i < geometry->size(); ++i) (*geometry)[i] *= vectorMasks[i * 4 + 3];
    }
}

// Visits one effect's pixels inside a rect, each with its colour and coverage. A mask that hides
// effects cuts them here; any other mask is already in the shape the effect was drawn from.
template <typename Visit>
static void forEffectPixels(const Layer &layer, const EffectImage &effect, const Rect &rect, std::vector<float> &pixels, std::vector<float> &knock, Visit visit) {
    const Rect part = rect.intersected({effect.x, effect.y, effect.image.width(), effect.image.height()});
    if (part.empty()) return;
    const std::size_t count = std::size_t(part.w) * part.h * 4;
    pixels.resize(count);
    const Area area{part, pixels.data()};
    for (int y = part.y; y < part.y + part.h; ++y) effect.image.read({part.x - effect.x, y - effect.y, part.w, 1}, area.at(part.x, y));
    std::vector<float> row;
    if (layer.mask && layer.mask->hidesEffects) applyMask(*layer.mask, area, row);
    if (layer.secondMask && layer.secondMask->hidesEffects) applyMask(*layer.secondMask, area, row);
    const bool knocks = effect.knockout.width() > 0;
    if (knocks) {
        knock.resize(count);
        const Area knockArea{part, knock.data()};
        for (int y = part.y; y < part.y + part.h; ++y) effect.knockout.read({part.x - effect.x, y - effect.y, part.w, 1}, knockArea.at(part.x, y));
        if (layer.mask && layer.mask->hidesEffects) applyMask(*layer.mask, knockArea, row);
        if (layer.secondMask && layer.secondMask->hidesEffects) applyMask(*layer.secondMask, knockArea, row);
    }
    for (std::size_t i = 0, p = 0; p < count; ++i, p += 4) {
        const int x = part.x + int(i % std::size_t(part.w)), y = part.y + int(i / std::size_t(part.w));
        visit(x, y, pixels.data() + p, knocks ? knock[p + 3] : -1.f);
    }
}

// A rasterized type layer no longer owns the reference editor’s text stroke, even if its
// cached pixels or style still came from a type layer.
static const EffectImage *centeredStrokeOnType(const Layer &layer) {
    if (!layer.style || !layer.style->centeredTextStroke || !layer.textGamma || !t_levels || !t_encoding ||
        layer.blend != Blend::Normal || layer.knockout || layer.interiorAsGroup || !layer.blendRanges.empty()) return nullptr;
    if (!layer.text && !(layer.psd && std::any_of(layer.psd->blocks.begin(), layer.psd->blocks.end(),
                                                  [](const auto &block) { return block.key == "TySh"; }))) return nullptr;
    return &*layer.style->centeredTextStroke;
}

// The glyph blends in text gamma. A centered stroke then replaces its entire band in
// document color: the part the stroke doesn't paint reveals the original backdrop.
static void drawCenteredTextStroke(const Layer &layer, const EffectImage &stroke, const Area &dst,
                                   const float *backdrop, const float *glyph) {
    compositeText(dst, glyph, 1.f);
    std::vector<float> pixels, knock;
    forEffectPixels(layer, stroke, dst.rect, pixels, knock, [&](int x, int y, const float *s, float band) {
        if (band <= 0.f) return;
        float *d = dst.at(x, y);
        const float *back = backdrop + (d - dst.pixels);
        const float kept = d[3] * (1.f - band), painted = s[3], revealed = back[3] * (band - painted);
        const float alpha = kept + revealed + painted;
        for (int c = 0; c < 3; ++c)
            d[c] = alpha > 0.f ? (d[c] * kept + back[c] * revealed + s[c] * painted) / alpha : 0.f;
        d[3] = alpha;
    });
    if (layer.opacity < 1.0) fadeText(dst, backdrop, float(layer.opacity));
}

// Unites a layer's effects of one side onto a buffer: exterior ones behind the layer, or interior
// ones on what lies beneath it.
static void uniteEffects(const Layer &layer, const Area &dst, bool exterior,
                         const float *shape = nullptr, const float *paint = nullptr, bool discrete = false) {
    std::vector<float> pixels, knock;
    // Effects were drawn for continuous Fill. Replace their edge concealment with the
    // discrete paint coverage; their blur/stroke geometry stays smooth.
    std::vector<float> smooth, resolved, geometry;
    if (exterior && discrete) {
        smooth.resize(std::size_t(dst.rect.w) * dst.rect.h * 4);
        renderSource(layer, {dst.rect, smooth.data()}, false);
        resolved.resize(smooth.size());
        dissolveSource(layer, {dst.rect, resolved.data()}, false, true, false, &geometry);
        if (layer.effectShape) {
            const Rect r = dst.rect.intersected(layer.bounds());
            for (int y = r.y; y < r.y + r.h; ++y)
                for (int x = r.x; x < r.x + r.w; ++x)
                    smooth[(std::size_t(y - dst.rect.y) * dst.rect.w + x - dst.rect.x) * 4 + 3] =
                        (*layer.effectShape)[std::size_t(y - layer.y) * layer.pixels.width() + x - layer.x];
        }
    }
    for (const EffectImage &effect : layer.style->effects) {
        if (effect.exterior != exterior) continue;
        forEffectPixels(layer, effect, dst.rect, pixels, knock, [&](int x, int y, const float *s, float) {
            // An effect's opacity and coverage both weigh in a weighted mode.
            float a = s[3] * effect.opacity;
            if (!geometry.empty() && effect.concealedByShape) {
                const std::size_t i = std::size_t(y - dst.rect.y) * dst.rect.w + x - dst.rect.x;
                const float original = smooth[i * 4 + 3], uncovered = 1.f - resolved[i * 4 + 3];
                const float correction = original < 1.f && uncovered > 0.f ?
                    (1.f - original * float(layer.fill)) / (1.f - original) * (1.f - geometry[i]) / uncovered : 0.f;
                a = std::clamp(a * correction, 0.f, 1.f);
            }
            if (effect.outsidePaintStroke && paint) {
                // The outside band and the styled paint occupy disjoint shares of a pixel.
                // The band already accounts for plain paint at Fill. Replace that compensation
                // with the coverage the compositor will actually draw over it.
                const std::size_t i = std::size_t(y - dst.rect.y) * dst.rect.w + (x - dst.rect.x);
                // A gradient or pattern can be transparent inside its shape.
                // Its stroke was built from that geometry, not from paint alpha.
                float coverage = 0.f;
                if (layer.effectShape) {
                    const int lx = x - layer.x, ly = y - layer.y;
                    if (lx >= 0 && ly >= 0 && lx < layer.pixels.width() && ly < layer.pixels.height()) {
                        const std::size_t index = std::size_t(ly) * layer.pixels.width() + lx;
                        if (index < layer.effectShape->size()) coverage = (*layer.effectShape)[index];
                    }
                } else if (shape) coverage = shape[i];
                const float left = 1.f - paint[i * 4 + 3];
                a = left > 0.f ? std::min(1.f, a * (1.f - coverage * float(layer.fill)) / left) : 0.f;
            }
            if (effect.hdrAddition && a > 0.f) {
                float *d = dst.at(x, y);
                const float ab = d[3], result = a + ab * (1.f - a);
                for (int c = 0; c < 3; ++c) d[c] = (ab * d[c] + a * s[c]) / result;
                d[3] = result;
            } else if (a > 0.f && a < 1.f && weightsEffectColour(effect)) {
                float *d = dst.at(x, y);
                const float ab = d[3];
                const float result = a + ab * (1.f - a);
                // A solid Stroke applies its opacity inside the blend equation.
                // Its antialiased footprint mixes that result with the backdrop.
                const float weight = effect.solidStrokeOpacity > 0.f ? effect.solidStrokeOpacity : a;
                const float coverage = std::min(a / weight, 1.f);
                for (int c = 0; c < 3; ++c) {
                    const float blended = weightedChannel(effect.blend, d[c], s[c], weight);
                    const float covered = coverage == 1.f ? blended : d[c] + coverage * (blended - d[c]);
                    d[c] = (ab * covered + (1.f - ab) * a * s[c]) / result;
                }
                d[3] = result;
            } else {
                unitePixel(dst.at(x, y), s, a, effect.blend);
            }
        });
    }
}

// Read the independent vector stroke only while the original cached paint remains.
// Its retained coordinates follow translations through the paint's current origin.
static bool clippingStroke(const Layer &layer, const Area &area, std::vector<float> &rgba) {
    if (!layer.psd || !layer.psd->vectorStroke || !layer.pixels.sharesAllTiles(layer.psd->vectorStrokePaint)) return false;
    const Layer &stroke = *layer.psd->vectorStroke;
    const int dx = layer.x - layer.psd->vectorStrokeX, dy = layer.y - layer.psd->vectorStrokeY;
    rgba.resize(std::size_t(area.rect.w) * area.rect.h * 4);
    stroke.pixels.read({area.rect.x - stroke.x - dx, area.rect.y - stroke.y - dy, area.rect.w, area.rect.h}, rgba.data());
    std::vector<float> row;
    if (layer.mask) applyMask(*layer.mask, {area.rect, rgba.data()}, row);
    if (layer.secondMask) applyMask(*layer.secondMask, {area.rect, rgba.data()}, row);
    return true;
}

static void separateStroke(const Area &area, const std::vector<float> &shape, std::vector<float> &stroke) {
    for (std::size_t p = 0; p < stroke.size(); p += 4) {
        const float fraction = shape[p / 4] > 0.f ? std::clamp(stroke[p + 3] / shape[p / 4], 0.f, 1.f) : 0.f;
        stroke[p + 3] = fraction;
        if (fraction < 1.f) for (int c = 0; c < 3; ++c)
            area.pixels[p + c] = (area.pixels[p + c] - stroke[p + c] * fraction) / (1.f - fraction);
    }
}

// Interior effects on the layer's own paint. shape is its coverage before Fill, one float a pixel.
static void paintInteriorEffects(const Layer &layer, const Area &own, const std::vector<float> &paintShape, bool discrete = false,
                                 const std::vector<float> *vectorStroke = nullptr, const float *strokeBackdrop = nullptr,
                                 std::vector<uint8_t> *roundingFlags = nullptr) {
    std::vector<float> pixels, knock, widened;
    const std::vector<float> *shapeIn = &paintShape;
    if (layer.effectShape && !discrete) {
        // A shape's path holds its interior effects where its paint has faded out.
        widened = paintShape;
        const std::vector<float> &path = *layer.effectShape;
        const int w = layer.pixels.width(), h = layer.pixels.height();
        const Rect r = own.rect.intersected(layer.bounds());
        for (int y = r.y; y < r.y + r.h; ++y)
            for (int x = r.x; x < r.x + r.w; ++x) {
                const std::size_t i = std::size_t(y - own.rect.y) * own.rect.w + std::size_t(x - own.rect.x);
                const std::size_t j = std::size_t(y - layer.y) * w + std::size_t(x - layer.x);
                if (j < std::size_t(w) * h) widened[i] = std::max(widened[i], path[j]);
            }
        shapeIn = &widened;
    }
    std::vector<float> smooth, resolved, geometry;
    if (discrete) {
        smooth.resize(std::size_t(own.rect.w) * own.rect.h * 4);
        renderSource(layer, {own.rect, smooth.data()}, false);
        resolved.resize(smooth.size());
        dissolveSource(layer, {own.rect, resolved.data()}, false, false, false, &geometry);
        if (layer.effectShape) {
            const Rect r = own.rect.intersected(layer.bounds());
            for (int y = r.y; y < r.y + r.h; ++y) for (int x = r.x; x < r.x + r.w; ++x) {
                const std::size_t at = std::size_t(y - own.rect.y) * own.rect.w + x - own.rect.x;
                smooth[at * 4 + 3] = (*layer.effectShape)[std::size_t(y - layer.y) * layer.pixels.width() + x - layer.x];
            }
        }
        // Grouped interiors stay inside the actual paint; ungrouped overlays can
        // cover a generating gradient's transparent interior.
        if (layer.interiorAsGroup) geometry = paintShape;
        shapeIn = &geometry;
    }
    const std::vector<float> &shape = *shapeIn;
    const auto restore = [&] {
        if (!vectorStroke) return;
        for (std::size_t p = 0; p < vectorStroke->size(); p += 4)
            for (int c = 0; c < 3; ++c)
                own.pixels[p + c] = own.pixels[p + c] * (1.f - (*vectorStroke)[p + 3]) + (*vectorStroke)[p + c] * (*vectorStroke)[p + 3];
        vectorStroke = nullptr;
    };
    for (const EffectImage &effect : layer.style->effects) {
        if (effect.exterior) continue;
        if (effect.aboveVectorStroke) restore();
        const bool translucentStroke = roundingFlags && !discrete && effect.blend == Blend::Normal &&
            effect.solidStrokeOpacity > 0.f && effect.solidStrokeOpacity < 1.f && &effect == &layer.style->effects.back();
        forEffectPixels(layer, effect, own.rect, pixels, knock, [&](int x, int y, const float *s, float k) {
            const std::size_t i = std::size_t(y - own.rect.y) * own.rect.w + std::size_t(x - own.rect.x);
            const float original = discrete ? smooth[i * 4 + 3] : 0.f;
            const float alpha = s[3] * effect.opacity * (discrete && original > 0.f && k < 0.f ? shape[i] / original : 1.f);
            // The opaque paint beneath a translucent Stroke has reached the document's byte precision.
            if (translucentStroke && alpha > 0.f && k > 0.f) {
                float *paint = own.at(x, y);
                if (paint[3] == 1.f)
                    for (int c = 0; c < 3; ++c) paint[c] = std::nearbyint(paint[c] * 255.f) / 255.f;
            }
            uint8_t flags = 0;
            if (effect.blendsStrokeWithBackdrop && strokeBackdrop) {
                const float *back = strokeBackdrop + 4 * i;
                float colour[3];
                blendColour(effect.blend, back, s, colour, t_levels != 32768);
                const float weight = effect.solidStrokeOpacity >= 0.f ? effect.solidStrokeOpacity :
                    k > 0.f && shape[i] > 0.f ? std::min(1.f, alpha / (k * shape[i])) : 1.f;
                const bool weighted = weight > 0.f && weight < 1.f && weightsEffectColour(effect);
                uint8_t beyond = 0;
                for (int c = 0; c < 3; ++c) {
                    if (weighted)
                        colour[c] = back[c] + (weightedChannel(effect.blend, back[c], s[c], weight) - back[c]) / weight;
                    colour[c] = s[c] + back[3] * (colour[c] - s[c]);
                    if (colour[c] < 0.f || colour[c] > 1.f) beyond |= 1 << c;
                }
                // The equivalent source colour for a weighted Stroke can lie
                // outside [0,1] until its alpha is composited onto the backdrop.
                if (weighted && effect.solidStrokeOpacity >= 0.f && alpha > 0.f) flags = beyond;
                effectOnPixel(own.at(x, y), colour, alpha, shape[i], k, Blend::Normal);
            } else {
                effectOnPixel(own.at(x, y), s, alpha, shape[i], k, effect.blend);
            }
            // At a translucent Stroke edge, quantize coverage now and colour after it
            // blends with the backdrop. Rounding both times shifts antialiased colours.
            if (translucentStroke && alpha > 0.f && k > 0.f && own.at(x, y)[3] > 0.f && own.at(x, y)[3] < 1.f)
                flags |= keepStrokeRGB;
            if (roundingFlags && flags) {
                if (roundingFlags->empty()) roundingFlags->resize(std::size_t(own.rect.w) * own.rect.h);
                (*roundingFlags)[i] |= flags;
            }
        });
    }
    restore();
}

// An adjustment changes the colour already in the buffer, faded by its mask, opacity and
// Fill, in its blend mode. Coverage stays what it was.
static void applyAdjustmentLayer(const Layer &layer, const Area &dst, std::vector<float> &scratch, const Layer *base = nullptr) {
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h;
    scratch.assign(dst.pixels, dst.pixels + count * 4);
    layer.adjustment->apply(scratch.data(), count);
    std::vector<float> coverage;
    const bool masked = layer.mask || layer.secondMask || (base && (base->mask || base->secondMask));
    if (masked) {
        coverage.assign(count * 4, 1.f);
        const Area area{dst.rect, coverage.data()};
        std::vector<float> row;
        if (layer.mask) applyMask(*layer.mask, area, row);
        if (layer.secondMask) applyMask(*layer.secondMask, area, row);
        // Clipped to an adjustment: its mask is the clipping shape.
        if (base && base->mask) applyMask(*base->mask, area, row);
        if (base && base->secondMask) applyMask(*base->secondMask, area, row);
    }
    const float fade = float(layer.opacity * layer.fill);
    for (std::size_t i = 0; i < count; ++i) {
        float *d = dst.pixels + i * 4;
        if (d[3] <= 0.f) continue;
        const float t = fade * (masked ? coverage[i * 4 + 3] : 1.f);
        if (t <= 0.f) continue;
        const float *s = scratch.data() + i * 4;
        float mixed[3] = {s[0], s[1], s[2]};
        if (layer.blend != Blend::Normal && layer.blend != Blend::Dissolve) blendColour(layer.blend, d, s, mixed, t_levels != 32768);
        for (int c = 0; c < 3; ++c) d[c] += (mixed[c] - d[c]) * t;
    }
}

// A layer's paint on its own: its exterior effects, pixels at Fill, interior effects.
static void renderStyled(const Layer &layer, const Area &out, std::vector<float> &scratch) {
    renderSource(layer, out, false);
    if (!layer.style) {
        if (layer.fill < 1.0) {
            const std::size_t count = std::size_t(out.rect.w) * out.rect.h * 4;
            for (std::size_t p = 3; p < count; p += 4) out.pixels[p] *= float(layer.fill);
        }
        return;
    }
    const std::size_t count = std::size_t(out.rect.w) * out.rect.h * 4;
    std::vector<float> shape(count / 4);
    const float fill = float(layer.fill);
    for (std::size_t p = 0; p < count; p += 4) {
        shape[p / 4] = out.pixels[p + 3];
        if (!layer.interiorAsGroup) out.pixels[p + 3] *= fill;
    }
    std::vector<float> stroke;
    const bool protects = layer.blend == Blend::Normal && !layer.isGroup && !layer.knockout && fill == 1.f && clippingStroke(layer, out, stroke);
    if (protects) separateStroke(out, shape, stroke);
    paintInteriorEffects(layer, out, shape, false, protects ? &stroke : nullptr);
    if (layer.interiorAsGroup && fill < 1.f)
        for (std::size_t p = 3; p < count; p += 4) out.pixels[p] *= fill;
    bool hasExterior = false;
    for (const EffectImage &e : layer.style->effects) hasExterior = hasExterior || e.exterior;
    if (!hasExterior) return;
    scratch.assign(count, 0.f);
    const Area behind{out.rect, scratch.data()};
    if ((layer.effectShape || fill < 1.f) && !layer.interiorAsGroup)
        uniteEffects(layer, behind, true, shape.data(), out.pixels);
    else uniteEffects(layer, behind, true);
    compositeOnto(behind, out.pixels, Blend::Normal, 1.f);
    std::copy(scratch.begin(), scratch.end(), out.pixels);
}

// The layers clipped to the one at index base, onto dst. With inside set they draw only there and
// blend with dst as it stands (Blend Clipped Layers as Group off); without it dst holds the base's
// own colour per unit of its shape.
static void drawClipped(const std::vector<LayerPtr> &list, int base, int top, const Area &dst, std::vector<float> &clip, const std::vector<float> *inside) {
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h * 4;
    std::vector<float> scratch;
    for (int c = base - 1; c >= top; --c) {
        const Layer &above = *list[std::size_t(c)];
        if (!above.visible) continue;
        if (above.isAdjustment) {
            if (above.adjustment) applyAdjustmentLayer(above, dst, clip);
            continue;
        }
        clip.resize(count);
        const Area clipped{dst.rect, clip.data()};
        const bool discrete = above.blend == Blend::Dissolve && !above.style;
        if (discrete) dissolveSource(above, clipped);
        else renderStyled(above, clipped, scratch);
        const float opacity = discrete ? 1.f : float(above.opacity);
        for (std::size_t p = 0; p < count; p += 4) {
            const float a = clip[p + 3] * opacity * (inside ? (*inside)[p / 4] : 1.f);
            unitePixel(dst.pixels + p, &clip[p], a, above.blend);
        }
    }
}

static void passStep(float *content, const float *backdrop, const float *paint, std::size_t pixels, Blend mode,
                     bool byFill, float fill, bool sixteen, float outer = 1.f) {
    const bool normal = mode == Blend::Normal;
    const bool special = !normal && weightsColour(mode);
    // 16-bit Difference weights its Fill like an opacity.
    const bool weighted = special && !(sixteen && mode == Blend::Difference);
    const bool fillWeights = special || byFill;
    for (std::size_t i = 0; i < pixels; ++i) {
        float *out = content + i * 4;
        const float *B = backdrop + i * 4, *C = paint + i * 4;
        const double A = std::clamp(out[3], 0.f, 1.f), s = std::clamp(C[3], 0.f, 1.f);
        if (s <= 0.0) continue;
        const double t = fillWeights ? fill : s;
        // outer: a group's own opacity, which fades its normalized blend rather than weighting it.
        const double o = outer * (fillWeights ? (fill > 1e-12f ? std::clamp(s / fill, 0.0, 1.0) : 0.0) : 1.0);
        const double At = A + t * (1 - A), A2 = A + o * t * (1 - A);
        if (A2 <= 1e-12) continue;
        const double ab = std::clamp(B[3], 0.f, 1.f);
        double premult[3];
        if (normal) {
            const double n = s * outer;
            for (int c = 0; c < 3; ++c) premult[c] = (1 - n) * A * out[c] + n * C[c];
        } else {
            float V[3], X[3], XL[3];
            for (int c = 0; c < 3; ++c) V[c] = At > 1e-12 ? float((A * out[c] + t * (1 - A) * B[c]) / At) : B[c];
            const double w = At > 1e-12 ? t / At : 0.0;
            if (!weighted) blendColour(mode, V, C, X, t_levels != 32768);
            if (!weighted && ab < 1) blendColour(mode, out, C, XL, t_levels != 32768);
            for (int c = 0; c < 3; ++c) {
                const double Y = std::clamp(weighted ? double(weightedChannel(mode, V[c], C[c], float(w))) : V[c] + w * (std::clamp(X[c], 0.f, 1.f) - V[c]), 0.0, 1.0);
                const double N = (At * Y + t * (1 - At) * C[c]) / (At + t * (1 - At));
                premult[c] = (1 - o) * A * out[c] + o * At * N;
                if (ab < 1) {
                    const double X2 = std::clamp(weighted ? double(weightedChannel(mode, out[c], C[c], fill)) : double(XL[c]), 0.0, 1.0);
                    const double q = weighted ? o : s;
                    premult[c] = ab * premult[c] + (1 - ab) * ((1 - q) * A * out[c] + s * (1 - A) * C[c] + q * A * X2);
                }
            }
        }
        for (int c = 0; c < 3; ++c) out[c] = float(premult[c] / A2);
        out[3] = float(A2);
    }
}

// Whether passStep models every child: no styles, clipping, knockouts, Blend If, channel limits,
// adjustments or Dissolve among the children it steps through.
static bool steppable(const std::vector<LayerPtr> &list) {
    for (const LayerPtr &child : list) {
        const Layer &l = *child;
        if (!l.visible) continue;
        if (l.style || l.frameStroke || l.clipped || l.knockout || !l.blendRanges.empty() || l.restrictedChannels || l.isAdjustment || l.blend == Blend::Dissolve)
            return false;
        // Below full Fill a group's children are isolated, so they may be anything; a Pass Through
        // group's still pass through.
        if (l.isGroup && (l.fill >= 1.0 || l.passThrough) && !steppable(l.children)) return false;
    }
    return true;
}

// Steps list (top first) onto content over backdrop B. A Pass Through child group's children join
// the same content; a group in a mode at full Fill paints its own children stepped over the same
// backdrop, then blends that in its mode; below full Fill its children are isolated and its
// blend is weighted by its Fill alone.
static void stepChildren(const std::vector<LayerPtr> &list, const Area &content, const float *backdrop) {
    const std::size_t count = std::size_t(content.rect.w) * content.rect.h * 4;
    const bool sixteen = t_levels == 32768;
    std::vector<float> paint, row;
    for (int i = int(list.size()) - 1; i >= 0; --i) {
        const Layer &l = *list[std::size_t(i)];
        if (!l.visible) continue;
        if (l.isGroup && l.passThrough) {
            if (l.opacity >= 1.0 && l.fill >= 1.0 && !l.mask && !l.secondMask) {
                stepChildren(l.children, content, backdrop);
                continue;
            }
            // Its opacity and masks apply once, to its finished result over the content so far.
            paint.assign(content.pixels, content.pixels + count);
            const Area through{content.rect, paint.data()};
            stepChildren(l.children, through, backdrop);
            std::vector<float> shares(count / 4, float(l.opacity * l.fill));
            if (l.mask || l.secondMask) {
                std::vector<float> cover(count, 1.f);
                const Area coverage{content.rect, cover.data()};
                if (l.mask) applyMask(*l.mask, coverage, row);
                if (l.secondMask) applyMask(*l.secondMask, coverage, row);
                for (std::size_t p = 0; p < shares.size(); ++p) shares[p] *= cover[p * 4 + 3];
            }
            mixTowards(through, content.pixels, 0.f, shares.data());
            std::copy(paint.begin(), paint.end(), content.pixels);
            continue;
        }
        paint.assign(count, 0.f);
        const Area own{content.rect, paint.data()};
        bool byFill = false;
        if (l.isGroup && l.fill >= 1.0) {
            stepChildren(l.children, own, backdrop);
            if (l.mask) applyMask(*l.mask, own, row);
            if (l.secondMask) applyMask(*l.secondMask, own, row);
        } else {
            renderSource(l, own, false);
            byFill = l.isGroup;
        }
        // A group's opacity fades its normalized blend (normalization precedes a wrapping group's
        // opacity); a layer's opacity is part of its coverage.
        const float outer = l.isGroup ? float(l.opacity) : 1.f;
        const float share = float((l.isGroup ? 1.0 : l.opacity) * l.fill);
        for (std::size_t p = 3; p < count; p += 4) paint[p] *= share;
        passStep(content.pixels, backdrop, paint.data(), count / 4, l.blend, byFill, float(l.fill), sixteen, outer);
    }
}

// Multiply and Screen layers with a knocked-out shadow blend their paint with the original
// backdrop. The drawn shadow already excludes the paint shape. Add just the
// paint's premultiplied change so a translucent edge covers the shadow once.
static void blendOverCutShadow(const Area &dst, const float *source, const float *backdrop, Blend mode) {
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h * 4;
    for (std::size_t p = 0; p < count; p += 4) {
        const float cover = source[p + 3], back = backdrop[p + 3];
        if (cover <= 0.f) continue;
        float *d = dst.pixels + p;
        const float alpha = d[3] + cover * (1.f - back);
        float mixed[3];
        blendColour(mode, backdrop + p, source + p, mixed, t_levels != 32768);
        for (int c = 0; c < 3; ++c) {
            const float s = source[p + c], b = backdrop[p + c];
            const float delta = (1.f - back) * s + back * (mixed[c] - b);
            d[c] = (d[c] * d[3] + cover * delta) / alpha;
        }
        d[3] = alpha;
    }
}

static bool byteComposition(const Layer &layer) {
    if (layer.text || layer.textGamma || layer.restrictedChannels || layer.passThrough) return false;
    if (!layer.style) {
        if (layer.fill != 1) return false;
        return layer.blend == Blend::Normal ||
               (layer.blendRanges.empty() && (layer.blend == Blend::Screen || layer.blend == Blend::Multiply));
    }
    if (layer.style->effects.size() != 1 || !layer.style->effects[0].byteShadow) return false;
    const EffectImage &shadow = layer.style->effects[0];
    if (layer.blend != Blend::Normal)
        return !layer.isGroup && layer.blendRanges.empty() && shadow.shadowCutByShape &&
               (layer.blend == Blend::Multiply || layer.blend == Blend::Screen);
    return layer.isGroup ? layer.fill == 1 && shadow.shadowKnockout : layer.blendRanges.empty();
}

static uint8_t byteBlend(Blend mode, uint8_t back, uint8_t source) {
    if (mode == Blend::Multiply) return uint8_t(oma_blendif_byte_multiply(back, source));
    if (mode == Blend::Screen) return uint8_t(255 - oma_blendif_byte_multiply(255 - back, 255 - source));
    return source;
}

// Apply the reference editor’s rounded byte stages. Pixels outside their domain keep the
// continuous composition already in dst, independently of where tile boundaries fall.
static void composeBytes(const Layer &layer, const Area &dst, const float *source, const float *backdrop) {
    const unsigned opacity = unsigned(std::lround(layer.opacity * 255)), fill = unsigned(std::lround(layer.fill * 255));
    const auto *ranges = layer.blendRanges.data();
    const unsigned count = unsigned(std::min<std::size_t>(4, layer.blendRanges.size() / 8));
    const EffectImage *shadow = layer.style ? &layer.style->effects[0] : nullptr;
    // Plain source-over on a translucent backdrop normalizes the unrounded
    // premultiplied colours. Masked Normal rasters keep that calculation even
    // below full opacity; use byte stages only on
    // opaque backdrop pixels. Other blend modes and unmasked fades retain theirs.
    const bool opaqueBackdrop = shadow || count ||
        (!layer.isGroup && layer.blend == Blend::Normal && (opacity == 255 || layer.mask || layer.secondMask));
    for (int y = 0; y < dst.rect.h; ++y)
        for (int x = 0; x < dst.rect.w; ++x) {
            const auto p = (std::size_t(y) * dst.rect.w + x) * 4;
            if (opaqueBackdrop && backdrop[p + 3] != 1.f) continue;
            uint8_t s[4], b[4], out[4];
            bool bounded = true;
            for (int c = 0; c < 4; ++c)
                bounded = bounded && oma_blendif_byte_quantize(source[p + c], &s[c]) &&
                                     oma_blendif_byte_quantize(backdrop[p + c], &b[c]);
            if (!bounded) continue;
            if (shadow) {
                const Rect &r = shadow->byteShadowRect;
                const int sx = dst.rect.x + x - shadow->x - r.x, sy = dst.rect.y + y - shadow->y - r.y;
                const unsigned a = sx >= 0 && sx < r.w && sy >= 0 && sy < r.h ? (*shadow->byteShadow)[std::size_t(sy) * r.w + sx] : 0;
                uint8_t shaded[4];
                for (int c = 0; c < 3; ++c) shaded[c] = uint8_t(oma_blendif_byte_multiply(b[c], 255 - a));
                shaded[3] = 255;
                if (layer.isGroup) oma_psd_shadow_byte_group_opaque(s, b, shaded, ranges, count, opacity, out);
                else {
                    for (int c = 0; c < 3; ++c) s[c] = byteBlend(layer.blend, b[c], s[c]);
                    oma_psd_shadow_byte_paint_opaque(s, b, shaded, fill, shadow->shadowKnockout, out);
                    for (int c = 0; c < 3; ++c) out[c] = uint8_t(oma_blendif_byte_mix(b[c], out[c], opacity));
                }
            } else if (count) {
                if (layer.isGroup) oma_blendif_byte_group_opaque(s, b, ranges, count, opacity, out);
                else oma_blendif_byte_normal_opaque(s, b, ranges, count, opacity, out);
            } else {
                s[3] = uint8_t(oma_blendif_byte_multiply(s[3], opacity));
                uint8_t blend[3];
                for (int c = 0; c < 3; ++c) blend[c] = byteBlend(layer.blend, b[c], s[c]);
                oma_blendif_byte_over(s, b, blend, out);
            }
            for (int c = 0; c < 4; ++c) dst.pixels[p + c] = out[c] / 255.f;
        }
}

// Switched-off channels keep the backdrop from before the layer, including
// its effects and knockout. Only covered backdrop pixels have a colour to keep.
static void restoreRestricted(const Area &dst, const std::vector<float> &before, int restricted) {
    if (!restricted) return;
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h * 4;
    for (std::size_t p = 0; p < count; p += 4)
        if (before[p + 3] > 0.f)
            for (int c = 0; c < 3; ++c)
                if ((restricted >> c) & 1) dst.pixels[p + c] = before[p + c];
}

static void drawListContent(const std::vector<LayerPtr> &list, const Area &dst, Knockouts knockouts, bool keepCoverage) {
    const std::size_t count = std::size_t(dst.rect.w) * dst.rect.h * 4;
    std::vector<float> source, clip, start, background, knocked, shape, backdrop, under, passed, behindGroup, beforeBase;
    std::vector<float> byteBackdrop, byteSource;
    bool anyKnockout = false;
    for (const LayerPtr &layer : list) anyKnockout = anyKnockout || layer->knockout;
    if (anyKnockout) {
        start.assign(dst.pixels, dst.pixels + count);
        knockouts.start = start.data();
    }
    for (int i = int(list.size()) - 1; i >= 0; --i) {
        const Layer &layer = *list[std::size_t(i)];
        // The clipped layers directly above this one belong to its stack.
        int top = i;
        while (top > 0 && list[std::size_t(top) - 1]->clipped) --top;
        const int stackTop = top;
        struct Advance { int &i; int to; ~Advance() { i = to; } } advance{i, stackTop};
        if (!layer.visible) continue;
        if (t_levels && i < int(list.size()) - 1) roundToLevels(dst, t_levels);
        const float opacity = float(layer.opacity);
        if (layer.isAdjustment) {
            if (stackTop == i) {
                if (layer.adjustment) applyAdjustmentLayer(layer, dst, source);
                continue;
            }
            // A clipping group on an adjustment: its content is the backdrop adjusted in full, the
            // clipped layers drawn onto that, and the whole mixed in through the base's masks,
            // opacity, Fill and mode.
            std::vector<float> content(dst.pixels, dst.pixels + count);
            const Area inside{dst.rect, content.data()};
            if (layer.adjustment) layer.adjustment->apply(content.data(), count / 4);
            for (int c = i - 1; c >= stackTop; --c) {
                const Layer &above = *list[std::size_t(c)];
                if (!above.visible) continue;
                if (above.isAdjustment) {
                    if (above.adjustment) applyAdjustmentLayer(above, inside, source);
                    continue;
                }
                source.resize(count);
                const Area clipped{dst.rect, source.data()};
                renderSource(above, clipped);
                compositeOnto(inside, source.data(), above.blend, float(above.opacity));
            }
            std::vector<float> coverage;
            if (layer.mask || layer.secondMask) {
                coverage.assign(count, 1.f);
                const Area area{dst.rect, coverage.data()};
                std::vector<float> row;
                if (layer.mask) applyMask(*layer.mask, area, row);
                if (layer.secondMask) applyMask(*layer.secondMask, area, row);
            }
            const float fade = float(layer.opacity * layer.fill);
            for (std::size_t p = 0; p < count; p += 4) {
                const float t = fade * (coverage.empty() ? 1.f : coverage[p + 3]);
                if (t <= 0.f) continue;
                float *d = dst.pixels + p;
                const float *s = &content[p];
                float mixed[3] = {s[0], s[1], s[2]};
                if (layer.blend != Blend::Normal && layer.blend != Blend::Dissolve && d[3] > 0.f) blendColour(layer.blend, d, s, mixed, t_levels != 32768);
                const float a = d[3] + (s[3] - d[3]) * t;
                if (a <= 0.f) continue;
                for (int k = 0; k < 3; ++k) d[k] = (d[k] * d[3] * (1 - t) + mixed[k] * s[3] * t) / a;
                d[3] = a;
            }
            continue;
        }
        // Below full Fill a Pass Through group renders as Normal, which confines its adjustments
        // to its own content. A knockout one composes isolated too, with its Fill applied.
        // So does one with layers clipped to it: they need its content as their shape, and one
        // with a style: its effects need the content's shape too.
        if (layer.isGroup && (layer.passThrough || knockouts.passAll) && !layer.knockout && layer.fill >= 1.0 && stackTop == i && !layer.style) {
            // Children blend with what is behind the group; opacity and mask fade the result.
            source.assign(dst.pixels, dst.pixels + count);
            drawList(layer.children, {dst.rect, source.data()}, knockouts);
            std::vector<float> coverage(count, 1.f);
            if (layer.mask || layer.secondMask) {
                const Area area{dst.rect, coverage.data()};
                std::vector<float> row;
                if (layer.mask) applyMask(*layer.mask, area, row);
                if (layer.secondMask) applyMask(*layer.secondMask, area, row);
            }
            if (!layer.passThrough && layer.blend != Blend::Normal) {
                // Inside a styled Pass Through's blended colour a group in a mode passes its
                // children through, then blends that result onto the backdrop in its own mode.
                for (std::size_t p = 0; p < count; p += 4) unitePixel(dst.pixels + p, &source[p], source[p + 3] * coverage[p + 3] * opacity, layer.blend);
                continue;
            }
            for (std::size_t p = 0; p < count; p += 4) {
                const float t = coverage[p + 3] * opacity;
                const float a0 = dst.pixels[p + 3], a1 = source[p + 3];
                const float a = a0 + (a1 - a0) * t;
                if (a > 0.f)
                    for (int c = 0; c < 3; ++c)
                        dst.pixels[p + c] = (dst.pixels[p + c] * a0 * (1.f - t) + source[p + c] * a1 * t) / a;
                dst.pixels[p + 3] = a;
            }
            continue;
        }
        if (layer.blend == Blend::Dissolve && !layer.style && !layer.knockout && stackTop == i && layer.blendRanges.empty() && !layer.restrictedChannels) {
            source.resize(count);
            dissolveSource(layer, {dst.rect, source.data()});
            compositeOnto(dst, source.data(), Blend::Normal, 1.f);
            continue;
        }
        if (layer.blend == Blend::Dissolve && !layer.style && !layer.knockout && stackTop < i && !layer.blendClipped &&
            layer.blendRanges.empty() && !layer.restrictedChannels) {
            // The clipping stack shares the base's discrete opacity and shape. Its Fill
            // decides where the base paint shows beneath the independently blended children.
            beforeBase.assign(dst.pixels, dst.pixels + count);
            source.resize(count);
            dissolveSource(layer, {dst.rect, source.data()}, true, false);
            shape.resize(count / 4);
            for (std::size_t i = 0; i < shape.size(); ++i) {
                const int x = dst.rect.x + int(i % std::size_t(dst.rect.w)), y = dst.rect.y + int(i / std::size_t(dst.rect.w));
                shape[i] = source[i * 4 + 3];
                if (shape[i] > 0.f && dissolveFills(x, y, float(layer.fill))) unitePixel(dst.pixels + i * 4, source.data() + i * 4, 1.f, Blend::Normal);
            }
            drawClipped(list, i, stackTop, dst, clip, nullptr);
            mixTowards(dst, beforeBase.data(), 0.f, shape.data());
            continue;
        }
        source.resize(count);
        const Area own{dst.rect, source.data()};
        if (const EffectImage *stroke = stackTop == i ? centeredStrokeOnType(layer) : nullptr) {
            backdrop.assign(dst.pixels, dst.pixels + count);
            renderSource(layer, own);
            drawCenteredTextStroke(layer, *stroke, dst, backdrop.data(), source.data());
            restoreRestricted(dst, backdrop, layer.restrictedChannels);
            continue;
        }
        bool hasExterior = false, hasInterior = false, interiorBlends = false, outsidePaintStroke = false;
        bool hasBackdropStroke = false;
        if (layer.style)
            for (const EffectImage &e : layer.style->effects) {
                (e.exterior ? hasExterior : hasInterior) = true;
                outsidePaintStroke = outsidePaintStroke || e.outsidePaintStroke;
                hasBackdropStroke = hasBackdropStroke || e.blendsStrokeWithBackdrop;
                interiorBlends = interiorBlends || (!e.exterior && e.blend != Blend::Normal && e.blend != Blend::Dissolve);
            }
        if (layer.knockout) {
            if (layer.restrictedChannels) backdrop.assign(dst.pixels, dst.pixels + count);
            if (hasExterior) uniteEffects(layer, dst, true);
            // Inside the shape, the backdrop becomes the knockout's, and the layer composites
            // over that at its Fill: out = lerp(native result, blend(backdrop, layer), shape).
            renderSource(layer, own, false);
            if (hasInterior) {
                shape.resize(count / 4);
                for (std::size_t p = 0; p < count; p += 4) shape[p / 4] = source[p + 3];
                paintInteriorEffects(layer, own, shape);
            }
            if (!layer.blendRanges.empty()) applyBlendIf(layer.blendRanges, source.data(), dst.pixels, count / 4);
            const float *revealed = layer.knockout == 2 ? knockouts.background : knockouts.start;
            knocked.assign(count, 0.f);
            if (revealed) knocked.assign(revealed, revealed + count);
            const float fill = float(layer.fill);
            compositeOnto({dst.rect, knocked.data()}, source.data(), layer.blend, fill);
            compositeOnto(dst, source.data(), layer.blend, opacity * fill);
            if (knocksOutCanvas(layer)) {
                for (std::size_t p = 3; p < count; p += 4) source[p] = 1.f;
                std::vector<float> row;
                for (const auto &mask : {layer.mask, layer.secondMask})
                    if (mask) applyMask(*mask, own, row);
            }
            for (std::size_t p = 0; p < count; p += 4) {
                const float cover = std::clamp(source[p + 3] * opacity, 0.f, 1.f);
                if (cover <= 0.f) continue;
                const float a0 = dst.pixels[p + 3], a1 = knocked[p + 3];
                const float a = a0 * (1.f - cover) + a1 * cover;
                for (int k = 0; k < 3; ++k)
                    dst.pixels[p + k] = a > 0.f ? (dst.pixels[p + k] * a0 * (1.f - cover) + knocked[p + k] * a1 * cover) / a : 0.f;
                dst.pixels[p + 3] = a;
            }
            restoreRestricted(dst, backdrop, layer.restrictedChannels);
            continue;
        }
        // Below full Fill an interior effect in a blend mode works on what lies beneath the
        // layer, and Fill mixes that with the whole layer.
        const bool styledDissolve = layer.blend == Blend::Dissolve && layer.style && !layer.isGroup && stackTop == i &&
                                    layer.blendRanges.empty() && !layer.restrictedChannels;
        const float fill = float(layer.fill);
        const bool useBytes = t_levels == 255 && stackTop == i && !keepCoverage && byteComposition(layer);
        if (useBytes) byteBackdrop.assign(dst.pixels, dst.pixels + count);
        // Blend Interior Effects as Group: the effects join the paint, and Fill fades them with it.
        const bool asGroup = hasInterior && layer.interiorAsGroup;
        const bool onBackdrop = fill < 1.f && interiorBlends && !asGroup;
        // Opacity fades the finished layer, its exterior effects with it. A weighted mode needs
        // the same: only Fill weights it.
        const bool fades = opacity < 1.f && (hasExterior || onBackdrop || weightsColour(layer.blend)) && (layer.blend != Blend::Dissolve || styledDissolve);
        // Off by default: the layer blends with its backdrop first, its interior effects over that.
        const bool blendsFirst = hasInterior && !layer.interiorAsGroup && layer.blend != Blend::Normal && layer.blend != Blend::Dissolve;
        if (layer.restrictedChannels) knocked.assign(dst.pixels, dst.pixels + count);
        if (fades) backdrop.assign(dst.pixels, dst.pixels + count);
        // A styled Pass Through group blends its children with the backdrop. Below full
        // Fill, an unstyled group limits adjustments to its own content while child blend
        // modes still use the backdrop.
        bool confinesAdjustments = false;
        if (layer.isGroup && !layer.style && layer.fill < 1.0)
            for (const LayerPtr &child : layer.children) confinesAdjustments = confinesAdjustments || child->isAdjustment;
        const bool passStyled = layer.isGroup && layer.passThrough && !confinesAdjustments;
        const bool stepped = passStyled && steppable(layer.children);
        if (stepped) {
            behindGroup.assign(dst.pixels, dst.pixels + count);
            passed.assign(count, 0.f);
            stepChildren(layer.children, {dst.rect, passed.data()}, behindGroup.data());
            if (t_levels) roundToLevels({dst.rect, passed.data()}, t_levels);
        } else if (passStyled) {
            behindGroup.assign(dst.pixels, dst.pixels + count);
            passed.assign(dst.pixels, dst.pixels + count);
            Knockouts throughAll = knockouts;
            throughAll.passAll = true;
            // Keep inputs unrounded until the combined operation completes.
            const int levels = std::exchange(t_levels, 0);
            drawList(layer.children, {dst.rect, passed.data()}, throughAll);
            t_levels = levels;
        }
        // Blend If's underlying slider reads what was there before the layer's own effects.
        std::vector<float> beforeEffects;
        const bool cutShadow = hasExterior && (layer.blend == Blend::Multiply || layer.blend == Blend::Screen) && !layer.isGroup &&
            stackTop == i && layer.blendRanges.empty() && layer.style->effects.size() == 1 &&
            layer.style->effects.front().shadowCutByShape;
        if ((hasExterior && !layer.blendRanges.empty()) || cutShadow)
            beforeEffects.assign(dst.pixels, dst.pixels + count);
        // Normal paint composes independently of its backdrop. Finish the interior first
        // when an outside stroke needs to know how much of each edge pixel it still owns.
        const bool strokeUnderPaint = outsidePaintStroke && (layer.effectShape || (hasInterior && fill < 1.f)) && layer.blend == Blend::Normal &&
                                      !layer.isGroup && !asGroup && !onBackdrop && stackTop == i;
        // Interior Stroke takes its blend colour from beneath the layer. Keep the
        // original backdrop if an exterior effect will paint over it first.
        std::vector<float> strokeBackground;
        const float *strokeBackdrop = nullptr;
        if (hasBackdropStroke) {
            if (hasExterior && !strokeUnderPaint) {
                if (fades) strokeBackdrop = backdrop.data();
                else if (!beforeEffects.empty()) strokeBackdrop = beforeEffects.data();
                else {
                    strokeBackground.assign(dst.pixels, dst.pixels + count);
                    strokeBackdrop = strokeBackground.data();
                }
            } else {
                strokeBackdrop = dst.pixels;
            }
        }
        if (hasExterior && !strokeUnderPaint) uniteEffects(layer, dst, true, nullptr, nullptr, styledDissolve);
        // Type in its text gamma fades by opacity in that same light, effects and all.
        const bool textFade = fades && layer.textGamma && t_levels && t_encoding && layer.blend == Blend::Normal &&
                              !blendsFirst && !onBackdrop && !(stackTop != i && !layer.blendClipped);
        if (onBackdrop) {
            under.assign(dst.pixels, dst.pixels + count);
            uniteEffects(layer, {dst.rect, under.data()}, false, nullptr, nullptr, styledDissolve);
        }
        const bool gradientDissolve = styledDissolve && dissolveGradient(layer);
        if (styledDissolve) dissolveSource(layer, own, false, gradientDissolve, false);
        else renderSource(layer, own, false);
        if (useBytes) {
            byteSource = source;
            // The byte stages round density and each mask product, applying pixel coverage
            // before vector coverage. Keep the continuous source above for groups and
            // Normal over translucent backdrops.
            if (!layer.isGroup && !layer.style && (layer.mask || layer.secondMask)) {
                layer.pixels.read({dst.rect.x - layer.x, dst.rect.y - layer.y, dst.rect.w, dst.rect.h}, byteSource.data());
                std::vector<float> row;
                for (bool vector : {false, true}) for (const auto &mask : {layer.mask, layer.secondMask})
                    if (mask && mask->fromVector == vector) applyMask(*mask, {dst.rect, byteSource.data()}, row, true);
            }
        }
        if (stepped) {
            // The stepped colour and coverage (a Fill-weighted child covers less than its pixels),
            // through the group's own masks.
            std::vector<float> row;
            const Area steppedArea{dst.rect, passed.data()};
            if (layer.mask) applyMask(*layer.mask, steppedArea, row);
            if (layer.secondMask) applyMask(*layer.secondMask, steppedArea, row);
            std::copy(passed.begin(), passed.end(), source.begin());
        } else if (passStyled) {
            for (std::size_t p = 0; p < count; p += 4) {
                const float a = source[p + 3];
                if (a <= 1e-6f) continue;
                const float kept = behindGroup[p + 3] * (1.f - a);
                for (int c = 0; c < 3; ++c) {
                    const float blended = std::clamp((passed[p + c] * passed[p + 3] - behindGroup[p + c] * kept) / a, 0.f, 1.f);
                    source[p + c] = (blended + source[p + c] * (1.f - a)) / (2.f - a);
                }
            }
        }
        // A weighted mode takes Fill inside its equation instead of as coverage.
        const bool fillWeighs = weightsColour(layer.blend) && !blendsFirst && !onBackdrop && !asGroup && fill < 1.f;
        // Styled Dissolve resolves paint coverage, Fill and final opacity independently.
        const bool dissolves = layer.blend == Blend::Dissolve && !blendsFirst;
        const float paint = onBackdrop || asGroup || fillWeighs || dissolves ? 1.f : fill;
        const bool clips = stackTop != i;
        std::vector<float> protectedStroke;
        bool restoreInteriorStroke = false;
        if (hasInterior || clips || paint < 1.f) {
            shape.resize(count / 4);
            for (std::size_t p = 0; p < count; p += 4) shape[p / 4] = source[p + 3];
            // Clipped layers paint inside the shape whatever its Fill: work per unit of shape.
            for (std::size_t p = 0; p < count; p += 4) source[p + 3] = paint;
            if (layer.blendClipped || !clips) {
                const bool protectInterior = hasInterior && layer.blend == Blend::Normal && !layer.isGroup && fill == 1.f;
                const bool protects = (clips || protectInterior) && paint == 1.f && clippingStroke(layer, own, protectedStroke);
                restoreInteriorStroke = protects && protectInterior;
                if (protects) separateStroke(own, shape, protectedStroke);
                drawClipped(list, i, stackTop, own, clip, nullptr);
                if (protects && !restoreInteriorStroke) for (std::size_t p = 0; p < count; p += 4)
                    unitePixel(source.data() + p, protectedStroke.data() + p, protectedStroke[p + 3], Blend::Normal);
            }
            for (std::size_t p = 0; p < count; p += 4) source[p + 3] *= shape[p / 4];
        }
        if (blendsFirst) {
            for (std::size_t p = 0; p < count; p += 4) {
                const float ab = dst.pixels[p + 3];
                if (ab <= 0.f || source[p + 3] <= 0.f) continue;
                float mixed[3];
                blendColour(layer.blend, &dst.pixels[p], &source[p], mixed, t_levels != 32768);
                for (int c = 0; c < 3; ++c) source[p + c] = (1.f - ab) * source[p + c] + ab * mixed[c];
            }
        }
        // Clipped layers blending on their own still go under the base's interior effects.
        const bool effectsOverClips = clips && !layer.blendClipped && hasInterior && !asGroup;
        if (styledDissolve && !asGroup && !gradientDissolve)
            for (std::size_t p = 3; p < count; p += 4) {
                const std::size_t j = p / 4;
                if (!dissolveFills(dst.rect.x + int(j % dst.rect.w), dst.rect.y + int(j / dst.rect.w), fill)) source[p] = 0.f;
            }
        if (hasInterior && !effectsOverClips) {
            const bool roundPaint = t_levels == 255 && layer.blend == Blend::Normal && !layer.isGroup;
            std::vector<uint8_t> roundingFlags;
            paintInteriorEffects(layer, own, shape, styledDissolve, restoreInteriorStroke ? &protectedStroke : nullptr,
                                 strokeBackdrop, roundPaint ? &roundingFlags : nullptr);
            if (roundPaint) roundToLevels(own, t_levels, false, roundingFlags.empty() ? nullptr : roundingFlags.data());
        }
        if (strokeUnderPaint) uniteEffects(layer, dst, true, shape.data(), source.data());
        if (asGroup && fill < 1.f && !gradientDissolve)
            for (std::size_t p = 3; p < count; p += 4) {
                const std::size_t j = p / 4;
                source[p] *= styledDissolve ? float(dissolveFills(dst.rect.x + int(j % dst.rect.w), dst.rect.y + int(j / dst.rect.w), fill)) : fill;
            }
        // With effects outside the shape: This Layer fades the paint's
        // colour toward the original backdrop and keeps its coverage, so the shadow stays cut out;
        // Underlying Layer fades the finished styled result, before opacity.
        std::vector<float> ownCover, underCover;
        if (!layer.blendRanges.empty() && !beforeEffects.empty()) {
            blendIfCoverages(layer.blendRanges, source.data(), beforeEffects.data(), count / 4, ownCover, underCover);
            for (std::size_t p = 0; p < count; p += 4) {
                const float t = ownCover[p / 4], back = beforeEffects[p + 3];
                for (int c = 0; c < 3; ++c) source[p + c] = beforeEffects[p + c] + (source[p + c] - beforeEffects[p + c]) * (back > 0.f ? t : 1.f);
                source[p + 3] *= back + (1.f - back) * t;
            }
        } else if (!layer.blendRanges.empty()) {
            applyBlendIf(layer.blendRanges, source.data(), dst.pixels, count / 4);
        }
        // Clipped layers blending on their own (Blend Clipped Layers as Group off) go over
        // the base drawn at full strength, and the base's coverage and opacity then fade
        // the lot into the backdrop.
        const bool clipsAlone = clips && !layer.blendClipped && !dissolves;
        if (clipsAlone) {
            beforeBase.assign(dst.pixels, dst.pixels + count);
            for (std::size_t p = 0; p < count; p += 4) {
                const float s = shape[p / 4];
                source[p + 3] = s > 0.f ? std::min(source[p + 3] / s, 1.f) : 0.f;
                shape[p / 4] = s * (fades ? 1.f : opacity);
            }
        }
        if (dissolves && clips && !layer.style && layer.blendClipped) {
            clip.resize(count);
            dissolveSource(layer, {dst.rect, clip.data()}, true);
            for (std::size_t p = 3; p < count; p += 4) source[p] = clip[p];
            compositeOnto(dst, source.data(), Blend::Normal, 1.f);
        } else if (cutShadow) blendOverCutShadow(dst, source.data(), beforeEffects.data(), layer.blend);
        else if (dissolves && !onBackdrop && !asGroup) compositeOnto(dst, source.data(), Blend::Dissolve, (fades ? 1.f : opacity) * (styledDissolve ? 1.f : fill));
        else if (layer.textGamma && t_levels && t_encoding && layer.blend == Blend::Normal && !blendsFirst) compositeText(dst, source.data(), fades || clipsAlone ? 1.f : opacity);
        else compositeOnto(dst, source.data(), blendsFirst ? Blend::Normal : layer.blend, fades || clipsAlone ? 1.f : opacity, fillWeighs ? fill : 1.f);
        if (clipsAlone) {
            drawClipped(list, i, stackTop, dst, clip, nullptr);
            mixTowards(dst, beforeBase.data(), 0.f, shape.data());
        } else if (clips && !layer.blendClipped) drawClipped(list, i, stackTop, dst, clip, &shape);
        if (effectsOverClips) uniteEffects(layer, dst, false);
        if (onBackdrop) mixTowards(dst, under.data(), fill);
        if (!underCover.empty()) mixTowards(dst, beforeEffects.data(), 0.f, underCover.data());
        if (textFade) fadeText(dst, backdrop.data(), opacity);
        else if (fades && styledDissolve) {
            for (std::size_t j = 0; j < count / 4; ++j)
                if (!dissolveShows(dst.rect.x + int(j % dst.rect.w), dst.rect.y + int(j / dst.rect.w), opacity))
                    std::copy_n(backdrop.data() + j * 4, 4, dst.pixels + j * 4);
        } else if (fades) mixTowards(dst, backdrop.data(), opacity);
        if (useBytes) composeBytes(layer, dst, byteSource.data(), byteBackdrop.data());
        restoreRestricted(dst, knocked, layer.restrictedChannels);
        if (layer.isBackground && !knockouts.background) {
            background.assign(dst.pixels, dst.pixels + count);
            knockouts.background = background.data();
        }
    }
    if (t_levels) roundToLevels(dst, t_levels, keepCoverage);
}

static void drawList(const std::vector<LayerPtr> &list, const Area &dst, Knockouts knockouts, bool keepCoverage) {
    if (std::none_of(list.begin(), list.end(), [](const LayerPtr &l) { return l->visible && l->frameStroke; })) {
        drawListContent(list, dst, knockouts, keepCoverage);
        return;
    }
    // The frame stroke is a separate pass just above the group. It follows the
    // group's visibility and blend mode, while its own opacity is always full.
    std::vector<LayerPtr> expanded;
    for (const LayerPtr &layer : list) {
        if (layer->visible && layer->frameStroke) {
            if (layer->frameStroke->blend == layer->blend) expanded.push_back(layer->frameStroke);
            else {
                auto stroke = std::make_shared<Layer>(*layer->frameStroke);
                stroke->blend = layer->blend;
                expanded.push_back(std::move(stroke));
            }
        }
        expanded.push_back(layer);
    }
    drawListContent(expanded, dst, knockouts, keepCoverage);
}

void renderChildren(const Layer &group, const Rect &rect, float *rgba) {
    std::fill(rgba, rgba + std::size_t(rect.w) * rect.h * 4, 0.f);
    drawList(group.children, {rect, rgba}, {});
}

std::vector<float> groupStyleShape(const Layer &group, const Rect &rect) {
    std::vector<float> shape(std::size_t(rect.w) * rect.h);
    const bool stepped = group.passThrough && steppable(group.children);
    std::vector<float> rgba, backdrop;
    for (int y = 0; y < rect.h; y += kTileSize) {
        const Rect band{rect.x, rect.y + y, rect.w, std::min(kTileSize, rect.h - y)};
        const std::size_t pixels = std::size_t(band.w) * band.h;
        rgba.assign(pixels * 4, 0.f);
        if (stepped) {
            // The reference editor uses the stepped coverage for the group's effects as well
            // as its paint. Special blend modes contribute their child Fill here.
            backdrop.resize(pixels * 4);
            stepChildren(group.children, {band, rgba.data()}, backdrop.data());
        } else {
            drawList(group.children, {band, rgba.data()}, {});
        }
        for (std::size_t p = 0; p < pixels; ++p) shape[std::size_t(y) * rect.w + p] = rgba[p * 4 + 3];
    }
    return shape;
}

// The pixel mask a layer shows alone, if one does: the first non-vector mask of a layer so flagged.
static const LayerMask *shownMask(const std::vector<LayerPtr> &list) {
    for (const LayerPtr &layer : list) {
        if (layer->maskShown)
            for (const MaskPtr &mask : {layer->mask, layer->secondMask})
                if (mask && !mask->fromVector && !mask->derived) return mask.get();
        if (const LayerMask *inside = shownMask(layer->children)) return inside;
    }
    return nullptr;
}

// An unchanged bottom stack may supply the starting pixels for an ordinary float stack.
// DocumentProjection validates its layer identities, encoding and bounds before calling.
static void composeRegion(const DocumentState &state, const Rect &rect, Surface &target, const Surface *backdrop,
                          std::size_t lowerCount, int originX, int originY, bool exporting) {
    const Rect area = rect.intersected({0, 0, target.width(), target.height()});
    if (area.empty()) return;
    // Viewing a mask alone: its values as an opaque grey over the whole canvas.
    if (const LayerMask *mask = exporting ? nullptr : shownMask(state.layers)) {
        std::vector<float> row(std::size_t(area.w) * 4);
        const Rect bounds{mask->x, mask->y, mask->pixels.width(), mask->pixels.height()};
        for (int y = area.y; y < area.y + area.h; ++y) {
            std::vector<float> samples(std::size_t(area.w) * 4, 0.f);
            mask->pixels.read({area.x - bounds.x, y - bounds.y, area.w, 1}, samples.data());
            for (int x = 0; x < area.w; ++x) {
                const bool inside = x + area.x >= bounds.x && x + area.x < bounds.x + bounds.w && y >= bounds.y && y < bounds.y + bounds.h;
                const float v = inside ? samples[std::size_t(x) * 4] : mask->outside;
                row[std::size_t(x) * 4] = row[std::size_t(x) * 4 + 1] = row[std::size_t(x) * 4 + 2] = v;
                row[std::size_t(x) * 4 + 3] = 1.f;
            }
            target.write({area.x, y, area.w, 1}, row.data());
        }
        return;
    }
    const auto top = std::find_if(state.layers.begin(), state.layers.end(), [](const LayerPtr &l) { return l->visible; });
    if (!backdrop && top == state.layers.end()) {
        target.fill(area, {});
        return;
    }
    struct Job { int column, row; };
    std::vector<Job> jobs;
    for (int row = area.y / kTileSize; row <= (area.y + area.h - 1) / kTileSize; ++row)
        for (int column = area.x / kTileSize; column <= (area.x + area.w - 1) / kTileSize; ++column)
            jobs.push_back({column, row});
    // A tile's copy on write touches only its own slot once the grid exists,
    // so workers may unshare different tiles at the same time.
    // Mask coverage over the final linear paint or finished group remains a
    // float in the working image. The 8-bit merged PSD quantizes it on write.
    const bool keepCoverage = state.compositeLevels == 255 && top != state.layers.end() && ((*top)->mask || (*top)->secondMask) &&
                              ((*top)->isGroup || state.encoding->linearLight());
    const bool singlePaint = state.layers.size() == 1 && top != state.layers.end() &&
                           !(*top)->isGroup && !(*top)->isAdjustment && !(*top)->style && !(*top)->text &&
                           !((*top)->smart && (*top)->smart->filters) &&
                           !(*top)->mask && !(*top)->secondMask && !(*top)->clipped && (*top)->blendRanges.empty() &&
                           (*top)->blend == Blend::Normal && (*top)->fill == 1;
    // A single full-opacity Normal layer retains all 65536 stored samples,
    // including the alpha of a placed image.
    const bool unblended = state.compositeLevels == 32768 && singlePaint && (*top)->opacity == 1;
    const Surface *overClear = nullptr;
    if (!originX && !originY && singlePaint && (unblended || !state.compositeLevels) && !backdrop) {
        const Layer &layer = **top;
        if (!layer.frameStroke && !layer.knockout && !layer.restrictedChannels &&
            layer.bounds() == Rect{0, 0, target.width(), target.height()})
            overClear = &layer.pixels;
    }
    std::vector<LayerPtr> upper;
    if (backdrop) upper.assign(state.layers.begin(), state.layers.end() - lowerCount);
    const auto &layers = backdrop ? upper : state.layers;
    std::atomic<std::size_t> next{0};
    auto worker = [&] {
        struct Levels { int before = t_levels; Levels(int l) { t_levels = l; } ~Levels() { t_levels = before; } } levels(unblended ? 0 : state.compositeLevels);
        struct Encoding { const ColourEncoding *before = t_encoding; Encoding(const ColourEncoding *e) { t_encoding = e; } ~Encoding() { t_encoding = before; } } encoding(state.encoding.get());
        std::vector<float> pixels;
        for (std::size_t i; (i = next.fetch_add(1)) < jobs.size();) {
            const auto [column, row] = jobs[i];
            const Rect tile = target.tileRect(column, row);
            const Rect piece = tile.intersected(area);
            if (overClear && (*top)->opacity == 1 && piece == tile && target.shareTileOverClear(*overClear, column, row)) continue;
            // Read the lone float layer once. Its only blend is Normal over clear.
            if (overClear && (*top)->opacity > 0 && (*top)->opacity < 1) {
                pixels.resize(std::size_t(piece.w) * piece.h * 4);
                overClear->read(piece, pixels.data());
                const float opacity = float((*top)->opacity);
                for (std::size_t pos = 0; pos < pixels.size(); pos += 4) {
                    float *pixel = pixels.data() + pos;
                    Colour result{};
                    unitePixel<true>(result.data(), pixel, pixel[3] * opacity, Blend::Normal);
                    std::copy(result.begin(), result.end(), pixel);
                }
                target.writeUnshared(piece, pixels.data());
                continue;
            }
            // A complete physical row (or any single scanline) has the packed
            // stride drawList requires. The pin also detaches shared history.
            if (backdrop && (piece.w == kTileSize || piece.h == 1)) {
                auto pin = target.writableTile(column, row);
                float *out = pin.samples() + (std::size_t(piece.y - tile.y) * kTileSize + (piece.x - tile.x)) * 4;
                backdrop->read(piece, out);
                drawList(layers, {piece, out}, {}, keepCoverage);
                continue;
            }
            if (backdrop) {
                pixels.resize(std::size_t(piece.w) * piece.h * 4);
                backdrop->read(piece, pixels.data());
            } else pixels.assign(std::size_t(piece.w) * piece.h * 4, 0.f);
            const Rect input{piece.x + originX, piece.y + originY, piece.w, piece.h};
            drawList(layers, {input, pixels.data()}, {}, keepCoverage);
            target.writeUnshared(piece, pixels.data());
        }
    };
    const unsigned count = std::min<std::size_t>(std::max(1u, std::thread::hardware_concurrency()), jobs.size());
    oma::runWorkers(count, worker);
}

void compositeWithBackdrop(const DocumentState &state, const Rect &rect, Surface &target, const Surface *backdrop, std::size_t lowerCount) {
    composeRegion(state, rect, target, backdrop, lowerCount, 0, 0, false);
}

void compositeRegion(const DocumentState &state, int x, int y, Surface &target) {
    composeRegion(state, {0, 0, target.width(), target.height()}, target, nullptr, 0, x, y, true);
}

void compositeInto(const DocumentState &state, const Rect &rect, Surface &target) {
    compositeWithBackdrop(state, rect, target, nullptr, 0);
}

bool SmartPlacement::perspective() const {
    // Affine: the fourth corner is where the other three put it.
    const double x = nonAffine[2] + nonAffine[6] - nonAffine[0], y = nonAffine[3] + nonAffine[7] - nonAffine[1];
    return std::fabs(x - nonAffine[4]) > 1e-6 || std::fabs(y - nonAffine[5]) > 1e-6;
}

}  // namespace oma::core
