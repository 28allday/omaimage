#include "automationstudio.h"
#include "actions.h"
#include <QCoreApplication>
#include <QJSEngine>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QTimer>
#ifdef Q_OS_LINUX
#include <sys/resource.h>
#endif
extern "C" {
#include "../core/api/bridge.h"
}

namespace {
constexpr qint64 limit = 1024 * 1024;
bool validCode(const QString &code) {
    return !code.trimmed().isEmpty() && code.toUtf8().size() <= 128 * 1024 && !code.contains(QChar::Null);
}
}

int AutomationStudio::worker(int argc, char **argv) {
    QCoreApplication app(argc, argv);
#ifdef Q_OS_LINUX
    // A runaway script must not exhaust the editor's heap or monopolise a CPU.
    const rlimit cpu{2, 2};
    setrlimit(RLIMIT_CPU, &cpu);
    const rlimit memory{1024ull * 1024 * 1024, 1024ull * 1024 * 1024};
    setrlimit(RLIMIT_AS, &memory);
#endif
    QFile in, out;
    if (!in.open(stdin, QIODevice::ReadOnly) || !out.open(stdout, QIODevice::WriteOnly)) return 2;
    const auto payload = QJsonDocument::fromJson(in.read(limit)).object();
    const QString code = payload["code"].toString();
    if (!validCode(code)) return 2;
    QJSEngine js;
    js.globalObject().setProperty("document", js.toScriptValue(payload["document"].toObject().toVariantMap()));
    const auto value = js.evaluate(QStringLiteral("JSON.stringify((function(document){'use strict';\n") + code +
                                   QStringLiteral("\n})(Object.freeze(document)))"), "plugin.omajs");
    const QByteArray result = value.isError()
        ? QJsonDocument(QJsonObject{{"error", value.toString().left(512)}}).toJson(QJsonDocument::Compact)
        : value.toString().toUtf8();
    return result.size() <= limit && out.write(result) == result.size() && out.flush() ? 0 : 3;
}

AutomationStudio::AutomationStudio(Actions &target)
    : actions(target), library("plugins.json", [](const QVariantMap &item) {
          return item.size() == 2 && validCode(item["code"].toString());
      }), network(new QNetworkAccessManager(this)) {
    status = library.error;
}
AutomationStudio::~AutomationStudio() { cancel(); }

bool AutomationStudio::busy() const { return process || reply; }
void AutomationStudio::clear(const QString &message) {
    status = message;
    pending.clear();
    emit changed();
}
void AutomationStudio::remember() {
    document = oma_docs_id(oma_docs_current());
    layer = oma_layer_selected_id();
    revision = oma_history_token();
}
void AutomationStudio::review(const QVariantMap &preset) {
    if (!Actions::validPreset(preset)) return clear(tr("Expected a list of 1–256 supported action commands."));
    pending = preset;
    status = tr("Review the commands before applying them.");
    emit changed();
}
QStringList AutomationStudio::commands() const {
    QStringList lines;
    for (const auto &step : pending.value("steps").toList()) lines << actions.describe(step.toMap());
    return lines;
}
QString AutomationStudio::readScript(const QUrl &file) {
    if (busy()) return {};
    QFile input(file.toLocalFile());
    if (!file.isLocalFile() || !input.open(QIODevice::ReadOnly) || input.size() > 128 * 1024) {
        clear(tr("Choose a readable local script of up to 128 KB."));
        return {};
    }
    auto source = QString::fromUtf8(input.read(128 * 1024 + 1));
    if (!validCode(source)) { clear(tr("The script is empty or invalid.")); return {}; }
    clear(tr("Review the script before running it."));
    return source;
}
bool AutomationStudio::install(const QString &name, const QString &code) {
    if (busy()) return false;
    if (!SavedPresets::validName(name) || !validCode(code)) {
        clear(tr("Enter a plug-in name and a script of up to 128 KB."));
        return false;
    }
    auto rows = library.rows;
    for (const auto &row : rows)
        if (row.toMap()["name"].toString().compare(name, Qt::CaseInsensitive) == 0) {
            clear(tr("A plug-in already uses this name."));
            return false;
        }
    rows << QVariantMap{{"name", name}, {"code", code}};
    const bool ok = library.save(rows);
    clear(ok ? tr("Plug-in saved in this profile.") : library.error);
    return ok;
}
bool AutomationStudio::remove(int index) {
    if (busy() || index < 0 || index >= library.rows.size()) return false;
    auto rows = library.rows;
    rows.removeAt(index);
    const bool ok = library.save(rows);
    clear(ok ? tr("Plug-in removed.") : library.error);
    return ok;
}
void AutomationStudio::preview(const QString &code) {
    if (busy()) return;
    if (!validCode(code) || !oma_action_ready()) return clear(tr("Finish the current edit and enter a valid script."));
    remember();
    const QJsonObject context{{"width", oma_doc_width()}, {"height", oma_doc_height()},
                              {"layers", oma_layer_top_count()}, {"layerName", QString::fromUtf8(oma_layer_name(layer))}};
    auto *job = new QProcess(this);
    process = job;
    clear(tr("Running script…"));
    connect(job, &QProcess::errorOccurred, this, [this,job](QProcess::ProcessError error) {
        if (job != process || error != QProcess::FailedToStart) return;
        process = nullptr;
        job->deleteLater();
        clear(tr("Could not start the script worker."));
    });
    connect(job, &QProcess::finished, this, [this,job](int exit, QProcess::ExitStatus mode) {
        job->deleteLater();
        if (job != process) return;
        process = nullptr;
        if (exit || mode != QProcess::NormalExit) return clear(tr("Script stopped or exceeded its resource limit."));
        const auto result = QJsonDocument::fromJson(job->readAllStandardOutput());
        if (result.object().contains("error")) return clear(result.object()["error"].toString());
        review({{"name", tr("Script")}, {"steps", result.array().toVariantList()}});
    });
    QTimer::singleShot(3500, job, [this,job] {
        if (job == process) { cancel(); clear(tr("The script took too long.")); }
    });
    job->start(QCoreApplication::applicationFilePath(), {"--omajs-worker"});
    job->write(QJsonDocument(QJsonObject{{"code",code},{"document",context}}).toJson(QJsonDocument::Compact));
    job->closeWriteChannel();
}
bool AutomationStudio::apply() {
    if (busy() || pending.isEmpty()) return false;
    if (!oma_action_ready() || document != oma_docs_id(oma_docs_current()) ||
        layer != oma_layer_selected_id() || revision != oma_history_token()) {
        clear(tr("The document changed. Preview the commands again."));
        return false;
    }
    const auto preset = pending;
    pending.clear();
    const bool ok = actions.playPreset(preset);
    clear(ok ? tr("Applied as one undo step.") : actions.error());
    return ok;
}
void AutomationStudio::cancel() {
    if (process) {
        auto *job = process.data();
        process = nullptr;
        job->kill();
    }
    if (reply) {
        auto *job = reply.data();
        reply = nullptr;
        job->abort();
    }
    clear({});
}

