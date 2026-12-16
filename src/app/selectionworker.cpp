// Invoked only by --selection-worker. The controller supplies one photo in
// a private working directory, then sends bounded JSON lines on stdin.
// Requests cannot specify paths, model files, libraries or programs.
#include "../core/segmentmodel.h"
#include "verifiedruntime.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace {
using namespace oma::selection;
template <size_t N> std::array<float, N> coordinates(const QJsonValue &value) {
    const auto a = value.toArray();
    std::array<float, N> result{};
    if (a.size() != N) throw std::runtime_error("Invalid selection coordinates.");
    for (size_t i = 0; i < N; ++i) {
        const double x = a[i].toDouble(-1);
        if (!std::isfinite(x) || x < 0 || x > 1) throw std::runtime_error("Keep selection points inside the image.");
        result[i] = float(x);
    }
    return result;
}
// A SAM 3 draft needs colour refinement even when no SAM 2.1 detector
// or encoder has been loaded. Only open the runtime for an actual prompt.
struct Inference {
    VerifiedRuntime runtime{VerifiedRuntime::Task::Selection};
    Model model{*runtime.api, runtime.path, runtime.device};
};
QJsonObject handle(std::optional<Inference> &engine, const QJsonObject &request) {
    const auto action = request["action"].toString().toStdString();
    if (action == "refine") {
        refineFiles({request["radius"].toInt(-1), request["shift"].toDouble(-100),
                     request["feather"].toDouble(-1), request["brushRadius"].toInt(-1)});
        return {{"ok", true}};
    }
    Prompts prompts;
    const auto points = request["points"].toArray(), boxes = request["boxes"].toArray();
    if (points.size() + boxes.size() > 64 || boxes.size() > 16) throw std::runtime_error("Too many prompts.");
    for (const auto &entry : points) {
        const auto point = coordinates<3>(entry);
        if (point[2] != 0 && point[2] != 1) throw std::runtime_error("Invalid point label.");
        prompts.points.push_back(point);
    }
    for (const auto &entry : boxes) {
        const auto box = coordinates<4>(entry);
        if (box[0] >= box[2] || box[1] >= box[3]) throw std::runtime_error("Draw a box around the object.");
        prompts.boxes.push_back(box);
    }
    if (!engine) engine.emplace();
    auto &model = engine->model;
    // Keep the existing detector's ranking and sky sampling when the
    // separate SAM 3 process will draw the actual outline.
    if (request["locate"].toBool()) model.locate(action, prompts);
    else model.select(action, prompts);
    QJsonArray selectedPoints, selectedBoxes;
    for (const auto &p : prompts.points) selectedPoints.append(QJsonArray{p[0], p[1], p[2]});
    for (const auto &b : prompts.boxes) selectedBoxes.append(QJsonArray{b[0], b[1], b[2], b[3]});
    return {{"ok", true}, {"points", selectedPoints}, {"boxes", selectedBoxes}};
}
} // namespace

int omaSelectionWorker() try {
    QFile input, output;
    if (!input.open(stdin, QIODevice::ReadOnly) || !output.open(stdout, QIODevice::WriteOnly)) return 1;
    std::optional<Inference> engine;
    for (;;) {
        const auto line = input.readLine(32769);
        if (line.isEmpty()) return 0;
        if (!line.endsWith('\n')) return 1;
        QJsonObject result;
        try {
            result = handle(engine, QJsonDocument::fromJson(line).object());
        } catch (const std::exception &e) {
            result = {{"error", QString::fromUtf8(e.what()).simplified().left(300)}};
        }
        if (engine) result["backend"] = QString::fromStdString(engine->model.backend());
        const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n';
        if (output.write(bytes) != bytes.size() || !output.flush()) return 1;
    }
} catch (const std::exception &e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
