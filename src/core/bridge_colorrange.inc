// Select > Color Range: a detached session over a snapshot of the image (the composite, or the
// selected layer drawn alone) and of the selection. Samples and tones are matched in encoded sRGB
// (values past 1 kept); the preview and Apply never change the image until Apply's one step.
// Included after bridge_tools.inc.

namespace bridge {

struct ColorRangeSession {
    int document = -1;
    uint64_t revision = 0;
    int width = 0, height = 0;
    Surface source;                         // encoded sRGB, unassociated, canvas sized
    std::shared_ptr<const Surface> selection;
};

inline float encodeSrgb(float v) {
    const float a = std::abs(v);
    const float e = a <= 0.0031308f ? 12.92f * a : 1.055f * std::pow(a, 1.f / 2.4f) - 0.055f;
    return std::copysign(e, v);
}

inline bool colorRangeValid(const ColorRangeSession *s, const OmaColorRangeOptions *o) {
    if (!s || !o || o->mode < 0 || o->mode > 3 || o->operation < 0 || o->operation > 3 || o->positive_count < 0 || o->positive_count > 32 ||
        o->negative_count < 0 || o->negative_count > 32 || !std::isfinite(o->fuzziness) || o->fuzziness < 0 || o->fuzziness > 255 ||
        !std::isfinite(o->low) || !std::isfinite(o->high) || o->low < 0 || o->high > 255 || o->low > o->high)
        return false;
    for (int n = 0; n < o->positive_count; ++n)
        for (int c = 0; c < 3; ++c)
            if (!std::isfinite(o->positive[n][c])) return false;
    for (int n = 0; n < o->negative_count; ++n)
        for (int c = 0; c < 3; ++c)
            if (!std::isfinite(o->negative[n][c])) return false;
    return true;
}

inline bool colorRangeCurrent(const ColorRangeSession *s) {
    const Document *d = doc();
    return s && d && d->id() == s->document && d->revision() == s->revision && d->state().width == s->width &&
           d->state().height == s->height && !d->state().quickMask;
}

inline float colorRangeMatch(const float *rgb, const float samples[32][3], int count, double fuzz) {
    double nearest = std::numeric_limits<double>::max();
    for (int n = 0; n < count; ++n) {
        double distance = 0;
        for (int c = 0; c < 3; ++c) distance = std::max(distance, std::abs(double(rgb[c]) - samples[n][c]));
        nearest = std::min(nearest, distance);
    }
    return float(fuzz > 0 ? std::clamp(1 - nearest / fuzz, 0.0, 1.0) : nearest <= 1e-6 ? 1.0 : 0.0);
}

inline float colorRangeCoverage(const float *rgba, const OmaColorRangeOptions *o) {
    for (int c = 0; c < 4; ++c)
        if (!std::isfinite(rgba[c])) return 0;
    if (rgba[3] <= 0) return 0;
    const double fuzz = o->fuzziness / 255.0;
    double amount;
    if (o->mode == 0) {
        amount = colorRangeMatch(rgba, o->positive, o->positive_count, fuzz);
        amount = std::max(0.0, amount - colorRangeMatch(rgba, o->negative, o->negative_count, fuzz));
    } else {
        const double tone = std::clamp(.2126 * rgba[0] + .7152 * rgba[1] + .0722 * rgba[2], 0.0, 1.0);
        const double distance = std::max(0.0, std::max(o->low / 255.0 - tone, tone - o->high / 255.0));
        amount = fuzz > 0 ? std::clamp(1 - distance / fuzz, 0.0, 1.0) : distance <= 1e-6 ? 1.0 : 0.0;
    }
    if (o->invert) amount = 1 - amount;
    return float(amount * std::clamp(double(rgba[3]), 0.0, 1.0));
}

inline double colorRangePreviewSize(const ColorRangeSession *s, int maxSize, int *w, int *h) {
    if (w) *w = 0;
    if (h) *h = 0;
    if (!s || !w || !h || maxSize < 1 || maxSize > 2048) return 0;
    const double scale = std::min(1.0, double(maxSize) / std::max(s->width, s->height));
    *w = std::max(1, int(std::floor(s->width * scale)));
    *h = std::max(1, int(std::floor(s->height * scale)));
    return scale;
}

// The preview's pixel (px, py) as the nearest canvas pixel.
inline void colorRangeAt(const ColorRangeSession &s, double scale, int px, int py, float *rgba) {
    const int x = std::min(s.width - 1, int(px / scale)), y = std::min(s.height - 1, int(py / scale));
    s.source.read({x, y, 1, 1}, rgba);
}

}  // namespace

