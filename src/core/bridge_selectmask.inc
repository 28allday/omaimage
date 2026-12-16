// Select and Mask: a detached workspace over the selected layer drawn alone and the selection.
// Brushes mark foreground, background or an edge to refine; Update builds the mask at full size
// (edge band of the radius refined by a colour guided filter, the image as its guide; smoothed,
// shifted, feathered, contrast; optionally colours cleaned toward the sure foreground), which
// the preview and Apply share. Apply: the selection, a mask on the layer, or a new masked layer.
// Nothing touches the image or its history before Apply. Included after bridge_colorrange.inc.

namespace bridge {

struct SelectMaskSession {
    int document = -1, layer = -1;
    uint64_t revision = 0;
    int width = 0, height = 0;
    std::vector<float> source;      // the layer drawn alone (its effects, mask and opacity), linear RGBA, canvas sized
    std::vector<float> selection;   // the selection when it began
    std::vector<float> marks;       // -1 none, 0 background, 1 foreground, .5 refine
    std::deque<std::vector<float>> brushUndo;
    std::vector<float> mask, pixels;
    OmaSelectMaskOptions options{};
    bool valid = false;
};

inline bool visiblePixel(const float *p) { return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && std::isfinite(p[3]) && p[3] > 0; }

inline bool selectMaskCurrent(const SelectMaskSession *s) {
    const Document *d = doc();
    if (!s || !d || d->id() != s->document || d->revision() != s->revision || d->state().quickMask) return false;
    const DocumentState &st = d->state();
    return st.selected.size() == 1 && st.selected.front() == s->layer && st.width == s->width && st.height == s->height;
}

// Box sums over a plane by an integral image: the mean over the (2r+1) square around each pixel.
inline void boxMean(const std::vector<double> &in, int w, int h, int r, std::vector<double> &out) {
    std::vector<double> sum(std::size_t(w + 1) * std::size_t(h + 1), 0.0);
    for (int y = 0; y < h; ++y) {
        double row = 0;
        for (int x = 0; x < w; ++x) {
            row += in[std::size_t(y) * w + x];
            sum[std::size_t(y + 1) * (w + 1) + (x + 1)] = sum[std::size_t(y) * (w + 1) + (x + 1)] + row;
        }
    }
    out.assign(std::size_t(w) * h, 0.0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int x0 = std::max(0, x - r), x1 = std::min(w, x + r + 1), y0 = std::max(0, y - r), y1 = std::min(h, y + r + 1);
            const double s = sum[std::size_t(y1) * (w + 1) + x1] - sum[std::size_t(y0) * (w + 1) + x1] - sum[std::size_t(y1) * (w + 1) + x0] +
                             sum[std::size_t(y0) * (w + 1) + x0];
            out[std::size_t(y) * w + x] = s / double((x1 - x0) * (y1 - y0));
        }
}

// The colour guided filter (He, Sun and Tang): alpha as a local linear function of the colour,
// fitted to the trimap p over windows of radius r, regularised by eps.
inline std::vector<double> guidedFilter(const std::vector<double> (&I)[3], const std::vector<double> &p, int w, int h, int r, double eps) {
    const std::size_t n = std::size_t(w) * h;
    std::vector<double> mI[3], mp, mIp[3], var[6];
    for (int c = 0; c < 3; ++c) boxMean(I[c], w, h, r, mI[c]);
    boxMean(p, w, h, r, mp);
    std::vector<double> t(n);
    for (int c = 0; c < 3; ++c) {
        for (std::size_t i = 0; i < n; ++i) t[i] = I[c][i] * p[i];
        boxMean(t, w, h, r, mIp[c]);
    }
    static const int pairs[6][2] = {{0, 0}, {0, 1}, {0, 2}, {1, 1}, {1, 2}, {2, 2}};
    for (int k = 0; k < 6; ++k) {
        for (std::size_t i = 0; i < n; ++i) t[i] = I[pairs[k][0]][i] * I[pairs[k][1]][i];
        boxMean(t, w, h, r, var[k]);
    }
    std::vector<double> a[3], b(n);
    for (int c = 0; c < 3; ++c) a[c].assign(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double rr = var[0][i] - mI[0][i] * mI[0][i] + eps, rg = var[1][i] - mI[0][i] * mI[1][i], rb = var[2][i] - mI[0][i] * mI[2][i];
        const double gg = var[3][i] - mI[1][i] * mI[1][i] + eps, gb = var[4][i] - mI[1][i] * mI[2][i], bb = var[5][i] - mI[2][i] * mI[2][i] + eps;
        const double cov[3] = {mIp[0][i] - mI[0][i] * mp[i], mIp[1][i] - mI[1][i] * mp[i], mIp[2][i] - mI[2][i] * mp[i]};
        // The 3x3 covariance inverted by cofactors.
        const double i00 = gg * bb - gb * gb, i01 = gb * rb - rg * bb, i02 = rg * gb - gg * rb;
        const double i11 = rr * bb - rb * rb, i12 = rb * rg - rr * gb, i22 = rr * gg - rg * rg;
        const double det = rr * i00 + rg * i01 + rb * i02;
        if (std::abs(det) < 1e-12) continue;
        a[0][i] = (i00 * cov[0] + i01 * cov[1] + i02 * cov[2]) / det;
        a[1][i] = (i01 * cov[0] + i11 * cov[1] + i12 * cov[2]) / det;
        a[2][i] = (i02 * cov[0] + i12 * cov[1] + i22 * cov[2]) / det;
        b[i] = mp[i] - a[0][i] * mI[0][i] - a[1][i] * mI[1][i] - a[2][i] * mI[2][i];
    }
    // The fit is in a and b: the planes it came from go before their means are taken.
    for (auto *planes : {mI, mIp}) for (int c = 0; c < 3; ++c) std::vector<double>().swap(planes[c]);
    for (auto &plane : var) std::vector<double>().swap(plane);
    std::vector<double>().swap(mp);
    std::vector<double>().swap(t);
    std::vector<double> ma[3], mb, q(n);
    for (int c = 0; c < 3; ++c) {
        boxMean(a[c], w, h, r, ma[c]);
        std::vector<double>().swap(a[c]);
    }
    boxMean(b, w, h, r, mb);
    for (std::size_t i = 0; i < n; ++i) q[i] = ma[0][i] * I[0][i] + ma[1][i] * I[1][i] + ma[2][i] * I[2][i] + mb[i];
    return q;
}

inline SelectionPtr planeSelection(const std::vector<float> &plane, int w, int h) {
    Coverage c(Rect{0, 0, w, h});
    c.values = plane;
    return makeSelection(w, h, c);
}
inline std::vector<float> selectionPlane(const SelectionPtr &s, int w, int h) {
    if (!s) return std::vector<float>(std::size_t(w) * h, 0.f);
    return readSelection(s, {0, 0, w, h}).values;
}

// The matte: sure inside (contracted by radius), sure outside (expanded by it), brush marks over
// both; the band between refined by the guided filter. 3 too big, 4 not both sure parts.
inline int selectMaskMatte(const SelectMaskSession &s, const std::vector<float> &base, int radius, std::vector<float> &matte) {
    const int w = s.width, h = s.height;
    const std::size_t n = std::size_t(w) * h;
    if (n > std::size_t(64) * 1024 * 1024) return 3;
    SelectionPtr sharp = planeSelection(base, w, h);
    sharp = sharpenSelection(sharp, w, h);
    const std::vector<float> inside = selectionPlane(radius ? shrinkSelection(sharp, w, h, radius) : sharp, w, h);
    const std::vector<float> outside = selectionPlane(radius ? growSelection(sharp, w, h, radius) : sharp, w, h);
    std::vector<double> trimap(n);
    std::size_t fg = 0, bg = 0;
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (std::size_t i = 0; i < n; ++i) {
        double t = s.marks[i] >= 0 ? s.marks[i] : inside[i] >= .5f ? 1 : outside[i] < .5f ? 0 : .5;
        if (!visiblePixel(&s.source[i * 4])) t = 0;
        trimap[i] = t;
        fg += t == 1;
        bg += t == 0;
        if (t != 0 && t != 1) {
            const int x = int(i % std::size_t(w)), y = int(i / std::size_t(w));
            x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
    }
    if (!fg || !bg) return 4;
    matte.assign(n, 0.f);
    for (std::size_t i = 0; i < n; ++i) matte[i] = float(trimap[i] == .5 ? base[i] : trimap[i]);
    if (x1 < x0) return 0;
    // The band and a margin of the filter's reach, filtered as one piece.
    const int r = std::max(4, radius);
    const int bx0 = std::max(0, x0 - 2 * r), by0 = std::max(0, y0 - 2 * r), bx1 = std::min(w - 1, x1 + 2 * r), by1 = std::min(h - 1, y1 + 2 * r);
    const int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
    std::vector<double> I[3], p(std::size_t(bw) * bh);
    for (auto &plane : I) plane.resize(p.size());
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const std::size_t at = std::size_t(by0 + y) * w + (bx0 + x), j = std::size_t(y) * bw + x;
            for (int c = 0; c < 3; ++c) I[c][j] = std::clamp(double(srgbEncode(std::clamp(s.source[at * 4 + c], 0.f, 1.f))), 0.0, 1.0);
            p[j] = trimap[at];
        }
    if (oma_progress_cancelled()) return 2;
    const std::vector<double> q = guidedFilter(I, p, bw, bh, r, 1e-4);
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const std::size_t at = std::size_t(by0 + y) * w + (bx0 + x);
            const double t = trimap[at];
            if (t == 0 || t == 1) continue;
            const double v = q[std::size_t(y) * bw + x];
            matte[at] = std::isfinite(v) ? float(std::clamp(v, 0.0, 1.0)) : base[at];
        }
    return 0;
}

