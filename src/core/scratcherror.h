#pragma once
#include <system_error>

namespace oma::core {
class ScratchReadError final : public std::system_error {
public:
    ScratchReadError(int code, const std::string &folder)
        : std::system_error(code, std::generic_category(),
                            "Could not read image data from " + folder + ". Check the scratch drive and retry") {}
};
} // namespace oma::core
