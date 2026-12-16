// Free Transform's geometry and resampling: a projective map of the image plane (scale, rotate,
// skew, distort and perspective are all one), the rect its result lands in, and pixels drawn
// through it. The transform tools (bridge_transform.inc) build the map from the grid the person
// drags; this file knows nothing about layers.
#pragma once
#include <vector>

#include "resize.h"
#include "surface.h"

namespace oma::core::transform {

// x' = (m0 x + m1 y + m2) / w, y' = (m3 x + m4 y + m5) / w, w = m6 x + m7 y + m8.
struct Projective {
    double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    // False where the point goes to infinity.
    bool map(double x, double y, double *ox, double *oy) const;
    // The denominator: its sign tells which side of the horizon a point is on.
    double w(double x, double y) const { return m[6] * x + m[7] * y + m[8]; }
    bool inverse(Projective *out) const;
    // This map followed by after.
    Projective then(const Projective &after) const;
    bool affine() const;
    // The affine part as transformTextLayer takes it (x' = a0 x + a1 y + a2, y' = a3 x + a4 y + a5).
    void affine6(double a[6]) const;
    static Projective translation(double dx, double dy);
    // The map taking four points onto four others (x, y pairs, matching order). False when either
    // set is degenerate (three in a line).
    static bool fromPoints(const double from[8], const double to[8], Projective *out);
};

// A quad's corners in the grid's order: top left, top right, bottom left, bottom right.
// Convex and not folded (either winding: a flip is fine).
bool convexQuad(const double quad[8]);
// The corners of rect in grid order.
void rectQuad(const Rect &r, double quad[8]);

// Where a transformed rect's pixels go: 0 the quad's bounds (Adjust), 1 the source rect (Clip),
// 2 the largest upright rect inside the quad (Crop to result), 3 the largest of the source's
// aspect, centred (Crop with aspect). Empty when there is nothing to draw.
Rect targetRect(const Projective &map, const Rect &source, int clip);

// An immutable sampling source. RGBA is premultiplied once; successive maps
// can reuse it without rereading or converting the original layer.
class PreparedSource {
public:
    explicit PreparedSource(resize::Plane source);
    Rect rect() const { return pixels.rect(); }
private:
    resize::Plane pixels;
    friend bool warp(const PreparedSource &, float, const Projective &, int, const Rect &, resize::Plane *);
    friend bool warpToSurface(const PreparedSource &, const Projective &, int, const Rect &, Surface *);
};

// Pixels drawn through map into target. source: straight RGBA (4 channels) or grey (1). Outside
// the source, RGBA is clear and grey is exterior. method: resize::Method (Nearest, Bilinear,
// Bicubic; NoHalo and LoHalo draw as Bicubic). Reductions average several samples a pixel, so
// they never alias. False when the map cannot be inverted or the target is too big.
bool warp(const resize::Plane &source, float exterior, const Projective &map, int method, const Rect &target, resize::Plane *out);
bool warp(const PreparedSource &source, float exterior, const Projective &map, int method, const Rect &target, resize::Plane *out);

// Draw a prepared RGBA source into a new tiled surface. Local pixel (0, 0) is target's origin.
bool warpToSurface(const PreparedSource &source, const Projective &map, int method, const Rect &target, Surface *out);

}  // namespace oma::core::transform
