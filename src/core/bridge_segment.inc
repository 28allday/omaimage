// Quick Selection and Object Selection (oma_sel_segment): GrabCut over the image as shown, at
// most 1024 pixels on its long side, seeded by brush strokes (with the canvas edges and the
// current selection as probable background and foreground) or by a box; the result, at full size,
// combines with the selection in one step. Refine Selection (oma_sel_refine): shift, feather and
// contrast on a copy, previewed without touching the image. Included after bridge_tools.inc.

namespace bridge {

inline int segmentProgress(double value, void *) {
    oma_core_progress_step(value);
    return oma_progress_cancelled();
}

// The selection refined on a copy: grown or contracted by shift, feathered, then its edge made harder.
inline SelectionPtr refinedSelection(const DocumentState &st, double feather, int shift, double contrast) {
    if (!st.selection || st.quickMask || !std::isfinite(feather) || feather < 0 || feather > 100 || shift < -100 || shift > 100 ||
        !std::isfinite(contrast) || contrast < 0 || contrast > 100)
        return nullptr;
    if (selectionBounds(st.selection).empty()) return nullptr;
    SelectionPtr s = st.selection;
    if (shift > 0) s = growSelection(s, st.width, st.height, shift);
    else if (shift < 0) s = shrinkSelection(s, st.width, st.height, -shift);
    if (feather > 0) s = featherSelection(s, st.width, st.height, feather);
    if (contrast > 0 && s) {
        Coverage c = readSelection(s, {0, 0, st.width, st.height});
        const double span = 1.0 - contrast / 100.0;
        for (float &v : c.values) v = span > 0 ? float(std::clamp((v - .5) / span + .5, 0.0, 1.0)) : (v >= .5f ? 1.f : 0.f);
        s = makeSelection(st.width, st.height, c);
    }
    return s;
}

}  // namespace

