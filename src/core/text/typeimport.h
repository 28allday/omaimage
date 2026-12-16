// PSD type (a layer's TySh record, with the document's Txt2 text table) as an editable text
// layer: its words and runs, paragraph settings, frame and point anchor. the reference editor’s saved glyph
// pixels are kept, placed inside the raster this engine's layout would draw, so the layer looks
// as PSD drew it until its text is edited.
#pragma once
#include <cstddef>
#include <cstdint>

#include "../surface.h"
#include "textlayout.h"

namespace oma::psd { struct EngineValue; }

namespace oma::core::textlayer {

struct ImportedType {
    TextContent text;
    Surface pixels;      // the reference editor’s pixels, padded to the layout's raster
    int x = 0, y = 0;    // where they are
};

// Horizontal point and paragraph type whose transform only translates. False leaves the layer
// as the reference editor’s pixels with its records (warped, vertical and path type, transformed type,
// paragraph settings this layout cannot draw, records it cannot read).
bool importType(const uint8_t *tysh, std::size_t size, const uint8_t *txt2, std::size_t txt2Size, double xres, double yres,
                const Surface &pixels, int x, int y, ImportedType *out);

// A whole, uniformly styled paragraph whose words alone changed. Keep the source's local
// formatting and matching Txt2 runs; the caller supplies the newly laid-out frame and editor.
bool retainRetypedRuns(const std::vector<uint8_t> &sourceType, const psd::EngineValue &table, const TextContent &text,
                       const std::string &words, const std::string &font, std::string &engine, std::string &paragraph, std::string &style);

}  // namespace oma::core::textlayer
