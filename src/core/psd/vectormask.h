// Draws a layer's vector mask from its path records (vmsk, vsms) when PSD saved
// no render of it, and applies the mask parameters.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace oma::psd {

struct VectorMask {
    int x = 0, y = 0, width = 0, height = 0;     // the drawn area, in image coordinates
    std::vector<float> coverage;                 // width*height
    float outside = 0.f;                         // value beyond that area
    bool disabled = false;
};

struct VectorBounds {
    double left, top, right, bottom;
};

// Geometric bounds of the authored path in document coordinates, including cubic extrema.
std::optional<VectorBounds> vectorPathBounds(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight);

// the reference editor’s 1/32-pixel path bounds, including quantization while finding cubic extrema.
std::optional<VectorBounds> quantizedVectorPathBounds(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight);

// False when the records are damaged or hold no path.
bool rasterizeVectorMask(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight, VectorMask &out);

// Coverage of a byte-depth solid fill inside its finite vectorPathBounds, clipped to the canvas.
bool rasterizeByteSolidFill(const uint8_t *data, std::size_t size, int documentWidth, int documentHeight,
                            const VectorBounds &bounds, VectorMask &out, bool pixelAligned = false);

// A vmsk or vsms block's path moved by (dx, dy) pixels on a document of that size: every point,
// and the clipboard record's bounds. The flags and other records stay as they are.
std::vector<uint8_t> translatedVectorMask(const uint8_t *data, std::size_t size, double dx, double dy, int documentWidth, int documentHeight);

// the reference editor’s parameters: feather is a Gaussian blur of that sigma, then
// mask' = 1 - density * (1 - mask). The plane grows to hold the blur's reach.
void applyMaskParameters(std::vector<float> &plane, int &x, int &y, int &width, int &height, float outside, double density, double feather);

}  // namespace oma::psd
