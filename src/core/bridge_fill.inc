// The Paint Bucket and the Gradient tool: a fill over an area, laid on the selected layer, its mask
// when that is the paint target, or Quick Mask, through the selection at the brush's opacity.
// Included after bridge_paint.inc.

namespace bridge {

struct BucketSettings {
    double tolerance = 32;   // the reference editor’s 0..255
    int mode = 0;            // 0 foreground, 1 background, 2 the current pattern
};
inline BucketSettings g_bucket;

// Where a fill goes.
struct FillTarget {
    enum Kind { Pixels, Mask, QuickMask };
    Kind kind = Pixels;
    int layer = -1;
    bool keepAlpha = false, invertLevel = false;
};

inline bool fillTarget(Document *d, FillTarget *t) {
    const DocumentState &state = d->state();
    if (state.quickMask && !state.channels.empty()) {
        t->kind = FillTarget::QuickMask;
        t->invertLevel = state.channels.front()->kind == SavedChannel::SelectedAreas;
        return true;
    }
    if (state.selected.size() != 1) {
        refuse("Select one layer to fill.");
        return false;
    }
    const Layer *layer = findLayer(state, state.selected.front());
    if (!layer || layer->isGroup || layer->isAdjustment) {
        refuse("Select a pixel layer to fill.");
        return false;
    }
    if (!layer->visible) {
        refuse("The layer is hidden.");
        return false;
    }
    const Engine &e = engine();
    t->layer = layer->id;
    if (pixelMask(*layer) && std::count(e.maskTargets.begin(), e.maskTargets.end(), layer->id)) {
        t->kind = FillTarget::Mask;
        return true;
    }
    if (layer->locks & (kLockPixels | kLockAll)) {
        refuse("The layer is locked.");
        return false;
    }
    if (needsRasterize(*layer)) {
        refuse("Rasterize the layer before filling it.");
        return false;
    }
    t->keepAlpha = (layer->locks & kLockAlpha) != 0;
    return true;
}

// Fills area, one step called name. shade gives a row's coverage (0..1), colour in the document's
// values with its alpha, and the grey a mask or Quick Mask takes, for w pixels from x.
using Shade = std::function<void(int y, int x, int w, float *cover, float *rgba, float *grey)>;
inline int applyFill(Document *d, const FillTarget &t, const Rect &wanted, const char *name, const Shade &shade) {
    DocumentState next = d->state();
    const Rect canvas{0, 0, next.width, next.height};
    const Rect area = wanted.intersected(canvas);
    if (area.empty()) return 1;
    const Coverage within = next.selection ? readSelection(next.selection, area) : Coverage();
    const float opacity = float(g_brush.opacity);
    std::vector<float> cover(std::size_t(area.w)), rgba(std::size_t(area.w) * 4), grey(std::size_t(area.w)), row(std::size_t(area.w) * 4);
    // A row's strength at each pixel: coverage, through the selection, at the opacity, by the colour's alpha.
    auto shadeRow = [&](int y) {
        shade(y, area.x, area.w, cover.data(), rgba.data(), grey.data());
        for (int x = 0; x < area.w; ++x) {
            float &m = cover[std::size_t(x)];
            m *= opacity;
            if (next.selection) m *= within.at(area.x + x, y);
        }
    };
    auto level = [&](int x) { return t.invertLevel ? 1 - grey[std::size_t(x)] : grey[std::size_t(x)]; };
    if (t.kind == FillTarget::QuickMask) {
        const SavedChannel &now = *next.channels.front();
        auto surface = now.pixels ? std::make_shared<Surface>(*now.pixels) : std::make_shared<Surface>(next.width, next.height);
        for (int y = area.y; y < area.y + area.h; ++y) {
            shadeRow(y);
            surface->read({area.x, y, area.w, 1}, row.data());
            for (int x = 0; x < area.w; ++x) {
                float *p = &row[std::size_t(x) * 4];
                p[0] += (level(x) - p[0]) * cover[std::size_t(x)] * rgba[std::size_t(x) * 4 + 3];
                p[1] = p[2] = p[3] = 0;
            }
            surface->write({area.x, y, area.w, 1}, row.data());
        }
        auto mask = std::make_shared<SavedChannel>(now);
        mask->pixels = std::move(surface);
        next.channels.front() = std::move(mask);
    } else {
        editLayer(next, t.layer, [&](Layer &layer) {
            if (t.kind == FillTarget::Mask) {
                MaskPtr *slot = editableMaskSlot(layer);
                if (!slot) return;
                LayerMask mask = **slot;
                const float outside = mask.outside;
                extendSurface(mask.pixels, mask.x, mask.y, canvas, {outside, outside, outside, 1.f});
                for (int y = area.y; y < area.y + area.h; ++y) {
                    shadeRow(y);
                    mask.pixels.read({area.x - mask.x, y - mask.y, area.w, 1}, row.data());
                    for (int x = 0; x < area.w; ++x) {
                        float *p = &row[std::size_t(x) * 4];
                        p[0] += (level(x) - p[0]) * cover[std::size_t(x)] * rgba[std::size_t(x) * 4 + 3];
                        p[1] = p[2] = p[0];
                        p[3] = 1;
                    }
                    mask.pixels.write({area.x - mask.x, y - mask.y, area.w, 1}, row.data());
                }
                *slot = std::make_shared<LayerMask>(std::move(mask));
                return;
            }
            // The layer grows to the canvas first, so the fill reaches wherever it goes.
            extendSurface(layer.pixels, layer.x, layer.y, canvas, {0, 0, 0, 0});
            for (int y = area.y; y < area.y + area.h; ++y) {
                shadeRow(y);
                layer.pixels.read({area.x - layer.x, y - layer.y, area.w, 1}, row.data());
                for (int x = 0; x < area.w; ++x) {
                    const float *c = &rgba[std::size_t(x) * 4];
                    const float a = cover[std::size_t(x)] * c[3];
                    if (a <= 0) continue;
                    float *p = &row[std::size_t(x) * 4];
                    if (t.keepAlpha) {
                        for (int k = 0; k < 3; ++k) p[k] += (c[k] - p[k]) * a;
                    } else {
                        const float out = a + p[3] * (1 - a);
                        for (int k = 0; k < 3; ++k) p[k] = out > 0 ? (c[k] * a + p[k] * p[3] * (1 - a)) / out : c[k];
                        p[3] = out;
                    }
                }
                layer.pixels.write({area.x - layer.x, y - layer.y, area.w, 1}, row.data());
            }
        });
    }
    d->commit(name, std::move(next));
    notify();
    return 0;
}

}  // namespace