extern "C" {

int oma_sel_segment(const double *xy, int points, double diameter, int rectangular, int operation);
#if BRIDGE_HERE
int oma_sel_segment(const double *xy, int points, double diameter, int rectangular, int operation) {
    Document *d = doc();
    if (!d || d->state().quickMask || !xy || points < 1 || points > 100000 || !std::isfinite(diameter) || diameter < 1 || diameter > 1000 ||
        operation < 0 || operation > 3 || (rectangular && points != 2))
        return 1;
    for (int i = 0; i < points * 2; ++i)
        if (!std::isfinite(xy[i])) return 1;
    const DocumentState &st = d->state();
    const int iw = st.width, ih = st.height;
    const double scale = std::min(1.0, 1024.0 / std::max(iw, ih));
    const int w = int(std::floor(iw * scale)), h = int(std::floor(ih * scale));
    if (w < 2 || h < 2) return 1;
    const std::size_t count = std::size_t(w) * std::size_t(h);
    // The image as shown, in encoded sRGB bytes, sampled at the analysis size.
    std::vector<unsigned char> rgb(count * 3), labels(count), result(count);
    std::vector<float> alpha(count), previous(count, 0.f);
    {
        const Surface &composite = d->composite();
        std::vector<float> row(std::size_t(iw) * 4);
        const Coverage sel = st.selection ? readSelection(st.selection, {0, 0, iw, ih}) : Coverage{};
        for (int y = 0; y < h; ++y) {
            const int sy = std::min(ih - 1, int((y + .5) / scale));
            composite.read({0, sy, iw, 1}, row.data());
            st.encoding->toLinear(row.data(), std::size_t(iw));
            for (int x = 0; x < w; ++x) {
                const int sx = std::min(iw - 1, int((x + .5) / scale));
                const float *p = &row[std::size_t(sx) * 4];
                const std::size_t i = std::size_t(y) * std::size_t(w) + std::size_t(x);
                for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = (unsigned char)std::lround(std::clamp(srgbEncode(std::clamp(p[c], 0.f, 1.f)), 0.f, 1.f) * 255);
                alpha[i] = p[3];
                if (st.selection) previous[i] = sel.at(sx, sy);
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        labels[i] = rectangular ? 0 : previous[i] > .5f ? 3 : 2;
        if (alpha[i] <= 0) labels[i] = 0;
    }
    if (rectangular) {
        const int x0 = int(std::floor(std::clamp(std::min(xy[0], xy[2]) * scale, 0.0, double(w))));
        const int y0 = int(std::floor(std::clamp(std::min(xy[1], xy[3]) * scale, 0.0, double(h))));
        const int x1 = int(std::ceil(std::clamp(std::max(xy[0], xy[2]) * scale, 0.0, double(w))));
        const int y1 = int(std::ceil(std::clamp(std::max(xy[1], xy[3]) * scale, 0.0, double(h))));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                if (alpha[std::size_t(y) * w + x] > 0) labels[std::size_t(y) * w + x] = 3;
    } else {
        // The canvas edges anchor the background; the strokes mark foreground (or, subtracting, background).
        for (int x = 0; x < w; ++x) {
            if (previous[std::size_t(x)] <= .5f) labels[std::size_t(x)] = 0;
            if (previous[std::size_t(h - 1) * w + x] <= .5f) labels[std::size_t(h - 1) * w + x] = 0;
        }
        for (int y = 0; y < h; ++y) {
            if (previous[std::size_t(y) * w] <= .5f) labels[std::size_t(y) * w] = 0;
            if (previous[std::size_t(y) * w + w - 1] <= .5f) labels[std::size_t(y) * w + w - 1] = 0;
        }
        const double radius = std::max(1.5, diameter * scale / 2);
        for (int point = 0; point < points; ++point) {
            const int from = std::max(0, point - 1);
            const double ax = std::clamp(xy[from * 2] * scale, -radius, w + radius), ay = std::clamp(xy[from * 2 + 1] * scale, -radius, h + radius);
            const double bx = std::clamp(xy[point * 2] * scale, -radius, w + radius), by = std::clamp(xy[point * 2 + 1] * scale, -radius, h + radius);
            const int steps = std::max(1, int(std::ceil(std::hypot(bx - ax, by - ay) / std::max(1.0, radius * .5))));
            for (int step = 0; step <= steps; ++step) {
                const double cx = ax + (bx - ax) * step / steps, cy = ay + (by - ay) * step / steps;
                for (int y = std::max(0, int(std::floor(cy - radius))); y < std::min(h, int(std::ceil(cy + radius))); ++y)
                    for (int x = std::max(0, int(std::floor(cx - radius))); x < std::min(w, int(std::ceil(cx + radius))); ++x)
                        if (std::hypot(x + .5 - cx, y + .5 - cy) <= radius && alpha[std::size_t(y) * w + x] > 0)
                            labels[std::size_t(y) * w + x] = operation == 2 ? 0 : 1;
            }
        }
    }
    const int document = d->id();
    const unsigned progress = oma_core_progress_begin("Selecting foreground", 1);
    int status = oma_segment_mask(rgb.data(), labels.data(), w, h, result.data(), segmentProgress, nullptr);
    oma_core_progress_end(progress);
    if (!doc() || doc()->id() != document) status = 2;
    if (status == 1) {
        refuse("Include both foreground and background. Try a smaller outline or a longer foreground stroke.");
        return 1;
    }
    if (status) return status;
    // At full size, nearest; what is fully clear stays out.
    Coverage shape(Rect{0, 0, iw, ih});
    {
        const Surface &composite = doc()->composite();
        std::vector<float> row(std::size_t(iw) * 4);
        for (int y = 0; y < ih; ++y) {
            composite.read({0, y, iw, 1}, row.data());
            const int sy = std::min(h - 1, int(y * scale));
            for (int x = 0; x < iw; ++x) {
                const int sx = std::min(w - 1, int(x * scale));
                shape.ref(x, y) = row[std::size_t(x) * 4 + 3] > 0 && result[std::size_t(sy) * w + sx] ? 1.f : 0.f;
            }
        }
    }
    // A subtracting stroke marks background: what stays is the found foreground within the selection.
    const SelectOp op = !rectangular && operation == 2 ? SelectOp::Intersect
                        : operation == 1                ? SelectOp::Add
                        : operation == 2                ? SelectOp::Subtract
                        : operation == 3                ? SelectOp::Intersect
                                                        : SelectOp::Replace;
    const DocumentState &now = doc()->state();
    return selectionStep(rectangular ? "Object Selection" : "Quick Selection", combine(now.selection, now.width, now.height, shape, op));
}
#endif

unsigned char *oma_sel_refine_preview(double feather, int shift, double contrast, int maxSize, int *width, int *height);
#if BRIDGE_HERE
unsigned char *oma_sel_refine_preview(double feather, int shift, double contrast, int maxSize, int *width, int *height) {
    if (width) *width = 0;
    if (height) *height = 0;
    Document *d = doc();
    if (!d || !width || !height || maxSize < 1 || maxSize > 2048) return nullptr;
    const DocumentState &st = d->state();
    const SelectionPtr s = refinedSelection(st, feather, shift, contrast);
    if (!s) return nullptr;
    const double scale = std::min(1.0, double(maxSize) / std::max(st.width, st.height));
    *width = std::max(1, int(std::floor(st.width * scale)));
    *height = std::max(1, int(std::floor(st.height * scale)));
    auto *out = static_cast<unsigned char *>(std::malloc(std::size_t(*width) * std::size_t(*height)));
    if (!out) return nullptr;
    const Coverage c = readSelection(s, {0, 0, st.width, st.height});
    for (int y = 0; y < *height; ++y)
        for (int x = 0; x < *width; ++x) {
            const float v = c.at(std::min(st.width - 1, int(x / scale)), std::min(st.height - 1, int(y / scale)));
            out[std::size_t(y) * std::size_t(*width) + std::size_t(x)] = (unsigned char)std::lround(std::clamp(v, 0.f, 1.f) * 255);
        }
    return out;
}
#endif

int oma_sel_refine(double feather, int shift, double contrast, int output);
#if BRIDGE_HERE
int oma_sel_refine(double feather, int shift, double contrast, int output) {
    Document *d = doc();
    if (!d || output < 0 || output > 1) return 1;
    const DocumentState &st = d->state();
    const int id = st.selected.size() == 1 ? st.selected.front() : -1;
    const Layer *layer = findLayer(st, id);
    if (output && (!layer || pixelMask(*layer) || (layer->isGroup && !layer->isAdjustment && !layer->smart) || (layer->locks & kLockAll))) return 1;
    const SelectionPtr s = refinedSelection(st, feather, shift, contrast);
    if (!s) return 1;
    if (!output) return feather || shift || contrast ? selectionStep("Refine Selection", s) : 0;
    // As a layer mask (the selection's own tiles, as Reveal Selection makes one), the selection gone, one step.
    DocumentState next = st;
    auto mask = std::make_shared<LayerMask>();
    mask->outside = 0.f;
    mask->pixels = *s;
    editLayer(next, id, [&](Layer &l) { (l.mask ? l.secondMask : l.mask) = mask; });
    next.selection = nullptr;
    d->commit("Refine Selection to Layer Mask", std::move(next));
    Engine &e = engine();
    if (std::find(e.maskTargets.begin(), e.maskTargets.end(), id) == e.maskTargets.end()) e.maskTargets.push_back(id);
    notifyWhole();
    return 0;
}
#endif

}  // extern "C"
