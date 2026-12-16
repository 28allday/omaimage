// SAM 2.1 Hiera Tiny. Only the image encoder uses Vulkan. The interactive
// decoder stays on CPU and reuses the embedding throughout the preview.
#pragma once
#include "../segmentmodel.h"
#include "onnxmodel.h"
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>

namespace oma::selection {
class Sam final : private inference::OnnxModel {
    Handle<OrtSession> decoder;
    std::vector<Value> features;
    bool usingGpu = false;

    std::vector<Value> embed(const Value &input, const OrtSessionOptions *config) {
        auto encoder = load("sam2.encoder.onnx", config);
        auto result = run(encoder.get(), {"image"}, {input.get()}, {"high_res_feats_0", "high_res_feats_1", "image_embed"});
        floats(result[0], {1, 32, 256, 256});
        floats(result[1], {1, 64, 128, 128});
        floats(result[2], {1, 256, 64, 64});
        return result;
    }
    bool matches(const Value &cpu, const Value &candidate, std::initializer_list<int64_t> shape) {
        const auto *reference = floats(cpu, shape);
        const auto *actual = floats(candidate, shape);
        size_t n = 1;
        for (const auto size : shape) n *= size;
        // Match the tolerances used by OmaRAW's encoder qualification.
        for (size_t i = 0; i < n; ++i)
            if (std::abs(reference[i] - actual[i]) > .05f + .02f * std::abs(actual[i])) return false;
        return true;
    }
    void encode(const cv::Mat &source) {
        cv::Mat scaled;
        cv::resize(source, scaled, {1024, 1024}, 0, 0,
                   std::min(source.rows, source.cols) > 1024 ? cv::INTER_AREA : cv::INTER_LINEAR);
        auto image = cv::dnn::blobFromImage(scaled, 1. / 255., scaled.size(), cv::Scalar(), true);
        const float mean[] = {.485f, .456f, .406f}, stddev[] = {.229f, .224f, .225f};
        for (int c = 0; c < 3; ++c) {
            auto *plane = image.ptr<float>(0, c);
            for (int i = 0; i < 1024 * 1024; ++i)
                plane[i] = (plane[i] - mean[c]) / stddev[c];
        }
        auto input = tensor(image.ptr<float>(), {1, 3, 1024, 1024});
        if (gpu == "check" || gpu == "verified") {
            try {
                auto accelerated = vulkan();
                auto candidate = embed(input, accelerated.get());
                if (gpu == "check") {
                    auto reference = embed(input, nullptr);
                    if (!matches(reference[0], candidate[0], {1, 32, 256, 256}) ||
                        !matches(reference[1], candidate[1], {1, 64, 128, 128}) ||
                        !matches(reference[2], candidate[2], {1, 256, 64, 64})) {
                        features = std::move(reference);
                        return;
                    }
                }
                features = std::move(candidate);
                usingGpu = true;
                return;
            } catch (const std::exception &) {
                // Driver, allocation or non-finite output errors all use
                // the same trusted CPU path for this image.
            }
        }
        features = embed(input, nullptr);
    }

  public:
    Sam(const OrtApi &api, const std::string &path, const std::string &gpu)
        : OnnxModel(api, path, gpu), decoder(nullptr, api.ReleaseSession) {}

    std::string backend() const { return features.empty() ? "" : usingGpu ? "Vulkan" : "CPU"; }

    cv::Mat predict(const cv::Mat &image, const std::vector<Point> &points, const Box *box) {
        if (features.empty()) encode(image);
        if (!decoder) decoder = load("sam2.decoder.onnx");
        std::vector<float> coordinates, labels;
        auto add = [&](float x, float y, float label) {
            coordinates.push_back(x * 1024);
            coordinates.push_back(y * 1024);
            labels.push_back(label);
        };
        for (const auto &p : points) add(p[0], p[1], p[2]);
        if (box) {
            add((*box)[0], (*box)[1], 2);
            add((*box)[2], (*box)[3], 3);
        }
        const int64_t n = labels.size();
        std::vector<float> mask(256 * 256);
        float hasMask = 0;
        auto coords = tensor(coordinates.data(), {1, n, 2});
        auto classes = tensor(labels.data(), {1, n});
        auto prior = tensor(mask.data(), {1, 1, 256, 256});
        auto usePrior = tensor(&hasMask, {1});
        auto result = run(decoder.get(),
                          {"high_res_feats_0", "high_res_feats_1", "image_embed", "point_coords", "point_labels",
                           "mask_input", "has_mask_input"},
                          {features[0].get(), features[1].get(), features[2].get(), coords.get(), classes.get(),
                           prior.get(), usePrior.get()},
                          {"masks", "iou_predictions"});
        const auto *scores = floats(result[1], {1, 3});
        const auto best = std::max_element(scores, scores + 3) - scores;
        auto *masks = floats(result[0], {1, 3, 256, 256});
        return cv::Mat(256, 256, CV_32F, masks + best * 256 * 256).clone();
    }
};
} // namespace oma::selection
