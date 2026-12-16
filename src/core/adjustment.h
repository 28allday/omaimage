// An adjustment layer's operation. Works on the document's encoded values.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

namespace oma::core {

class Adjustment {
public:
    virtual ~Adjustment() = default;
    // Replaces the colour of each unassociated RGBA pixel in place. Alpha stays. Must be thread-safe.
    virtual void apply(float *rgba, std::size_t pixels) const = 0;
};
using AdjustmentPtr = std::shared_ptr<const Adjustment>;

// What an adjustment may need to know about its document.
struct AdjustmentContext {
    int depth = 8;              // 8, 16 or 32 bits per channel
    bool gray = false;          // the document is grayscale
    const uint8_t *icc = nullptr;   // the document's profile, when it has one
    std::size_t iccSize = 0;
    // The layer's CgEd block, when it has one: Brightness/Contrast keeps its amounts there.
    const uint8_t *contentGenerator = nullptr;
    std::size_t contentGeneratorSize = 0;
};

// The operation for an adjustment layer's info block, identified by its key (levl, curv, brit,
// blnc, blwh, hue2, "hue ", selc, mixr, grdm, phfl, expA, nvrt, thrs, post, vibA, clrL). Null when
// the key is not an adjustment or its data is damaged: the layer then draws nothing.
AdjustmentPtr makeAdjustment(const char *key, const uint8_t *data, std::size_t size, const AdjustmentContext &context);

// True for the keys above.
bool isAdjustmentKey(const char *key);

}  // namespace oma::core