extern "C" {

// One-pixel selections and local corrections made with a single pointer press.
int oma_tool_click(int x, int y, int operation);
#if BRIDGE_HERE
int oma_tool_click(int x, int y, int operation) {
    Document *d = doc();
    if (!d || strokeActive() || d->state().quickMask || operation < 0 || operation > 3) return 1;
    const auto &state = d->state();
    if (x < 0 || y < 0 || x >= state.width || y >= state.height) return 1;
    const int tool = oma_tool_get();
    if (tool == OMA_TOOL_SINGLE_ROW || tool == OMA_TOOL_SINGLE_COLUMN) {
        const bool row = tool == OMA_TOOL_SINGLE_ROW;
        const auto stripe = rectangleShape(row ? 0 : x, row ? y : 0, row ? state.width : 1, row ? 1 : state.height,
                                           state.width, state.height);
        return selectionStep(row ? "Single Row Marquee" : "Single Column Marquee",
                             combine(state.selection, state.width, state.height, stripe, SelectOp(operation)));
    }
    if (tool != OMA_TOOL_MAGIC_ERASER && tool != OMA_TOOL_RED_EYE) return 1;
    FillTarget target;
    if (!fillTarget(d, &target)) return 1;
    if (target.kind != FillTarget::Pixels || filterMaskTargeted(state, target.layer)) {
        refuse("Choose the pixel layer thumbnail for this tool.");
        return 1;
    }
    const auto *layer = findLayer(state, target.layer);
    const Rect bounds = Rect{layer->x, layer->y, layer->pixels.width(), layer->pixels.height()}.intersected(
        {0, 0, state.width, state.height});
    const bool erase = tool == OMA_TOOL_MAGIC_ERASER;
    Coverage region;
    if (erase) {
        if (target.keepAlpha) { refuse("Unlock transparency to use Magic Eraser."); return 1; }
        RowSource source;
        if (!colourSource(d, false, false, &source)) return 1;
        WandSettings settings;
        settings.painting = true;
        settings.contiguous = g_wand.contiguous;
        settings.diagonal = g_wand.diagonal;
        settings.tolerance = g_wand.tolerance / 255.;
        settings.antialias = g_wand.antialias;
        settings.transparent = false;
        region = wandRegion(source, state.width, state.height, x, y, settings);
    } else {
        // Follow the nearest connected red pupil. A white catchlight at the click is common.
        const int radius = std::max(1, int(std::ceil(g_brush.size / 2)));
        const auto box = bounds.intersected({x - radius, y - radius, 2 * radius + 1, 2 * radius + 1});
        if (box.empty()) return 1;
        region = Coverage(box);
        std::vector<float> pixels(region.values.size() * 4);
        layer->pixels.read({box.x - layer->x, box.y - layer->y, box.w, box.h}, pixels.data());
        state.encoding->toLinear(pixels.data(), region.values.size());
        int nearest = -1, best = radius * radius + 1;
        for (int j = 0; j < box.h; ++j) for (int i = 0; i < box.w; ++i) {
            const int at = j * box.w + i, dx = box.x + i - x, dy = box.y + j - y, dist = dx * dx + dy * dy;
            const float *p = pixels.data() + at * 4;
            if (dist > radius * radius || p[3] <= 0 || p[0] < .025f || p[0] <= 1.5f * std::max(p[1], p[2])) continue;
            region.values[at] = -1;
            if (dist < best) { nearest = at; best = dist; }
        }
        if (nearest < 0) { refuse("Click closer to the red pupil or increase the pupil diameter."); return 1; }
        std::vector<int> queue{nearest};
        region.values[nearest] = 1;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const int at = queue[i];
            for (int j = -1; j <= 1; ++j) for (int k = -1; k <= 1; ++k) {
                const int col = at % box.w + k, row = at / box.w + j;
                if (col < 0 || col >= box.w || row < 0 || row >= box.h) continue;
                const int n = row * box.w + col;
                if (region.values[n] < 0) { region.values[n] = 1; queue.push_back(n); }
            }
        }
    }
    const auto area = bounds.intersected(region.rect);
    if (area.empty()) return 1;
    const auto mask = state.selection ? readSelection(state.selection, area) : Coverage();
    DocumentState next = state;
    bool changed = false;
    editLayer(next, layer->id, [&](Layer &out) {
        std::vector<float> row(std::size_t(area.w) * 4), corrected(row.size());
        for (int j = area.y; j < area.y + area.h; ++j) {
            const Rect strip{area.x - layer->x, j - layer->y, area.w, 1};
            layer->pixels.read(strip, row.data());
            if (!erase) {
                corrected = row;
                state.encoding->toLinear(corrected.data(), area.w);
                for (int i = 0; i < area.w; ++i) {
                    float *p = corrected.data() + i * 4;
                    p[0] = (p[1] + p[2]) * .5f;
                }
                state.encoding->fromLinear(corrected.data(), area.w);
            }
            bool dirty = false;
            for (int i = 0; i < area.w; ++i) {
                const float m = float(g_brush.opacity) * region.at(area.x + i, j) * (state.selection ? mask.at(area.x + i, j) : 1);
                float *p = row.data() + i * 4;
                if (m <= 0 || p[3] <= 0) continue;
                if (erase) p[3] *= 1 - m;
                else for (int k = 0; k < 3; ++k) p[k] += (corrected[i * 4 + k] - p[k]) * m;
                dirty = changed = true;
            }
            if (dirty) out.pixels.write(strip, row.data());
        }
    });
    if (!changed) return 1;
    d->commit(erase ? "Magic Eraser" : "Red Eye", std::move(next));
    notify();
    return 0;
}
#endif