// Colours near the edge pulled toward the sure foreground's colours spread outward (decontaminate).
inline void cleanColours(const SelectMaskSession &s, const std::vector<float> &mask, std::vector<float> &pixels, const OmaSelectMaskOptions &o) {
    const int w = s.width, h = s.height;
    const std::size_t n = std::size_t(w) * h;
    Coverage plane[5];
    for (auto &c : plane) {
        c = Coverage(Rect{0, 0, w, h});
    }
    for (std::size_t i = 0; i < n; ++i) {
        const float *p = &s.source[i * 4];
        const bool known = mask[i] >= .99f && visiblePixel(p);
        const float a = known ? std::clamp(p[3], 0.f, 1.f) : 0.f;
        for (int c = 0; c < 3; ++c) plane[c].values[i] = known ? p[c] * a : 0.f;
        plane[3].values[i] = a;
    }
    for (int c = 0; c < 4; ++c) featherCoverage(plane[c], double(o.color_radius) * 2.5);
    for (std::size_t i = 0; i < n; ++i) {
        const float m = mask[i], spreadA = plane[3].values[i];
        if (m <= 0 || m >= .99f || spreadA <= 1e-5f || !visiblePixel(&pixels[i * 4])) continue;
        const double amount = (1 - m) * o.decontaminate / 100.0;
        for (int c = 0; c < 3; ++c) pixels[i * 4 + c] = float(pixels[i * 4 + c] * (1 - amount) + plane[c].values[i] / spreadA * amount);
    }
}

}  // namespace

