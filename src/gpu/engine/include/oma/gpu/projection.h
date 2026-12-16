#pragma once
#include <oma/gpu/pipeline.h>
#include "projectionlayer.h"

namespace oma::gpu {
// A bounded LRU of resident source tiles. Only changed sources upload; all
// intermediate composites stay on the device. One final float download
// supplies the legacy engine’s authoritative projection (picking, tools, export, canvas).
// There is deliberately no approximate CPU compositor here: a refusal
// leaves the caller to render its original legacy graph.
class Projection {
public:
    explicit Projection(Options = {});
    ~Projection();
    bool supportsNativeCompositing();
    bool cached(const ProjectionLayer &, ProjectionRect);
    uint64_t residentRevision(const ProjectionLayer &);   // 0 when no tile is resident
    // With `into` (rect-sized RGBA float rows) the composite downloads
    // straight there and the result carries no image of its own.
    // download false: the result stays on the device (for mirror()).
    Result render(const std::vector<ProjectionLayer> &, ProjectionRect, float *into = nullptr, bool download = true);
    // A document's composite on the device: the whole image, kept equal to the
    // engine's projection by mirroring every validated rect into it, so the
    // interface (on the same device) can take pixels without a readback.
    // `pixels` (rect-sized rows at `stride` bytes) or, when null, the output
    // of the render() just before, of which the rect is a part. 0 done, 1 failed
    // (the composite no longer holds this rect), 2 done on a composite just
    // (re)created for this image size: nothing else in it is valid yet.
    int mirror(uint64_t document, int imageWidth, int imageHeight, ProjectionRect, const float *pixels, size_t stride);
    // Hands the composite to the interface: its writes finished, laid out for
    // transfer. `image` is the VkImage. Mirroring into a held composite fails
    // until release(); release waits on `semaphore` (a timeline VkSemaphore,
    // 0 for none) reaching `value` before the device touches it again.
    struct Held { uint64_t image = 0; int layout = 0, width = 0, height = 0; };
    bool hold(uint64_t document, Held *);
    void release(uint64_t document, int layout, uint64_t semaphore, uint64_t value);
    void drop(uint64_t document);
    // A rect of the document's composite downloaded (rect-sized rows at
    // `stride` bytes): the engine's pixels where it rendered on the device only.
    bool read(uint64_t document, ProjectionRect, float *pixels, size_t stride);
    void clear();
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
