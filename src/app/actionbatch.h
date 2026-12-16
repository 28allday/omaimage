#pragma once
#include <QProcess>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantMap>
#include <functional>
#include <memory>

class Actions;

// The editor owns the queue and publishes completed files. Each worker gets
// one immutable action, one input and a private directory on the output disk.
class ActionBatch : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(int done READ done NOTIFY changed)
    Q_PROPERTY(int total READ total NOTIFY changed)
    Q_PROPERTY(int written READ written NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QStringList errors READ errors NOTIFY changed)
public:
    using Guard = std::function<QString(const QUrl &)>;
    ActionBatch(Actions &actions, Guard guard);
    ~ActionBatch() override;
    static int processFile(Actions &actions, const QString &input, const QString &format, const QString &destination);
    Q_INVOKABLE bool start(int index, const QUrl &input, const QUrl &output,
                           const QString &prefix, const QString &suffix, const QString &format);
    Q_INVOKABLE void cancel();
    bool running() const { return m_running; }
    int total() const { return m_files.size(); }
    int done() const { return m_done; }
    int written() const { return m_written; }
    QString status() const { return m_status; }
    QStringList errors() const { return m_errors; }
signals:
    void changed();
private:
    void next();
    void finish(const QString &error);
    Actions &m_actions;
    Guard m_guard;
    std::unique_ptr<QTemporaryDir> m_scratch;
    QProcess m_process;
    QStringList m_files, m_errors;
    QString m_output, m_prefix, m_suffix, m_format, m_status, m_destination;
    QByteArray m_preset;
    bool m_running=false, m_cancel=false;
    int m_done=0, m_written=0;
};
