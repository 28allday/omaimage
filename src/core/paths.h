// Paths as PSD keeps them: path records (26 bytes each, points as 8.24 fractions of the
// canvas, y before x), the same records a vector mask holds. A document's paths are stored as
// those records, so they follow Image Size as the reference editor’s do and save as they are; editing
// decodes them into strokes of knots in image pixels and encodes them again.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace oma::core::paths {

struct Knot {
    double inX = 0, inY = 0;        // the handle coming into the anchor
    double x = 0, y = 0;            // the anchor
    double outX = 0, outY = 0;      // the handle leaving it
    bool linked = true;             // smooth: its handles move together
};

struct Stroke {                     // the reference editor’s subpath
    std::vector<Knot> knots;
    bool closed = false;
    int operation = 1;              // the subpath's shape operation as a vector mask keeps it (0 exclude, 1 add,
                                    // 2 subtract, 3 intersect); -1 continues the previous shape
};

struct Decoded {
    std::vector<Stroke> strokes;
    bool initialFill = false;       // the initial-fill record (selector 8): starts full
    bool hasFillRule = false;       // the file had a fill-rule record (selector 6)
    std::vector<uint8_t> clipboard; // its clipboard record (selector 7), as read; empty when none
};

// False when the records are damaged. A fraction is of a canvas width x height.
bool decode(const uint8_t *data, std::size_t size, int width, int height, Decoded &out);
// The records for strokes on that canvas: a fill-rule record first, as The reference writer writes,
// the initial-fill and clipboard records when the decoded path had them, then each subpath.
std::vector<uint8_t> encode(const Decoded &path, int width, int height);

// A point quantized as the records store it: what an encoded point decodes to.
double onGrid(double v, int size);

// Coverage of the path over the canvas (0..1 per pixel, width x height): its closed shapes, as
// a selection or a fill makes it. Open strokes are closed straight back to their first anchor,
// as the reference editor’s Fill Path and Make Selection close them. False when nothing has an area.
bool coverage(const Decoded &path, int width, int height, std::vector<float> &out);

// Every point taken through map (image pixels) and the fractions taken of a new canvas: Canvas
// Size, Crop, rotating and flipping the canvas. Image Size needs nothing: the fractions scale.
std::vector<uint8_t> mapped(const uint8_t *data, std::size_t size, const std::function<void(double &x, double &y)> &map,
                            int fromWidth, int fromHeight, int toWidth, int toHeight);

// The polyline of one stroke (curves flattened), image pixels, for the overlay and snapping.
std::vector<double> polyline(const Stroke &stroke);
// The nearest point on any stroke to (x, y); false when the path has none.
bool nearest(const Decoded &path, double x, double y, double &nx, double &ny);

}  // namespace oma::core::paths