void oma_bucket_set_tolerance(double t);
#if BRIDGE_HERE
void oma_bucket_set_tolerance(double t) {
    if (std::isfinite(t)) g_bucket.tolerance = std::clamp(t, 0.0, 255.0);
}
#endif
double oma_bucket_get_tolerance(void);
#if BRIDGE_HERE
double oma_bucket_get_tolerance(void) { return g_bucket.tolerance; }
#endif
void oma_bucket_set_fill_mode(int m);
#if BRIDGE_HERE
void oma_bucket_set_fill_mode(int m) { g_bucket.mode = std::clamp(m, 0, 2); }
#endif
int oma_bucket_get_fill_mode(void);
#if BRIDGE_HERE
int oma_bucket_get_fill_mode(void) { return g_bucket.mode; }
#endif

// The Paint Bucket: the colours like the one at (x, y) and joined to it, on the selected layer,
// filled with the foreground or background colour or the current pattern from the canvas's corner.
int oma_bucket_fill(double x, double y, int fillType);
#if BRIDGE_HERE
int oma_bucket_fill(double x, double y, int fillType) {
    Document *d = doc();
    if (!d || !std::isfinite(x) || !std::isfinite(y) || fillType < 0 || fillType > 2 || strokeActive()) return 1;
    const DocumentState &state = d->state();
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    if (ix < 0 || iy < 0 || ix >= state.width || iy >= state.height) return 1;
    if (state.quickMask) {
        refuse("Leave Quick Mask to use the Paint Bucket.");
        return 1;
    }
    FillTarget target;
    if (!fillTarget(d, &target)) return 1;
    RowSource source;
    if (!colourSource(d, false, false, &source)) return 1;
    WandSettings settings;
    settings.painting = true;
    settings.tolerance = g_bucket.tolerance / 255.0;
    const Coverage region = wandRegion(source, state.width, state.height, ix, iy, settings);
    PreparedTile tile;
    Colour colour{0, 0, 0, 1};
    float shade = 0;
    if (fillType == 2) {
        const PatternEntryPtr pattern = currentPattern();
        if (!pattern || !pattern->data.valid()) {
            refuse("Choose a pattern to fill with.");
            return 1;
        }
        tile = prepareTile(state, pattern->data);
    } else {
        const double *paint = fillType == 1 ? engine().background : engine().foreground;
        colour = documentColour(state, paint);
        shade = float(grey(paint));
    }
    return applyFill(d, target, region.rect, "Paint Bucket", [&](int row, int from, int width, float *cover, float *rgba, float *greys) {
        for (int i = 0; i < width; ++i) {
            const int px = from + i;
            cover[i] = region.at(px, row);
            if (fillType == 2) {
                const int tx = ((px % tile.w) + tile.w) % tile.w, ty = ((row % tile.h) + tile.h) % tile.h;
                const std::size_t at = std::size_t(ty) * tile.w + std::size_t(tx);
                std::copy_n(&tile.rgba[at * 4], 4, rgba + std::size_t(i) * 4);
                greys[i] = tile.grey[at];
            } else {
                std::copy_n(colour.data(), 4, rgba + std::size_t(i) * 4);
                greys[i] = shade;
            }
        }
    });
}
#endif

