// Image Size resampling kernels for plain buffers. The bridge (bridge_image.inc) applies
// them to every layer, mask and channel. Integer documents (8 and 16 bits) resample their
// channel codes (0..255, 0..32768) in the file's own encoding, colour and alpha apart,
// rounding and clipping after every pass; float documents resample their values. Nearest
// samples a common image grid; Bicubic uses the reference editor’s Q14 kernel on a 1/128
// grid, with a box pre-filter for severe reductions; Bilinear and every float resize use
// two taps above half size and whole-interval averages below.
#pragma once
#include <vector>

#include "surface.h"

namespace oma::core::resize {

enum Method { Nearest = 0, Bilinear = 1, Bicubic = 2, NoHalo = 3, LoHalo = 4 };

// The whole image's change of size: everything is sampled on this grid.
struct Grid {
    int sourceW = 0, sourceH = 0, targetW = 0, targetH = 0;
    double sx = 1, sy = 1;
    Method method = Bicubic;
    int quantum = 0;   // 255 or 32768 for an integer document; 0 for float
    Grid(int sw, int sh, int tw, int th, Method m, int q)
        : sourceW(sw), sourceH(sh), targetW(tw), targetH(th), sx(double(tw) / sw), sy(double(th) / sh), method(m), quantum(q) {}
};

// An image-coordinate edge on the new grid, rounded down or up; exact for whole numbers.
double edge(const Grid &g, double v, bool horizontal, bool up);
// A rect's place on the new grid, its edges rounded outwards. False when empty or out of range.
bool scaleRect(const Grid &g, const Rect &source, Rect *out);

// Pixels at an image position: straight RGBA (4 channels) or one value a pixel (a mask's grey).
struct Plane {
    int x = 0, y = 0, w = 0, h = 0, channels = 4;
    std::vector<float> v;
    Plane() = default;
    Plane(int x0, int y0, int width, int height, int c, float fill = 0)
        : x(x0), y(y0), w(width), h(height), channels(c), v(std::size_t(std::max(width, 0)) * std::max(height, 0) * c, fill) {}
    float *row(int r) { return v.data() + std::size_t(r) * w * channels; }
    const float *row(int r) const { return v.data() + std::size_t(r) * w * channels; }
    Rect rect() const { return {x, y, w, h}; }
};

// An upright or rotated Smart Object sampled in its integer parent's encoding, with
// the reference editor’s Bicubic Automatic placement kernel. Matrix rows are (sx, kx, tx), (ky, sy, ty).
bool placement(const Plane &source, const std::array<double, 6> &affine, int quantum, Plane *out);

// A layer's paint resized. bounds is the layer's rect (its storage); domain, when given, is the
// rect the paint and its linked mask share, which the paint is sampled across. The result's
// rect is the scaled domain or bounds. False when it cannot be done (out of memory, or values
// an integer document cannot hold: unbounded is then set).
bool paint(const Grid &g, const Plane &source, const Rect *domain, Plane *out, bool *unbounded);
// A raster mask resized across domain (its own rect when null), outside its pixels `exterior`.
// group: PSD keeps a white group mask white outside its scaled content.
bool mask(const Grid &g, const Plane &source, float exterior, const Rect *domain, Plane *out, bool *unbounded);
// The image's own rect at the new size, by the float kernels whatever the document: the
// selection and saved channels.
bool canvas(const Grid &g, const Plane &source, Plane *out);

// PSD paints colour into hidden pixels from the nearest visible one, so interpolation
// never pulls in a hidden colour. Straight RGBA; true when done.
bool fillHiddenColour(Plane &p);

}  // namespace oma::core::resize
