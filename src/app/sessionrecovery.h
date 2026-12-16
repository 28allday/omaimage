#pragma once
#include <QObject>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QPointer>
#include <array>
#include <functional>
#include <memory>
#include <map>

class ColourPipeline;
class QLockFile;
class QUrl;
class ResourceModel;

// Native images stay on the engine thread. Automatic saves serialize one
// changed document per idle tick; immutable files precede the atomic manifest.
class SessionRecovery : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY sessionsChanged)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool automatic READ automatic WRITE setAutomatic NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool hasWork READ hasWork NOTIFY changed)
public:
    struct Policy {
        int intervalMs=120000, idleMs=10000, pollMs=2000;
        qint64 maximumBytes=qint64(2)*1024*1024*1024;
    };
    SessionRecovery(ColourPipeline &,std::function<QString()> ready,std::function<void()> refresh,QObject *parent=nullptr);
    ~SessionRecovery() override;
    bool start(const QString &root={},bool automatic=true);
    void setPolicy(const Policy &policy);
    QVariantList sessions() const { return m_sessions; }
    QString status() const { return m_status; }
    QString error() const { return m_error; }
    bool automatic() const { return m_automatic; }
    bool busy() const { return m_busy; }
    bool hasWork() const;
    QJsonObject diagnosticState() const;
    void attachResources(ResourceModel &,ResourceModel &,ResourceModel &,QObject *window);
    void attachWindow(QObject *window) { m_window=window; }
    // Restoring an unfinished path must raise the pen through the application:
    // leaving the pen tool ends an open stroke and clears the selection.
    void setPenTool(std::function<bool()> raise) { m_penTool=std::move(raise); }
    // Same for the crop tool: a pending crop belongs to the tool stack, and
    // restoring it means raising that tool through the application first.
    void setCropTool(std::function<bool()> raise) { m_cropTool=std::move(raise); }
    // The transform capsule names its own tool, so this one takes an id. It
    // must go through the application: selecting the tool inside the shim
    // leaves the interface still showing the previous one.
    void setTransformTool(std::function<bool(int)> raise) { m_transformTool=std::move(raise); }
    // Effect sessions live in the engine but their dialogs follow the
    // application's signals, so begin, edit and cancel go through it.
    struct EffectSession {
        std::function<bool(const QString &op,const QString &title)> begin;
        std::function<bool(int layer,int index)> edit;
        std::function<void()> cancel;
        std::function<bool(int page,int layer)> styleBegin;
        std::function<void()> styleCancel;
    };
    void setEffectSession(EffectSession session) { m_effect=std::move(session); }
    void setAutomatic(bool);
    QString savePathError(const QUrl &) const;
    QString directory() const { return m_directory; }
    Q_INVOKABLE void rescan();
    Q_INVOKABLE bool checkpointNow();
    Q_INVOKABLE bool restore(const QString &session);
    Q_INVOKABLE bool discard(const QString &session);
    Q_SLOT void stagedChanged();
    // Record deliberate tab closure immediately, without another image save.
    void reconcile();
    // Call only after the user approved a normal close. Destruction alone keeps
    // the manifest so unexpected exits can be recovered by the next process.
    void finishCleanly();
    // The interface renderer failed and the process is about to relaunch:
    // save what it can, keep every file, release the lock so the next process
    // may restore, and name the session for it. Empty when nothing started.
    QString prepareRestart();
signals:
    void changed();
    void sessionsChanged();
    void problem(const QString &message);
protected:
    bool eventFilter(QObject *,QEvent *) override;