extern "C" {

void oma_color_range_end(void *session);
#if BRIDGE_HERE
void oma_color_range_end(void *session) { delete static_cast<ColorRangeSession *>(session); }
#endif

void *oma_color_range_begin(int sampleMerged);
#if BRIDGE_HERE
void *oma_color_range_begin(int sampleMerged) {
    Document *d = doc();
    if (!d || d->state().quickMask) return nullptr;
    const DocumentState &st = d->state();
    auto s = std::make_unique<ColorRangeSession>();
    s->document = d->id();
    s->revision = d->revision();
    s->width = st.width;
    s->height = st.height;
    s->selection = st.selection;
    s->source = Surface(st.width, st.height);
    std::vector<float> row(std::size_t(st.width) * 4);
    if (sampleMerged) {
        const Surface &composite = d->composite();
        for (int y = 0; y < st.height; ++y) {
            composite.read({0, y, st.width, 1}, row.data());
            st.encoding->toLinear(row.data(), std::size_t(st.width));
            for (std::size_t i = 0; i < row.size(); i += 4)
                for (int c = 0; c < 3; ++c) row[i + c] = encodeSrgb(row[i + c]);
            s->source.write({0, y, st.width, 1}, row.data());
        }
    } else {
        // One selected layer, drawn alone (its effects, mask and opacity), as the old engine took it.
        if (st.selected.size() != 1) return nullptr;
        const int id = st.selected.front();
        for (int y = 0; y < st.height; ++y) {
            if (oma_layer_render_linear(id, 0, y, st.width, 1, row.data()) != 0) return nullptr;
            for (std::size_t i = 0; i < row.size(); i += 4)
                for (int c = 0; c < 3; ++c) row[i + c] = encodeSrgb(row[i + c]);
            s->source.write({0, y, st.width, 1}, row.data());
        }
    }
    return s.release();
}
#endif

int oma_color_range_sample(void *session, double x, double y, float rgb[3]);
#if BRIDGE_HERE
int oma_color_range_sample(void *session, double x, double y, float rgb[3]) {
    auto *s = static_cast<ColorRangeSession *>(session);
    if (!s || !rgb || !std::isfinite(x) || !std::isfinite(y) || x < 0 || x >= 1 || y < 0 || y >= 1) return 1;
    float pixel[4];
    s->source.read({int(x * s->width), int(y * s->height), 1, 1}, pixel);
    for (float v : pixel)
        if (!std::isfinite(v)) return 1;
    if (pixel[3] <= 0) return 1;
    std::copy_n(pixel, 3, rgb);
    return 0;
}
#endif

float *oma_color_range_image(void *session, int maxSize, int *width, int *height);
#if BRIDGE_HERE
float *oma_color_range_image(void *session, int maxSize, int *width, int *height) {
    auto *s = static_cast<ColorRangeSession *>(session);
    const double scale = colorRangePreviewSize(s, maxSize, width, height);
    if (!scale) return nullptr;
    auto *pixels = static_cast<float *>(std::malloc(sizeof(float) * std::size_t(*width) * std::size_t(*height) * 4));
    if (!pixels) return nullptr;
    for (int y = 0; y < *height; ++y)
        for (int x = 0; x < *width; ++x) {
            float *p = pixels + (std::size_t(y) * std::size_t(*width) + std::size_t(x)) * 4;
            colorRangeAt(*s, scale, x, y, p);
            for (int c = 0; c < 3; ++c) {   // back to linear light, as the interface shows images
                const float a = std::abs(p[c]);
                p[c] = std::copysign(a <= 0.04045f ? a / 12.92f : std::pow((a + 0.055f) / 1.055f, 2.4f), p[c]);
            }
        }
    return pixels;
}
#endif

unsigned char *oma_color_range_preview(void *session, const OmaColorRangeOptions *o, int maxSize, int *width, int *height);
#if BRIDGE_HERE
unsigned char *oma_color_range_preview(void *session, const OmaColorRangeOptions *o, int maxSize, int *width, int *height) {
    auto *s = static_cast<ColorRangeSession *>(session);
    const double scale = colorRangePreviewSize(s, maxSize, width, height);
    if (!scale || !colorRangeValid(s, o)) return nullptr;
    const std::size_t count = std::size_t(*width) * std::size_t(*height);
    auto *mask = static_cast<unsigned char *>(std::malloc(count));
    if (!mask) return nullptr;
    const Coverage original = s->selection ? readSelection(s->selection, {0, 0, s->width, s->height}) : Coverage{};
    for (int y = 0; y < *height; ++y)
        for (int x = 0; x < *width; ++x) {
            float rgba[4];
            colorRangeAt(*s, scale, x, y, rgba);
            double value = colorRangeCoverage(rgba, o);
            const float was = s->selection ? original.at(std::min(s->width - 1, int(x / scale)), std::min(s->height - 1, int(y / scale))) : 0.f;
            if (o->operation == 1) value = std::max(double(was), value);
            else if (o->operation == 2) value = std::max(0.0, was - value);
            else if (o->operation == 3) value = std::min(double(was), value);
            mask[std::size_t(y) * std::size_t(*width) + std::size_t(x)] = (unsigned char)std::clamp(std::lround(value * 255), 0L, 255L);
        }
    return mask;
}
#endif

int oma_color_range_apply(void *session, const OmaColorRangeOptions *o);
#if BRIDGE_HERE
int oma_color_range_apply(void *session, const OmaColorRangeOptions *o) {
    auto *s = static_cast<ColorRangeSession *>(session);
    if (!colorRangeValid(s, o) || !colorRangeCurrent(s) || (o->mode == 0 && !o->positive_count)) return 1;
    const unsigned progress = oma_core_progress_begin("Color Range", 1);
    struct End { unsigned t; ~End() { oma_core_progress_end(t); } } end{progress};
    Coverage shape(Rect{0, 0, s->width, s->height});
    std::vector<float> row(std::size_t(s->width) * 4);
    for (int y = 0; y < s->height; ++y) {
        if (y % 64 == 0) {
            oma_core_progress_step(.9 * (y + 1) / s->height + .05);
            if (oma_progress_cancelled()) return 2;
        }
        s->source.read({0, y, s->width, 1}, row.data());
        for (int x = 0; x < s->width; ++x) shape.ref(x, y) = colorRangeCoverage(&row[std::size_t(x) * 4], o);
    }
    oma_core_progress_step(.97);
    if (oma_progress_cancelled()) return 2;
    const DocumentState &st = doc()->state();
    const SelectOp op = o->operation == 1 ? SelectOp::Add : o->operation == 2 ? SelectOp::Subtract : o->operation == 3 ? SelectOp::Intersect : SelectOp::Replace;
    return selectionStep("Color Range", combine(st.selection, st.width, st.height, shape, op)) ? 1 : 0;
}
#endif

}  // extern "C"
