// A filter's settings as the filter dialogs show them: named, typed and bounded, read from and
// written to a PSD Smart Filter's descriptor (Fltr). The names are the ones the interface has
// always used for these operations.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace oma::psd { struct Descriptor; }

namespace oma::core::filters {

enum ParamType { kDouble = 0, kInt = 1, kBool = 2, kEnum = 3, kColour = 4 };

struct Param {
    const char *name;      // the dialog's key ("radius")
    const char *label;
    ParamType type;
    double minimum, maximum, fallback;
    const char *key;       // the descriptor's key ("Rds ")
    std::vector<const char *> choices;   // an enumeration's labels
    std::vector<const char *> values;    // and the descriptor's values for them
};

// The settings a PSD filter class shows. Empty for one that has none here.
const std::vector<Param> &paramsFor(const std::string &classId);

// A setting's value in filter (the class's fallback when absent; an enumeration's index).
double readParam(const psd::Descriptor &filter, const Param &param);

// filter with one setting changed, clamped to its bounds.
void writeParam(psd::Descriptor &filter, const Param &param, double value);

}  // namespace oma::core::filters
