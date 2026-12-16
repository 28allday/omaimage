// Nomos8k SPAN OTF Medium. One session is reused across preview and output.
#pragma once
#include "onnxmodel.h"

namespace oma::inference {
class Nomos final : private OnnxModel {
    Handle<OrtSession> session;
    bool accelerated = false;

    std::vector<float> predict(OrtSession *engine, int w, int h, float *rgb) {
        auto in = tensor(rgb, {1, 3, h, w});
        auto outputs = run(engine, {"image"}, {in.get()}, {"output"});
        const auto *p = floats(outputs.front(), {1, 3, 4 * h, 4 * w});
        std::vector<float> image(p, p + 3 * 16 * w * h);
        for (auto &v : image)
            v = std::clamp(v, 0.f, 1.f);
        return image;
    }

  public:
    Nomos(const OrtApi &api, const std::string &path, const std::string &device)
        : OnnxModel(api, path, device), session(nullptr, api.ReleaseSession) {
        if (device == "check") {
            try {
                auto config = vulkan();
                auto candidate = load("nomos8k.onnx", config.get());
                // Qualify this model on a known gradient and edge. A user's
                // first tile may be blank or fully transparent.
                constexpr int w = 48, h = 40;
                std::vector<float> input(3 * w * h);
                for (int i = 0; i < w * h; ++i) {
                    input[i] = float(i % w) / w;
                    input[i + w * h] = float(i / w) / h;
                    input[i + 2 * w * h] = i % w < 20 ? .75f : .25f;
                }
                const auto ref = predict(load("nomos8k.onnx").get(), w, h, input.data());
                const auto trial = predict(candidate.get(), w, h, input.data());
                if (std::equal(ref.begin(), ref.end(), trial.begin(),
                               [](float a, float b) { return std::abs(a - b) < .005f; })) {
                    session = std::move(candidate);
                    accelerated = true;
                    return;
                }
            } catch (const std::exception &) {
                // Missing Vulkan features or incompatible driver.
            }
        }
        session = load("nomos8k.onnx");
    }
    bool usingGpu() const { return accelerated; }
    std::vector<float> enlarge(int w, int h, float *rgb) {
        try {
            return predict(session.get(), w, h, rgb);
        } catch (const std::exception &) {
            if (!accelerated) throw;
            accelerated = false;
            session = load("nomos8k.onnx");
            return predict(session.get(), w, h, rgb);
        }
    }
};
} // namespace oma::inference
