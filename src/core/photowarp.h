#pragma once
#include "photostack.h"
#include <array>
namespace oma::core::photography {

// Pin coordinates are in normalized layer space. Each contains the source
// point followed by where it should appear. 4 or 6 row-major corners
// describe one or two adjacent perspective planes.
using Pin = std::array<double, 4>;
struct Deformation {
    enum Kind { Original, Puppet, Perspective, Scale } kind = Original;
    int width = 0, height = 0;
    std::vector<Pin> pins;
};
using Tick = std::function<bool(double)>;
bool deform(const Photo &source, const Deformation &op, Photo &output, std::string &error, int previewSize = 0,
            const Tick &tick = {});
bool editPhotograph(int document, int layer, const Deformation &op, Photo *preview, std::string &error);

} // namespace oma::core::photography
