#pragma once
#include <cstddef>
#include <cstdint>

// Private, same-executable pipe. Each request contains just a padded tile of
// straight, floating-point RGBA. No file names or document handles cross it.
namespace oma::upscale {
constexpr uint32_t magic = 0x3150554f;
constexpr int tile = 192;
// SPAN sees up to 21 neighbours on either side. Leave room for the colour
// correction and for extending RGB under the edges of transparent objects.
constexpr int border = 32;
struct Request {
    uint32_t tag = magic;
    int32_t width, height, factor, strength;
    bool valid() const {
        return tag == magic && width > 0 && height > 0 && width <= tile && height <= tile && (factor == 2 || factor == 4) &&
               strength >= 0 && strength <= 100;
    }
    int paddedWidth() const { return width + 2 * border; }
    int paddedHeight() const { return height + 2 * border; }
    size_t inputs() const { return size_t(paddedWidth()) * paddedHeight() * 4; }
    size_t outputs() const { return size_t(width) * height * factor * factor * 4; }
};
struct Reply {
    uint32_t tag = magic, accelerated = 0;
};
static_assert(sizeof(Request) == 20 && sizeof(Reply) == 8 && sizeof(float) == 4);
} // namespace oma::upscale
