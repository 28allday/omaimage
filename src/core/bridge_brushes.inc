// The brush library: the stock tips and the user's own (.vbr .gbr .gih, and .abr) in the
// profile's brushes folder, the Brushes panel's editors, and the tip the paint tools use.
// Included at the end of bridge_core.cpp, after bridge_library.inc and before bridge_paint.inc.

#include "brushes.h"

namespace oma::core {
using BrushEntry = Resource<Brush>;
using BrushEntryPtr = std::shared_ptr<const BrushEntry>;
}  // namespace oma::core

namespace bridge {

inline std::string brushBytes(const Brush &brush) {
    switch (brush.kind) {
    case Brush::Generated: return writeVbr(brush);
    case Brush::Bitmap: return writeGbr(brush.bitmap, brush.name);
    default: return writeGih(brush);
    }
}

template <>
struct Traits<Brush> {
    static constexpr const char *folder = "brushes", *noun = "brush";
    static constexpr const char *unreadable = "That file holds no brushes OmaImage can read (.vbr, .gbr, .gih or .abr).";
    static const std::string &name(const Brush &b) { return b.name; }
    static void rename(Brush &b, const std::string &name) {
        b.name = name;
        if (b.kind == Brush::Bitmap) b.bitmap.name = name;
    }
    static std::vector<Brush> read(const fs::path &path) {
        std::string bytes;
        return readWhole(path, &bytes) ? readBrushFile(bytes, lowerExtension(path), path.stem().string()) : std::vector<Brush>{};
    }
    static std::string write(const Brush &b) { return brushBytes(b); }
    static const char *extension(const Brush &b) { return brushExtension(b); }
    static bool sameKind(const Brush &a, const Brush &b) { return a.kind == b.kind; }
    static std::vector<Brush> stock() { return stockBrushes(); }
};

inline Library<Brush> g_brushes;

inline BrushEntryPtr brushAt(int i) { return g_brushes.at(i); }
inline int brushIndex(const BrushEntryPtr &entry) { return g_brushes.index(entry); }

// The tip a paint stroke uses.
inline std::shared_ptr<const BrushEntry> paintingBrush() { return g_brushes.get().current; }

// A frame of an entry, prepared for painting.
inline std::shared_ptr<const TipImage> tipImage(const BrushEntry &entry, int frame) {
    const Brush &b = entry.data;
    const BrushBitmap *bitmap = b.kind == Brush::Bitmap ? &b.bitmap : b.kind == Brush::Pipe && frame < int(b.pipe.frames.size()) ? &b.pipe.frames[std::size_t(frame)] : nullptr;
    if (!bitmap || !bitmap->valid()) return nullptr;
    if (entry.images.size() <= std::size_t(frame)) entry.images.resize(std::size_t(frame) + 1);
    auto &image = entry.images[std::size_t(frame)];
    if (!image) image = std::make_shared<TipImage>(bitmap->width, bitmap->height, bitmap->mask.data(), bitmap->colour() ? bitmap->rgb.data() : nullptr);
    return image;
}

inline void selectBrush(const BrushEntryPtr &entry) {
    g_brushes.get().current = entry;
    // The tip comes at its own size, spacing and hardness, as a PSD preset does.
    const Brush &b = entry->data;
    double size = 1;
    switch (b.kind) {
    case Brush::Generated: size = 2 * b.generated.radius; break;
    case Brush::Bitmap: size = std::max(b.bitmap.width, b.bitmap.height); break;
    case Brush::Pipe: size = b.pipe.frames.empty() ? 1 : std::max(b.pipe.frames[0].width, b.pipe.frames[0].height); break;
    }
    oma_brush_set_size(size);
    oma_brush_set_spacing(b.spacing() / 100.0);
    oma_brush_set_hardness(b.kind == Brush::Generated ? b.generated.hardness : 1.0);
}

// A bitmap tip's pixels fitted inside max_w by max_h, as premultiplied BGRA (mask-only tips black).
inline void tipThumbnail(const BrushBitmap &bitmap, bool colours, int maxW, int maxH, unsigned char *dest, int *outW, int *outH) {
    const double scale = std::min({1.0, double(maxW) / bitmap.width, double(maxH) / bitmap.height});
    const int w = std::max(1, int(std::lround(bitmap.width * scale))), h = std::max(1, int(std::lround(bitmap.height * scale)));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // The mean of the source pixels this one covers.
            const int sx0 = x * bitmap.width / w, sx1 = std::max(sx0 + 1, (x + 1) * bitmap.width / w);
            const int sy0 = y * bitmap.height / h, sy1 = std::max(sy0 + 1, (y + 1) * bitmap.height / h);
            double a = 0, rgb[3] = {0, 0, 0};
            for (int sy = sy0; sy < sy1; ++sy)
                for (int sx = sx0; sx < sx1; ++sx) {
                    const std::size_t i = std::size_t(sy) * bitmap.width + sx;
                    const double m = bitmap.mask[i] / 255.0;
                    a += m;
                    if (colours && bitmap.colour())
                        for (int k = 0; k < 3; ++k) rgb[k] += m * bitmap.rgb[i * 3 + std::size_t(k)];
                }
            const double n = double(sx1 - sx0) * (sy1 - sy0);
            unsigned char *p = dest + (std::size_t(y) * w + x) * 4;
            p[0] = (unsigned char)std::lround(rgb[2] / n);
            p[1] = (unsigned char)std::lround(rgb[1] / n);
            p[2] = (unsigned char)std::lround(rgb[0] / n);
            p[3] = (unsigned char)std::lround(a / n * 255);
        }
    *outW = w;
    *outH = h;
}

