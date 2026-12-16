#pragma once
#include <OpenColorIO/OpenColorIO.h>

namespace oma::gpu {
// Match the implicit alpha of an OCIO CPU processor reading three channels.
// The shader carries the source's actual coverage through separately.
inline constexpr const char *packedRgbAlpha = OCIO_VERSION_HEX >= 0x02060000 ? "1.0" : "0.0";
}
