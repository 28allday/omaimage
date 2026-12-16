// Working-file records for native CMYK and Lab Smart Objects.
#pragma once
#include <algorithm>
#include "../document.h"

namespace oma::core::nativecolour {
inline const std::vector<uint8_t> signature{'O', 'm', 'a', 1};
inline bool projected(const Layer &layer) {
    return layer.smart && layer.psd && std::any_of(layer.psd->blocks.begin(), layer.psd->blocks.end(),
        [](const auto &b) { return b.key == "omNS" && b.data == signature; });
}
inline bool isCmykProfile(const std::vector<uint8_t> &data) {
    return data.size() >= 128 && std::equal(data.begin() + 16, data.begin() + 20, "CMYK") &&
           std::equal(data.begin() + 36, data.begin() + 40, "acsp");
}
// A separately chosen input assumption is never the public document ICC (1039).
inline const std::vector<uint8_t> *assumption(const DocumentState &state) {
    if (state.psd && state.psd->mode == 4) {
        for (const auto &b : state.psd->globals)
            if (b.key == "omCP" && isCmykProfile(b.data)) return &b.data;
        // No preference was applied to this untagged document. Its embedded
        // original must keep that interpretation if the preference later changes.
        if (std::none_of(state.psd->resources.begin(), state.psd->resources.end(),
                         [](const auto &r) { return r.id == 1039 && !r.data.empty(); })) {
            static const std::vector<uint8_t> untagged;
            return &untagged;
        }
    }
    return nullptr;
}
void setAssumedProfile(const char *path);
std::string assumedProfilePath();
std::vector<uint8_t> defaultProfile();
}  // namespace oma::core::nativecolour
