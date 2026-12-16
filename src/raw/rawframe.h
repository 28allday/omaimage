#pragma once
// A decoded camera RAW, before any creative decision. LibRaw unpacks,
// subtracts black, applies the as-shot white balance and demosaics; nothing
// else. The pixels stay in the camera's own colour, linear, 65535 = the sensor
// clipping in every channel (LibRaw scales the as-shot multipliers so the
// smallest is one, which is what keeps a blown highlight neutral).
//
// 16 bits are kept rather than float: that is what the sensor delivered, and
// a 102 MP frame is 612 MB this way against 1.2 GB.
#include <cstdint>
#include <string>
#include <vector>

namespace omaraw {

struct Frame {
    int width = 0, height = 0;
    std::vector<uint16_t> rgb;          // width*height*3
    float camToRec709[3][3] = {{1,0,0},{0,1,0},{0,0,1}};   // balanced camera RGB -> linear Rec.709, rows sum to one
    float xyzToCam[3][3] = {};          // CIE XYZ -> unbalanced camera RGB, when the file or LibRaw knows it
    bool hasXyzToCam = false;           // without it the temperature scale is relative to the as-shot light
    float asShotMul[3] = {1,1,1};       // as-shot raw multipliers, green = 1
    float baselineExposure = 0;         // DNG BaselineExposure, stops
    std::string make, model, lens;
    float iso = 0, shutter = 0, aperture = 0, focal = 0;
    long long timestamp = 0;
};

// True for the file extensions LibRaw is asked to open. Case-insensitive.
bool isRawPath(const std::string &path);
// Detect rendered JPEGs transferred with a .DNG suffix. Keep camera files
// with a JPEG header and a genuine appended sensor frame on the RAW path.
bool isRawSource(const std::string &path);
// The extensions themselves, lower case, without the dot.
const std::vector<std::string> &rawExtensions();

// Decodes at full resolution. Returns false with a message a person can read.
bool decode(const std::string &path, Frame &frame, std::string &error);

// Box-filters to at most `longEdge` on the longer side (never enlarges). The
// develop chain is pointwise, so a proxy made this way previews the full
// render exactly, up to the averaging itself.
Frame reduce(const Frame &frame, int longEdge);

}
