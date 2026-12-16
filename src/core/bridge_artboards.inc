// Artboards: a group whose record (Layer::artboard) gives its bounds and background. The group draws
// both from the record (rebuildArtboard), so they are not layers anyone can edit apart from it, and
// a save writes artb from it. Included by bridge_core.cpp.

namespace bridge {

inline const Layer *artboardLayer(int id) {
    const Layer *layer = layerById(id);
    return layer && layer->isGroup && layer->artboard ? layer : nullptr;
}

inline bool validBoard(int x, int y, int width, int height) {
    const long long limit = 300000;
    return width > 0 && height > 0 && width <= 32768 && height <= 32768 && uint64_t(width) * height <= 268435456 && std::llabs((long long) x) <= limit && std::llabs((long long) y) <= limit;
}

inline bool validBackground(int background, double red, double green, double blue) {
    if (background < 1 || background > 4) return false;
    for (double v : {red, green, blue})
        if (!std::isfinite(v) || v < 0 || v > 1) return false;
    return true;
}

// the reference editor’s document RGB controls truncate fractional channel codes on
// entry even in 16-bit documents.
// A background type switch alone preserves the stored colour.
inline double boardCode(double value) { return std::floor(value * 255.0) / 255.0; }

inline bool updateBoardCanvas(DocumentState &state, int id, bool first = false) {
    state.artboardLayoutEdited = true;
    if (first || !boards::settings(state).expand) return true;
    const int w = state.width, h = state.height;
    // A board placed within the canvas never causes a different, deliberately
    // off-canvas board to move into view.
    const Rect &r = findLayer(state, id)->artboard->rect;
    if (r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= h) return true;
    int dx, dy;
    if (!boards::fitCanvas(state, dx, dy)) return false;
    if (w != state.width || h != state.height || dx || dy)
        state.selection = shiftCanvas(state.selection, state.width, state.height, dx, dy);
    return true;
}

// Changes an artboard's record and draws its background and bounds again, as one undo step.
inline int editArtboard(int id, const char *undoName, const std::function<void(Artboard &)> &edit) {
    Document *d = doc();
    const Layer *layer = artboardLayer(id);
    if (!d || !layer) return 1;
    DocumentState next = d->state();
    editLayer(next, id, [&](Layer &group) {
        auto board = std::make_shared<Artboard>(*group.artboard);
        edit(*board);
        group.artboard = std::move(board);
        rebuildArtboard(group, [] { return engine().nextItemId++; });
    });
    if (!(layer->artboard->rect == findLayer(next, id)->artboard->rect)) {
        if (boards::settings(next).nest) boards::unnest(next, id);
        if (!updateBoardCanvas(next, id)) return 1;
    }
    d->commit(undoName, std::move(next));
    d->invalidateAll();
    notify();
    return 0;
}

}  // namespace

int oma_artboard_get(int id, OmaArtboardInfo *info);
#if BRIDGE_HERE
int oma_artboard_get(int id, OmaArtboardInfo *info) {
    const Layer *layer = artboardLayer(id);
    if (!layer || !info) return 1;
    const Artboard &board = *layer->artboard;
    *info = {board.rect.x, board.rect.y, board.rect.w, board.rect.h, board.background, board.red, board.green, board.blue};
    return 0;
}
#endif

// The artboard and everything on it move together.
int oma_artboard_move(int id, int x, int y);
#if BRIDGE_HERE
int oma_artboard_move(int id, int x, int y) {
    Document *d = doc();
    const Layer *layer = artboardLayer(id);
    if (!d || !layer || (layer->locks & (kLockPosition | kLockAll))) return 1;
    const Rect &r = layer->artboard->rect;
    // Large imported PSBs may exceed the authoring size limit. A move
    // reuses the existing surfaces without allocating a new board.
    if (std::abs(int64_t(x)) > 300000 || std::abs(int64_t(y)) > 300000) return 1;
    if (r.x == x && r.y == y) return 0;
    const int dx = x - r.x, dy = y - r.y;
    DocumentState next = d->state();
    editLayer(next, id, [&](Layer &group) {
        translateLayer(group, dx, dy);
        // A group has no raster origin. Its artboard rectangle owns the position.
        group.x = group.y = 0;
    });
    if (!redrawFilters(next, id) || !updateBoardCanvas(next, id)) return 1;
    d->commit("Move Artboard", std::move(next));
    d->invalidateAll();
    notify();
    return 0;
}
#endif

// New bounds; the contents stay where they are and the bounds clip them.
int oma_artboard_resize(int id, int x, int y, int width, int height);
#if BRIDGE_HERE
int oma_artboard_resize(int id, int x, int y, int width, int height) {
    const Layer *layer = artboardLayer(id);
    if (!layer || (layer->locks & (kLockPosition | kLockAll)) || !validBoard(x, y, width, height)) return 1;
    const Rect &r = layer->artboard->rect;
    if (r.x == x && r.y == y && r.w == width && r.h == height) return 0;
    return editArtboard(id, "Resize Artboard", [&](Artboard &board) { board.rect = {x, y, width, height}; });
}
#endif