private:
    ColourPipeline &m_colour;
    std::function<QString()> m_ready;
    std::function<void()> m_refresh;
    std::function<bool()> m_penTool,m_cropTool;
    std::function<bool(int)> m_transformTool;
    EffectSession m_effect;
    Policy m_policy;
    QString m_root,m_directory,m_status,m_error;
    std::unique_ptr<QLockFile> m_lock;
    QJsonArray m_records;
    QJsonArray m_resources;
    QJsonObject m_staged,m_stagedTokens;
    int m_shapeEpoch=-1;
    qint64 m_metadataAttemptedAt=-1;
    std::array<ResourceModel *,3> m_resourceModels{};
    std::array<QJsonObject,3> m_resourceTokens;
    std::array<quint64,3> m_resourceRevision{};
    std::array<qint64,3> m_resourceSavedAt{{-1,-1,-1}},m_resourceAttemptedAt{{-1,-1,-1}};
    std::array<double,3> m_resourceDuration{};
    QPointer<QObject> m_window;
    bool m_restoringDrafts=false;
    QVariantList m_sessions;
    QTimer m_timer;
    QElapsedTimer m_input,m_clock;
    QHash<int,qint64> m_savedAt;
    QHash<int,qint64> m_attemptedAt;
    QHash<int,double> m_saveDuration;
    QSet<QString> m_restored;
    struct Handoff;
    std::map<QString,std::unique_ptr<Handoff>> m_handoffs;
    QJsonObject m_publishedView;
    int m_publishedCurrent=-1;
    bool m_started=false,m_automatic=false,m_busy=false;
    bool fail(const QString &);
    bool checkpoint(int index);
    QString textEpoch() const;
    QJsonObject textUi(int index,QString &error) const;
    QJsonObject currentTextRecord(QJsonObject) const;
    bool restoreText(const QJsonObject &,QString &error);
    void rollbackText();
    QString penToken() const;
    QJsonObject penState() const;
    QJsonObject penUi(int index,QString &error) const;
    QJsonObject currentPenRecord(QJsonObject) const;
    bool restorePen(const QJsonObject &,QString &error);
    void rollbackPen();
    QString cropToken() const;
    QJsonObject cropState() const;
    QJsonObject cropUi(int index,QString &error) const;
    QJsonObject currentCropRecord(QJsonObject) const;
    bool restoreCrop(const QJsonObject &,QString &error);
    void rollbackCrop();
    QString transformToken() const;
    QJsonObject transformState() const;
    QJsonObject transformUi(int index,QString &error) const;
    QJsonObject currentTransformRecord(QJsonObject) const;
    bool restoreTransform(const QJsonObject &,QString &error);
    void rollbackTransform();
    QString polygonToken() const;
    QJsonObject polygonState() const;
    QJsonObject polygonUi(int index,QString &error) const;
    QJsonObject currentPolygonRecord(QJsonObject) const;
    bool restorePolygon(const QJsonObject &,QString &error);
    void rollbackPolygon();
    // A pending foreground select is a painted trimap: a capsule beside the
    // snapshot plus one compressed mask file, written only when the trimap
    // changes and remembered here so an unchanged one is never rewritten.
    QString foregroundToken() const;
    QJsonObject foregroundState() const;
    QJsonObject foregroundUi(int index,QString &error) const;
    QJsonObject currentForegroundRecord(QJsonObject) const;
    bool attachForegroundBlob(QJsonObject &capsule,QString &newFile);
    bool restoreForeground(const QJsonObject &,const QString &directory,QString &error);
    void rollbackForeground();
    QJsonObject m_foregroundBlob;
    QString m_foregroundBlobToken;
    // A filter session (a live preview, or an existing effect being edited)
    // and a layer-style session, each a capsule beside the snapshot.
    QString filterToken() const;
    QJsonObject filterState() const;
    QJsonObject filterUi(int index,QString &error) const;
    QJsonObject currentFilterRecord(QJsonObject) const;
    bool restoreFilter(const QJsonObject &,QString &error);
    void rollbackFilter();
    QString styleToken() const;
    QJsonObject styleState() const;
    QJsonObject styleUi(int index,QString &error) const;
    QJsonObject currentStyleRecord(QJsonObject) const;
    bool restoreStyle(const QJsonObject &,QString &error);
    void rollbackStyle();
    QJsonObject effectUi() const;
    bool publish(const QJsonArray &,const QJsonArray &,const QJsonObject &);
    QJsonObject resourceUi(QString &error) const;
    bool checkpointResource(int kind,const QJsonObject &ui);
    QJsonArray currentResources(const QJsonArray &) const;
    bool restoreResources(const QJsonArray &,const QString &,QString &);
    void rollbackResources(const QJsonArray &);
    QJsonObject stagedUi(QString &error) const;
    bool checkpointStaged(QJsonObject);
    QJsonObject currentStaged(const QJsonObject &) const;
    bool restoreStaged(const QJsonObject &,QString &error);
    void rollbackStaged();
    QJsonObject viewState() const;
    void poll();
    void cleanFiles(const QString &directory,const QSet<QString> &keep={});
    bool removeSession(const QString &id);
    void settleHandoffs(bool closingAll=false);
};
