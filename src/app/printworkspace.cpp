// Include the engine before Qt defines the slots macro.
#include "../core/printplates.h"
#include "editingworkspace.h"
#include "../core/api/bridge.h"
#include <QColor>
#include <QFile>
#include <QSaveFile>
#include <QUrl>

QVariantMap EditingWorkspace::printJob(const QVariantMap &settings) {
    using namespace oma::core::printing;
    const auto fail = [](const QString &why) { return QVariantMap{{"ok", false}, {"error", why}}; };
    const auto command = settings.value("command", "info").toString();
    Job job;
    job.document = settings.value("document", -1).toInt();
    job.layer = settings.value("layer", -1).toInt();
    if (command == "copy" || command == "pdf" || command == "separate") {
        job.action = command == "copy" ? Job::Copy : Job::Output;
        job.separations = command == "separate";
        job.model = settings.value("mode", 4).toInt() == 9 ? Lab : CMYK;
        job.depth = settings.value("depth", 16).toInt();
        const auto path = settings["profile"].toString().trimmed();
        if (!path.isEmpty() && !(job.action == Job::Copy && job.model == Lab)) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() < 128 || file.size() > 64 * 1024 * 1024)
                return fail(tr("Choose a readable CMYK ICC profile."));
            const auto data = file.readAll();
            if (data.size() != file.size()) return fail(tr("Unable to read the complete profile."));
            job.profile.assign(data.begin(), data.end());
        }
    } else if (command == "paint") {
        job.action = Job::Paint;
        job.channel = settings.value("plate", -1).toInt();
        bool ok = false;
        job.value = settings["value"].toDouble(&ok);
        if (!ok) return fail(tr("Enter the new value for this plate."));
    } else if (command == "spot") {
        job.action = Job::InkSettings;
        job.inkId = settings.value("id", -1).toInt();
        job.ink.name = settings["name"].toString().trimmed().toStdString();
        job.ink.solidity = settings.value("solidity", 100).toInt();
        const auto colour = QColor::fromString(settings["colour"].toString());
        if (!colour.isValid()) return fail(tr("Enter a spot colour such as #bd276b."));
        job.ink.colour = {colour.redF(), colour.greenF(), colour.blueF()};
        job.replace = settings.value("replace", false).toBool();
    } else if (command != "info")
        return fail(tr("Unknown print command."));
    QSaveFile destination;
    if (job.action == Job::Output) {
        const auto url = settings["url"].toUrl();
        if (!url.isLocalFile() || !url.toLocalFile().endsWith(".pdf", Qt::CaseInsensitive))
            return fail(tr("Choose a local PDF destination."));
        if (m_fileWriteGuard) {
            const auto reason = m_fileWriteGuard(url);
            if (!reason.isEmpty()) return fail(reason);
        }
        destination.setFileName(url.toLocalFile());
        if (!destination.open(QIODevice::WriteOnly)) return fail(destination.errorString());
    }
    Report report;
    std::string error;
    if (!runJob(job, report, error)) return fail(QString::fromStdString(error));
    if (job.action == Job::Output) {
        const auto length = qint64(report.output.size());
        if (length == 0 || destination.write(reinterpret_cast<const char *>(report.output.data()), length) != length ||
            !destination.commit())
            return fail(tr("Could not write the PDF. %1").arg(destination.errorString()));
    } else if (job.action == Job::Inspect) {
        QVariantList inks;
        for (const auto &entry : report.inks) {
            const auto &ink = entry.second;
            const auto rgb = QColor::fromRgbF(ink.colour[0], ink.colour[1], ink.colour[2]);
            inks << QVariantMap{{"id", entry.first},
                                {"name", QString::fromStdString(ink.name)},
                                {"solidity", ink.solidity},
                                {"colour", rgb.name()}};
        }
        return {{"ok", true},
                {"mode", report.model},
                {"depth", report.depth},
                {"profile", report.tagged},
                {"inks", inks},
                {"selection", bool(oma_sel_bounds(nullptr, nullptr, nullptr, nullptr))}};
    } else {
        emit edited();
        emit changed();
    }
    return {{"ok", true}, {"document", oma_docs_id(oma_docs_current())}};
}
