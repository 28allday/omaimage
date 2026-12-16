#pragma once
#include <cstddef>
#include <cstdint>
#include "../core/api/omaprojection.h"

// App-local loadable adapter for the application's GPU engine. The host checks
// both this ABI and OCIO's version before passing a ConstProcessorRcPtr.
constexpr int OMA_COLOUR_GPU_ABI = 12;
struct OmaGpuInfo {
    int available = 0, maxTextureSize = 0;
    char device[256] = {}, reason[512] = {};
};
struct OmaGpuStats {
    int usedVulkan = 0, passed = 0, preferred = 0;
    double milliseconds = 0, cpuMs = 0, gpuMs = 0, maxError = 0;
    uint64_t uploaded = 0, downloaded = 0;
    unsigned allocations = 0;
    char reason[512] = {};
};
// The process's one Vulkan device (see oma/gpu/device.h): Vulkan handles as
// void pointers, and the queue the interface submits on.
struct OmaSharedDevice {
    void *instance = nullptr, *physicalDevice = nullptr, *device = nullptr, *getInstanceProcAddr = nullptr;
    uint32_t queueFamily = 0, queueIndex = 0;
    char name[256] = {}, reason[512] = {};
};
struct OmaColourGpuApi {
    int abi;
    const char *ocioVersion;
    void *(*create)(const char *device, uint64_t budget);
    void (*destroy)(void *);
    int (*info)(void *, OmaGpuInfo *);
    // mode: 0 automatic, 1 explicit Vulkan diagnostic, 2 CPU diagnostic.
    int (*transform)(void *, const void *ocioProcessor, const float *rgba,
                     int w, int h, size_t stride, int mode, float *output, OmaGpuStats *);
    int (*benchmark)(void *, const void *ocioProcessor, const float *rgba,
                     int w, int h, size_t stride, OmaGpuStats *);
    int (*lastBenchmark)(void *, OmaGpuStats *);
    int (*decision)(void *, const void *ocioProcessor, int w, int h); // 0 untried, 1 CPU, 2 Vulkan
    int (*warmup)(void *, const void *ocioProcessor, const float *, int w, int h, size_t stride);
    // Display bytes straight from the engine: BGRA, 8-bit, premultiplied by
    // coverage; the download is a quarter of the float one. benchmark,
    // decision and warmup above judge THIS pipeline, the one the display
    // uses; transform (float) stays for diagnostics.
    int (*transformPacked)(void *, const void *ocioProcessor, const float *rgba,
                           int w, int h, size_t stride, int mode, uint8_t *bgra, OmaGpuStats *);
    // Gaussian blur of a straight-alpha linear tile, in place, on the device
    // or not at all (0 done, 1 not done and the tile is untouched). Admission
    // is by tile size: blurDecision as decision, blurWarmup queues the
    // measurement.
    // Zero right and bottom select the native sampled Gaussian kernel.
    int (*blur)(void *, float *rgba, int w, int h, size_t stride, double sigmaX, double sigmaY, int right, int bottom, OmaGpuStats *);
    int (*blurDecision)(void *, int w, int h);   // 0 untried, 1 CPU, 2 Vulkan, 3 being measured
    int (*blurWarmup)(void *, const float *rgba, int w, int h, size_t stride);
    void *(*projectionCreate)(const char *device, uint64_t budget);
    void (*projectionDestroy)(void *);
    int (*projectionCached)(void *, const OmaProjectionLayer *, int, int, int, int, int, uint64_t *revisions);
    int (*projectionRender)(void *, const OmaProjectionLayer *, int, int, int, int, int, float *, uint64_t *, uint64_t *);
    // Creates the shared device before any context (0 done; 1 not, and
    // `reason` says why). Contexts created after it work on it.
    int (*sharedDevice)(const char *device, const char *const *instanceExtensions, int count, OmaSharedDevice *);
    // The document composite on the shared device (oma::gpu::Projection::mirror,
    // hold, release, drop). pixels null: the previous render's output.
    int (*projectionMirror)(void *, uint64_t document, int imageW, int imageH, int x, int y, int w, int h, const float *pixels, size_t stride);
    int (*projectionHold)(void *, uint64_t document, uint64_t *image, int *layout, int *w, int *h);   // 0 held
    void (*projectionRelease)(void *, uint64_t document, int layout, uint64_t semaphore, uint64_t value);
    void (*projectionDrop)(void *, uint64_t document);
    // A rect of the composite downloaded (0 done).
    int (*projectionRead)(void *, uint64_t document, int x, int y, int w, int h, float *pixels, size_t stride);
    // projectionRender with a null output renders on the device only.
    // Appended in ABI 12. Tile parity is a prerequisite for whole-job timing.
    int (*blurQualification)(void *, int w, int h);
};
using OmaColourGpuEntry = const OmaColourGpuApi *(*)();
