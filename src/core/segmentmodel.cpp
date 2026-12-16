// Local selection only. The worker has a disposable photo and a verified
// detector, encoder and decoder. It has no document handle or provider.
#include "segmentmodel.h"
#include "selectionedge.h"
#include "worker/sam.h"
#include <opencv2/imgcodecs.hpp>
#include <cmath>
#include <optional>

namespace oma::selection {
namespace {
struct Detection {
    Box box;
    int category;
    float score;

    bool person() const { return category == 0; }
    bool animal() const { return category >= 14 && category <= 23; }
    double area() const { return (box[2] - box[0]) * (box[3] - box[1]); }
    double rank() const {
        const double distance = .5 * std::hypot(box[0] + box[2] - 1, box[1] + box[3] - 1);
        const double boost = person() || animal() ? 1.25 : category >= 1 && category <= 8 ? 1.1 : 1.;
        return score * (.45 + .55 * std::sqrt(std::min(area(), .65))) * std::max(.55, 1 - .55 * distance) * boost;
    }
    bool overlaps(const Detection &other) const {
        const auto &b = other.box;
        const double w = std::min(box[2], b[2]) - std::max(box[0], b[0]);
        const double h = std::min(box[3], b[3]) - std::max(box[1], b[1]);
        return w > 0 && h > 0 && w * h > .45 * (area() + other.area() - w * h);
    }
};

// Same COCO class order, top-left letterbox, grid decoding, suppression and
// subject ranking as OmaRAW AutoTags::detectBoxes and bestSubject.
std::vector<Detection> detect(const cv::Mat &photo, const std::string &path) {
    auto detector = cv::dnn::readNetFromONNX(path);
    const double scale = 416. / std::max(photo.cols, photo.rows);
    const int width = std::max(1, int(photo.cols * scale)), height = std::max(1, int(photo.rows * scale));
    cv::Mat padded(416, 416, CV_8UC3, cv::Scalar::all(114));
    cv::resize(photo, padded(cv::Rect(0, 0, width, height)), {width, height}, 0, 0, cv::INTER_LINEAR);
    detector.setInput(cv::dnn::blobFromImage(padded));
    const auto prediction = detector.forward();
    if (prediction.type() != CV_32F || prediction.total() != 3549 * 85 || !prediction.isContinuous())
        throw std::runtime_error("Unexpected YOLOX output.");
    std::vector<Detection> candidates, kept;
    const auto *p = prediction.ptr<float>();
    for (const int stride : {8, 16, 32}) {
        const int grid = 416 / stride;
        for (int y = 0; y < grid; ++y) {
            for (int x = 0; x < grid; ++x, p += 85) {
                if (!(p[4] >= .20f)) continue;
                int category = -1;
                float score = .20f;
                for (int i = 0; i < 80; ++i) {
                    const float value = p[4] * p[5 + i];
                    if (value >= score && value <= 1) {
                        category = i;
                        score = value;
                    }
                }
                if (category < 0) continue;
                const float cx = (p[0] + x) * stride, cy = (p[1] + y) * stride;
                const float rx = .5f * stride * std::exp(std::clamp(p[2], -10.f, 10.f));
                const float ry = .5f * stride * std::exp(std::clamp(p[3], -10.f, 10.f));
                Box box{std::clamp((cx - rx) / width, 0.f, 1.f), std::clamp((cy - ry) / height, 0.f, 1.f),
                        std::clamp((cx + rx) / width, 0.f, 1.f), std::clamp((cy + ry) / height, 0.f, 1.f)};
                if (box[2] - box[0] >= .015f && box[3] - box[1] >= .015f) candidates.push_back({box, category, score});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto &a, const auto &b) { return a.score > b.score; });
    for (const auto &d : candidates) {
        if (std::none_of(kept.begin(), kept.end(), [&](const auto &k) { return d.overlaps(k); })) kept.push_back(d);
        if (kept.size() == 16) break;
    }
    std::sort(kept.begin(), kept.end(), [](const auto &a, const auto &b) { return a.rank() > b.rank(); });
    return kept;
}

// YOLOX has no sky category. Seed SAM on smooth blue or light grey patches
// along the top edge. Skip busy silhouettes instead of guessing the horizon.
std::vector<Point> skyPoints(const cv::Mat &photo) {
    std::vector<Point> points;
    for (const Point &p : {Point{.15f, .10f, 1}, Point{.5f, .05f, 1}, Point{.85f, .10f, 1}}) {
        const int x = int(p[0] * photo.cols), y = int(p[1] * photo.rows);
        const int w = std::max(1, photo.cols / 40), h = std::max(1, photo.rows / 40);
        const auto patch = cv::Rect(x - w, y - h, 2 * w + 1, 2 * h + 1) & cv::Rect({}, photo.size());
        cv::Scalar mean, sigma;
        cv::meanStdDev(photo(patch), mean, sigma);
        const auto b = mean[0], g = mean[1], r = mean[2];
        const bool blue = b > 42 && b > r + 12 && b > g && g > r;
        const bool light = std::min({b, g, r}) > 130 && std::max({b, g, r}) - std::min({b, g, r}) < 44;
        if ((blue || light) && std::max({sigma[0], sigma[1], sigma[2]}) < 26) points.push_back(p);
    }
    if (points.empty()) throw std::runtime_error("No clear sky detected. Click in the sky to select it.");
    return points;
}

} // namespace

struct Model::State {
    cv::Mat photo;
    Sam sam;
    std::string directory;
    std::optional<std::vector<Detection>> detections;
    State(const OrtApi &api, const std::string &path, const std::string &gpu) : sam(api, path, gpu), directory(path) {
        photo = loadPhoto();
    }

