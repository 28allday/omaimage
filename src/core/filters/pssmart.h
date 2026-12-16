// Smart Filters operate on encoded samples at the document’s integer depth.
#pragma once
#include <string>
#include <vector>

#include "../surface.h"

namespace oma::psd { struct Descriptor; }

namespace oma::core::filters {

// Displace prefers the embedded DspD planes when present. External maps use the PSD at the
// absolute path the alias stores, else by its file name in folder (the folder of the file the
// document was opened from). An empty folder means the one a MapFolder on this thread names, if
// any. Without a readable map Displace is not drawn (the reference editor’s saved pixels stand).

// True when item (one filterFX list entry: its Fltr descriptor, or its filterID for the filters
// PSD keys that way) is one of these. Native allows additional modes
// only when creating a filter or explicitly previewing a saved rendering.
bool smart2Supports(const psd::Descriptor &item, const std::string &folder = {}, bool native = false);

// Runs it on rgba: unassociated encoded RGBA over rect, row-major, rewritten in place; rect may
// grow. canvas is the document's bounds; depth 8, 16 or 32. False, with a reason, when it cannot.
bool runSmart2(const psd::Descriptor &item, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth, std::string *why,
               const std::string &folder = {});

// While one lives, Displace on this thread looks for its map by name in folder (when the calls
// above are given none). For callers that cannot pass the document's folder down.
class MapFolder {
public:
    explicit MapFolder(std::string folder);
    ~MapFolder();
    MapFolder(const MapFolder &) = delete;
    MapFolder &operator=(const MapFolder &) = delete;

private:
    std::string m_previous;
};

// ---- between the files of this port (pssmart.cpp, pssmart_displace.cpp, pssmart_liquify.cpp) ----
namespace smart2 {
// The folder Displace searches: folder, else this thread's MapFolder's.
std::string mapFolder(const std::string &folder);
bool displaceSupports(const psd::Descriptor &item, const std::string &folder, std::string *why);
bool runDisplace(const psd::Descriptor &item, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth, std::string *why,
                 const std::string &folder);
bool liquifySupports(const psd::Descriptor &item, std::string *why);
bool runLiquify(const psd::Descriptor &item, std::vector<float> &rgba, Rect &rect, const Rect &canvas, int depth, std::string *why);
}  // namespace smart2

}  // namespace oma::core::filters
