#pragma once

#include <functional>
#include <string>
#include <vector>

namespace oma::core::photography {

// Straight linear RGBA, including transparency at the boundary of the
// actual photograph. Coordinates are in the reference document's space.
struct Photo {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<float> pixels;
};
enum class Mode { Align, Blend, Panorama, Focus };
struct Result {
    int left = 0, top = 0, width = 0, height = 0;
    std::vector<Photo> layers; // aligned copies in input order, or one merged result
};

// The first image anchors registration. No input changes on failure.
bool compose(const std::vector<Photo> &photos, Mode mode, Result &out, std::string &error,
             const std::function<bool(int, int)> &progress = {});

} // namespace oma::core::photography
