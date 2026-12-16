#include "aicli.h"
#include "sam3worker.h"
#include "selectionassist.h"
#include <QImageReader>
#include <algorithm>

namespace ai_cli {
static QList<int> coordinates(const QString &text, int count) {
    const auto parts = text.split(',');
    if (parts.size() != count) fail("Check the number of comma-separated coordinates.", 2);
    QList<int> values;
    for (const auto &part : parts) {
        bool ok;
        const auto value = part.toInt(&ok);
        if (!ok || value < 0 || value > 32768) fail("Use non-negative pixel coordinates within the image.", 2);
        values << value;
    }
    return values;
}

static QPointF pixel(const QString &text, const QSize &size) {
    const auto pos = coordinates(text, 2);
    if (pos[0] >= size.width() || pos[1] >= size.height()) fail("Point is outside the image.", 2);
    return {pos[0] + .5, pos[1] + .5};
}

QVariantList stroke(const QString &path, const QSize &size, bool normalized) {
    QVariantList points;
    const auto segments = path.split(';');
    if (segments.size() > (normalized ? 4096 : 10000)) fail("Too many points in a stroke.", 2);
    for (const auto &segment : segments) {
        const auto pos = pixel(segment, size);
        if (normalized)
            points << QVariant::fromValue(QVariantList{pos.x() / size.width(), pos.y() / size.height()});
        else
            points << pos.x() << pos.y();
    }
    return points;
}

static QImage initialMask(const Arguments &a, const QSize &size) {
    if (a.has("rect")) {
        const auto r = coordinates(a.get("rect"), 4);
        if (!r[2] || !r[3] || r[0] + r[2] > size.width() || r[1] + r[3] > size.height())
            fail("The rectangle must fit inside the image and have positive width and height.", 2);
        QImage mask(size, QImage::Format_Grayscale8);
        if (mask.isNull()) fail("Cannot allocate the selection.");
        mask.fill(0);
        for (int y = r[1]; y < r[1] + r[3]; ++y) std::fill_n(mask.scanLine(y) + r[0], r[2], 255);
        return mask;
    }
    QImageReader reader(a.get("mask"), "png");
    reader.setAutoDetectImageFormat(false);
    if (reader.size() != size) fail("The mask must be a PNG matching the document dimensions.", 3);
    const auto image = reader.read();
    if (image.isNull()) fail("Cannot read the mask PNG.", 3);
    auto mask = image.convertToFormat(QImage::Format_Grayscale8);
    if (mask.isNull()) fail("Cannot allocate the selection.");
    if (image.hasAlphaChannel()) {
        const auto rgba = image.convertToFormat(QImage::Format_RGBA8888);
        if (rgba.isNull()) fail("Cannot read mask transparency.");
        for (int y = 0; y < size.height(); ++y) {
            auto *out = mask.scanLine(y);
            const auto *in = rgba.constScanLine(y);
            for (int x = 0; x < size.width(); ++x) out[x] = (out[x] * in[x * 4 + 3] + 127) / 255;
        }
    }
    return mask;
}

QImage selection(const Arguments &a, const QSize &size, QJsonObject &result) {
    const QString tool = a.target.isEmpty() ? a.get("select", "object") : a.target;
    if (!QStringList{"object", "sky", "subject", "animal", "people"}.contains(tool))
        fail("Choose subject, sky, people, animal or object.", 2);
    const bool loaded = a.has("mask") || a.has("rect");
    if ((a.has("mask") && a.has("rect")) || (loaded && tool != "object"))
        fail("Start with one of --mask, --rect or automatic detection.", 2);
    if (a.command == "refine" && !a.has("mask")) fail("Refine requires --mask.", 2);
    const auto model = a.get(a.maskOutput() ? "model" : "selection-model", "auto");
    if (!QStringList{"auto", "sam2", "sam2.1", "sam3"}.contains(model))
        fail("Choose auto, sam2 or sam3 for selection.", 2);
    if (!loaded && tool == "object" && a.steps.isEmpty()) {
        if (a.maskOutput() || a.command == "fill" || a.has("select") || a.has("selection-model") || a.has("fine") ||
            a.has("radius") || a.has("shift") || a.has("feather") || a.has("invert") || a.has("brush-size"))
            fail("Choose an automatic selection, enter an object prompt or supply --mask or --rect.", 2);
        return {};
    }
    const bool preferSam3 = model == "auto" || model == "sam3";
    if (a.has("text") && !preferSam3) fail("Text selection requires SAM 3.", 2);
    if ((a.has("text") || model == "sam3") && !Sam3Worker::installed())
        fail("SAM 3 is not installed. Run omaimage ai install sam3.");
    if (a.has("fine") && a.has("radius")) fail("Choose --fine or an explicit --radius.", 2);
    const int longest = std::max(size.width(), size.height());
    const double diameter = a.number("brush-size", std::min(20., longest * .5), 1, longest * .5);
    const int margin = a.integer("delete-margin", 2, 0, 8);
    const double w = size.width(), h = size.height();
    SelectionAssist draft;
    const auto await = [&] {
        waitWhile([&] { return draft.running(); });
        if (!draft.error().isEmpty()) fail(draft.error());
        if (draft.sam3Fallback() && model == "sam3") fail("SAM 3 failed. Try --model auto to allow SAM 2.1 fallback.");
    };
    const auto finishArea = [&] {
        if (!draft.areaReady()) fail("This selection area is empty. Add a prompt or paint a region.", 2);
        if (a.has("fine") || (a.command == "refine" && !a.has("radius"))) {
            draft.refine();
            await();
        }
        draft.adjustEdges(a.integer("radius", draft.edgeRadius(), 0, 32), a.number("shift", draft.edgeShift(), -8, 8),
                          a.number("feather", draft.feather(), 0, 8));
        await();
    };
    draft.beginBatch(tool, preferSam3);
    await();
    if (loaded && !draft.loadMask(initialMask(a, size))) fail("The supplied mask is empty.", 3);
    bool importedArea = loaded;
    for (const auto &[step, value] : a.steps) {
        if (importedArea &&
            (step == "text" || step == "box" || step == "point" || step == "brush" || step == "exclude"))
            fail("Use --add-area before a SAM prompt to preserve the existing mask.", 2);
        if (step == "add-area") {
            finishArea();
            const int previous = draft.areaCount();
            draft.addArea();
            if (previous == draft.areaCount()) fail("Selection area limit reached.");
            importedArea = false;
        } else if (step == "text") {
            draft.describe(value);
        } else if (step == "point" || step == "exclude") {
            const auto pos = pixel(value, size);
            draft.point(pos.x() / w, pos.y() / h, step == "exclude");
        } else if (step == "box") {
            const auto box = coordinates(value, 4);
            if (box[2] <= box[0] || box[3] <= box[1] || box[2] > w || box[3] > h)
                fail("Use top-left and bottom-right box corners within the image.", 2);
            draft.box(box[0] / w, box[1] / h, box[2] / w, box[3] / h);
        } else {
            if (step == "refine-brush" && !draft.areaReady()) fail("Select an area before refining its edge.", 2);
            draft.stroke(stroke(value, size, true), diameter / (2 * longest), step == "erase", step == "brush",
                         step == "refine-brush");
        }
        await();
    }
    finishArea();
    const bool predicted = !draft.backend().isEmpty();
    const auto used = predicted ? (draft.useSam3() ? "sam3" : "sam2") : "mask";
    result["selectionModel"] = used;
    result["selectionBackend"] = predicted ? draft.backend() : QStringLiteral("CPU");
    result["areas"] = draft.areaCount();
    if (draft.sam3Fallback()) result["warning"] = "SAM 3 failed. Used SAM 2.1.";
    if (a.has("invert")) {
        auto combined = draft.combinedMask(false);
        if (combined.isNull()) fail("Cannot combine the selection.");
        combined.invertPixels();
        draft.beginBatch("object", false);
        await();
        if (!draft.loadMask(combined)) fail("The inverted selection is empty.", 2);
    }
    const bool grow = a.has("removal-mask") || a.has("delete-margin") || (a.command == "fill" && !loaded);
    const bool eligible = !a.has("invert") && draft.canCleanDelete();
    if (margin && !eligible && (a.has("removal-mask") || a.has("delete-margin")))
        fail("Removal margins need a non-inverted, unfeathered object or mask.", 2);
    const int padding = grow && eligible ? margin : 0;
    draft.setDeleteMargin(padding);
    result["deleteMargin"] = padding;
    if (a.maskOutput()) {
        auto mask = draft.combinedMask(padding > 0);
        if (mask.isNull()) fail("Cannot combine the selection.");
        return mask;
    }
    if (!draft.apply()) fail(draft.error());
    return {};
}
} // namespace ai_cli
