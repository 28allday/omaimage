#include "adjustment.h"

#include <cstring>

#include "adjust/adjust.h"

namespace oma::core {

namespace {

class NeutralAdjustment final : public Adjustment {
public:
    void apply(float *, std::size_t) const override {}
};

AdjustmentPtr build(const char *key, const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    using namespace adjust;
    const auto is = [key](const char *name) { return !std::strncmp(key, name, 4); };
    if (is("levl")) return makeLevels(data, size, context);
    if (is("curv")) return makeCurves(data, size, context);
    if (is("brit")) return makeBrightnessContrast(data, size, context);
    if (is("blnc")) return makeColorBalance(data, size);
    if (is("blwh")) return makeBlackWhite(data, size, context);
    if (is("hue2") || is("hue ")) return makeHueSaturation(data, size, context);
    if (is("selc")) return makeSelectiveColor(data, size, context);
    if (is("mixr")) return makeChannelMixer(data, size);
    if (is("grdm")) return makeGradientMap(data, size);
    if (is("phfl")) return makePhotoFilter(data, size, context);
    if (is("expA")) return makeExposure(data, size, context);
    if (is("nvrt")) return makeInvert();
    if (is("thrs")) return makeThreshold(data, size, context);
    if (is("post")) return makePosterize(data, size, context);
    if (is("vibA")) return makeVibrance(data, size);
    if (is("clrL")) return makeColorLookup(data, size, context);
    return nullptr;
}

}  // namespace

namespace adjust {
AdjustmentPtr neutral() { return std::make_shared<const NeutralAdjustment>(); }
}  // namespace adjust

bool isAdjustmentKey(const char *key) {
    static const char *keys[] = {"levl", "curv", "brit", "blnc", "blwh", "hue2", "hue ", "selc", "mixr", "grdm", "phfl", "expA", "nvrt", "thrs", "post", "vibA", "clrL"};
    for (const char *k : keys)
        if (!std::strncmp(key, k, 4)) return true;
    return false;
}

AdjustmentPtr makeAdjustment(const char *key, const uint8_t *data, std::size_t size, const AdjustmentContext &context) {
    return key ? build(key, data, size, context) : nullptr;
}

}  // namespace oma::core
