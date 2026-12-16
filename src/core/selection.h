// A document's selection: how much of each canvas pixel is selected, 0..1. It is held in the red
// samples of a canvas-sized Surface, so undo states share its tiles like any layer's; nothing
// outside the canvas is ever selected. A document with nothing selected holds none at all.
#pragma once
#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

#include "surface.h"

namespace oma::core {

using SelectionPtr = std::shared_ptr<const Surface>;

// How a new shape meets the selection already there.
enum class SelectOp { Replace = 0, Add = 1, Subtract = 2, Intersect = 3 };

// Coverage over a rect, row by row; zero outside it.
struct Coverage {
    Rect rect;
    std::vector<float> values;
    Coverage() = default;
    explicit Coverage(const Rect &r) : rect(r), values(std::size_t(std::max(r.w, 0)) * std::max(r.h, 0), 0.f) {}
    float at(int x, int y) const {
        x -= rect.x;
        y -= rect.y;
        return x >= 0 && y >= 0 && x < rect.w && y < rect.h ? values[std::size_t(y) * rect.w + x] : 0.f;
    }
    float &ref(int x, int y) { return values[std::size_t(y - rect.y) * rect.w + (x - rect.x)]; }
};

// Polls for cancellation during long work: true stops it.
using Cancelled = std::function<bool()>;

// The box holding the positive samples of a coverage channel (red for a selection, alpha for paint).
Rect coverageBounds(const Surface &surface, int channel);
Rect selectionBounds(const SelectionPtr &selection);
// How selected one pixel is; 0 outside the canvas or with no selection.
float selectionValue(const SelectionPtr &selection, int x, int y);
// The selection's coverage over rect (zero where nothing is selected).
Coverage readSelection(const SelectionPtr &selection, const Rect &rect);
// A selection of the canvas from coverage; null when nothing ends up selected.
SelectionPtr makeSelection(int width, int height, const Coverage &coverage);

// Shapes, clipped to the canvas. Antialiased edges have fractional coverage.
Coverage rectangleShape(double x, double y, double w, double h, int width, int height);
Coverage ellipseShape(double x, double y, double w, double h, bool antialias, int width, int height);
// A closed outline (x, y pairs), filled even-odd as a lasso fills it.
Coverage polygonShape(const std::vector<double> &points, bool antialias, int width, int height);

// The selection after shape meets it under op.
SelectionPtr combine(const SelectionPtr &selection, int width, int height, const Coverage &shape, SelectOp op);
SelectionPtr selectAll(int width, int height);
SelectionPtr invertSelection(const SelectionPtr &selection, int width, int height);

// Select > Modify. Each acts on the canvas, outside of which nothing is selected.
SelectionPtr growSelection(const SelectionPtr &selection, int width, int height, int radius);
SelectionPtr shrinkSelection(const SelectionPtr &selection, int width, int height, int radius);
// style: 0 hard, 1 smooth, 2 feathered.
SelectionPtr borderSelection(const SelectionPtr &selection, int width, int height, int radius, int style);
SelectionPtr featherSelection(const SelectionPtr &selection, int width, int height, double radius);
// Hard edges: what is more than half selected becomes selected, the rest not.
SelectionPtr sharpenSelection(const SelectionPtr &selection, int width, int height);
// A circular median of the coverage; the canvas edge repeats outward, so a full selection stays
// full. False when cancelled.
bool smoothSelection(const SelectionPtr &selection, int width, int height, int radius, SelectionPtr *out,
                     const Cancelled &cancelled = {});

// The coverage blurred: a Gaussian whose deviation is radius / 3.5, outside counting as zero.
void featherCoverage(Coverage &coverage, double radius);

// Selecting by colour. A source hands over one canvas row at a time: width unassociated RGBA
// floats for row y, transparent where it has nothing. Workers call it from several threads.
using RowSource = std::function<void(int y, float *rgba)>;

// The Magic Wand. tolerance is in the source's own values (the reference editor’s 0..255 over 255).
struct WandSettings {
    double tolerance = 32.0 / 255;
    bool antialias = true, transparent = true, diagonal = false, contiguous = true;
    // Paint Bucket and Magic Eraser use the full colour falloff as paint opacity.
    bool painting = false;
};
// How each canvas pixel matches the colour at (x, y): the largest channel difference against the
// tolerance. Only full matches connect to the seed. Antialiasing can add up to one pixel of
// partial coverage outside that region. Transparent pixels match only a transparent seed,
// and only with transparent set.
Coverage wandRegion(const RowSource &source, int width, int height, int x, int y, const WandSettings &settings);

// Select > Grow and Select > Similar. The colours under pixels at least half selected are the
// seeds; a visible pixel within tolerance of any seed (each channel, in the source's values) joins
// at its own opacity, and what was selected stays as it was. Grow (contiguous) keeps only what
// joins the selection through such pixels. 0 done, 1 no seed colour (nothing visible under the
// selection), 2 cancelled, 3 out of working memory.
int extendByColour(const SelectionPtr &selection, const RowSource &source, int width, int height, bool contiguous,
                   double tolerance, bool diagonal, SelectionPtr *out, const Cancelled &cancelled = {});

}  // namespace oma::core
