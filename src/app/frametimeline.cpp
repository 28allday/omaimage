#include "frametimeline.h"
#include <QBuffer>
#include <QFile>
#include <webp/encode.h>
#include <QColorSpace>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <webp/mux.h>
#include <memory>
extern "C" {
#include "../core/api/bridge.h"
}

namespace {
constexpr int maxFrames = 512;
constexpr int maxPixels = 16 * 1024 * 1024;
QVariantList sources(bool comps) {
    QVariantList rows;
    if (comps) {
        std::unique_ptr<char, decltype(&oma_free)> json(oma_layer_comps_json(), &oma_free);
        const auto list = QJsonDocument::fromJson(json ? json.get() : "{}").object()["comps"].toArray();
        for (const auto &item : list) {
            const auto obj = item.toObject();
            if (obj["id"].toInteger() > 0)
                rows << QVariantMap{{"comp",true},{"source",obj["id"].toInteger()},{"name",obj["name"].toString()},{"ms",100}};
        }
    } else {
        for (int index = oma_layer_top_count() - 1; index >= 0; --index) {
            const int id = oma_layer_top_at(index);
            if (!oma_layer_is_adjustment(id))
                rows << QVariantMap{{"comp",false},{"source",id},{"name",QString::fromUtf8(oma_layer_name(id))},{"ms",100}};
        }
    }
    return rows;
}

bool matches(const QVariantList &rows) {
    if (rows.isEmpty() || rows.size() > maxFrames) return false;
    const bool comps = rows.first().toMap()["comp"].toBool();
    const auto options = sources(comps);
    for (const auto &v : rows) {
        const auto row = v.toMap();
        const auto obj = QJsonObject::fromVariantMap(row);
        if (obj.size() != 4 || !obj["comp"].isBool() || obj["comp"].toBool() != comps || !obj["name"].isString() ||
            obj["source"].toInteger(-1) < 0 || obj["ms"].toInt() < 10 || obj["ms"].toInt() > 60000) return false;
        bool found = false;
        for (const auto &opt : options) {
            const auto candidate = opt.toMap();
            if (candidate["source"].toLongLong() == obj["source"].toInteger() && candidate["name"] == row["name"]) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}
// Live IDs survive reordering but are allocated anew on reopen. Translate
// only at the file boundary, using the PSD writer's exact layer numbering.
bool translateLayers(QVariantList &rows, int version, bool saving) {
    if (rows.isEmpty() || rows.size() > maxFrames) return false;
    if (rows.first().toMap()["comp"].toBool()) return true;
    const int count = oma_layer_top_count();
    QVector<uint32_t> saved(count);
    if (version == 2 && oma_layer_top_psd_ids(saved.data(), count)) return false;
    QHash<qint64, qint64> ids;
    QHash<QString, int> names;
    for (int i = 0; i < count; ++i) {
        const int live = oma_layer_top_at(i);
        if (oma_layer_is_adjustment(live)) continue;
        if (version == 1) {
            ids.insert(i, live);
            ++names[QString::fromUtf8(oma_layer_name(live))];
        } else if (saved[i]) {
            if (saving) ids.insert(live, saved[i]);
            else ids.insert(saved[i], live);
        }
    }
    for (auto &item : rows) {
        auto row = item.toMap();
        const auto source = QJsonValue::fromVariant(row["source"]).toInteger(-1);
        if (!ids.contains(source)) return false;
        if (version == 1 && names.value(row["name"].toString()) != 1) return false;
        row["source"] = ids.value(source);
        item = row;
    }
    return true;
}

bool writeFile(const QUrl &url, const QByteArray &bytes, const QString &suffix) {
    if (!url.isLocalFile() || !url.toLocalFile().endsWith(suffix, Qt::CaseInsensitive) || bytes.isEmpty()) return false;
    QSaveFile file(url.toLocalFile());
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
}

bool FrameTimeline::fail(const QString &message) {
    status = message;
    emit changed();
    return false;
}
bool FrameTimeline::current() const {
    return oma_doc_is_open() && document == oma_docs_id(oma_docs_current());
}
void FrameTimeline::checkDocument() {
    const int id = oma_doc_is_open() ? oma_docs_id(oma_docs_current()) : -1;
    if (id == document) return;
    document = id;
    sequence.clear();
    undoStack.clear();
    redoStack.clear();
    status.clear();
    emit changed();
}
void FrameTimeline::replace(const QVariantList &rows) {
    if (sequence != rows) {
        undoStack.append(sequence);
        if (undoStack.size() > 100) undoStack.removeFirst();
        redoStack.clear();
        sequence = rows;
    }
    status.clear();
    emit changed();
}
bool FrameTimeline::build(bool comps) {
    checkDocument();
    if (!current()) return fail(tr("Open a document first."));
    const auto rows = sources(comps);
    if (rows.isEmpty() || rows.size() > maxFrames) return fail(tr("Choose a source with 1–512 layers or layer comps."));
    replace(rows);
    return true;
}
bool FrameTimeline::edit(int frame, const QString &operation, int value) {
    if (!current() || frame < 0 || frame >= sequence.size()) return false;
    auto rows = sequence;
    if (operation == "duration" && value >= 10 && value <= 60000) {
        auto row = rows.at(frame).toMap();
        row["ms"] = value;
        rows[frame] = row;
    } else if (operation == "move" && value >= 0 && value < rows.size()) rows.move(frame,value);
    else if (operation == "duplicate" && rows.size() < maxFrames) rows.insert(frame + 1, sequence.at(frame));
    else if (operation == "remove") rows.removeAt(frame);
    else return fail(tr("Check the frame position and duration (10–60,000 ms)."));
    replace(rows);
    return true;
}
bool FrameTimeline::undo(bool forward) {
    auto &from = forward ? redoStack : undoStack;
    auto &to = forward ? undoStack : redoStack;
    if (!current() || from.empty()) return false;
    to.append(sequence);
    sequence = from.takeLast();
    status.clear();
    emit changed();
    return true;
}
bool FrameTimeline::available() const {
    return current() && matches(sequence) && oma_doc_width() <= WEBP_MAX_DIMENSION && oma_doc_height() <= WEBP_MAX_DIMENSION &&
           qint64(oma_doc_width()) * oma_doc_height() <= maxPixels;
}
QImage FrameTimeline::render(int index) {
    if (index < 0 || index >= sequence.size()) return {};
    const int w = oma_doc_width(), h = oma_doc_height();
    QImage linear(w,h,QImage::Format_RGBA32FPx4);
    auto *pixels = reinterpret_cast<float *>(linear.bits());
    if (!pixels) return {};
    const auto row = sequence[index].toMap();
    if (row["comp"].toBool()) {
        if (oma_design_read_linear(0,row["source"].toUInt(),w,h,pixels,nullptr)) return {};
    } else if (oma_layer_render_linear(row["source"].toInt(),0,0,w,h,pixels)) return {};
    linear.setColorSpace(QColorSpace::SRgbLinear);
    return linear.convertedToColorSpace(QColorSpace::SRgb, QImage::Format_RGBA8888);
}
QString FrameTimeline::preview(int frame) {
    if (!available()) {
        fail(tr("Check frame sources and canvas size. Preview supports up to 16 megapixels."));
        return {};
    }
    auto image = render(frame);
    if (image.isNull()) { fail(tr("Could not render this frame.")); return {}; }
    if (image.width() > 720 || image.height() > 420)
        image = image.scaled(720,420,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG")) return {};
    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(buffer.data().toBase64());
}
bool FrameTimeline::load(const QUrl &url) {
    checkDocument();
    QFile file(url.toLocalFile());
    if (!current() || !url.isLocalFile() || !file.open(QIODevice::ReadOnly) || file.size() > 1024*1024)
        return fail(tr("Could not open this timeline."));
    const auto obj = QJsonDocument::fromJson(file.readAll()).object();
    auto rows = obj["frames"].toArray().toVariantList();
    const int version = obj["version"].toInt();
    if ((version != 1 && version != 2) || obj["width"].toInt() != oma_doc_width() ||
        obj["height"].toInt() != oma_doc_height() || !translateLayers(rows, version, false) || !matches(rows))
        return fail(tr("The timeline has invalid, missing or ambiguous sources. Check the document or rebuild the sequence."));
    replace(rows);
    return true;
}
bool FrameTimeline::save(const QUrl &url) {
    if (m_fileWriteGuard) {
        const auto reason = m_fileWriteGuard(url);
        if (!reason.isEmpty()) return fail(reason);
    }
    if (!current() || !matches(sequence)) return fail(tr("Check the timeline’s frame sources."));
    auto rows = sequence;
    if (!translateLayers(rows, 2, true)) return fail(tr("Could not identify the frame layers for saving."));
    const auto bytes = QJsonDocument(QJsonObject{{"version",2},{"width",oma_doc_width()},{"height",oma_doc_height()},
                                            {"frames",QJsonArray::fromVariantList(rows)}}).toJson();
    if (bytes.size() > 1024*1024 || !writeFile(url,bytes,".omaframes")) return fail(tr("Could not save the .omaframes file."));
    status = tr("Timeline saved.");
    emit changed();
    return true;
}
bool FrameTimeline::exportWebp(const QUrl &url) {
    if (m_fileWriteGuard) {
        const auto reason = m_fileWriteGuard(url);
        if (!reason.isEmpty()) return fail(reason);
    }
    if (!available()) return fail(tr("Check the frame sources and the 16 megapixel canvas limit."));
    const int w = oma_doc_width(), h = oma_doc_height();
    std::unique_ptr<WebPAnimEncoder, decltype(&WebPAnimEncoderDelete)> encoder(WebPAnimEncoderNew(w,h,nullptr), &WebPAnimEncoderDelete);
    WebPConfig config;
    if (!encoder || !WebPConfigInit(&config)) return fail(tr("Could not start the WebP encoder."));
    config.lossless = 1;
    config.method = 3;
    int time = 0;
    for (int i = 0; i < sequence.size(); ++i) {
        const QImage image = render(i);
        WebPPicture picture;
        if (image.isNull() || !WebPPictureInit(&picture)) return fail(tr("Could not render frame %1.").arg(i+1));
        picture.width = w;
        picture.height = h;
        picture.use_argb = 1;
        const bool ok = WebPPictureImportRGBA(&picture,image.constBits(),int(image.bytesPerLine())) &&
                        WebPAnimEncoderAdd(encoder.get(), &picture, time, &config);
        WebPPictureFree(&picture);
        if (!ok) return fail(tr("Could not encode frame %1.").arg(i+1));
        time += sequence[i].toMap()["ms"].toInt();
    }
    WebPData data{};
    const bool ok = WebPAnimEncoderAdd(encoder.get(), nullptr, time, nullptr) && WebPAnimEncoderAssemble(encoder.get(), &data) &&
                    writeFile(url,QByteArray::fromRawData(reinterpret_cast<const char *>(data.bytes),qsizetype(data.size)),".webp");
    WebPDataClear(&data);
    if (!ok) return fail(tr("Could not write the WebP file."));
    status = tr("Exported %1 frames.").arg(sequence.size());
    emit changed();
    return true;
}