// The Gradient tool: from (x0, y0) to (x1, y1), linear or radial, over the selection or the canvas.
int oma_gradient_draw(double x0, double y0, double x1, double y1);
#if BRIDGE_HERE
int oma_gradient_draw(double x0, double y0, double x1, double y1) {
    Document *d = doc();
    if (!d || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) || strokeActive()) return 1;
    const double dx = x1 - x0, dy = y1 - y0, length2 = dx * dx + dy * dy;
    if (length2 <= 0) return 1;
    FillTarget target;
    if (!fillTarget(d, &target)) return 1;
    const DocumentState &state = d->state();
    // The gradient tabulated finely, in the document's values, with its greys.
    constexpr int kSteps = 4096;
    const Gradient gradient = toolGradient();
    const Engine &e = engine();
    std::vector<float> table(std::size_t(kSteps + 1) * 4), greys(std::size_t(kSteps) + 1), alpha(std::size_t(kSteps) + 1);
    for (int i = 0; i <= kSteps; ++i) {
        double c[4];
        gradientColour(gradient, double(i) / kSteps, e.foreground, e.background, c);
        for (int k = 0; k < 3; ++k) table[std::size_t(i) * 4 + std::size_t(k)] = srgbDecode(float(std::clamp(c[k], 0.0, 1.0)));
        table[std::size_t(i) * 4 + 3] = 1;
        alpha[std::size_t(i)] = float(std::clamp(c[3], 0.0, 1.0));
        greys[std::size_t(i)] = float(grey(c));
    }
    state.encoding->fromLinear(table.data(), std::size_t(kSteps) + 1);
    const bool radial = g_gradientTool.type == 1;
    const double length = std::sqrt(length2);
    const Rect area = editArea(state);
    return applyFill(d, target, area, "Gradient", [&](int row, int from, int width, float *cover, float *rgba, float *grey) {
        const double py = row + 0.5 - y0;
        for (int i = 0; i < width; ++i) {
            const double px = from + i + 0.5 - x0;
            const double t = std::clamp(radial ? std::hypot(px, py) / length : (px * dx + py * dy) / length2, 0.0, 1.0);
            const double f = t * kSteps;
            const int at = std::min(int(f), kSteps - 1);
            const float frac = float(f - at);
            float *c = rgba + std::size_t(i) * 4;
            for (int k = 0; k < 3; ++k) {
                const float a = table[std::size_t(at) * 4 + std::size_t(k)], b = table[std::size_t(at + 1) * 4 + std::size_t(k)];
                c[k] = a + (b - a) * frac;
            }
            c[3] = alpha[std::size_t(at)] + (alpha[std::size_t(at) + 1] - alpha[std::size_t(at)]) * frac;
            grey[i] = greys[std::size_t(at)] + (greys[std::size_t(at) + 1] - greys[std::size_t(at)]) * frac;
            cover[i] = 1;
        }
    });
}
#endif

}  // extern "C"
