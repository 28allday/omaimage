// SHA-256, for content fingerprints in diagnostics.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace oma::core {

// Lowercase hex digest of size bytes.
std::string sha256Hex(const void *data, std::size_t size);

}  // namespace oma::core
