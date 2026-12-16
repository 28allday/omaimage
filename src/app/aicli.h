// Internal types for the single-shot, headless "omaimage ai" commands.
#pragma once
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QVariant>
#include <functional>

class AssistController;

namespace ai_cli {
struct Error {
    int code;
    QString message;
};

[[noreturn]] void fail(const QString &message, int code = 4);
void checkInterrupt();
void waitWhile(const std::function<bool()> &busy);
QByteArray readStdin(int limit, bool singleLine);

struct Arguments {
    QString command, target;
    QHash<QString, QString> options;
    QList<std::pair<QString, QString>> steps;
    bool has(const QString &name) const { return options.contains(name); }
    QString get(const QString &name, const QString &fallback = {}) const { return options.value(name, fallback); }
    int integer(const QString &name, int fallback, int low, int high) const;
    double number(const QString &name, double fallback, double low, double high) const;
    bool maskOutput() const { return command == "select" || command == "refine"; }
};

QJsonObject manageModels(const Arguments &args);
QVariantMap recipe(AssistController &controller, const QString &model, bool edit, bool installing = false);
QImage selection(const Arguments &args, const QSize &size, QJsonObject &result);
QVariantList stroke(const QString &path, const QSize &size, bool normalized);
QJsonObject processImage(const Arguments &args, const char *program);
} // namespace ai_cli
