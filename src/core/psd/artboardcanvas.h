#pragma once

#include "../document.h"

namespace oma::core::boards {

struct Settings {
    bool nest = true, expand = true, shrink = true;
};
Settings settings(const DocumentState &state);
Rect extent(const Layer &layer);
bool fitCanvas(DocumentState &state, int &dx, int &dy);
void unnest(DocumentState &state, int id);

// PSD and PSB use artwork coordinates. A working save additionally remembers
// the untrimmed editor canvas, independently of the public artd descriptor.
struct SavedCanvas {
    std::vector<uint8_t> descriptor;
    std::vector<uint8_t> workspace;
};
SavedCanvas prepare(DocumentState &copy, bool working, bool big);
void restore(DocumentState &state);

} // namespace oma::core::boards
