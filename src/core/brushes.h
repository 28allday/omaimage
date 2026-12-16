// Brush tips and their files: parametric tips (the legacy engine’s .vbr), bitmap tips (.gbr), multi-tip brushes
// that pick a frame per dab (.gih), and the reference editor’s sampled brushes (.abr, read only).
#pragma once
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "paint.h"

namespace oma::core {

// A bitmap tip: coverage 0..255, and its own colours (sRGB bytes, kept as stored even where
// nothing is covered) when it is a colour tip.
struct BrushBitmap {
    int width = 0, height = 0;
    std::vector<uint8_t> mask;
    std::vector<uint8_t> rgb;   // width * height * 3, or empty
    std::string name;
    int spacing = 25;           // percent of the tip's size
    bool colour() const { return !rgb.empty(); }
    bool valid() const;
};

// A parametric tip, as the legacy engine’s generated brushes: shape 0 circle, 1 square, 2 diamond.
struct GeneratedBrush {
    int shape = 0, spikes = 2, spacing = 20;
    double radius = 32, hardness = 0.8, aspect = 1, angle = 0;
    bool valid() const;
};

// How a multi-tip brush picks a frame along one axis.
enum PipeSelect { PipeConstant, PipeIncremental, PipeAngular, PipeVelocity, PipeRandom, PipePressure, PipeTiltX, PipeTiltY };

struct BrushPipe {
    std::vector<BrushBitmap> frames;
    int dimension = 1;
    int rank[4] = {1, 1, 1, 1};
    int select[4] = {PipeIncremental, 0, 0, 0};
    int spacing = 25;
};

struct Brush {
    enum Kind { Generated, Bitmap, Pipe };
    Kind kind = Generated;
    std::string name;
    GeneratedBrush generated;
    BrushBitmap bitmap;
    BrushPipe pipe;
    int spacing() const;   // percent
};

// What a pipe frame is picked by: the pen and its motion at the dab.
struct PipeInput {
    double pressure = 1, direction = 0, velocity = 0, xtilt = 0, ytilt = 0;
};

// Frames 1..256 of 1..4096 px a side and 32 million pixels in all.
bool pipeFramesValid(const std::vector<BrushBitmap> &frames);
// 1..4 axes of 1..256 slots, modes 0..7, a product from the frame count up to 65,536.
bool pipeLayoutValid(int frames, int dimension, const int *rank, const int *select);
// The frame for one dab, advancing index (one per axis) as the legacy engine’s pipes do.
int pipePick(const BrushPipe &pipe, int *index, const PipeInput &input, std::mt19937 &random);

// The paint core's tip for a parametric brush at its own size.
Tip generatedTip(const GeneratedBrush &brush);
// A parametric tip's mask at its own size, as legacy sizes it (odd width and height).
BrushBitmap renderGenerated(const GeneratedBrush &brush, const std::string &name);

// Files. Readers take the whole file and return false (or nothing) when it is not one.
bool readVbr(const std::string &bytes, Brush *out);
bool readGbr(const std::string &bytes, std::size_t *offset, BrushBitmap *out);
bool readGih(const std::string &bytes, Brush *out);
// .abr versions 1, 2 and 6 (sampled tips); stem names tips that carry no name.
std::vector<Brush> readAbr(const std::string &bytes, const std::string &stem);
// A file by its extension (.vbr .gbr .gih .abr, any case); stem is its name without the extension.
std::vector<Brush> readBrushFile(const std::string &bytes, const std::string &extension, const std::string &stem);

std::string writeVbr(const Brush &brush);
std::string writeGbr(const BrushBitmap &bitmap, const std::string &name);
// Empty when the pipe cannot be written (see pipeFramesValid and pipeLayoutValid).
std::string writeGih(const Brush &brush);
// The native extension for a brush of this kind: .vbr, .gbr or .gih.
const char *brushExtension(const Brush &brush);

// The tips every library starts with.
std::vector<Brush> stockBrushes();

}  // namespace oma::core
