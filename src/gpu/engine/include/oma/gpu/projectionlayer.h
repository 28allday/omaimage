#pragma once
#include <cstdint>

namespace oma::gpu {
// Tiles of the real document graph, in one linear RGB space, bottom first.
// Masks have already multiplied source alpha. Identity is never reused;
// revision changes for source/mask edits, not opacity or blend-mode changes.
struct ProjectionRect { int x=0,y=0,width=0,height=0; };
struct ProjectionLayer {
    uint64_t identity=0, revision=0;
    const float *rgba=nullptr; // extent-sized rows; omitted only when cached() returns true
    float opacity=1;
    enum Mode { Normal, Multiply, Screen, Overlay, Darken, Lighten,
                Difference, Exclusion, Addition, Subtract, HardLight, LumaLightenOnly } mode=Normal;
    // legacy composites each layer in a space of its own: the union is a lerp
    // in that space, the blend function runs in the blend space. Linear
    // sources in, linear composite out; the TRC round trips per layer.
    enum Space { Linear, Srgb, TextGamma } compositeSpace=Linear, blendSpace=Linear;
    enum Composite { Union, ClipToBackdrop, Replace, NativeUnion } compositeMode=Union;
    ProjectionRect extent;     // the layer in image coordinates; empty = contributes nothing
    ProjectionRect update;     // the part of the extent rgba holds (tight rows); the whole extent when equal to it
    // Groups: a begin entry carries the group's opacity, mode, spaces and composite mode; a mask entry
    // (alpha = mask) may follow it; an end entry closes it. Children between composite into an intermediate.
    enum Kind { Layer, GroupBegin, GroupEnd, GroupMask } kind=Layer;
    bool passThrough=false;    // children composite onto the backdrop; the result replaces it by opacity*mask
    int quantise=0;            // bits of the engine's group buffer (0 float, 8, 16): the result is rounded to them
    float fill=1;              // PSD Fill: weights the colour operation of Difference and Addition
    int adjust=0;              // group begin: 0 none, 1 brightness-contrast (legacy), 2 gradient map, 3 color lookup, 4 color balance, 5 a curve per channel (PSD Brightness/Contrast), on the pass-through backdrop
    float adj[12]={0,0,0,0,0,0,0,0,0,0,0,0};   // brightness/2, slant; color balance: input black, input white and gamma per channel (3 x 4, one vec4 each)
    int adjSpace=0;
    const float *adjTable=nullptr;   // gradient map: adjTableLen RGB rows along luminosity; color lookup: an adjTableLen^3 cube, red fastest; curve: 256 RGB rows, each channel through its own component
    int adjTableLen=0;
};
}