    const std::vector<Detection> &objects() {
        if (!detections) detections = detect(photo, directory + "yolox_nano.onnx");
        return *detections;
    }

    Prompts automatic(const std::string &action) {
        if (action == "sky") return {skyPoints(photo), {}};
        if (action != "subject" && action != "people" && action != "animal")
            throw std::runtime_error("Unknown selection request.");
        Prompts result;
        for (const auto &d : objects()) {
            if ((action == "people" && !d.person()) || (action == "animal" && !d.animal())) continue;
            // Keep the best person even in a difficult photo. Demand a
            // stronger match before adding more people to the same mask.
            if (!result.boxes.empty() && d.score < .55f) continue;
            result.boxes.push_back(d.box);
            if (action != "people") break;
        }
        if (result.boxes.empty()) {
            const std::string what = action == "people" ? "person" : action == "animal" ? "animal" : "clear subject";
            throw std::runtime_error("No " + what + " detected. Click or drag a box around the subject.");
        }
        // A frame-filling box alone barely constrains SAM. In close-ups
        // include a foreground point to disambiguate the background.
        if (result.boxes.size() == 1) {
            const auto &b = result.boxes.front();
            if ((b[2] - b[0]) * (b[3] - b[1]) > .90f)
                result.points.push_back({(b[0] + b[2]) * .5f, (b[1] + b[3]) * .5f, 1});
        }
        return result;
    }

    // A long scribble can span parts with different textures, such as a
    // face and a jacket. Use a detected object's box only if a separate
    // SAM prediction confirms the brush actually touched that object.
    void anchorBrush(Prompts &prompts, bool proposeOnly = false) {
        if (!prompts.boxes.empty() || prompts.points.size() < 2) return;
        for (const auto &d : objects()) {
            if (d.score < .55f) continue;
            const auto &b = d.box;
            if (!std::all_of(prompts.points.begin(), prompts.points.end(), [&](const auto &p) {
                    return p[2] && p[0] >= b[0] && p[0] <= b[2] && p[1] >= b[1] && p[1] <= b[3];
                })) continue;
            if (proposeOnly) {
                // The SAM 3 worker will check the stroke against its own mask.
                prompts.boxes = {b};
                return;
            }
            const auto predicted = sam.predict(photo, {}, &b);
            const auto hits = std::count_if(prompts.points.begin(), prompts.points.end(), [&](const auto &p) {
                return predicted.at<float>(std::min(255, int(p[1] * 256)), std::min(255, int(p[0] * 256))) > 0;
            });
            if (size_t(hits) * 4 >= prompts.points.size() * 3) {
                prompts.boxes = {b};
                return;
            }
        }
    }

    cv::Mat mask(const Prompts &prompts) {
        cv::Mat logits;
        if (prompts.boxes.empty()) {
            if (std::none_of(prompts.points.begin(), prompts.points.end(), [](const auto &p) { return p[2] == 1; }))
                throw std::runtime_error("Click inside an object first.");
            logits = sam.predict(photo, prompts.points, nullptr);
        } else {
            // People may contain several separate instances. Give each box
            // its own SAM prediction, then unite them at the native grid.
            for (const auto &box : prompts.boxes) {
                auto points = prompts.points;
                if (prompts.boxes.size() > 1) {
                    std::erase_if(points, [&](const auto &p) {
                        return p[2] && (p[0] < box[0] || p[0] > box[2] || p[1] < box[1] || p[1] > box[3]);
                    });
                }
                auto prediction = sam.predict(photo, points, &box);
                if (logits.empty()) logits = prediction;
                else cv::max(logits, prediction, logits);
            }
        }
        // Resize signed logits before thresholding, including at document
        // sizes larger than the editor preview.
        cv::Mat full;
        cv::resize(logits, full, photo.size(), 0, 0, cv::INTER_LINEAR);
        return full > 0;
    }
};

Model::Model(const OrtApi &api, const std::string &directory, const std::string &gpu)
    : state(std::make_unique<State>(api, directory, gpu)) {}
Model::~Model() = default;
void Model::locate(const std::string &action, Prompts &prompts) {
    if (action == "brush") state->anchorBrush(prompts, true);
    else prompts = state->automatic(action);
}
std::string Model::backend() const { return state->sam.backend(); }

void Model::select(const std::string &action, Prompts &prompts) {
    if (action == "brush") state->anchorBrush(prompts);
    else if (action != "mask") prompts = state->automatic(action);
    const auto result = state->mask(prompts);
    const auto count = size_t(cv::countNonZero(result));
    if (!count) throw std::runtime_error("No object found. Try a box or another point.");
    if (count >= result.total() * .998)
        throw std::runtime_error("The outline covers the whole image. Try a tighter box or exclude a point.");
    if (!cv::imwrite("result.pgm", result)) throw std::runtime_error("Cannot write the temporary selection.");
}
} // namespace oma::selection
