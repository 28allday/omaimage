// Layer styles as the Layer Style dialog edits them: the reference editor’s effects
// descriptor (the lfx2 block), read and changed through the dialog's own properties. The
// descriptor is the style: it is what the renderers draw from and what a PSD save writes.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "psd/descriptor.h"

namespace oma::core::styleedit {

// The dialog's effects, in its order (bridge.h OMA_STYLE_*).
enum Kind { kDropShadow, kOuterGlow, kStroke, kBevel, kInnerShadow, kInnerGlow, kColorOverlay, kGradientOverlay, kSatin, kPatternOverlay, kCount };

const char *name(int kind);

// An lfx2 block's descriptor; a new, empty style when block is null or damaged.
std::shared_ptr<psd::Descriptor> read(const std::vector<uint8_t> *block);
// The block for a descriptor: its version words, then the descriptor.
std::vector<uint8_t> write(const psd::Descriptor &style);

struct Instance { int kind = -1, index = 0; };
std::vector<Instance> instances(const psd::Descriptor &style);
bool present(const psd::Descriptor &style, int kind, int instance = 0);
bool enabled(const psd::Descriptor &style, int kind, int instance = 0);
// Turning an effect on adds it with the reference editor’s defaults when it is absent; off keeps its settings.
void setEnabled(psd::Descriptor &style, int kind, bool on, int instance = 0);
// The whole style on or off (masterFXSwitch); each effect keeps its own switch.
bool visible(const psd::Descriptor &style);
void setVisible(psd::Descriptor &style, bool on);
// Update the angles stored inside enabled effects that follow the document light.
bool syncGlobalLight(psd::Descriptor &style, double angle, double altitude);
// Takes the effect out of the style.
void remove(psd::Descriptor &style, int kind, int instance = 0);
// Back to the defaults, keeping whether it is on.
void reset(psd::Descriptor &style, int kind, int instance = 0);
// The enabled effects, in the dialog's order.
std::vector<int> kinds(const psd::Descriptor &style);

// A property in the dialog's units (bridge.h "Layer Styles"). Absent effects answer their
// defaults. False for a property the effect does not have. globalAngle answers for an effect
// using the global light.
bool get(const psd::Descriptor &style, int kind, const std::string &prop, double globalAngle, double *value, int instance = 0);
// Changes one property, adding the effect (off) with defaults when absent. *globalAngle is
// updated when an effect using the global light changes its angle.
bool set(psd::Descriptor &style, int kind, const std::string &prop, double value, double *globalAngle, int instance = 0);
// Position in percent of the gradient's alignment box; shared by GdFl and Gradient Overlay.
bool setGradientPosition(psd::Descriptor &gradient, double x, double y);
bool setPatternReference(psd::Descriptor &style, int kind, const psd::Descriptor &pattern, int instance = 0);
// Shadow geometry at once: the angle in degrees, the distance in pixels.
bool setOffset(psd::Descriptor &style, int kind, double angle, double distance, double *globalAngle, int instance = 0);
// sRGB 0..1. which 0: the effect's colour; 1: a Gradient Overlay's second.
bool colour(const psd::Descriptor &style, int kind, int which, double rgb[3], int instance = 0);
bool setColour(psd::Descriptor &style, int kind, int which, const double rgb[3], int instance = 0);

// A gradient's stops as its record holds them: location and midpoint 0..1, colours 0..1 in the
// document's encoding, opacity 0..1.
struct ColourStop { double location, r, g, b, midpoint; };
struct OpacityStop { double location, opacity, midpoint; };
// Replaces the stops of the gradient a Gradient Overlay or a gradient Stroke draws, keeping its
// name, form and smoothness. False for other effects, or with no colour stop.
bool setGradientStops(psd::Descriptor &style, int kind, const std::vector<ColourStop> &colours,
                      const std::vector<OpacityStop> &opacities);

// The interface's blend index (oma_blend_mode_*) for the reference editor’s BlnM id, and back (null out of range).
int blendIndexOf(const std::string &id);
const char *blendIdAt(int index);

}  // namespace oma::core::styleedit
