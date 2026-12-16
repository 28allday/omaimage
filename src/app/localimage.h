#pragma once
#include "../core/assist.h"
#include <QImage>
#include <QTemporaryDir>

namespace localimage {
using oma::core::assist::Input;

QSize modelSize(const Input &input, bool lama, bool vulkan);
QImage source(const Input &input);
QString dataUrl(const QImage &view);
bool prepare(const Input &input, bool selection, const QSize &size, const QTemporaryDir &dir);
QByteArray lamaRequest(const Input &input, const QSize &size);
QImage lamaResult(const QByteArray &reply, const QSize &size, QString &backend);
void matchBoundary(QImage &output, const Input &input, const QSize &model);
} // namespace localimage
