// Smart Filters: the filters PSD keeps on a Smart Object (SoLd's filterFX), redrawn here from
// the object's unfiltered render. The filterFX descriptor stays the record of the stack: an edit
// changes it, a save writes it back. PSD applies the list in its stored order, then mixes the
// result with the unfiltered render through the shared filter mask.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "adjustment.h"
#include "surface.h"

namespace oma::psd { struct Descriptor; }

namespace oma::core {

struct SmartFilterStack {
    std::shared_ptr<const psd::Descriptor> fx;   // filterFX as it is now
    bool edited = false;                         // fx differs from the file's: a save writes it
    // The object's unfiltered render (the Filter Effects record's cache): document coordinates,
    // the document's encoded values, unassociated RGBA. Null when the file has none.
    std::shared_ptr<const std::vector<float>> unfiltered;
    Rect unfilteredRect;
    // The shared filter mask, 0..1 over maskRect. Null when there is none.
    std::shared_ptr<const std::vector<float>> mask;
    Rect maskRect;
    // The unfiltered render or the mask differ from the file's Filter Effects record: a save writes
    // the placement's record afresh.
    bool cacheEdited = false;
    // Depth of a decoded Filter Effects record. Zero if there is no saved cache.
    int cacheDepth = 0;
    // The folder of the file the document was opened from: Displace finds its map there.
    std::string folder;
    // The filters' result before the mask, which is what PSD stores as the layer's pixels
    // (it draws the mask when it composites). The layer itself shows the masked result. Empty
    // while it is the file's own (the stored channels).
    Surface filtered;
    int filteredX = 0, filteredY = 0;
    // The layer's pixels when filtered was made: a save writes filtered only while the layer still
    // shows these (anything else that redrew the layer leaves its own pixels to be written).
    Surface shown;
    // Native filters and explicitly accepted previews, by settings digest.
    // Kept in a private layer block ("omSF") for a working save to reopen.
    std::vector<uint32_t> drawnHere;
};
using SmartFilterStackPtr = std::shared_ptr<const SmartFilterStack>;

namespace smartfilters {

// Restore an empty filter menu name from the localized settings descriptor on import.
bool restoreMissingNames(psd::Descriptor &fx);

// One filter as the Layers panel lists it.
struct Entry {
    std::string name;        // the reference editor’s menu name, without its dots
    std::string classId;     // the filter's descriptor class (GsnB, BanW...)
    bool enabled = true;
    double opacity = 1;
    std::string blend;       // the reference editor’s blend mode id ("Nrml"...)
    bool renderable = false; // this engine can draw it
};

// The filters in the reference editor’s list order (the order they apply in).
std::vector<Entry> entries(const SmartFilterStack &stack);
bool stackEnabled(const SmartFilterStack &stack);
bool maskEnabled(const SmartFilterStack &stack);
bool maskLinked(const SmartFilterStack &stack);
bool maskExtendsWhite(const SmartFilterStack &stack);

// Edits: a new stack, marked edited. Null when the index is out of range.
SmartFilterStackPtr withFilterEnabled(const SmartFilterStack &stack, int index, bool enabled);
SmartFilterStackPtr withStackEnabled(const SmartFilterStack &stack, bool enabled);
SmartFilterStackPtr withMaskEnabled(const SmartFilterStack &stack, bool enabled);
SmartFilterStackPtr withMaskLinked(const SmartFilterStack &stack, bool linked);
SmartFilterStackPtr withFilterRemoved(const SmartFilterStack &stack, int index);
SmartFilterStackPtr withFilterOpacity(const SmartFilterStack &stack, int index, double opacity);
SmartFilterStackPtr withFilterBlend(const SmartFilterStack &stack, int index, const std::string &blend);
SmartFilterStackPtr withFilterMoved(const SmartFilterStack &stack, int from, int to);
// A stack for a Smart Object that has none yet: the reference editor’s filterFX with no filters, over the
// object's unfiltered render (document coordinates, encoded values, unassociated RGBA). mask (0..1
// over maskRect, or null for none) is the shared filter mask; outside it the filters show where
// extendWhite. Marked edited, its Filter Effects record new.
SmartFilterStackPtr newStack(std::shared_ptr<const std::vector<float>> unfiltered, const Rect &rect,
                             std::shared_ptr<const std::vector<float>> mask, const Rect &maskRect, bool extendWhite);
// the reference editor’s filterFX entry for a filter of settings' class, as its Filter menu adds one: the
// menu name (with the reference editor’s dots when it has a dialog), Normal at 100%, the colours it was
// applied with (0..255), its settings (none for Find Edges and Facet) and its filterID.
psd::Descriptor filterEntry(const psd::Descriptor &settings, const std::string &title, const double foreground[3], const double background[3]);
// The stack with entry applied after the others (the top of the reference editor’s list). Null without a descriptor.
SmartFilterStackPtr withFilterAdded(const SmartFilterStack &stack, const psd::Descriptor &entry);
// True when this engine draws the entry (folder: where Displace finds its map).
bool drawsEntry(const psd::Descriptor &entry, const std::string &folder);

// The private layer block ("omSF") that keeps drawnHere, and the stack's drawnHere read from one.
// Empty when it has none.
std::vector<uint8_t> drawnHereBlock(const SmartFilterStack &stack);
void readDrawnHereBlock(SmartFilterStack &stack, const uint8_t *data, std::size_t size);
// The shared mask replaced (null: none, the filters everywhere).
SmartFilterStackPtr withMask(const SmartFilterStack &stack, std::shared_ptr<const std::vector<float>> mask, const Rect &rect);
// The filter's settings (its Fltr descriptor) replaced.
SmartFilterStackPtr withFilterSettings(const SmartFilterStack &stack, int index, const psd::Descriptor &settings);
// A copy of the filter's settings, null when it has none.
std::shared_ptr<psd::Descriptor> filterSettings(const SmartFilterStack &stack, int index);
// Copy the stack for an explicit preview. The original stays preserved until commit.
SmartFilterStackPtr previewStack(const SmartFilterStack &stack, int index);

// The stack drawn over its unfiltered render: what the layer shows, in the document's encoded
// values, at (*x, *y); unmasked (when given) is the same area before the mask, what a save stores.
// document gives its depth (8-bit filters run the reference editor’s integer paths), grey and profile. canvas is the
// document's bounds. False, with a reason, when it cannot be drawn here (no unfiltered render, or
// an enabled filter this engine does not run).
bool render(const SmartFilterStack &stack, const Rect &canvas, const AdjustmentContext &document, Surface *pixels, int *x, int *y,
            Surface *unmasked, std::string *why);

}  // namespace smartfilters

namespace filters {

// the reference editor’s Gaussian Blur on premultiplied encoded RGBA over rect (row-major, rect.w x rect.h),
// in place. canvas is the document's bounds: the result covers rect and canvas, so rect may grow.
// bytes runs the 8-bit document's rounding.
void gaussianBlur(std::vector<float> &premultiplied, Rect &rect, const Rect &canvas, double radius, bool bytes);

}  // namespace filters

}  // namespace oma::core