extern "C" {

void oma_select_mask_end(void *session);
#if BRIDGE_HERE
void oma_select_mask_end(void *session) { delete static_cast<SelectMaskSession *>(session); }
#endif

void *oma_select_mask_begin(void);
#if BRIDGE_HERE
void *oma_select_mask_begin(void) {
    Document *d = doc();
    if (!d) return nullptr;
    const DocumentState &st = d->state();
    if (st.quickMask || !st.selection || selectionBounds(st.selection).empty() || st.selected.size() != 1) return nullptr;
    const int id = st.selected.front();
    const Layer *l = findLayer(st, id);
    if (!l || !l->visible || l->isGroup || l->clipped || !l->blendRanges.empty() || filterMaskTargeted(st, id)) return nullptr;
    auto s = std::make_unique<SelectMaskSession>();
    s->document = d->id();
    s->revision = d->revision();
    s->layer = id;
    s->width = st.width;
    s->height = st.height;
    s->source.assign(std::size_t(st.width) * std::size_t(st.height) * 4, 0.f);
    for (int y = 0; y < st.height; ++y)
        if (oma_layer_render_linear(id, 0, y, st.width, 1, s->source.data() + std::size_t(y) * std::size_t(st.width) * 4) != 0) return nullptr;
    s->selection = selectionPlane(st.selection, st.width, st.height);
    s->marks.assign(std::size_t(st.width) * std::size_t(st.height), -1.f);
    return s.release();
}
#endif

int oma_select_mask_stroke(void *session, const double *xy, int points, double diameter, int mode);
#if BRIDGE_HERE
int oma_select_mask_stroke(void *session, const double *xy, int points, double diameter, int mode) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (!selectMaskCurrent(s) || !xy || points < 1 || points > 10000 || !std::isfinite(diameter) || diameter < 1 || diameter > 500 || mode < 0 || mode > 2)
        return 1;
    for (int i = 0; i < points * 2; ++i)
        if (!std::isfinite(xy[i]) || xy[i] < 0 || xy[i] >= 1) return 1;
    if (s->brushUndo.size() == 20) s->brushUndo.pop_front();
    s->brushUndo.push_back(s->marks);
    s->valid = false;
    const int w = s->width, h = s->height;
    const double radius = diameter / 2;
    const float value = mode == 0 ? 1.f : mode == 1 ? 0.f : .5f;
    for (int p = 0; p < points; ++p) {
        const int from = std::max(0, p - 1);
        const double ax = xy[from * 2] * w, ay = xy[from * 2 + 1] * h, bx = xy[p * 2] * w, by = xy[p * 2 + 1] * h;
        const int steps = std::max(1, int(std::ceil(std::hypot(bx - ax, by - ay) / std::max(.5, radius * .4))));
        for (int k = 0; k <= steps; ++k) {
            const double cx = ax + (bx - ax) * k / steps, cy = ay + (by - ay) * k / steps;
            for (int y = std::max(0, int(std::floor(cy - radius))); y < std::min(h, int(std::ceil(cy + radius))); ++y)
                for (int x = std::max(0, int(std::floor(cx - radius))); x < std::min(w, int(std::ceil(cx + radius))); ++x)
                    if (std::hypot(x + .5 - cx, y + .5 - cy) <= radius) s->marks[std::size_t(y) * w + x] = value;
        }
    }
    return 0;
}
#endif

