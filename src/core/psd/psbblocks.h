// Only these PSD tagged blocks widen their length when going from PSD to PSB.
#pragma once
#include <string_view>

namespace oma::psd {
enum class PsbLength { Four, Eight, EightPreviouslyFour };
inline constexpr PsbLength psbBlockLength(std::string_view key) {
    for (auto k : {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn", "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD"})
        if (key == k) return PsbLength::Eight;
    // Older OmaImage PSBs wrote these as 8BIM with a four-byte length.
    for (auto k : {"FELS", "lnk3", "lnkE", "pths", "extd", "extn", "cinf", "artd"})
        if (key == k) return PsbLength::EightPreviouslyFour;
    return PsbLength::Four;
}
} // namespace oma::psd
