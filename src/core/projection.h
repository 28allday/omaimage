// Optional Vulkan compositing of a document's dirty region. CPU compositing owns all refusals.
#pragma once
#include <cstdint>
#include <memory>

namespace oma::core {
struct DocumentState;
struct Rect;
struct Layer;
class Surface;

class DocumentProjection {
public:
    DocumentProjection();
    ~DocumentProjection();
    void compose(const DocumentState &state, const Rect &dirty, Surface &target);
    void invalidateMirror();
    uint64_t deviceId();
    bool sync(const DocumentState &state, const Surface &target);
private:
    struct Cache;
    std::unique_ptr<Cache> cache;
};

// The same source and masks used by the CPU compositor, before layer Fill and opacity.
void projectionSource(const Layer &layer, const Rect &rect, float *pixels);
bool projectionDeviceAvailable();
// A device can display the CPU composite even when native shader precision is unavailable.
bool projectionNativePrecisionRefused();
// Read the resident canvas composite through the graphics runtime.
bool readDeviceProjection(uint64_t document, const Rect &rect, float *pixels);
}
