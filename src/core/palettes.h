// Swatch palettes: named sRGB colours, read and written as the .gpl format.
#pragma once
#include <string>
#include <vector>

namespace oma::core {

struct Swatch {
    double rgb[3] = {0, 0, 0};   // sRGB 0..1, on the file's 8-bit steps
    std::string name;
};

struct Palette {
    std::string name;
    int columns = 0;             // how many a row the file suggests; 0 leaves it to the panel
    std::vector<Swatch> swatches;
};

// A colour as a palette keeps it: clamped, on the nearest 8-bit step, as a .gpl file holds it.
double swatchValue(double v);

// the legacy engine’s palette file: "GIMP Palette", then Name: and Columns: lines, # comments, and one colour a
// line as red green blue (0..255) and an optional name. False if it is not one.
bool readGpl(const std::string &bytes, Palette *out);
std::string writeGpl(const Palette &p);

std::vector<Palette> stockPalettes();

}  // namespace oma::core
