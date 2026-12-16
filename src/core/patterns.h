// Pattern tiles and the legacy engine’s .pat files. A tile is sRGB bytes with straight alpha; the bucket and
// pattern fills repeat it from the canvas's corner.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace oma::core {

struct Pattern {
    std::string name;
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;   // width * height * 4
    bool valid() const;
};

// A .pat file: grey, grey and alpha, RGB or RGBA. False when it is not one.
bool readPat(const std::string &bytes, Pattern *out);
// Always RGBA, so whatever the tile holds survives.
std::string writePat(const Pattern &pattern);

// The tiles every library starts with.
std::vector<Pattern> stockPatterns();

// the reference editor’s identifier for a tile in a document: a UUID drawn from its name and pixels, so the
// same tile always gets the same one.
std::string patternIdentifier(const Pattern &pattern);
// The tile as one record of a document's pattern block (Patt): its length, the record (version
// 1, RGB, its name and identifier, the pixels as 8-bit planes with transparency) and padding.
std::vector<uint8_t> patternRecord(const Pattern &pattern, const std::string &identifier);

}  // namespace oma::core