int oma_select_mask_undo_brush(void *session);
#if BRIDGE_HERE
int oma_select_mask_undo_brush(void *session) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (!selectMaskCurrent(s) || s->brushUndo.empty()) return 1;
    s->marks = std::move(s->brushUndo.back());
    s->brushUndo.pop_back();
    s->valid = false;
    return 0;
}
#endif
int oma_select_mask_reset_brush(void *session);
#if BRIDGE_HERE
int oma_select_mask_reset_brush(void *session) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (!selectMaskCurrent(s)) return 1;
    if (s->brushUndo.size() == 20) s->brushUndo.pop_front();
    s->brushUndo.push_back(s->marks);
    std::fill(s->marks.begin(), s->marks.end(), -1.f);
    s->valid = false;
    return 0;
}
#endif

int oma_select_mask_update(void *session, const OmaSelectMaskOptions *o);
#if BRIDGE_HERE
int oma_select_mask_update(void *session, const OmaSelectMaskOptions *o) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (!selectMaskCurrent(s) || !o) return 1;
    s->valid = false;
    if (o->radius < 0 || o->radius > 100 || o->smooth < 0 || o->smooth > 100 || o->shift < -100 || o->shift > 100 || !std::isfinite(o->feather) ||
        o->feather < 0 || o->feather > 100 || !std::isfinite(o->contrast) || o->contrast < 0 || o->contrast > 100 || !std::isfinite(o->decontaminate) ||
        o->decontaminate < 0 || o->decontaminate > 100 || o->color_radius < 1 || o->color_radius > 100)
        return 1;
    const int w = s->width, h = s->height;
    const std::size_t n = std::size_t(w) * h;
    std::vector<float> base = s->selection;
    bool refine = o->radius > 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (s->marks[i] == 0 || s->marks[i] == 1) base[i] = s->marks[i];
        if (s->marks[i] == .5f) refine = true;
    }
    const unsigned progress = oma_core_progress_begin("Select and Mask", 1);
    struct End { unsigned t; ~End() { oma_core_progress_end(t); } } end{progress};
    oma_core_progress_step(.05);
    std::vector<float> matte = base;
    int status = oma_progress_cancelled() ? 2 : 0;
    if (!status && refine) status = selectMaskMatte(*s, base, o->radius, matte);
    if (status) return status;
    oma_core_progress_step(.55);
    SelectionPtr sel = planeSelection(matte, w, h);
    if (o->smooth) {
        SelectionPtr smoothed;
        if (!smoothSelection(sel, w, h, o->smooth, &smoothed, [] { return oma_progress_cancelled() != 0; })) return 2;
        sel = smoothed;
    }
    if (o->shift > 0) sel = growSelection(sel, w, h, o->shift);
    if (o->shift < 0) sel = shrinkSelection(sel, w, h, -o->shift);
    if (o->feather > 0) sel = featherSelection(sel, w, h, o->feather);
    matte = selectionPlane(sel, w, h);
    const double span = 1 - o->contrast / 100.0;
    for (std::size_t i = 0; i < n; ++i)
        matte[i] = !std::isfinite(matte[i]) || !visiblePixel(&s->source[i * 4]) ? 0.f
                   : span > 0                                                    ? float(std::clamp((matte[i] - .5) / span + .5, 0.0, 1.0))
                                                                                 : (matte[i] >= .5f ? 1.f : 0.f);
    oma_core_progress_step(.75);
    if (oma_progress_cancelled()) return 2;
    std::vector<float> pixels = s->source;
    if (o->decontaminate > 0) cleanColours(*s, matte, pixels, *o);
    oma_core_progress_step(1);
    if (oma_progress_cancelled()) return 2;
    if (!selectMaskCurrent(s)) return 1;
    s->mask = std::move(matte);
    s->pixels = std::move(pixels);
    s->options = *o;
    s->valid = true;
    return 0;
}
#endif

