// The Filter menu's filters that have no Smart Filter kernel here (Lens Blur, Radial Blur, Smart
// Blur, the Distort filters, Add Noise, Reduce Noise, Color Halftone, Crystallize, Clouds, Lens Flare, Oil Paint,
// Wind, De-Interlace). They run on a pixel layer's encoded values with the reference editor’s dialog settings
// (paramsFor(class)), and as Smart Filters on a Smart Object (smartfilters.cpp: over the canvas, in
// the entry's colours, with its seed). the reference editor’s saved pixels stand until the user accepts
// an available native preview. SmartFilterStack::drawnHere remembers those choices.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../surface.h"

namespace oma::psd { struct Descriptor; }

namespace oma::core::filters {

struct MenuContext {
    Rect frame;                                    // where the filter is laid out: the selection's bounds, else the canvas
    float foreground[3] = {0, 0, 0};               // encoded, for Clouds
    float background[3] = {1, 1, 1};
    uint32_t seed = 1;                             // the random filters' (Add Noise, Wave, Clouds, Wind) seed
    bool legacy = false;                           // existing omSF noise and radial renders
};

// True when classId is one of these.
bool menuFilter(const std::string &classId);

// Runs the filter settings (a descriptor of its class) on rgba: unassociated encoded RGBA over rect,
// row-major, rewritten in place; rect may grow to the canvas. depth 8, 16 or 32. False, with a
// reason, when it cannot.
bool runMenuFilter(const psd::Descriptor &settings, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth,
                   const MenuContext &context, std::string *why);

}  // namespace oma::core::filters
