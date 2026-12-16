// The same LaMa FP32 export and linear-light view transform as OmaRAW.
// The document and its full-resolution mask stay in the parent process.
#pragma once
#include "onnxmodel.h"
#include "lamablend.h"
#include "../api/fillprotocol.h"

namespace oma::inference {
class Lama final : private OnnxModel {
    static constexpr int side = OMA_LAMA_SIDE;
    static constexpr int plane = side * side;

    // Scale the visible context before the reversible highlight compression.
    // A saturated object inside the mask must not affect the exposure.
    static double exposure(const std::vector<float> &rgba) {
        std::vector<float> samples;
        for (size_t i = 0; i < rgba.size(); i += 4) {
            if (!rgba[i + 3]) continue;
            for (int c = 0; c < 3; ++c) samples.push_back(std::max(0.f, rgba[i + c]));
        }
        if (samples.empty()) throw std::runtime_error("No visible context for AI Fill.");
        const auto percentile = samples.begin() + (samples.size() - 1) * 95 / 100;
        std::nth_element(samples.begin(), percentile, samples.end());
        return 1. / std::max(.05, double(*percentile));
    }

    static float encode(float linear, double scale) {
        const double x = std::max(0., linear * scale);
        const double m = x / (1 + x);
        const double srgb = m <= .0031308 ? m * 12.92 : 1.055 * std::pow(m, 1 / 2.4) - .055;
        return float(std::round(srgb * 255.) / 255.);
    }
    static float decode(float value, double scale) {
        const double x = std::clamp(double(value), 0., 254.5) / 255.;
        const double m = x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
        return float(m / (1 - m) / scale);
    }
    static int mirror(int x, int length) {
        x %= 2 * length;
        return x < length ? x : 2 * length - 1 - x;
    }

    std::vector<float> predict(const Value &image, const Value &mask, const OrtSessionOptions *config) {
        auto session = load("lama.onnx", config);
        auto output = run(session.get(), {"image", "mask"}, {image.get(), mask.get()}, {"output"});
        const auto *rgb = floats(output.front(), {1, 3, side, side});
        return {rgb, rgb + plane * 3};
    }

    std::vector<float> infer(const Value &image, const Value &mask, bool &accelerated) {
        accelerated = false;
        if (gpu == "check" || gpu == "verified") {
            try {
                auto options = vulkan();
                auto result = predict(image, mask, options.get());
                if (gpu == "check") {
                    // OmaRAW qualifies each model independently. Passing SAM's
                    // check does not imply the Fourier layers here will agree.
                    auto reference = predict(image, mask, nullptr);
                    for (size_t i = 0; i < result.size(); ++i)
                        if (std::abs(reference[i] - result[i]) > 2.f + .02f * std::abs(result[i])) return reference;
                }
                accelerated = true;
                return result;
            } catch (const std::exception &) {
                // An unsupported operator, driver error or invalid tensor
                // leaves the same immutable input available to CPU inference.
            }
        }
        return predict(image, mask, nullptr);
    }

  public:
    Lama(const OrtApi &api, const std::string &path, const std::string &device)
        : OnnxModel(api, path, device) {}

    bool repair(int width, int height, std::vector<float> &rgba) {
        const double scale = exposure(rgba);
        std::vector<float> image(3 * plane), mask(plane);
        // Expand the model's blind area slightly to hide anti-aliased fringes.
        // The editor still clips the applied repair to its native mask.
        const int pad = int(std::lround(.005 * std::max(width, height)));
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto *p = rgba.data() + (y * width + x) * 4;
                if (!p[3]) {
                    const int x0 = std::max(0, x - pad), x1 = std::min(width, x + pad + 1);
                    for (int r = std::max(0, y - pad); r <= std::min(height - 1, y + pad); ++r)
                        std::fill_n(mask.data() + r * side + x0, x1 - x0, 1.f);
                } else {
                    for (int c = 0; c < 3; ++c) image[c * plane + y * side + x] = encode(p[c], scale);
                }
            }
        }
        for (int y = 0; y < side; ++y) {
            for (int x = y < height ? width : 0; x < side; ++x) {
                const int dst = y * side + x, src = mirror(y, height) * side + mirror(x, width);
                mask[dst] = mask[src];
                for (int c = 0; c < 3; ++c) image[c * plane + dst] = image[c * plane + src];
            }
        }
        if (std::count(mask.begin(), mask.end(), 0.f) < 16)
            throw std::runtime_error("Include more surrounding image detail.");
        auto rgb = tensor(image.data(), {1, 3, side, side});
        auto hole = tensor(mask.data(), {1, 1, side, side});
        bool accelerated = false;
        auto out = infer(rgb, hole, accelerated);
        if (pad) matchLamaBoundary(width, height, rgba.data(), image.data(), mask.data(), out.data());
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                auto *p = rgba.data() + (y * width + x) * 4;
                if (p[3]) continue;
                for (int c = 0; c < 3; ++c) {
                    p[c] = decode(out[c * plane + y * side + x], scale);
                    if (!std::isfinite(p[c])) throw std::runtime_error("Invalid AI Fill patch.");
                }
                p[3] = 1;
            }
        }
        return accelerated;
    }
};
} // namespace oma::inference