float *oma_select_mask_preview(void *session, int original, int maxSize, int *width, int *height);
#if BRIDGE_HERE
float *oma_select_mask_preview(void *session, int original, int maxSize, int *width, int *height) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (width) *width = 0;
    if (height) *height = 0;
    if (!s || !s->valid || !width || !height || maxSize < 1 || maxSize > 2048) return nullptr;
    const double scale = std::min(1.0, double(maxSize) / std::max(s->width, s->height));
    *width = std::max(1, int(std::floor(s->width * scale)));
    *height = std::max(1, int(std::floor(s->height * scale)));
    auto *out = static_cast<float *>(std::malloc(sizeof(float) * std::size_t(*width) * std::size_t(*height) * 4));
    if (!out) return nullptr;
    const std::vector<float> &from = original ? s->source : s->pixels;
    for (int y = 0; y < *height; ++y)
        for (int x = 0; x < *width; ++x) {
            const std::size_t at = std::size_t(std::min(s->height - 1, int(y / scale))) * s->width + std::size_t(std::min(s->width - 1, int(x / scale)));
            float *p = out + (std::size_t(y) * std::size_t(*width) + std::size_t(x)) * 4;
            std::copy_n(&from[at * 4], 4, p);
            if (!original) p[3] *= s->mask[at];
        }
    return out;
}
#endif

