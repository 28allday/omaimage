// the reference editor’s Filter Effects records (global FEid / FXid blocks): per placed Smart Object, the
// unfiltered render of the object in document coordinates and its Smart Filter mask. Keyed by the
// placement UUID (SoLd "placed"), not the embedded source's. Parsing is bounds checked; a damaged
// record is absent, never an all-white mask.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "psdfile.h"

namespace oma::psd {

struct FilterEffects {
    Rect32 cacheRect;                  // the unfiltered render
    int depth = 8;
    std::vector<float> cache[4];       // red, green, blue, alpha planes, 0..1; empty when not stored
    bool hasMask = false;
    Rect32 maskRect;
    std::vector<float> mask;           // 0..1 over maskRect
};

// The record for one placement in a FEid/FXid block. False when absent or damaged.
bool readFilterEffects(const Span &block, const std::string &placement, FilterEffects &out);

// One placement's record to write: its id and what it holds (the cache as red, green, blue and alpha
// planes, 0..1; the mask when hasMask).
struct FilterEffectsRecord {
    std::string placement;
    FilterEffects effects;
};

// A Filter Effects block: existing's records kept byte for byte except those records replaces, which
// are written afresh, and any new ones added. existing may be empty (a new block, version 3).
std::vector<uint8_t> writeFilterEffects(const Span &existing, const std::vector<FilterEffectsRecord> &records);

}  // namespace oma::psd