// What a brush looks like as one bitmap: a parametric tip rendered, a multi-tip brush's first frame.
inline BrushBitmap brushFace(const Brush &b) {
    switch (b.kind) {
    case Brush::Generated: return renderGenerated(b.generated, b.name);
    case Brush::Bitmap: return b.bitmap;
    default: return b.pipe.frames.empty() ? BrushBitmap{} : b.pipe.frames.front();
    }
}

}  // namespace

// A private tip the Brushes panel edits; the library changes only when it is saved.
struct OmaBrushEditor {
    Brush tip;
    BrushEntryPtr source;
    int index[4] = {0, 0, 0, 0};   // a multi-tip preview's place on each axis
    std::mt19937 random{1};
};

namespace bridge {

inline bool editorBitmap(const OmaBrushEditor *e) { return e && e->tip.kind == Brush::Bitmap; }
inline bool editorPipe(const OmaBrushEditor *e) { return e && e->tip.kind == Brush::Pipe; }

// A multi-tip draft's frames and layout, applied whole or not at all.
inline int setPipe(OmaBrushEditor *e, std::vector<BrushBitmap> frames, int dimension, const int *rank, const int *select) {
    if (!pipeFramesValid(frames) || !pipeLayoutValid(int(frames.size()), dimension, rank, select)) return 1;
    BrushPipe &pipe = e->tip.pipe;
    pipe.frames = std::move(frames);
    pipe.dimension = dimension;
    for (int i = 0; i < 4; ++i) {
        pipe.rank[i] = i < dimension ? rank[i] : 1;
        pipe.select[i] = i < dimension ? select[i] : PipeConstant;
        e->index[i] = 0;
    }
    return 0;
}

}  // namespace