unsigned char *oma_select_mask_preview_mask(void *session, int maxSize, int *width, int *height);
#if BRIDGE_HERE
unsigned char *oma_select_mask_preview_mask(void *session, int maxSize, int *width, int *height) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (width) *width = 0;
    if (height) *height = 0;
    if (!s || !s->valid || !width || !height || maxSize < 1 || maxSize > 2048) return nullptr;
    const double scale = std::min(1.0, double(maxSize) / std::max(s->width, s->height));
    *width = std::max(1, int(std::floor(s->width * scale)));
    *height = std::max(1, int(std::floor(s->height * scale)));
    auto *out = static_cast<unsigned char *>(std::malloc(std::size_t(*width) * std::size_t(*height)));
    if (!out) return nullptr;
    for (int y = 0; y < *height; ++y)
        for (int x = 0; x < *width; ++x) {
            const std::size_t at = std::size_t(std::min(s->height - 1, int(y / scale))) * s->width + std::size_t(std::min(s->width - 1, int(x / scale)));
            out[std::size_t(y) * std::size_t(*width) + std::size_t(x)] = (unsigned char)std::lround(std::clamp(s->mask[at], 0.f, 1.f) * 255);
        }
    return out;
}
#endif

int oma_select_mask_apply(void *session, int output);
#if BRIDGE_HERE
int oma_select_mask_apply(void *session, int output) {
    auto *s = static_cast<SelectMaskSession *>(session);
    if (!selectMaskCurrent(s) || !s->valid || output < 0 || output > 2 || (s->options.decontaminate > 0 && output != 2)) return 1;
    Document *d = doc();
    if (output == 0) {
        s->valid = false;
        return selectionStep("Select and Mask", planeSelection(s->mask, s->width, s->height));
    }
    const DocumentState &st = d->state();
    const Layer *l = findLayer(st, s->layer);
    if (!l) return 1;
    auto mask = std::make_shared<LayerMask>();
    mask->outside = 0.f;
    mask->pixels = *planeSelection(s->mask, s->width, s->height);
    DocumentState next = st;
    int target = s->layer;
    if (output == 1) {
        if (pixelMask(*l) || (l->locks & (kLockPixels | kLockAll))) return 1;
        editLayer(next, s->layer, [&](Layer &layer) { (layer.mask ? layer.secondMask : layer.mask) = mask; });
    } else {
        // A new layer of the (cleaned) pixels with the mask, above the original, which is hidden.
        auto layer = std::make_shared<Layer>();
        layer->id = target = engine().nextItemId++;
        layer->name = l->name + " — masked";
        layer->blend = l->blend;   // its opacity is in the pixels, as the original drew them
        layer->pixels = Surface(s->width, s->height);
        std::vector<float> row(std::size_t(s->width) * 4);
        for (int y = 0; y < s->height; ++y) {
            std::copy_n(s->pixels.data() + std::size_t(y) * std::size_t(s->width) * 4, row.size(), row.data());
            st.encoding->fromLinear(row.data(), std::size_t(s->width));
            layer->pixels.write({0, y, s->width, 1}, row.data());
        }
        layer->mask = mask;
        int index = 0;
        ownerList(next, s->layer, &index);
        insertLayer(next, std::move(layer), parentOf(next, s->layer), index);
        editLayer(next, s->layer, [](Layer &original) { original.visible = false; });
    }
    next.selected = {target};
    next.selection = nullptr;
    d->commit("Select and Mask", std::move(next));
    Engine &e = engine();
    if (std::find(e.maskTargets.begin(), e.maskTargets.end(), target) == e.maskTargets.end()) e.maskTargets.push_back(target);
    s->valid = false;
    notifyWhole();
    return 0;
}
#endif

}  // extern "C"
