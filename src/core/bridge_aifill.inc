// The original selection stays in document coordinates. Only an aspect-preserving
// view of its neighbourhood goes through the private LaMa worker. Included by
// bridge_texturefill.inc inside namespace bridge.
constexpr int kAiFillMaxSide = 32768;
constexpr std::size_t kAiFillMaxArea = 32000000;
inline bool aiFillSize(int w, int h) {
    return w > 0 && h > 0 && w <= kAiFillMaxSide && h <= kAiFillMaxSide && std::size_t(w) * h <= kAiFillMaxArea;
}

#if BRIDGE_HERE
// A zero margin requests the same automatic context as OmaRAW. Slide the
// crop inwards at image edges so useful surroundings stay in view.
static Rect aiFillContext(Rect box, int width, int height, int margin) {
    if (margin) return Rect{box.x - margin, box.y - margin, box.w + 2 * margin, box.h + 2 * margin}
                           .intersected({0, 0, width, height});
    const int side = int(std::ceil(std::max({double(OMA_LAMA_SIDE), std::max(width, height) * .32, std::max(box.w, box.h) * 2.5})));
    const int w = std::min(side, width), h = std::min(side, height);
    return {std::clamp(box.x - (w - box.w + 1) / 2, 0, width - w),
            std::clamp(box.y - (h - box.h + 1) / 2, 0, height - h), w, h};
}

static OmaFill *aiFillFrom(Coverage target, int margin, bool afterClear = false) {
    auto *d = doc();
    const auto &st = d->state();
    const Rect region = aiFillContext(target.rect, st.width, st.height, margin);
    if (!aiFillSize(region.w, region.h)) return nullptr;
    const double scale = std::min(1., double(OMA_LAMA_SIDE) / std::max(region.w, region.h));
    const int w = std::max(1, int(std::lround(region.w * scale)));
    const int h = std::max(1, int(std::lround(region.h * scale)));
    const int size = w * h;
    auto fill = std::make_unique<OmaFill>();
    fillSource(*fill, *d, afterClear);
    fill->document = d->id();
    fill->changes = d->changes();
    fill->x = region.x;
    fill->y = region.y;
    fill->width = w;
    fill->height = h;
    fill->context = region;
    fill->target = std::move(target);
    FillEdge edge(*fill);
    fill->before.resize(size * 4);
    fill->coverage.resize(size);
    fill->remainder.resize(size * 4);
    fill->input.resize(size * 4);
    const Surface &composite = d->composite();
    std::vector<float> row(std::size_t(region.w) * 4);
    std::vector<int> column(region.w);
    for (int x = 0; x < region.w; ++x) column[x] = int((x + .5) * w / region.w);
    struct Sample {
        double rgb[3]{}, left[3]{};
        double opacity = 0, remaining = 0, coverage = 0;
        int count = 0;
    };
    int known = 0, selected = 0, y = 0;
    std::vector<Sample> samples(w);
    for (int v = 0; v < h; ++v) {
        std::fill(samples.begin(), samples.end(), Sample{});
        while (y < region.h && int((y + .5) * h / region.h) == v) {
            composite.read({region.x, region.y + y, region.w, 1}, row.data());
            st.encoding->toLinear(row.data(), std::size_t(region.w));
            for (int x = 0; x < region.w; ++x) {
                const float *p = row.data() + x * 4;
                for (int c = 0; c < 4; ++c)
                    if (!std::isfinite(p[c])) return nullptr;
                const float alpha = std::clamp(p[3], 0.f, 1.f);
                const float coverage = fill->target.at(region.x + x, region.y + y);
                if (!(coverage >= 0 && coverage <= 1)) return nullptr;
                auto &sample = samples[column[x]];
                const auto before = edge.original(p, coverage, region.x + x, region.y + y);
                const double remain = (1. - coverage) * before[3];
                for (int c = 0; c < 3; ++c) {
                    sample.rgb[c] += p[c] * alpha;
                    sample.left[c] += before[c] * remain;
                }
                sample.opacity += alpha;
                sample.remaining += remain;
                sample.coverage += coverage;
                ++sample.count;
            }
            ++y;
        }
        for (int u = 0; u < w; ++u) {
            const auto &s = samples[u];
            if (!s.count) return nullptr;
            const int i = v * w + u;
            // Any contact hides this cell from the model, even a thin hair
            // crossing an otherwise visible block at high source resolution.
            const bool donor = s.opacity > 0 && s.coverage == 0;
            known += donor;
            selected += s.coverage > 0;
            fill->coverage[i] = float(s.coverage / s.count);
            for (int c = 0; c < 3; ++c) {
                const float colour = s.opacity > 0 ? float(s.rgb[c] / s.opacity) : 0.f;
                fill->before[4 * i + c] = colour;
                fill->input[4 * i + c] = donor ? colour : 0.f;
                fill->remainder[4 * i + c] = float(s.left[c] / s.count);
            }
            fill->before[4 * i + 3] = float(s.opacity / s.count);
            fill->input[4 * i + 3] = donor ? 1.f : 0.f;
            fill->remainder[4 * i + 3] = float(s.remaining / s.count);
        }
    }
    if (!selected || known < 16) return nullptr;
    return fill.release();
}

// Interpolate the small repair at native pixel centres. Only the new layer's
// RGB is interpolated. Keep the native removal mask for the final blend.
static void aiFillRow(const OmaFill &fill, int y, float *row) {
    const auto &box = fill.target.rect;
    const auto &region = fill.context;
    const int w = fill.width, h = fill.height;
    const double v = std::clamp((y + box.y - region.y + .5) * h / region.h - .5, 0., double(h - 1));
    const int a = int(v), b = std::min(a + 1, h - 1);
    for (int x = 0; x < box.w; ++x) {
        const double u = std::clamp((x + box.x - region.x + .5) * w / region.w - .5, 0., double(w - 1));
        const int l = int(u), r = std::min(l + 1, w - 1);
        const float coverage = fill.target.values[std::size_t(y) * box.w + x];
        for (int c = 0; c < 3; ++c) {
            const auto at = [&](int iy) {
                return (1 - (u - l)) * fill.result[(iy * w + l) * 4 + c] + (u - l) * fill.result[(iy * w + r) * 4 + c];
            };
            row[4 * x + c] = coverage > 0 ? float((1 - (v - a)) * at(a) + (v - a) * at(b)) : 0.f;
        }
        row[4 * x + 3] = coverage;
    }
}
#endif
