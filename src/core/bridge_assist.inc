// The external process never holds an engine handle. Snapshot the visible
// document and only publish its result if the same revision is still current.
#include "assist.h"

#if BRIDGE_HERE
namespace oma::core::assist {
namespace {
bool available(Document *d) {
    return d && !oma_progress_active() && !strokeActive() && !transformActive() && !sessionLive() &&
           oma_text_edit_current() < 0 && !oma_ts_edit_pending() && !d->state().quickMask;
}
uint8_t sampleByte(float v) {
    return std::isfinite(v) ? uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)) : 0;
}
} // namespace
bool capture(Task task, Input &input, std::string &error) try {
    auto *d = doc();
    if (!available(d)) {
        error = "Open an image, finish live edits and leave Quick Mask first.";
        return false;
    }
    auto &s = d->state();
    int w = s.width, h = s.height;
    if (w < 1 || h < 1 || w > 32768 || h > 32768 || std::size_t(w) * h > 32000000) {
        error = "Use a document up to 32 megapixels and 32,768 pixels per side.";
        return false;
    }
    input = {};
    input.task = task;
    input.document = d->id();
    input.revision = d->changes();
    input.width = w;
    input.height = h;
    if (!input.selects() && std::any_of(s.layers.begin(), s.layers.end(), [](auto &l) { return bool(l->artboard); })) {
        error = "Create a regular document for generation or editing.";
        return false;
    }
    input.rgba.resize(std::size_t(w) * h * 4);
    if (task == Task::Edit || (input.selects() && s.selection)) input.mask.resize(std::size_t(w) * h, 255);
    const auto &frame = d->composite();
    const auto srgb = ColourEncoding::srgb();
    std::vector<float> row(w * 4);
    for (int y = 0; y < h; ++y) {
        Rect line{0, y, w, 1};
        frame.read(line, row.data());
        s.encoding->toLinear(row.data(), w);
        srgb->fromLinear(row.data(), w);
        auto *target = input.rgba.data() + std::size_t(w) * 4 * y;
        for (int x = 0; x < w; ++x) {
            for (int c = 0; c < 4; ++c)
                target[4 * x + c] = sampleByte(row[4 * x + c]);
            if (!target[4 * x + 3]) std::fill_n(target + 4 * x, 3, 0);
        }
        if (!input.mask.empty() && s.selection) {
            const auto lineMask = readSelection(s.selection, line);
            std::transform(lineMask.values.begin(), lineMask.values.end(), input.mask.data() + std::size_t(y) * w,
                           sampleByte);
        }
    }
    return true;
} catch (const std::bad_alloc &) {
    error = "Not enough memory for the preview.";
    return false;
}

