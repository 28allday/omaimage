// The local upscaler takes a snapshot of the visible composite. Only this
// document-thread adapter sees document state, file names or colour profiles.
#include "upscale.h"

namespace oma::core::upscale {
bool current(const Source &source, std::string &error) {
    auto *d = doc();
    if (assist::available(d) && d->id() == source.document && d->changes() == source.revision &&
        d->state().width == source.width && d->state().height == source.height)
        return true;
    error = "The image changed. Close AI Upscale and open it again.";
    return false;
}

namespace {
bool directLayer(const DocumentState &s) {
    if (s.layers.size() != 1) return false;
    const auto &l = *s.layers.front();
    return l.x == 0 && l.y == 0 && l.pixels.width() == s.width && l.pixels.height() == s.height && l.visible &&
           l.opacity == 1 && l.fill == 1 && l.blend == Blend::Normal && !l.isGroup && !l.mask && !l.secondMask && !l.text &&
           !l.smart && !l.isAdjustment && !l.gradientPixels && !l.style && !l.effects && !l.alphaIsShape && !l.clipped &&
           !l.restrictedChannels && l.blendRanges.empty() && !l.knockout && !l.frameStroke;
}
} // namespace

bool capture(Source &source, std::string &error) try {
    auto *d = doc();
    if (!assist::available(d)) {
        error = "Open an image, finish live edits and leave Quick Mask first.";
        return false;
    }
    const auto &s = d->state();
    Source snapshot;
    snapshot.width = s.width;
    snapshot.height = s.height;
    if (!snapshot.supports(2)) {
        error = "Use an image up to 32 megapixels and 32,768 pixels per side for 2× enlargement.";
        return false;
    }
    snapshot.document = d->id();
    snapshot.revision = d->changes();
    if (geometryNeedsUndrawable(s)) {
        error = "This Smart Object has filters that cannot be resized.";
        return false;
    }
    snapshot.direct = directLayer(s);
    const auto &frame = d->composite();
    auto &pixels = snapshot.pixels;
    pixels.resize(size_t(s.width) * s.height * 4);
    const auto srgb = ColourEncoding::srgb();
    for (int y = 0; y < s.height; ++y) {
        auto *row = pixels.data() + size_t(y) * s.width * 4;
        frame.read({0, y, s.width, 1}, row);
        s.encoding->toLinear(row, s.width);
        srgb->fromLinear(row, s.width);
        for (int i = 0; i < 4 * s.width; ++i) {
            if (!std::isfinite(row[i])) row[i] = 0;
            if (i % 4 == 3 && row[i] < 1.f) snapshot.transparent = true;
        }
    }
    source = std::move(snapshot);
    return true;
} catch (const std::bad_alloc &) {
    error = "Not enough memory to prepare AI Upscale.";
    return false;
}

bool append(const Source &source, Result &r, int factor, int x, int y, int w, int h, std::vector<float> &rgba,
            std::string &error) try {
    if (!current(source, error)) return false;
    if (!source.supports(factor) || (r.layer && r.factor != factor) || x != r.x || y != r.y || w <= 0 || h <= 0 ||
        w > source.width * factor - x || h > source.height * factor - y || (x && h != r.rowHeight) ||
        rgba.size() != size_t(w) * h * 4 ||
        !std::all_of(rgba.begin(), rgba.end(), [](float f) { return std::isfinite(f); })) {
        error = "Invalid AI Upscale tile.";
        return false;
    }
    if (!r.layer) {
        r.layer = std::make_shared<Layer>();
        r.factor = factor;
        r.layer->pixels = Surface(source.width * factor, source.height * factor);
    }
    ColourEncoding::srgb()->toLinear(rgba.data(), w * h);
    doc()->state().encoding->fromLinear(rgba.data(), w * h);
    r.layer->pixels.write({x, y, w, h}, rgba.data());
    r.rowHeight = h;
    r.x += w;
    if (r.x == source.width * factor) {
        r.x = 0;
        r.y += h;
    }
    return true;
} catch (const std::bad_alloc &) {
    error = "Not enough memory for this size. Try a smaller image.";
    return false;
}

bool publish(const Source &source, Result &r, std::string &error) try {
    if (!current(source, error)) return false;
    if (!r.layer || !source.supports(r.factor) || r.x || r.y != source.height * r.factor) {
        error = "The enlarged image is incomplete.";
        return false;
    }
    auto &e = engine();
    auto *d = doc();
    const auto &s = d->state();
    const int w = source.width * r.factor, h = source.height * r.factor;
    DocumentState next;
    if (!scaledState(s, next, w, h, resize::Bicubic, 0, !source.direct)) {
        error = "Could not resize all layers. The image is unchanged.";
        return false;
    }
    if (source.direct) {
        // Keep the existing layer identity, name, background status and locks.
        auto copy = std::make_shared<Layer>(*s.layers.front());
        copy->pixels = r.layer->pixels;
        copy->fxRefX *= r.factor;
        copy->fxRefY *= r.factor;
        next.layers.front() = std::move(copy);
    } else {
        // A composite applied over live type, RAW or masked pixels must not
        // replace their editable data. Avoid compositing soft alpha twice.
        if (source.transparent && !next.layers.empty()) {
            auto group = std::make_shared<Layer>();
            group->id = e.nextItemId++;
            group->name = "Source layers";
            group->isGroup = group->passThrough = true;
            group->visible = false;
            group->children = std::move(next.layers);
            next.layers = {group};
        }
        r.layer->id = e.nextItemId++;
        r.layer->name = "AI Upscale " + std::to_string(r.factor) + "×";
        next.layers.insert(next.layers.begin(), r.layer);
        next.selected = {r.layer->id};
    }
    d->commit("AI Upscale", std::move(next));
    d->invalidateAll();
    r = {};
    notifyWhole();
    if (e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
    return true;
} catch (const std::bad_alloc &) {
    error = "Not enough memory to resize all layers.";
    return false;
}
} // namespace oma::core::upscale