extern "C" {

// ---- editing a brush ----
int oma_brush_editable(int i);
#if BRIDGE_HERE
int oma_brush_editable(int i) { return brushAt(i) ? 1 : 0; }
#endif
int oma_brush_is_bitmap(int i);
#if BRIDGE_HERE
int oma_brush_is_bitmap(int i) {
    const BrushEntryPtr entry = brushAt(i);
    return entry && entry->data.kind == Brush::Bitmap;
}
#endif
int oma_brush_is_pipe(int i);
#if BRIDGE_HERE
int oma_brush_is_pipe(int i) {
    const BrushEntryPtr entry = brushAt(i);
    return entry && entry->data.kind == Brush::Pipe;
}
#endif

OmaBrushEditor *oma_brush_editor_new(int i);
#if BRIDGE_HERE
OmaBrushEditor *oma_brush_editor_new(int i) {
    auto *e = new OmaBrushEditor;
    if (i == -1) {
        e->tip.kind = Brush::Generated;
        e->tip.name = "Custom Brush";
        return e;
    }
    const BrushEntryPtr entry = brushAt(i);
    if (!entry || (entry->data.kind == Brush::Pipe && !pipeFramesValid(entry->data.pipe.frames))) {
        delete e;
        return nullptr;
    }
    e->source = entry;
    e->tip = entry->data;
    return e;
}
#endif
OmaBrushEditor *oma_brush_editor_clone(OmaBrushEditor *e);
#if BRIDGE_HERE
OmaBrushEditor *oma_brush_editor_clone(OmaBrushEditor *e) { return e ? new OmaBrushEditor(*e) : nullptr; }
#endif
void oma_brush_editor_free(OmaBrushEditor *e);
#if BRIDGE_HERE
void oma_brush_editor_free(OmaBrushEditor *e) { delete e; }
#endif

OmaBrushEditor *oma_brush_editor_from_mask(const unsigned char *mask, int w, int h, int spacing);
#if BRIDGE_HERE
OmaBrushEditor *oma_brush_editor_from_mask(const unsigned char *mask, int w, int h, int spacing) {
    if (!mask || w < 1 || h < 1 || w > 4096 || h > 4096 || spacing < 1 || spacing > 500) return nullptr;
    auto *e = new OmaBrushEditor;
    e->tip.kind = Brush::Bitmap;
    e->tip.name = e->tip.bitmap.name = "Image Brush";
    e->tip.bitmap.width = w;
    e->tip.bitmap.height = h;
    e->tip.bitmap.spacing = spacing;
    e->tip.bitmap.mask.assign(mask, mask + std::size_t(w) * h);
    return e;
}
#endif
int oma_brush_editor_set_spacing(OmaBrushEditor *e, int spacing);
#if BRIDGE_HERE
int oma_brush_editor_set_spacing(OmaBrushEditor *e, int spacing) {
    if (!e || spacing < 1 || spacing > 500) return 1;
    switch (e->tip.kind) {
    case Brush::Generated: e->tip.generated.spacing = spacing; break;
    case Brush::Bitmap: e->tip.bitmap.spacing = spacing; break;
    case Brush::Pipe:
        e->tip.pipe.spacing = spacing;
        for (BrushBitmap &frame : e->tip.pipe.frames) frame.spacing = spacing;
        break;
    }
    return 0;
}
#endif
// Only a brush still in the library, in the brushes folder and in its own native format.
int oma_brush_editor_can_update(OmaBrushEditor *e);
#if BRIDGE_HERE
int oma_brush_editor_can_update(OmaBrushEditor *e) { return e && g_brushes.canUpdate(e->source, e->tip); }
#endif
unsigned char *oma_brush_editor_pixels(OmaBrushEditor *e, int *w, int *h, int *color, int *spacing);
#if BRIDGE_HERE
unsigned char *oma_brush_editor_pixels(OmaBrushEditor *e, int *w, int *h, int *color, int *spacing) {
    if (!editorBitmap(e) || !w || !h || !color || !spacing) return nullptr;
    const BrushBitmap &b = e->tip.bitmap;
    if (!b.valid() || b.width > 4096 || b.height > 4096) return nullptr;
    const std::size_t count = std::size_t(b.width) * b.height;
    auto *rgba = static_cast<unsigned char *>(std::malloc(count * 4));
    if (!rgba) return nullptr;
    for (std::size_t i = 0; i < count; ++i) {
        for (int k = 0; k < 3; ++k) rgba[i * 4 + std::size_t(k)] = b.colour() ? b.rgb[i * 3 + std::size_t(k)] : 0;
        rgba[i * 4 + 3] = b.mask[i];
    }
    *w = b.width;
    *h = b.height;
    *color = b.colour();
    *spacing = b.spacing;
    return rgba;
}
#endif
int oma_brush_editor_replace(OmaBrushEditor *e, const unsigned char *rgba, int w, int h, int color);
#if BRIDGE_HERE
int oma_brush_editor_replace(OmaBrushEditor *e, const unsigned char *rgba, int w, int h, int color) {
    if (!editorBitmap(e) || !rgba || w < 1 || h < 1 || w > 4096 || h > 4096) return 1;
    BrushBitmap &b = e->tip.bitmap;
    const std::size_t count = std::size_t(w) * h;
    b.width = w;
    b.height = h;
    b.mask.resize(count);
    b.rgb.assign(color ? count * 3 : 0, 0);
    for (std::size_t i = 0; i < count; ++i) {
        b.mask[i] = rgba[i * 4 + 3];
        if (color) std::copy_n(rgba + i * 4, 3, &b.rgb[i * 3]);
    }
    return 0;
}
#endif
void oma_brush_editor_get(OmaBrushEditor *e, OmaBrushSpec *s);
#if BRIDGE_HERE
void oma_brush_editor_get(OmaBrushEditor *e, OmaBrushSpec *s) {
    if (!e || !s || e->tip.kind != Brush::Generated) return;
    const GeneratedBrush &g = e->tip.generated;
    s->shape = g.shape;
    s->spikes = g.spikes;
    s->spacing = g.spacing;
    s->diameter = 2 * g.radius;
    s->hardness = g.hardness;
    s->aspect = g.aspect;
    s->angle = g.angle;
}
#endif
int oma_brush_editor_set(OmaBrushEditor *e, const OmaBrushSpec *s);
#if BRIDGE_HERE
int oma_brush_editor_set(OmaBrushEditor *e, const OmaBrushSpec *s) {
    if (!e || !s || e->tip.kind != Brush::Generated || s->shape < 0 || s->shape > 2 || s->spikes < 2 || s->spikes > 20 ||
        s->spacing < 1 || s->spacing > 500 || !std::isfinite(s->diameter) || s->diameter < 0.2 || s->diameter > 8000 ||
        !std::isfinite(s->hardness) || s->hardness < 0 || s->hardness > 1 || !std::isfinite(s->aspect) || s->aspect < 1 ||
        s->aspect > 20 || !std::isfinite(s->angle) || s->angle < 0 || s->angle > 180)
        return 1;
    GeneratedBrush &g = e->tip.generated;
    g.shape = s->shape;
    g.spikes = s->spikes;
    g.spacing = s->spacing;
    g.radius = s->diameter / 2;
    g.hardness = s->hardness;
    g.aspect = s->aspect;
    g.angle = s->angle;
    return 0;
}
#endif
// The tip's coverage fitted inside max_size, premultiplied BGRA in black.
int oma_brush_editor_preview(OmaBrushEditor *e, int maxSize, unsigned char *dest, int *w, int *h);
#if BRIDGE_HERE
int oma_brush_editor_preview(OmaBrushEditor *e, int maxSize, unsigned char *dest, int *w, int *h) {
    if (!e || !dest || !w || !h || maxSize < 1 || maxSize > 512) return 1;
    const BrushBitmap face = brushFace(e->tip);
    if (!face.valid()) return 1;
    tipThumbnail(face, false, maxSize, maxSize, dest, w, h);
    return 0;
}
#endif
int oma_brush_editor_save(OmaBrushEditor *e, const char *name, int asCopy, char *message, int messageSize);
#if BRIDGE_HERE
int oma_brush_editor_save(OmaBrushEditor *e, const char *name, int asCopy, char *message, int messageSize) {
    if (!e) {
        say(message, messageSize, "There is no brush to save.");
        return -1;
    }
    const BrushEntryPtr saved = g_brushes.save(e->tip, e->source, asCopy != 0, name, message, messageSize);
    if (!saved) return -1;
    selectBrush(saved);
    return brushIndex(saved);
}
#endif

// Recovery snapshots: a new private native file, and a scratch draft read back from one.
const char *oma_brush_editor_extension(OmaBrushEditor *e);
#if BRIDGE_HERE
const char *oma_brush_editor_extension(OmaBrushEditor *e) { return e ? brushExtension(e->tip) : ""; }
#endif
int oma_brush_editor_checkpoint(OmaBrushEditor *e, const char *path, char *message, int size);
#if BRIDGE_HERE
int oma_brush_editor_checkpoint(OmaBrushEditor *e, const char *path, char *message, int size) {
    say(message, size, "");
    if (!e || !path || path[0] != '/' || lowerExtension(path) != brushExtension(e->tip)) {
        say(message, size, "Choose a new native file for this resource snapshot.");
        return 1;
    }
    Brush copy = e->tip;
    if (copy.name.empty()) copy.name = "Recovery draft";
    if (!writeExclusive(path, brushBytes(copy))) {
        say(message, size, "The resource snapshot could not be written.");
        return 1;
    }
    return 0;
}
#endif
OmaBrushEditor *oma_brush_editor_restore(const char *path, char *message, int size);
#if BRIDGE_HERE
OmaBrushEditor *oma_brush_editor_restore(const char *path, char *message, int size) {
    say(message, size, "");
    std::string bytes;
    std::vector<Brush> brushes;
    if (readSnapshot(path, {".vbr", ".gbr", ".gih"}, &bytes)) brushes = readBrushFile(bytes, lowerExtension(path), fs::path(path).stem().string());
    if (brushes.size() != 1) {
        say(message, size, "The resource snapshot is incomplete, too large or invalid.");
        return nullptr;
    }
    const Brush &brush = brushes.front();
    if ((brush.kind == Brush::Pipe && !pipeFramesValid(brush.pipe.frames)) ||
        (brush.kind == Brush::Bitmap && (brush.bitmap.width > 4096 || brush.bitmap.height > 4096))) {
        say(message, size, "This brush snapshot exceeds the editor limits.");
        return nullptr;
    }
    auto *e = new OmaBrushEditor;
    e->tip = brush;
    return e;
}
#endif

// ---- multi-tip brushes ----
// A new multi-tip draft holding one frame: a bitmap tip, or a parametric tip as its mask.
OmaBrushEditor *oma_brush_pipe_new(int index);
#if BRIDGE_HERE
OmaBrushEditor *oma_brush_pipe_new(int index) {
    const BrushEntryPtr entry = brushAt(index);
    if (!entry || entry->data.kind == Brush::Pipe) return nullptr;
    BrushBitmap frame = brushFace(entry->data);
    if (!frame.valid() || frame.width > 4096 || frame.height > 4096) return nullptr;
    frame.name = entry->data.name;
    auto *e = new OmaBrushEditor;
    e->tip.kind = Brush::Pipe;
    e->tip.name = "Multi-tip Brush";
    e->tip.pipe.spacing = frame.spacing;
    const int rank = 1, select = PipeIncremental;
    if (setPipe(e, {frame}, 1, &rank, &select)) {
        delete e;
        return nullptr;
    }
    return e;
}
#endif
int oma_brush_pipe_count(OmaBrushEditor *e);
#if BRIDGE_HERE
int oma_brush_pipe_count(OmaBrushEditor *e) { return editorPipe(e) ? int(e->tip.pipe.frames.size()) : 0; }
#endif
OmaBrushEditor *oma_brush_pipe_frame(OmaBrushEditor *e, int i);
#if BRIDGE_HERE
OmaBrushEditor *oma_brush_pipe_frame(OmaBrushEditor *e, int i) {
    if (!editorPipe(e) || i < 0 || i >= int(e->tip.pipe.frames.size()) || !pipeFramesValid(e->tip.pipe.frames)) return nullptr;
    auto *frame = new OmaBrushEditor;
    frame->tip.kind = Brush::Bitmap;
    frame->tip.bitmap = e->tip.pipe.frames[std::size_t(i)];
    if (frame->tip.bitmap.name.empty()) frame->tip.bitmap.name = "Frame";
    frame->tip.name = frame->tip.bitmap.name;
    return frame;
}
#endif
int oma_brush_pipe_get_layout(OmaBrushEditor *e, int *ranks, int *modes);
#if BRIDGE_HERE
int oma_brush_pipe_get_layout(OmaBrushEditor *e, int *ranks, int *modes) {
    if (!editorPipe(e) || !ranks || !modes) return 0;
    const BrushPipe &p = e->tip.pipe;
    for (int i = 0; i < p.dimension; ++i) {
        ranks[i] = p.rank[i];
        modes[i] = p.select[i];
    }
    return p.dimension;
}
#endif
int oma_brush_pipe_set_layout(OmaBrushEditor *e, int dimensions, const int *ranks, const int *modes);
#if BRIDGE_HERE
int oma_brush_pipe_set_layout(OmaBrushEditor *e, int dimensions, const int *ranks, const int *modes) {
    if (!editorPipe(e)) return 1;
    return setPipe(e, e->tip.pipe.frames, dimensions, ranks, modes);
}
#endif
// Replaces frame index, or appends with -1. A layout of several axes never changes implicitly:
// 2 asks for one sequence first.
int oma_brush_pipe_set_frame(OmaBrushEditor *e, int index, OmaBrushEditor *frame);
#if BRIDGE_HERE
int oma_brush_pipe_set_frame(OmaBrushEditor *e, int index, OmaBrushEditor *frame) {
    if (!editorPipe(e) || !editorBitmap(frame) || index < -1 || index >= int(e->tip.pipe.frames.size())) return 1;
    BrushPipe &p = e->tip.pipe;
    if (index < 0 && p.dimension > 1) return 2;
    std::vector<BrushBitmap> frames = p.frames;
    BrushBitmap added = frame->tip.bitmap;
    if (added.name.empty()) added.name = "Frame";
    int rank[4], select[4];
    std::copy_n(p.rank, 4, rank);
    std::copy_n(p.select, 4, select);
    if (index < 0) {
        frames.push_back(std::move(added));
        rank[0] = int(frames.size());
    } else {
        frames[std::size_t(index)] = std::move(added);
    }
    return setPipe(e, std::move(frames), p.dimension, rank, select);
}
#endif
int oma_brush_pipe_remove(OmaBrushEditor *e, int index);
#if BRIDGE_HERE
int oma_brush_pipe_remove(OmaBrushEditor *e, int index) {
    if (!editorPipe(e) || index < 0 || index >= int(e->tip.pipe.frames.size()) || e->tip.pipe.frames.size() < 2) return 1;
    BrushPipe &p = e->tip.pipe;
    if (p.dimension > 1) return 2;
    std::vector<BrushBitmap> frames = p.frames;
    frames.erase(frames.begin() + index);
    const int rank = int(frames.size()), select = p.select[0];
    return setPipe(e, std::move(frames), 1, &rank, &select);
}
#endif
int oma_brush_pipe_move(OmaBrushEditor *e, int from, int to);
#if BRIDGE_HERE
int oma_brush_pipe_move(OmaBrushEditor *e, int from, int to) {
    if (!editorPipe(e)) return 1;
    BrushPipe &p = e->tip.pipe;
    const int n = int(p.frames.size());
    if (from < 0 || to < 0 || from >= n || to >= n) return 1;
    std::vector<BrushBitmap> frames = p.frames;
    BrushBitmap moving = std::move(frames[std::size_t(from)]);
    frames.erase(frames.begin() + from);
    frames.insert(frames.begin() + to, std::move(moving));
    return setPipe(e, std::move(frames), p.dimension, p.rank, p.select);
}
#endif
int oma_brush_pipe_spacing(OmaBrushEditor *e);
#if BRIDGE_HERE
int oma_brush_pipe_spacing(OmaBrushEditor *e) { return editorPipe(e) ? e->tip.pipe.spacing : 25; }
#endif
int oma_brush_pipe_set_spacing(OmaBrushEditor *e, int spacing);
#if BRIDGE_HERE
int oma_brush_pipe_set_spacing(OmaBrushEditor *e, int spacing) {
    return editorPipe(e) ? oma_brush_editor_set_spacing(e, spacing) : 1;
}
#endif
int oma_brush_pipe_pick(OmaBrushEditor *e, double pressure, double direction, double velocity, double xtilt, double ytilt, int reset);
#if BRIDGE_HERE
int oma_brush_pipe_pick(OmaBrushEditor *e, double pressure, double direction, double velocity, double xtilt, double ytilt, int reset) {
    if (!editorPipe(e) || !std::isfinite(pressure) || !std::isfinite(direction) || !std::isfinite(velocity) || !std::isfinite(xtilt) ||
        !std::isfinite(ytilt))
        return -1;
    if (reset) std::fill(std::begin(e->index), std::end(e->index), 0);
    const PipeInput input{std::clamp(pressure, 0.0, 1.0), std::clamp(direction, 0.0, 1.0), std::clamp(velocity, 0.0, 1.0),
                          std::clamp(xtilt, -1.0, 1.0), std::clamp(ytilt, -1.0, 1.0)};
    return pipePick(e->tip.pipe, e->index, input, e->random);
}
#endif

float *oma_brush_capture(int selection, int *w, int *h, char *message, int size);
#if BRIDGE_HERE
float *oma_brush_capture(int selection, int *w, int *h, char *message, int size) {
    return captureImage(selection, true, w, h, message, size);
}
#endif

}  // extern "C"
