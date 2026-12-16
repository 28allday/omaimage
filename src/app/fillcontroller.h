#pragma once
#include <QObject>
#include <QByteArray>
#include <QString>
#include <QVariant>
class ColourPipeline;
class QProcess;
struct OmaFill;

class FillController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString before READ before NOTIFY changed)
    Q_PROPERTY(QString after READ after NOTIFY changed)
    Q_PROPERTY(QString backend READ backend NOTIFY changed)
    Q_PROPERTY(bool ai READ ai NOTIFY changed)
    Q_PROPERTY(bool aiBrush READ aiBrush WRITE setAiBrush NOTIFY brushChanged)
public:
    explicit FillController(ColourPipeline &colour,QObject *parent=nullptr);
    ~FillController() override;
    bool active() const { return m_active; }
    bool busy() const { return m_process!=nullptr; }
    bool ready() const { return !m_after.isEmpty() && !busy(); }
    QString error() const { return m_error; }
    QString before() const { return m_before; }
    QString after() const { return m_after; }
    QString backend() const { return m_backend; }
    QString lastBackend() const { return m_lastBackend; }
    bool ai() const { return m_ai; }
    bool aiBrush() const { return m_aiBrush; }
    void setAiBrush(bool enabled) {
        if (m_aiBrush == enabled) return;
        m_aiBrush = enabled;
        emit brushChanged();
    }
    Q_INVOKABLE bool start(int margin, bool ai = false);
    Q_INVOKABLE bool remove(const QVariantList &coordinates,double diameter);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool apply();
signals:
    void changed();
    void brushChanged();
    void applied();
private:
    bool launch();
    void finish(int code, bool crashed, bool attemptedGpu);
    bool readResult();
    void stopWorker();
    void fail(const QString &message);
    QString preview(bool after);
    ColourPipeline &m_colour;
    OmaFill *m_fill=nullptr;
    QProcess *m_process=nullptr;
    QByteArray m_output, m_diagnostic;
    QString m_error,m_before,m_after;
    QString m_device = "check", m_backend, m_lastBackend;
    bool m_ai = false, m_aiBrush = false;
    bool m_active=false,m_automatic=false;
    int m_width=0,m_height=0,m_margin=0;
};
