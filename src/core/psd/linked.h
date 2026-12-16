// Smart Objects in PSD: the document's sources (lnk2, lnkD, lnk3 and lnkE: one record per
// embedded or linked file) and a layer's placement (SoLd / SoLE). References: the PSD
// specification ("Linked Layer", "Placed Layer Data") and psd-tools' reader, which also covers
// the later record versions.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../document.h"

namespace oma::psd {

// The records of one global block (key: its four characters). A record that cannot be taken
// apart is kept whole, with no kind and no id, so a save writes it back as it came; only a
// length that overruns the block ends the list.
bool readSmartSources(const char *key, const uint8_t *data, std::size_t size, oma::core::SmartSources &out);
// The block's bytes again: every source that came from key, each record with its length and
// padding.
std::vector<uint8_t> writeSmartSources(const char *key, const oma::core::SmartSources &sources);
// An embedded source with other file bytes (and name and type), its record rewritten to match.
std::shared_ptr<oma::core::SmartSource> withData(const oma::core::SmartSource &source, const std::vector<uint8_t> &bytes,
                                                 const std::string &name, const std::string &type);

// A new embedded source uses a version 8 record and contains the file bytes.
std::shared_ptr<oma::core::SmartSource> embeddedSource(const std::string &id, const std::string &name, const std::string &type,
                                                       const std::vector<uint8_t> &bytes);
// Embed a mapped file without copying it to an intermediate vector.
std::shared_ptr<oma::core::SmartSource> embeddedSource(const std::string &id, const std::string &name, const std::string &type,
                                                       const uint8_t *data, std::size_t size);
// A new linked source: the file at path, its type, size and modification time (seconds).
std::shared_ptr<oma::core::SmartSource> linkedSource(const std::string &id, const std::string &path, const std::string &type,
                                                     uint64_t size, double modified);
// A linked source's record with its paths: original as given, relative to the folder the
// document is saved in (empty: the file name alone).
std::shared_ptr<oma::core::SmartSource> withLinkPaths(const oma::core::SmartSource &source, const std::string &original,
                                                      const std::string &relative);
// The same source under another id (New Smart Object via Copy).
std::shared_ptr<oma::core::SmartSource> withId(const oma::core::SmartSource &source, const std::string &id);
// A placement's block for a new Smart Object (SoLd, version 4).
std::vector<uint8_t> placementBlock(const oma::core::SmartPlacement &placement);
// A new random id in the reference editor’s form (8-4-4-4-12 hexadecimal).
std::string newSmartId();

// Where a linked file is for a document opened from container: its relative path from the
// container's folder when that file is there, else its original path when that one is, else the
// relative one (a moved project whose file is not back yet).
std::string resolveLink(const oma::core::SmartSource &source, const std::string &container);
// path relative to the folder dir ("../assets/a.psd"); empty when it cannot be.
std::string relativePath(const std::string &dir, const std::string &path);

// A placement from its block (SoLd or SoLE: key, version and descriptor). Null when it is not one.
std::shared_ptr<oma::core::SmartPlacement> readPlacement(const uint8_t *data, std::size_t size);
// The block with the placement's transform and ids written in place of the ones it holds.
std::vector<uint8_t> writePlacement(const uint8_t *data, std::size_t size, const oma::core::SmartPlacement &placement);
std::vector<uint8_t> writeLegacyPlacement(const std::vector<uint8_t> &data, const oma::core::SmartPlacement &placement);

}  // namespace oma::psd
