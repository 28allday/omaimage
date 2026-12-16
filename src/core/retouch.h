// The retouch tools' arithmetic: Dodge and Burn, Blur and Sharpen, and the Healing Brush's blend.
// The bridge (bridge_paint.inc) runs them dab by dab along a stroke.
#pragma once

namespace oma::core {

// the legacy engine’s dodge and burn of one colour value, 0..1. range: 0 shadows, 1 midtones, 2 highlights;
// exposure 0..1.
float dodgeBurn(float value, bool burn, int range, double exposure);

// the legacy engine’s Blur and Sharpen kernel at a rate of 0..1: a 3 x 3 whose eight neighbours weigh side and
// whose centre weighs centre, the sum divided by divisor.
struct Kernel3 {
    float centre = 1, side = 0, divisor = 1;
};
Kernel3 convolveKernel(bool sharpen, double rate);

// Convolves straight-alpha RGBA. source is (w + 2) x (h + 2) pixels, a pixel's border around the
// w x h result; colours are weighted by alpha, so transparent pixels bring no colour.
void convolve3(const float *source, int w, int h, const Kernel3 &kernel, float *out);

// The Healing Brush: the source's texture with the destination's colour and light. Inside the mask
// (mask > 0) the result is the source plus the smoothest correction that meets the destination
// where the mask is zero and around the edge. All three are w x h; source, dest and out are RGBA.
// Returns the most multigrid cycles any channel took (0 when none needed solving).
int healPatch(const float *source, const float *dest, const float *mask, int w, int h, float *out, bool clip = true);

}  // namespace oma::core
