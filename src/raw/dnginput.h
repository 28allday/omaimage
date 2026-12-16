// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace omaraw {
// Leave native formats on LibRaw's regular path (an empty buffer). For
// compressed DNGs it cannot unpack, supply a private uncompressed view of
// the same raw IFD, retaining the original metadata and camera samples.
bool prepareDng(const std::string &path, std::vector<uint8_t> &input, std::string &error);
}
