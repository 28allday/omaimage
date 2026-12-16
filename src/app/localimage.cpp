#include "localimage.h"
#include "../core/api/fillprotocol.h"
#include <QBuffer>
#include <QColorSpace>
#include <QPainter>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace localimage {
using oma::core::assist::Task;

QImage source(const Input &in) {
    if (in.rgba.empty()) return {};
    return QImage(in.rgba.data(), in.width, in.height, in.width * 4, QImage::Format_RGBA8888);
}

QString dataUrl(const QImage &view) {
    QBuffer encoded;
    if (view.isNull() || !encoded.open(QIODevice::WriteOnly) || !view.save(&encoded, "PNG")) return {};
    return "data:image/png;base64," + QString::fromLatin1(encoded.data().toBase64());
}

QSize modelSize(const Input &in, bool lama, bool vulkan) {
    // Keep the inference budget independent of the native canvas size.
    const QSize size(in.resultWidth(), in.resultHeight());
    if (lama) return size.scaled(OMA_LAMA_SIDE, OMA_LAMA_SIDE, Qt::KeepAspectRatio);
    if (in.newDocument && size.width() % 16 == 0 && size.height() % 16 == 0 &&
        std::min(size.width(), size.height()) >= 256 && std::max(size.width(), size.height()) <= 1536 &&
        size.width() * size.height() <= 1024 * 1024) return size;
    // Editing adds a full reference and latent mask. A megapixel input
    // can push the Vulkan attention buffers out of device memory.
    const double side = vulkan && in.task != Task::Generate ? 800. : 1024.;
    const double scale = std::min(side / std::sqrt(double(size.width()) * size.height()),
                                  1536. / std::max(size.width(), size.height()));
    const auto align = [scale](int v) { return std::max(256, 16 * qRound(v * scale / 16)); };
    return QSize(align(size.width()), align(size.height()));
}

static QRect original(const Input &in, const QSize &size) {
    // Quantise shared boundaries once so reference, mask and canvas agree.
    const auto offset = [](int px, int total, int work) {
        return px ? std::max(1, qRound(double(px) * work / total)) : 0;
    };
    return QRect(QPoint(), size).adjusted(offset(in.left, in.resultWidth(), size.width()),
                                          offset(in.top, in.resultHeight(), size.height()),
                                          -offset(in.right, in.resultWidth(), size.width()),
                                          -offset(in.bottom, in.resultHeight(), size.height()));
}

static QImage anchored(const Input &in, const QSize &size, const QRect &area, const QColor &matte) {
    auto photo = source(in).scaled(area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (photo.isNull()) return {};
    QImage canvas(size, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) return {};
    canvas.fill(matte);
    QPainter painter(&canvas);
    painter.drawImage(area.topLeft(), photo.convertToFormat(canvas.format()));
    painter.end();
    return canvas.convertToFormat(QImage::Format_RGBA8888);
}

bool prepare(const Input &in, bool selection, const QSize &size, const QTemporaryDir &dir) {
    if (in.task == Task::Generate) return true;
    const auto area = original(in, size);
    if (area.width() < 8 || area.height() < 8) return false;
    auto image = anchored(in, size, area, QColor(128, 128, 128));
    if (image.isNull() || !image.save(dir.filePath("source.png"), "PNG")) return false;
    if (in.task == Task::Edit) {
        if (!selection) return true;
        QImage mask(in.mask.data(), in.width, in.height, in.width, QImage::Format_Grayscale8);
        return mask.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).save(dir.filePath("mask.png"), "PNG");
    }
    // The reference describes the framing. Hide an additional strip on
    // each growing edge during denoising, then discard that strip on Apply.
    // Repeat edge colours under the mask to avoid a grey latent boundary.
    QImage mask(size, QImage::Format_Grayscale8);
    if (mask.isNull()) return false;
    const int pad = std::min({8, area.width() / 5, area.height() / 5});
    const QRect known = area.adjusted(in.left ? pad : 0, in.top ? pad : 0,
                                      in.right ? -pad : 0, in.bottom ? -pad : 0);
    for (int y = 0; y < image.height(); ++y) {
        auto *line = image.scanLine(y);
        const auto *src = image.constScanLine(std::clamp(y, area.top(), area.bottom()));
        auto *m = mask.scanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            m[x] = known.contains(x, y) ? 0 : 255;
            if (!area.contains(x, y)) std::memcpy(line + 4 * x, src + 4 * std::clamp(x, area.left(), area.right()), 4);
        }
    }
    return image.save(dir.filePath("context.png"), "PNG") && mask.save(dir.filePath("mask.png"), "PNG");
}

QByteArray lamaRequest(const Input &in, const QSize &size) {
    const auto area = original(in, size);
    if (area.width() < 8 || area.height() < 8) return {};
    auto canvas = anchored(in, size, area, Qt::transparent);
    canvas.setColorSpace(QColorSpace::SRgb);
    auto image = canvas.convertedToColorSpace(QColorSpace::SRgbLinear, QImage::Format_RGBA32FPx4);
    if (image.isNull()) return {};
    auto *pixels = reinterpret_cast<float *>(image.bits());
    int known = 0;
    for (int i = 0; i < size.width() * size.height(); ++i) {
        auto &alpha = pixels[4 * i + 3];
        alpha = alpha > .99f ? 1.f : 0.f;
        known += alpha > 0;
    }
    if (known < 16) return {};
    const OmaFillHeader header{OMA_LAMA_MAGIC, uint32_t(size.width()), uint32_t(size.height()), 0};
    QByteArray bytes(reinterpret_cast<const char *>(&header), sizeof header);
    bytes.append(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes());
    return bytes;
}

