// The filters a pixel layer can run (Filter and Image > Adjustments on a layer), by the operation
// names and settings the interface has always used. Each rewrites the layer's pixels.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../colour.h"
#include "../surface.h"
#include "params.h"

namespace oma::core::filters {

struct PixelOp {
    const char *op;
    const char *title;
    std::vector<Param> params;   // key unused
    // Works on the document's encoded values (else on linear light).
    bool encoded = false;
    // Rewrites rgba, unassociated, over rect (row-major); it may grow rect. canvas is the document's
    // bounds; depth its bits. False, with a reason, when it cannot.
    std::function<bool(const std::vector<double> &values, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth, std::string *why)> run;
};

// The operation, null when there is none by that name.
const PixelOp *pixelOp(const std::string &op);
// Equalize's curve over the document's encoded values (index v * (size - 1)), measured from the
// image before it runs ("oma:equalize" works in bands and cannot measure it itself); empty after.
void setEqualizeCurve(std::vector<float> curve);

// Blur a linear, straight-alpha layer directly between its source and result tiles.
// Updates the canvas-space bounds when the result grows.
struct GaussianSurfaceTimes {
    double horizontalMs = 0, verticalMs = 0;
};
Surface gaussianBlurSurface(const Surface &source, Rect &bounds, double sx, double sy, bool clip,
                            GaussianSurfaceTimes *times = nullptr);

// The device takes straight linear pixels. Each tile includes the full support of both kernels.
// A refusal anywhere leaves the input surface and its bounds intact for the CPU fallback.
// An optional canvas-space region returns only that part of the normal output,
// with the original edge policy and full kernel neighbourhood preserved.
using GaussianDevice = std::function<bool(float *, int, int, double, double)>;
// Plan before allocating or reading pixels. False skips device staging; otherwise
// it supplies the maximum job dimensions allowed by the runtime's memory budget.
using GaussianPlan = std::function<bool(int, int, int &, int &)>;
// On the first device job the caller can supply the measured time of a full
// CPU render. The second tile has warm allocations and a compiled shader.
struct GaussianWarmup {
    double cpuMs = 0, secondTileMs = 0;
    std::int64_t remainingTiles = 0;
    bool finishOnCpu = false;
};
bool tryGaussianDevice(Surface &pixels, Rect &rect, const ColourEncoding &encoding, double sx, double sy, bool clip,
                       const GaussianDevice &device, const GaussianPlan &plan = {}, std::vector<float> *scratch = nullptr,
                       const Rect *region = nullptr, GaussianWarmup *warmup = nullptr);

// GEGL's Gaussian Blur: separable, on premultiplied linear values, one deviation per axis. With
// clip false the result grows past rect by the kernel's reach and reads transparency beyond it;
// with clip true it keeps rect and repeats its edge.
void geglGaussianBlur(std::vector<float> &rgba, Rect &rect, double deviationX, double deviationY, bool clip);

}  // namespace oma::core::filters