int oma_artboard_set_background(int id, int background, double red, double green, double blue);
#if BRIDGE_HERE
int oma_artboard_set_background(int id, int background, double red, double green, double blue) {
    const Layer *layer = artboardLayer(id);
    if (!layer || !validBackground(background, red, green, blue)) return 1;
    const Artboard &now = *layer->artboard;
    // A colour only matters to a custom background; the others keep the colour they had.
    if (background != 4) red = now.red, green = now.green, blue = now.blue;
    else {
        if (red != now.red) red = boardCode(red);
        if (green != now.green) green = boardCode(green);
        if (blue != now.blue) blue = boardCode(blue);
    }
    if (now.background == background && now.red == red && now.green == green && now.blue == blue) return 0;
    return editArtboard(id, "Artboard Background", [&](Artboard &board) {
        board.background = background;
        board.red = red;
        board.green = green;
        board.blue = blue;
    });
}
#endif

namespace bridge {

// A clipping chain moves with its base. Never split one at the insertion
// point, turn another artboard into a child, or move a locked background.
inline int collectBoardContents(DocumentState &state, Layer &board, bool nest) {
    const auto &selected = state.selected;
    const Layer *background = backgroundOf(state);
    std::vector<LayerPtr> outside;
    int position = -1;
    for (std::size_t first = 0; first < state.layers.size();) {
        std::size_t base = first;
        while (base + 1 < state.layers.size() && state.layers[base]->clipped) ++base;
        bool movable = nest;
        for (std::size_t i = first; i <= base; ++i) {
            const auto &l = state.layers[i];
            if (l.get() == background || l->isBackground || l->artboard || (l->locks & (kLockAll | kLockPosition))) movable = false;
            if (position < 0 && std::find(selected.begin(), selected.end(), l->id) != selected.end())
                position = int(outside.size());
        }
        const Layer &layer = *state.layers[base];
        const Rect bounds = boards::extent(layer);
        const bool placeholder = state.layers.size() == 1 && !layer.isGroup && !layer.isAdjustment && bounds.empty();
        const bool overlap = !bounds.intersected(board.artboard->rect).empty();
        auto &dest = movable && (placeholder || overlap) ? board.children : outside;
        dest.insert(dest.end(), state.layers.begin() + first, state.layers.begin() + base + 1);
        first = base + 1;
    }
    state.layers = std::move(outside);
    return std::max(0, position);
}

}  // namespace bridge

// Group intersecting loose layers at the selection in one history step.
int oma_artboard_create(const char *name, const OmaArtboardInfo *info);
#if BRIDGE_HERE
int oma_artboard_create(const char *name, const OmaArtboardInfo *info) {
    Document *d = doc();
    if (!d || !info || !validBoard(info->x, info->y, info->width, info->height) ||
        !validBackground(info->background, info->red, info->green, info->blue))
        return -1;
    DocumentState next = d->state();
    const auto settings = boards::settings(next);
    const bool first = std::none_of(next.layers.begin(), next.layers.end(), [](const auto &l) { return bool(l->artboard); });
    auto group = std::make_shared<Layer>();
    group->id = engine().nextItemId++;
    group->isGroup = true;
    group->passThrough = false;
    std::string title = name ? name : "";
    if (title.empty()) {
        int count = 0;
        forEachLayer(next, [&](const Layer &l) { count += l.artboard ? 1 : 0; });
        title = "Artboard " + std::to_string(count + 1);
    }
    group->name = title;
    auto board = std::make_shared<Artboard>();
    board->rect = {info->x, info->y, info->width, info->height};
    board->background = info->background;
    board->red = boardCode(info->red);
    board->green = boardCode(info->green);
    board->blue = boardCode(info->blue);
    group->artboard = std::move(board);
    const int at = collectBoardContents(next, *group, settings.nest);
    rebuildArtboard(*group, [] { return engine().nextItemId++; });
    const int id = group->id;
    insertLayer(next, group, -1, at);
    if (!updateBoardCanvas(next, id, first)) return -1;
    next.selected = {id};
    d->commit("New Artboard", std::move(next));
    d->invalidateAll();
    notify();
    return id;
}
#endif

// A local state shares immutable layers with the editor. Comp recall replaces
// only this copy's records, so history, Last Document State and selection
// are unaffected even when a comp can no longer be recalled.
int oma_design_read_linear(int board, unsigned int comp, int width, int height, float *dest, char **error);
#if BRIDGE_HERE
int oma_design_read_linear(int board, unsigned int comp, int width, int height, float *dest, char **error) try {
    if (error) *error = nullptr;
    const Document *d = doc();
    if (!d || !dest || width < 1 || height < 1 || uint64_t(width) * height > 268435456)
        return compResult(false, "Invalid design export size.", error);
    DocumentState state = d->state();
    std::string why;
    if (comp && !applyComp(state, comp, false, &why)) return compResult(false, why, error);
    Rect bounds{0, 0, state.width, state.height};
    if (board) {
        const Layer *source = findLayer(state, board);
        if (!source || !source->artboard || !source->isGroup)
            return compResult(false, "The selected artboard no longer exists.", error);
        bounds = source->artboard->rect;
        auto isolated = std::make_shared<Layer>(*source);
        // Exporting a named board explicitly includes that board, even when
        // hidden on the canvas. Its children's visibility still applies.
        isolated->visible = true;
        state.layers = {isolated};
    }
    if (width != bounds.w || height != bounds.h)
        return compResult(false, "The design dimensions changed. Reopen Export As.", error);
    Surface image(width, height);
    compositeRegion(state, bounds.x, bounds.y, image);
    image.read({0, 0, width, height}, dest);
    state.encoding->toLinear(dest, std::size_t(width) * height);
    return 0;
} catch (const ScratchReadError &failure) {
    refuse(failure.what());
    return 1;
}
#endif
