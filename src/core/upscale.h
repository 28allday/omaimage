#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oma::core {
struct Layer;
namespace upscale {
// Straight RGBA in display-referred sRGB. Keep the floating-point values
// outside the model's 0..1 range so highlights can survive enlargement.
struct Source {
    int document = -1, width = 0, height = 0;
    uint64_t revision = 0;
    bool direct = false, transparent = false;
    std::vector<float> pixels;
    bool supports(int factor) const {
        return (factor == 2 || factor == 4) && width > 0 && height > 0 && width <= 65536 / factor &&
               height <= 65536 / factor && int64_t(width) * height * factor * factor <= 128000000;
    }
};

// The output is detached until every tile is complete. Cancelling never
// changes the canvas, touches the original layer stack or writes history.
struct Result {
    std::shared_ptr<Layer> layer;
    int factor = 0, x = 0, y = 0, rowHeight = 0;
};

bool capture(Source &source, std::string &error);
bool current(const Source &source, std::string &error);
bool append(const Source &source, Result &result, int factor, int x, int y, int w, int h, std::vector<float> &rgba,
            std::string &error);
bool publish(const Source &source, Result &result, std::string &error);
} // namespace upscale
} // namespace oma::core
