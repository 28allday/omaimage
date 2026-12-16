// Original native-mode working saves, separate from the public PSD writer.
#pragma once
#include "../document.h"
#include "psdfile.h"
#include <vector>

namespace oma::core {
struct OriginalPsd {
    std::shared_ptr<const uint8_t> bytes;
    std::size_t size = 0;
    std::weak_ptr<const DocumentState> opened;
    std::string colourMetadata, linkedDirectory;
};

// A private image resource can pin the working colour interpretation without
// modifying the source layers, palette or composite. The original byte stream
// is reconstructed before it is embedded, even across multiple Save As cycles.
struct NativeSaveSettings {
    std::shared_ptr<std::vector<uint8_t>> original;
    std::string metadata;
    bool pinnedCmyk = false;
    std::vector<uint8_t> profile;
};
bool preservesNativeMode(int mode);
NativeSaveSettings nativeSaveSettings(const psd::PsdFile &file);
bool writeOriginalPsd(const OriginalPsd &original, const DocumentState &state, const std::string &path, std::string *error);
bool publishPsd(const std::string &path, const std::vector<psd::Span> &parts, std::string *error);
} // namespace oma::core
