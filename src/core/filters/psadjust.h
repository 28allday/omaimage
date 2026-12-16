// the reference editor’s adjustments as Smart Filters (Image > Adjustments on a Smart Object): each built from
// its filterFX descriptor (Fltr) as the adjustment layer's model works on its record.
#pragma once
#include <cstddef>
#include <memory>
#include <string>

#include "../adjustment.h"
#include "adjedit.h"

namespace oma::psd { struct Descriptor; }

namespace oma::core::filters {

// True when item's filter is one of these.
bool adjustmentSupports(const psd::Descriptor &item);

// The adjustment, or null when item is not one or its settings are damaged. image is what it
// filters (unassociated encoded RGBA): legacy Brightness/Contrast scales about its mean.
AdjustmentPtr makeAdjustmentFilter(const psd::Descriptor &item, const AdjustmentContext &context, const float *image, std::size_t pixels);

// The adjustments whose dialog edits a record as an adjustment layer's does (Levels, Curves,
// Hue/Saturation, Channel Mixer, Photo Filter, Selective Color, Color Balance): the Smart Filter class for a
// record key, and its title; null for the others.
const char *recordFilterClass(const std::string &key, const char **title = nullptr);

// The Smart Filter settings (Fltr) PSD keeps for the record; null when it cannot hold them.
std::shared_ptr<psd::Descriptor> recordFilterSettings(const AdjustmentRecord &record);

// The record a Smart Filter's settings are edited as; false when they are not one of these, or
// hold what the record cannot (a mapped curve, say).
bool filterSettingsRecord(const psd::Descriptor &settings, AdjustmentRecord *record);

}  // namespace oma::core::filters
