#pragma once
// The develop chain: a decoded Frame and a Settings in, linear Rec.709 float
// RGBA out, which is the document's working colour.
//
// Version 3 samples the oriented, cropped and lens-corrected camera image,
// runs the pointwise chain, then applies local masks and detail controls.
//   1 white balance   gains relative to the as-shot light, scaled so the
//                     smallest is one and clipped at one, so a blown
//                     highlight stays neutral whatever the balance
//   2 camera matrix   balanced camera RGB -> linear Rec.709 (may go negative
//                     for colours outside Rec.709; they are kept)
//   3 exposure        2^(exposure + the file's baseline exposure)
//   4 contrast        a power about 18 % grey, in linear light
//   5 shoulder        values between 0.7 and the exposed sensor clip are
//                     rolled into 0.7..1, so raising exposure compresses
//                     highlights instead of cutting them off
//   6 tone            blacks, whites, shadows and highlights on a 2.2 gamma
//                     scale
//   7 colour          vibrance and saturation about Rec.709 luminance
//   8 version 2     signed gamma tone curve and eight-sector colour mixer
// Steps 3 to 6 act on each channel alone, so they are one curve; render()
// tabulates it, reference() evaluates it exactly, and the check holds the two
// together.
//
// VERSION travels with saved settings. A change to what any step computes
// needs a new version and must keep the old one reproducible, or documents
// would change their pixels when reopened.
#include "rawspatial.h"
#include <string>
#include <array>

namespace omaraw {

constexpr int VERSION = 3;

struct Settings {
    int version = VERSION;
    bool asShot = true;          // ignore temperature/tint, use the camera's balance
    double temperature = 6500;   // kelvin, 2000..25000
    double tint = 0;             // -150..150, positive moves the picture toward magenta
    double exposure = 0;         // stops, -5..5
    double contrast = 0;         // the rest are -100..100
    double highlights = 0, shadows = 0, whites = 0, blacks = 0;
    double vibrance = 0, saturation = 0;
    // Version 2, after the original chain: a piecewise linear curve on the
    // signed gamma-2.2 scale, then eight smoothly blended colour sectors.
    // Version 1 ignores these; existing developments remain reproducible.
    std::array<double,5> curve = {0,.25,.5,.75,1};
    struct ColourBand {
        double hue=0, saturation=0, luminance=0; // degrees +/-30, percent +/-100
        bool operator==(const ColourBand &o) const {
            return hue==o.hue && saturation==o.saturation && luminance==o.luminance;
        }
    };
    std::array<ColourBand,8> mixer = {}; // red, orange, yellow, green, aqua, blue, purple, magenta
    Spatial spatial;
    void clamp();
    bool operator==(const Settings &) const;
    bool operator!=(const Settings &other) const { return !(*this==other); }
};

// The as-shot light as the temperature scale sees it. Without a camera
// matrix this is 6500 / 0 by construction.
void asShotBalance(const Frame &frame, double &temperature, double &tint);
// The balance that makes the given pixel neutral (a white balance picker).
// x, y are in frame pixels; a small neighbourhood is averaged.
bool neutralBalance(const Frame &frame, int x, int y, double &temperature, double &tint);

// Rows [y0, y0+rows) of the developed image (Projection dimensions), RGBA float, alpha one.
// render() is threaded and tabulated; reference() is the exact chain.
void render(const Frame &frame, const Settings &settings, int y0, int rows, float *rgba);
// A tightly packed rectangle in developed coordinates, including any
// neighbours needed by the detail filter but writing only the requested area.
void renderRegion(const Frame &frame, const Settings &settings, int x, int y, int width, int height, float *rgba);
void reference(const Frame &frame, const Settings &settings, int y0, int rows, float *rgba);

// Temperature and tint <-> CIE xy, exposed for the check.
void balanceToXy(double temperature, double tint, double &x, double &y);
void xyToBalance(double x, double y, double &temperature, double &tint);

}
