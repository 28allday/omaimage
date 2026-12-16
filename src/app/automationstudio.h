#pragma once

#include "savedpresets.h"
#include <QPointer>
#include <QUrl>

class Actions;
class QProcess;
class QNetworkAccessManager;
class QNetworkReply;

// Scripts only see a JSON document description. They return the same validated
// commands the Actions panel uses. Only explicit Apply can change a document.
class AutomationStudio final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QStringList commands READ commands NOTIFY changed)
    Q_PROPERTY(QVariantList plugins READ plugins NOTIFY changed)
public:
    explicit AutomationStudio(Actions &actions);
    ~AutomationStudio() override;
    static int worker(int argc, char **argv);
    bool busy() const;
    QString message() const { return status; }
    QStringList commands() const;
    QVariantList plugins() const { return library.rows; }
    Q_INVOKABLE QString readScript(const QUrl &file);
    Q_INVOKABLE bool install(const QString &name, const QString &code);
    Q_INVOKABLE bool remove(int index);
    Q_INVOKABLE void preview(const QString &code);
    Q_INVOKABLE bool apply();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void share(const QUrl &url, const QString &token, int action);
signals:
    void changed();
private:
    void clear(const QString &message);
    void review(const QVariantMap &preset);
    void remember();
    Actions &actions;
    SavedPresets library;
    QNetworkAccessManager *network;
    QPointer<QProcess> process;
    QPointer<QNetworkReply> reply;
    QString status;
    QVariantMap pending;
    int document = -1, layer = -1;
    quint64 revision = 0;
};
