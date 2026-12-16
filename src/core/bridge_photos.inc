// Photographic composites are new layers. All source surfaces and their
// native PSD records remain in the document and can be shown again.
#include "photostack.h"

#if BRIDGE_HERE
extern "C" int oma_photo_stack(int mode) {
    Document *d = doc();
    if (!d || mode < 0 || mode > 3 || !geometryFree() || oma_progress_active()) return 1;
    const auto before = d->snapshot();
    const auto &ids = before->selected;
    auto fail = [](const std::string &why) {
        refuse(why);
        return 1;
    };
    if (ids.size() < 2 || ids.size() > 16) return fail("Select 2 to 16 photograph layers in the Layers panel.");
    const char *names[] = {"Auto-Align Layers", "Auto-Blend Layers", "Panorama", "Focus Stack"};
    const char *name = names[mode];
    std::vector<const Layer *> sources;
    std::vector<Rect> extents;
    std::size_t area = 0;
    int insertAt = -1;
    for (std::size_t i = 0; i < before->layers.size(); ++i) {
        const Layer &layer = *before->layers[i];
        if (std::find(ids.begin(), ids.end(), layer.id) == ids.end()) continue;
        if (insertAt < 0) insertAt = int(i);
        if (!layer.visible || layer.locks || layer.isGroup || layer.isAdjustment || layer.clipped ||
            (i && before->layers[i - 1]->clipped) || layer.derived || layer.blend != Blend::Normal ||
            isBackgroundLayer(*before, layer))
            return fail("Choose visible, unlocked photographs with Normal blend and no clipping groups.");
        const Rect r = layerExtent(layer);
        if (r.empty() || r.w > 100000 || r.h > 100000 || (area += std::size_t(r.w) * r.h) > 64000000)
            return fail("Choose non-empty photographs totalling at most 64 megapixels.");
        sources.push_back(&layer);
        extents.push_back(r);
    }
    if (sources.size() != ids.size()) return fail("Choose separate photographs at the top level of the document.");
    const unsigned token = oma_core_progress_begin(name, 1);
    struct End {
        unsigned t;
        ~End() { oma_core_progress_end(t); }
    } end{token};
    auto proceed = [&](double p) {
        oma_core_progress_step(p);
        return !oma_progress_cancelled() && doc() == d && d->snapshot() == before;
    };
    try {
        std::vector<photography::Photo> photos;
        for (std::size_t i = 0; i < sources.size(); ++i) {
            if (!proceed(.1 * i / sources.size())) return 2;
            const auto r = extents[i];
            photography::Photo photo{r.x, r.y, r.w, r.h, std::vector<float>(std::size_t(r.w) * r.h * 4)};
            if (oma_layer_render_linear(sources[i]->id, r.x, r.y, r.w, r.h, photo.pixels.data()))
                return fail("Could not read a selected photograph.");
            photos.push_back(std::move(photo));
        }
        photography::Result result;
        std::string error;
        if (!photography::compose(photos, photography::Mode(mode), result, error,
                            [&](int p, int count) { return proceed(.1 + .75 * p / count); }))
            return oma_progress_cancelled() || doc() != d || d->snapshot() != before ? 2 : fail(error);
        photos.clear();

        DocumentState next = *before;
        const int dx = std::max(0, -result.left), dy = std::max(0, -result.top);
        const int width = std::max(next.width, result.left + result.width) + dx;
        const int height = std::max(next.height, result.top + result.height) + dy;
        const bool grows = width != next.width || height != next.height;
        if (grows) {
            if (width > 100000 || height > 100000 || std::size_t(width) * height > 268435456)
                return fail("The assembled canvas would be too large.");
            if (std::any_of(next.layers.begin(), next.layers.end(), [](const LayerPtr &l) { return bool(l->artboard); }))
                return fail("Assemble photographs outside artboards so the canvas can expand.");
            if (!resizeCanvas(next, width, height, dx, dy, -1))
                return fail("Unable to expand this canvas for the photographs.");
        }
        for (int id : ids)
            editLayer(next, id, [](Layer &l) { l.visible = false; });
        next.selected.clear();
        for (std::size_t i = 0; i < result.layers.size(); ++i) {
            if (!proceed(.85 + .14 * i / result.layers.size())) return 2;
            auto &photo = result.layers[i];
            auto layer = std::make_shared<Layer>();
            layer->id = engine().nextItemId++;
            layer->name = mode == 0 ? sources[i]->name + " (Aligned)" : name;
            layer->x = photo.x + dx;
            layer->y = photo.y + dy;
            layer->pixels = Surface(photo.w, photo.h);
            next.encoding->fromLinear(photo.pixels.data(), std::size_t(photo.w) * photo.h);
            layer->pixels.write({0, 0, photo.w, photo.h}, photo.pixels.data());
            next.layers.insert(next.layers.begin() + insertAt++, layer);
            next.selected.push_back(layer->id);
        }
        if (!proceed(1)) return 2;
        d->commit(name, std::move(next));
        d->invalidateAll();
        notifyWhole();
        auto &e = engine();
        if (grows && e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
        return 0;
    } catch (const std::bad_alloc &) {
        return fail("There is not enough memory for these photographs.");
    }
}
#endif

#include "photowarp.h"
#if BRIDGE_HERE
namespace oma::core::photography {
bool editPhotograph(int document, int id, const Deformation &op, Photo *preview, std::string &error) {
    auto fail = [&](const std::string &reason) {
        error = reason;
        return false;
    };
    auto *d = doc();
    if (!d || d->id() != document || oma_layer_selected_id() != id || oma_layers_selected_count() != 1)
        return fail("Select the original photograph and try again.");
    if (oma_progress_active() || strokeActive() || transformActive() || sessionLive() || oma_text_edit_current() >= 0)
        return fail("Finish the current edit before transforming a photograph.");
    const auto before = d->snapshot();
    const auto *l = findLayer(*before, id);
    if (!l || !l->visible || l->isGroup || l->isAdjustment || l->clipped || l->derived || l->blend != Blend::Normal ||
        parentOf(*before, id) >= 0 || l->locks || isBackgroundLayer(*before, *l))
        return fail("Select one visible, unlocked photograph at the top level with Normal blend.");
    int index = 0;
    if (!ownerList(*before, id, &index) || (index > 0 && before->layers[index - 1]->clipped))
        return fail("Release the clipping mask before deforming this photograph.");
    const Rect r = layerExtent(*l);
    if (r.w < 2 || r.h < 2 || r.w > 30000 || r.h > 30000 || std::size_t(r.w) * r.h > 32000000)
        return fail("Choose a photograph with at least two rows and columns and at most 32 megapixels.");
    if (!preview &&
        (op.kind == Deformation::Original || (op.kind == Deformation::Scale && op.width == r.w && op.height == r.h) ||
         (op.kind != Deformation::Scale &&
          std::none_of(op.pins.begin(), op.pins.end(), [](const auto &p) { return p[0] != p[2] || p[1] != p[3]; }))))
        return fail("Move a pin or change the dimensions before applying.");
    const char *name = op.kind == Deformation::Puppet        ? "Puppet Warp"
                       : op.kind == Deformation::Perspective ? "Perspective Warp"
                                                             : "Content-Aware Scale";
    const unsigned token = preview ? 0 : oma_core_progress_begin(name, 1);
    struct End {
        unsigned token;
        ~End() {
            if (token) oma_core_progress_end(token);
        }
    } end{token};
    auto tick = [&](double fraction) {
        if (token) oma_core_progress_step(fraction);
        return (!token || !oma_progress_cancelled()) && doc() == d && d->snapshot() == before;
    };
    try {
        if (!tick(0)) return fail("Cancelled.");
        Photo source{r.x, r.y, r.w, r.h, std::vector<float>(std::size_t(r.w) * r.h * 4)};
        if (oma_layer_render_linear(id, r.x, r.y, r.w, r.h, source.pixels.data()))
            return fail("Could not read the chosen photograph.");
        if (preview) return deform(source, op, *preview, error, 800);
        Photo result;
        if (!deform(source, op, result, error, 0, [&](double x) { return tick(.05 + .85 * x); })) return false;
        source.pixels.clear();
        DocumentState next = *before;
        const int w = std::max(next.width, result.x + result.w), h = std::max(next.height, result.y + result.h);
        const bool grow = w != next.width || h != next.height;
        if (grow) {
            if (w > 100000 || h > 100000 || std::size_t(w) * h > 268435456 ||
                std::any_of(next.layers.begin(), next.layers.end(), [](const auto &item) { return bool(item->artboard); }) ||
                !resizeCanvas(next, w, h, 0, 0, -1))
                return fail("Unable to expand this canvas for the result.");
        }
        editLayer(next, id, [](Layer &sourceLayer) { sourceLayer.visible = false; });
        auto transformed = std::make_shared<Layer>();
        transformed->id = engine().nextItemId++;
        transformed->name = name;
        transformed->x = result.x;
        transformed->y = result.y;
        transformed->pixels = Surface(result.w, result.h);
        next.encoding->fromLinear(result.pixels.data(), std::size_t(result.w) * result.h);
        transformed->pixels.write({0, 0, result.w, result.h}, result.pixels.data());
        next.layers.insert(next.layers.begin() + index, transformed);
        next.selected = {transformed->id};
        if (!tick(1)) return fail("Cancelled.");
        d->commit(name, std::move(next));
        d->invalidateAll();
        notifyWhole();
        auto &e = engine();
        if (grow && e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
        return true;
    } catch (const std::bad_alloc &) {
        return fail("There is not enough memory to transform this photograph.");
    }
}
} // namespace oma::core::photography
#endif
