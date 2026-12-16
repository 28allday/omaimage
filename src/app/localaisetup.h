#pragma once
#include <QObject>
#include <QProcess>
#include <QUrl>
#include <QVariantMap>

// Own the installer outside the popup. The user can return to editing
// while the optional per-user runtime is being prepared.
class LocalAiSetup final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap sam READ sam NOTIFY changed)
    Q_PROPERTY(bool bundled READ bundled NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool inspecting READ inspecting NOTIFY changed)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

  public:
    explicit LocalAiSetup(QObject *parent = nullptr);
    ~LocalAiSetup() override;
    void installForBackend(const QString &token, const QUrl &folder, const QString &backend);
    void offerOnStartup();
    QVariantMap sam() const { return details; }
    bool bundled() const { return included; }
    bool busy() const { return task == Install || task == Verify; }
    bool inspecting() const { return task == Inspect; }
    bool stopping() const { return cancelled; }
    QString message() const { return progress; }
    QString problem() const { return error; }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void install(const QString &token, const QUrl &folder, bool cpu);
    Q_INVOKABLE void verify();
    Q_INVOKABLE void cancel();

  signals:
    void offer(bool firstRun);
    void changed();
    void completed(bool success);

  private:
    enum Task { Idle, Inspect, Install, Verify };
    Task task = Idle;
    QProcess process;
    QVariantMap details;
    QString progress, error;
    bool included = false, cancelled = false, firstRun = false;
    void start(Task operation, QStringList args, const QByteArray &input = {});
    void readEvents();
    void finish(bool success);
};
