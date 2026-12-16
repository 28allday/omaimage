// Writes a document as a PSD or PSB file. Records the engine does not interpret go back as they came
// in; a layer still holding the pixels and masks it opened with keeps its saved channels byte for
// byte, and anything else is encoded from its live pixels at the document's depth.
#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "../document.h"

namespace oma::core {

// Map live layer IDs to the lyid records a save of this state will write.
std::map<int, uint32_t> psdLayerIds(const DocumentState &state);

struct PsdWriteOptions {
    bool big = false;                   // PSB
    int depth = 0;                      // 8, 16 or 32; 0 keeps the document's
    const std::vector<uint8_t> *icc = nullptr;   // the profile to embed instead of the document's
    // Make resource 1036 from the same composite as the merged image.
    std::vector<uint8_t> (*renderThumbnail)(const Surface &, const ColourEncoding &) = nullptr;
    // Private blocks written after a layer's own, by layer id (a recovery snapshot's edit record).
    const std::map<int, std::vector<std::pair<std::string, std::vector<uint8_t>>>> *layerBlocks = nullptr;
    // Where the file ends up when it is written elsewhere first: linked files' relative paths start
    // from this file's folder. Empty: from the path written.
    std::string destination;
    bool publicExport = false;
    // Export As may replace File Information with just the five authored
    // fields or an empty packet. A working save keeps the document metadata.
    std::optional<std::string> filteredXmp;
};

// The reason a save gives when text cannot be written as PSD type and its pixels alone would
// blend differently (its glyph edges blend in the reference editor’s text gamma).
extern const char kTextCompositionError[];

// PSD, or PSB when big. False, with a reason, when the document cannot be written yet.
bool writePsd(const DocumentState &state, const std::string &path, const PsdWriteOptions &options, std::string *error);
inline bool writePsd(const DocumentState &state, const std::string &path, bool big, std::string *error) {
    PsdWriteOptions options;
    options.big = big;
    return writePsd(state, path, options, error);
}

// The depth a save writes: the opened file's, else the composite's precision (8, 16 or 32).
int psdDepth(const DocumentState &state);
// A grayscale document needs RGB storage once an editable layer contains colour.
bool psdGrayHasColour(const DocumentState &state);

}  // namespace oma::core