// A cloud resource is a single action at an explicit WebDAV file URL. Downloads
// are data only. Never auto-run a downloaded action or redirect an access token.
void AutomationStudio::share(const QUrl &url, const QString &token, int action) {
    if (busy()) return;
    const bool upload = action >= 0;
    const bool local = url.scheme() == "http" && (url.host() == "127.0.0.1" || url.host() == "::1");
    if (!url.isValid() || (!local && url.scheme() != "https") || url.host().isEmpty() || url.path().isEmpty() ||
        url.path().endsWith('/') || !url.userInfo().isEmpty() || url.hasFragment() || token.contains('\r') || token.contains('\n'))
        return clear(tr("Enter an HTTPS WebDAV file URL without credentials."));
    if (!upload && !oma_workspace_ready()) return clear(tr("Open a document and finish the current edit first."));
    QNetworkRequest request(url);
    request.setTransferTimeout(20000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    if (!token.isEmpty()) request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    if (upload) {
        const auto resource = actions.presets().value(action).toMap();
        const auto bytes = QJsonDocument::fromVariant(resource).toJson(QJsonDocument::Compact);
        if (!Actions::validPreset(resource) || bytes.size() > limit) return clear(tr("Select a saved action under 1 MB."));
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        request.setRawHeader("If-None-Match", "*");
        reply = network->put(request, bytes);
    } else {
        remember();
        reply = network->get(request);
    }
    auto *job = reply.data();
    job->setReadBufferSize(limit + 1);
    connect(job, &QNetworkReply::readyRead, job, [job] { if (job->bytesAvailable() > limit) job->abort(); });
    connect(job, &QNetworkReply::finished, this, [this,job,upload] {
        job->deleteLater();
        if (job != reply) return;
        reply = nullptr;
        const int status = job->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 412 || status == 409) return clear(tr("The server reports a conflict. Choose a new file URL."));
        if (job->error() != QNetworkReply::NoError || status < 200 || status >= 300 || job->bytesAvailable() > limit)
            return clear(tr("WebDAV transfer failed. Check access, the file URL and the 1 MB limit."));
        if (upload) return clear(tr("Action uploaded."));
        review(QJsonDocument::fromJson(job->readAll()).object().toVariantMap());
    });
    clear(upload ? tr("Uploading action…") : tr("Downloading action…"));
}
