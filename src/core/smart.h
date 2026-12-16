// Smart Objects drawn from their source: the source decoded once (an embedded PSD composited by
// this engine, other formats by the image reader the application links), then sampled into its
// placement (the corner quad, perspective included).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "document.h"

namespace oma::core::smart {

// Straight RGBA in sourceEncoding when present, otherwise in linear working light.
struct Decoded {
    int width = 0, height = 0;
    std::vector<float> rgba;
    double resolution = 72;
    int depth = 32;
    // Straight original process channels, when drawn directly from a native PSD composite.
    Surface nativePlanes;
    int nativeMode = 0, nativeDepth = 0;
    std::shared_ptr<const ColourEncoding> sourceEncoding;
};

// The application's raster reader. Placement uses linear pixels. Edit Contents
// also needs the source's own precision and encoding for its embedded PSD.
bool decodeRaster(const uint8_t *data, std::size_t size, Decoded &out, bool nativePixels);

// Materialize a native colour PSD from its embedded bytes. The cache is disposable:
// a missing or corrupt entry is reconstructed from the document.
std::string nativeSourcePath(const uint8_t *bytes, std::size_t size);
void cacheNativeSources(const DocumentState &state);

// The source's file decoded, from a cache keyed by its bytes. Null, with a reason, when it cannot
// be (a linked file not embedded, a format nothing here reads).
std::shared_ptr<const Decoded> decode(const SmartSource &source, std::string *error, bool nativePixels = false,
                                      const std::vector<uint8_t> *assumedCmyk = nullptr);

// The placement drawn from decoded pixels in encoding (the document's): its pixels and where they
// start. False when the placement has no area or is too big to draw.
bool render(const Decoded &source, const SmartPlacement &placement, const ColourEncoding &encoding, int levels, Surface *pixels, int *x, int *y);

// The placement through an affine change of the document (x' = a0 x + a1 y + a2, y' = a3 x + a4 y
// + a5): both its quads moved.
SmartPlacement transformed(const SmartPlacement &placement, const double a[6]);

// The placement through a projective map of the document (x' = (m0 x + m1 y + m2) / w,
// y' = (m3 x + m4 y + m5) / w, w = m6 x + m7 y + m8): both its quads moved, perspective included.
SmartPlacement projected(const SmartPlacement &placement, const double m[9]);
// Resize the embedded source around its centre, retaining the placement's pixel scale.
bool resizeContents(SmartPlacement &placement, int width, int height);

SmartPlacement snapped(const SmartPlacement &placement);

}  // namespace oma::core::smart
