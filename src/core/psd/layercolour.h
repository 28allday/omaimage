// PSD sheet colours and the colour labels offered by OmaImage's Layers panel.
#pragma once
#include <cstdint>

namespace oma::core {
inline int layerColourFromPsd(unsigned code) {
    constexpr int tags[] = {0, 6, 4, 3, 2, 1, 7, 8}; // none, red, orange, yellow, green, blue, violet, grey
    return code < 8 ? tags[code] : 0;
}
inline uint16_t layerColourToPsd(int tag) {
    constexpr uint16_t codes[] = {0, 5, 4, 3, 2, 0, 1, 6, 7}; // PSD has no brown
    return tag >= 0 && tag < 9 ? codes[tag] : 0;
}
}  // namespace oma::core