QImage lamaResult(const QByteArray &reply, const QSize &size, QString &backend) {
    OmaFillHeader header{};
    if (reply.size() != qsizetype(sizeof header) + size.width() * size.height() * 16) return {};
    std::memcpy(&header, reply.constData(), sizeof header);
    if ((header.magic != OMA_LAMA_MAGIC && header.magic != OMA_LAMA_GPU) ||
        int(header.width) != size.width() || int(header.height) != size.height()) return {};
    QImage image(size, QImage::Format_RGBA32FPx4);
    if (image.isNull()) return {};
    std::memcpy(image.bits(), reply.constData() + sizeof header, image.sizeInBytes());
    image.setColorSpace(QColorSpace::SRgbLinear);
    backend = header.magic == OMA_LAMA_GPU ? "Vulkan" : "CPU";
    return image.convertedToColorSpace(QColorSpace::SRgb, QImage::Format_RGBA8888);
}

// Correct colour drift after decoding. Apply fine detail only at the
// join, then carry low-frequency differences into similar colours in the
// margins. Across a flat sky, a short fade would leave a visible rectangle.
// Prefix sums around one continuous perimeter include the corners and keep
// the per-pixel cost independent of both the margin and the image size.
void matchBoundary(QImage &output, const Input &in, const QSize &model) {
    const auto src = source(in);
    const int w = in.width, h = in.height, perimeter = 2 * (w + h);
    const int radius = std::clamp(qRound(8 * std::max(double(output.width()) / model.width(),
                                                     double(output.height()) / model.height())), 6, 48);
    struct Sum {
        std::array<int, 3> delta{}, stableDelta{}, prediction{};
        int count = 0, stable = 0;
    };
    std::vector<Sum> sums(perimeter + 1);
    for (int t = 0; t < perimeter; ++t) {
        // Top, right, bottom, left in clockwise order.
        int x, y;
        if (t < w) { x = t; y = 0; }
        else if (t < w + h) { x = w - 1; y = t - w; }
        else if (t < 2 * w + h) { x = 2 * w + h - 1 - t; y = h - 1; }
        else { x = 0; y = perimeter - 1 - t; }
        auto &s = sums[t + 1];
        s = sums[t];
        const auto *real = src.constScanLine(y) + 4 * x;
        if (real[3] < 250) continue;
        const auto *prediction = output.constScanLine(y + in.top) + 4 * (x + in.left);
        int peak = 0;
        for (int c = 0; c < 3; ++c) {
            const int delta = int(real[c]) - prediction[c];
            peak = std::max(peak, std::abs(delta));
            s.delta[c] += delta;
        }
        ++s.count;
        // A displaced tree or cloud must not colour the entire margin.
        if (peak > 42) continue;
        ++s.stable;
        for (int c = 0; c < 3; ++c) {
            s.stableDelta[c] += int(real[c]) - prediction[c];
            s.prediction[c] += prediction[c];
        }
    }
    const auto range = [&](int t, int extent) {
        const int start = t - extent, end = t + extent + 1;
        const auto &a = sums[start < 0 ? start + perimeter : start];
        const auto &b = sums[end > perimeter ? end - perimeter : end];
        Sum out = start < 0 || end > perimeter ? sums.back() : Sum{};
        out.count += b.count - a.count;
        out.stable += b.stable - a.stable;
        for (int c = 0; c < 3; ++c) {
            out.delta[c] += b.delta[c] - a.delta[c];
            out.stableDelta[c] += b.stableDelta[c] - a.stableDelta[c];
            out.prediction[c] += b.prediction[c] - a.prediction[c];
        }
        return out;
    };
    const int maxSpread = std::max(1, std::min(w, h) / 7);
    for (int y = 0; y < output.height(); ++y) {
        auto *line = output.scanLine(y);
        const int sy = std::clamp(y - in.top, 0, h - 1), dy = y - in.top - sy;
        for (int x = 0; x < output.width(); ++x) {
            if (!dy && x == in.left) {
                // Only the preview uses the centre. The engine never
                // writes it into the extension layer.
                std::memcpy(line + 4 * x, src.constScanLine(sy), 4 * w);
                x += w - 1;
                continue;
            }
            const int sx = std::clamp(x - in.left, 0, w - 1), dx = x - in.left - sx;
            const int d = std::abs(dx) + std::abs(dy);
            const int t = dy < 0 ? sx : dy > 0 ? 2 * w + h - 1 - sx :
                          dx < 0 ? perimeter - 1 - sy : w + sy;
            auto *p = line + 4 * x;
            const auto broad = range(t, std::min(maxSpread, 4 + d));
            const auto fine = d < radius ? range(t, d / 2) : Sum{};
            const double blend = fine.count ? double(radius - d) / radius : 0.;
            double weight = 0;
            if (broad.stable) {
                int mismatch = 0;
                for (int c = 0; c < 3; ++c)
                    mismatch = std::max(mismatch, std::abs(p[c] - broad.prediction[c] / broad.stable));
                weight = std::clamp((110. - mismatch) / 80., 0., 1.) * (1. - blend) / broad.stable;
            }
            for (int c = 0; c < 3; ++c) {
                const double shift = fine.delta[c] * blend / std::max(1, fine.count) + weight * broad.stableDelta[c];
                p[c] = uchar(std::clamp(qRound(p[c] + shift), 0, 255));
            }
        }
    }
}
} // namespace localimage
