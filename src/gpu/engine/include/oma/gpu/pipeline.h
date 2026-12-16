#pragma once
#include <OpenColorIO/OpenColorIO.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oma::gpu {
struct ImageView {
    int width = 0, height = 0;
    const float *pixels = nullptr;
    size_t rowBytes = 0;
    bool valid() const;
};
// Straight float32 RGBA in the caller's declared linear working space.
// Colour transforms alone may change that declaration; alpha is coverage.
struct Image {
    int width = 0, height = 0;
    std::vector<float> rgba;
    Image() = default;
    Image(int w, int h);
    bool valid() const;
    ImageView view() const;
};
// VulkanOnly runs on the device or not at all: no CPU replay, the result
// is empty and fallbackReason says why. For callers that keep a faster CPU
// path of their own.
enum class Preference { Automatic, Cpu, Vulkan, VulkanOnly };
enum class Decision { Untried, Cpu, Vulkan };
struct Capabilities {
    bool vulkan = false;
    std::string device, reason;
    uint32_t vendorId = 0, deviceId = 0, apiVersion = 0;
    int maxTextureSize = 0;
    bool exactSampledGaussian = false;
};
struct Result {
    Image image;
    // A pipeline ending in packDisplay() returns display bytes here instead
    // of image: BGRA, 8-bit, premultiplied by coverage. packed says which.
    std::vector<uint8_t> bytes;
    bool packed = false;
    bool usedVulkan = false, cancelled = false;
    std::string fallbackReason;
    double milliseconds = 0;
    uint64_t uploadedBytes = 0, downloadedBytes = 0;
    unsigned imageAllocations = 0;
};
struct Benchmark {
    bool passed = false, preferVulkan = false;
    double cpuMs = 0, vulkanMs = 0, maxError = 0, meanError = 0;
    std::string reason;
};
struct Options {
    // Exact runtime device name, for an explicit user selection or diagnostics.
    // Empty lets Vulkan choose a suitable device without vendor assumptions.
    std::string deviceName;
    uint64_t memoryBudgetBytes = 512ULL * 1024 * 1024;
    // An existing libplacebo device (pl_vulkan) to work on instead of creating
    // one: the process's shared device, which the interface draws with too.
    // Not owned; it outlives every context made on it.
    const void *vulkan = nullptr;
};

// Immutable operation list after submission. Every factory installs both a
// CPU implementation and its GPU counterpart; raw shaders are not an API.
class Pipeline {
public:
    Pipeline();
    Pipeline &colour(OCIO_NAMESPACE::ConstProcessorRcPtr processor);
    Pipeline &matrix(const std::array<float, 16> &rowMajor);
    Pipeline &exposure(float stops);
    Pipeline &gaussianBlur(float sigma);
    Pipeline &gaussianBlur(float sigmaX, float sigmaY);   // separable, either axis may be 0
    // Sampled normal distribution truncated at three times ceil(sigma), as the native filter uses.
    Pipeline &sampledGaussianBlur(float sigmaX, float sigmaY);
    // Preserve the native filter's double-precision slider values and weights.
    Pipeline &sampledGaussianBlurExact(double sigmaX, double sigmaY);
    // GEGL's finite IIR boundary convention. Limits are exclusive, in the
    // padded input's coordinates, and may lie beyond a submitted band.
    Pipeline &geglGaussianBlur(float sigmaX,float sigmaY,int right,int bottom);
    // Terminal: display bytes (BGRA, coverage-premultiplied, clamped to 0..1,
    // rounded half up, non-finite to zero). Nothing may follow it; the
    // download is a quarter of a float image.
    Pipeline &packDisplay();
    Pipeline &over(std::shared_ptr<const Image> foreground, float opacity = 1);
private:
    struct State;
    std::shared_ptr<State> state_;
    friend class Context;
};

// One context owns a Vulkan device, shader cache and reusable image pool.
// Calls are serialized. No manufacturer is used to select feature support.
// Automatic stays on CPU until this pipeline/size passes an end-to-end
// benchmark. A failed GPU job is replayed from the original input on CPU.
class Context {
public:
    explicit Context(Options = {});
    ~Context();
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    Capabilities capabilities();
    Result run(const Image &, const Pipeline &, Preference = Preference::Automatic,
               const std::atomic_bool *cancel = nullptr);
    Result run(ImageView, const Pipeline &, Preference = Preference::Automatic,
               const std::atomic_bool *cancel = nullptr);
    // Transfers optional float output storage into the job. A successful GPU
    // readback reuses its capacity; the caller can retain result.image for the
    // next job. Refusal and cancellation follow run()'s fallback rules and
    // never expose stale pixels. Storage must not alias input; packed
    // pipelines ignore it.
    Result runReusing(ImageView, const Pipeline &, Image storage, Preference = Preference::Automatic,
                      const std::atomic_bool *cancel = nullptr);
    // Match callers that retain runReusing()'s float output between jobs.
    // The first allocation stays in the discarded warm-up; ordinary run()
    // callers and packed pipelines keep their existing allocation behaviour.
    Benchmark benchmark(const Image &, const Pipeline &, int repeats = 3, bool reuseVulkanOutput = false);
    Benchmark benchmark(ImageView, const Pipeline &, int repeats = 3, bool reuseVulkanOutput = false);
    Result runAdaptive(ImageView, const Pipeline &, const std::atomic_bool *cancel = nullptr);
    // Nonblocking admission query for applications retaining their own CPU
    // path. Untried permits warmup; Cpu includes a pending or busy benchmark.
    Decision decision(int width, int height, const Pipeline &) const;
    // Callers measuring their own whole operation can use a parity-qualified
    // tile even when the library's contiguous CPU reference was faster.
    Decision parityDecision(int width, int height, const Pipeline &) const;
    // Queue measurement without running or copying a CPU result for the caller.
    // Retains at most one pending input, capped at 64 MiB. Returns if queued.
    bool warmup(ImageView, const Pipeline &, bool reuseVulkanOutput = false);
    Benchmark lastBenchmark() const;
    // A measurement is queued or running on the worker.
    bool busy() const;
private:
    struct State;
    Decision measuredDecision(int width, int height, const Pipeline &, bool parityOnly) const;
    struct Worker;
    std::unique_ptr<State> state_;
    std::unique_ptr<Worker> worker_;
};
}
