// A text layer's settings as a private PSD record ("omTx"), so a working save reopens with the same
// editable text and fonts. Each face it uses travels with its PostScript name and names: in a
// session that does not have the face, it comes back as that face's missing identity.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "textlayout.h"

namespace oma::core::textlayer {

// Lines of "key=value" (escaped), the fonts at the end.
std::string encodeText(const TextContent &text);
// False when the record is damaged. Fonts are bound to this session's catalogue: a lookup that
// is unknown here becomes the face's missing identity, in the layer's font and in its runs.
bool decodeText(const std::string &record, TextContent *text);

// The fingerprint of a layer's pixel channels (ids -1 to 2, as stored) that a record is written
// with: a record whose layer has other pixels now (another program changed them) is not used.
struct StoredChannel { int id; const uint8_t *data; std::size_t size; };
std::string channelsDigest(const std::vector<StoredChannel> &channels);

}  // namespace oma::core::textlayer
