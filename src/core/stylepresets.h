// The user's Layer Style library. A preset stores the editable PSD effects and the pattern
// tiles they reference. Older per-effect entries in the same library are read on demand.
#pragma once
#include "document.h"
#include "psd/descriptor.h"

namespace oma::core::stylepresets {

std::vector<std::string> names();
bool save(const std::string &name, const DocumentState &state, const psd::Descriptor &style);
std::shared_ptr<psd::Descriptor> load(int index, DocumentState &target, int &legacyPatternIndex);
bool erase(int index);

}  // namespace oma::core::stylepresets
