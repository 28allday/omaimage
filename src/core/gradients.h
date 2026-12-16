// Gradients as legacy keeps them: segments between stops, each with its own colours at either end
// (fixed, or taken from the foreground or background colour), a blend curve and a midpoint, and
// RGB or HSV colouring. Colours are sRGB-curved values with straight alpha, as .ggr files hold them.
#pragma once
#include <string>
#include <vector>

namespace oma::core {

// Blend curves and colourings, numbered as legacy numbers them.
enum GradientBlend { BlendLinear, BlendCurved, BlendSine, BlendSphereIncreasing, BlendSphereDecreasing, BlendStep };
enum GradientColouring { ColouringRgb, ColouringHsvCcw, ColouringHsvCw };
// Where an end's colour comes from.
enum GradientSource { SourceFixed, SourceForeground, SourceForegroundTransparent, SourceBackground, SourceBackgroundTransparent };

struct GradientSegment {
    double left = 0, middle = 0.5, right = 1;
    double leftColour[4] = {0, 0, 0, 1}, rightColour[4] = {1, 1, 1, 1};
    int blend = BlendLinear, colouring = ColouringRgb;
    int leftSource = SourceFixed, rightSource = SourceFixed;
};

struct Gradient {
    std::string name;
    std::vector<GradientSegment> segments;   // left to right, the first from 0, the last to 1
    bool valid() const;
};

// A new gradient as legacy makes one: black to white.
Gradient newGradient(const std::string &name);

// An end's colour as painted: fixed, or the foreground or background colour (sRGB), maybe clear.
void segmentColour(const GradientSegment &segment, bool right, const double *fg, const double *bg, double rgba[4]);
// The colour at pos (0..1), sRGB-curved with straight alpha.
void gradientColour(const Gradient &gradient, double pos, const double *fg, const double *bg, double rgba[4]);

bool readGgr(const std::string &bytes, Gradient *out);
std::string writeGgr(const Gradient &gradient);
// The gradients an SVG file defines (linear and radial), named by their ids or after stem.
std::vector<Gradient> readSvgGradients(const std::string &bytes, const std::string &stem);

// Editing by stops, the boundaries between segments (stop i starts segment i; the last ends the
// last). Each returns false, or -1, and changes nothing when the edit cannot be made.
bool gradientMoveStop(Gradient &g, int stop, double position);
// side 0 both colours at the stop, 1 the colour arriving, 2 the colour leaving.
bool gradientSetColour(Gradient &g, int stop, int side, const double rgba[4], bool opacityOnly, const double *fg, const double *bg);
int gradientAddStop(Gradient &g, double position, const double *fg, const double *bg);
bool gradientRemoveStop(Gradient &g, int stop);
bool gradientSetTransition(Gradient &g, int stop, int blend, int colouring, double midpoint);

std::vector<Gradient> stockGradients();

}  // namespace oma::core