bool apply(const Input &input, const uint8_t *pixels, int stride, std::string &error, bool keepSelection,
           const uint8_t *clearPixels) try {
    auto *d = doc();
    if (!pixels || !input.validSize() || stride < input.resultWidth() * (input.selects() ? 1 : 4)) {
        error = "Invalid preview dimensions.";
        return false;
    }
    const int w = input.resultWidth(), h = input.resultHeight();
    std::unique_ptr<Document> fresh;
    auto &e = engine();
    if (input.newDocument) {
        if (!e.started || oma_progress_active() || (d && !available(d))) {
            error = "Finish the current edit before creating a document.";
            return false;
        }
        fresh = std::make_unique<Document>(e.nextDocumentId++, w, h, 72.);
        fresh->limitHistory(e.historyStates);
        d = fresh.get();
    } else if (!available(d) || d->id() != input.document || d->changes() != input.revision ||
               d->state().width != input.width || d->state().height != input.height) {
        error = "The document changed. Make another preview.";
        return false;
    }
    if (input.selects()) {
        Coverage coverage({0, 0, w, h});
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                coverage.ref(x, y) = pixels[std::size_t(y) * stride + x] / 255.f;
        // The captured 8-bit mask is only for display. Preserve the document's
        // original floating-point edge coverage when extending a selection.
        auto result = keepSelection ? combine(d->state().selection, w, h, coverage, SelectOp::Add)
                                    : makeSelection(w, h, coverage);
        if (!result) {
            error = "No matching pixels found.";
            return false;
        }
        const char *name = input.task == Task::Subject  ? "Select Subject"
                           : input.task == Task::People ? "Select People"
                           : input.task == Task::Animal ? "Select Animal"
                           : input.task == Task::Object ? "Select Object"
                                                        : "Select Sky";
        std::shared_ptr<ObjectClear> objectClear;
        if (clearPixels) {
            // Keep just the bounds of the added coverage. Delete combines
            // this with the original high precision selection on demand.
            Rect bounds{};
            for (int y = 0; y < h; ++y) {
                const auto *mask = pixels + std::size_t(y) * stride;
                const auto *erase = clearPixels + std::size_t(y) * stride;
                int left = 0, right = w - 1;
                while (left < w && erase[left] <= mask[left]) ++left;
                if (left == w) continue;
                while (right > left && erase[right] <= mask[right]) --right;
                bounds = bounds.united({left, y, right - left + 1, 1});
            }
            if (!bounds.empty()) {
                objectClear = std::make_shared<ObjectClear>();
                objectClear->selection = result;
                objectClear->bounds = bounds;
                objectClear->pixels.resize(std::size_t(bounds.w) * bounds.h);
                for (int y = 0; y < bounds.h; ++y)
                    std::copy_n(clearPixels + std::size_t(y + bounds.y) * stride + bounds.x, bounds.w,
                                objectClear->pixels.data() + std::size_t(y) * bounds.w);
            }
        }
        return selectionStep(name, std::move(result), std::move(objectClear)) == 0;
    }
    auto next = d->state();
    const bool extend = input.task == Task::Extend;
    if (extend && (!geometryFree() || !resizeCanvas(next, w, h, input.left, input.top, -1))) {
        error = "Could not extend all layers. The original canvas is unchanged.";
        return false;
    }
    auto layer = std::make_shared<Layer>();
    layer->id = e.nextItemId++;
    layer->name = extend ? "AI Extend" : input.task == Task::Edit ? "Generated Edit" : "Generated Image";
    layer->pixels = Surface(w, h);
    const auto srgb = ColourEncoding::srgb();
    std::vector<float> row(w * 4);
    for (int y = 0; y < h; ++y) {
        auto *p = pixels + std::size_t(y) * stride;
        for (int i = 0; i < 4 * w; ++i)
            row[i] = p[i] / 255.f;
        srgb->toLinear(row.data(), w);
        next.encoding->fromLinear(row.data(), w);
        // Never cover existing pixels, even if the model repainted its
        // reference or supplied an opaque image. The centre stays sparse.
        if (extend && y >= input.top && y < h - input.bottom) {
            if (input.left) layer->pixels.write({0, y, input.left, 1}, row.data());
            if (input.right) layer->pixels.write({w - input.right, y, input.right, 1}, row.data() + 4 * (w - input.right));
        } else {
            layer->pixels.write({0, y, w, 1}, row.data());
        }
    }
    next.layers.insert(next.layers.begin(), layer);
    next.selected = {layer->id};
    if (fresh) {
        fresh->replaceQuietly(std::move(next));
        fresh->markNeverSaved();
        fresh->path = "Untitled " + std::to_string(e.nextUntitled++);
        e.documents.push_back(std::move(fresh));
        e.current = int(e.documents.size()) - 1;
    } else {
        d->commit(layer->name, std::move(next));
    }
    d->invalidateAll();
    notifyWhole();
    if ((input.newDocument || extend) && e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
    return true;
} catch (const std::bad_alloc &) {
    error = "Not enough memory to apply the result.";
    return false;
}
} // namespace oma::core::assist

#include "bridge_upscale.inc"
#endif
