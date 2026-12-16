#pragma once
#include "durablewrite.h"
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include <QVariantList>
#include <functional>

// User-facing save/close flow. Native document IDs keep a delayed answer
// attached to the right image, even if tab indices have changed.
class DocumentActions : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString loadingStage READ loadingStage NOTIFY loadingChanged)
    Q_PROPERTY(int loadingSeconds READ loadingSeconds NOTIFY loadingChanged)
    Q_PROPERTY(bool confirming READ confirming NOTIFY changed)
    Q_PROPERTY(bool awaitingPath READ awaitingPath NOTIFY changed)
    Q_PROPERTY(bool retryPath READ retryPath NOTIFY changed)
    Q_PROPERTY(bool closing READ closing NOTIFY changed)
    Q_PROPERTY(bool reverting READ reverting NOTIFY changed)
    Q_PROPERTY(bool copying READ copying NOTIFY changed)
    Q_PROPERTY(bool exporting READ exporting NOTIFY changed)
    Q_PROPERTY(QVariantList recentDocuments READ recentDocuments NOTIFY recentChanged)
    Q_PROPERTY(QStringList names READ names NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QUrl suggestedPath READ suggestedPath NOTIFY changed)
public:
    DocumentActions(std::function<QString(bool)> prepare, std::function<void()> refresh, QObject *parent=nullptr);
    bool active() const { return m_operation!=None; }
    QString loadingStage() const { return m_loadingStage; }
    int loadingSeconds() const { return m_loadingSeconds; }
    bool confirming() const { return m_confirming; }
    bool awaitingPath() const { return m_awaitingPath; }
    bool retryPath() const { return m_retryPath; }
    QString destinationError(const QUrl &url, int savingIndex = -1) const;
    bool closing() const { return m_operation==Close || m_operation==Quit; }
    bool reverting() const { return m_operation==Revert; }
    bool copying() const { return m_operation==Copy; }
    bool exporting() const { return m_operation==Export; }
    QVariantList recentDocuments() const;
    QStringList names() const;
    QString error() const { return m_error; }
    QUrl suggestedPath() const;
    void setSavePathGuard(std::function<QString(const QUrl &)> guard) { m_savePathGuard=std::move(guard); }
    // RAW files are developed, not imported: the handler answers true when it has taken the file.
    void setRawHandler(std::function<bool(const QUrl &,bool asLayers)> handler) { m_rawHandler=std::move(handler); }
    Q_INVOKABLE bool newImage(int width,int height,double resolution,int background);
    Q_INVOKABLE bool openImage(const QUrl &url);
    Q_INVOKABLE bool openAsLayers(const QUrl &url);
    bool developRaw(const QString &name, bool asLayer, const std::function<int()> &read);
    Q_INVOKABLE void clearRecent();
    void remember(const QUrl &url);
    Q_INVOKABLE void save();
    Q_INVOKABLE void saveAs();
    Q_INVOKABLE void saveCopy();
    Q_INVOKABLE bool canRevert(int index) const;
    Q_INVOKABLE void requestRevert(int index);
    Q_INVOKABLE QVariantMap metadataInfo() const;
    Q_INVOKABLE bool applyMetadata(int documentId,const QStringList &fields,bool clearOther);
    Q_INVOKABLE QVariantMap exportInfo() const;
    Q_INVOKABLE QVariantMap previewExport(int documentId,const QString &format,const QVariantMap &options);
    Q_INVOKABLE bool exportImage(int documentId,const QUrl &url,const QVariantMap &options);
    Q_INVOKABLE void requestClose(int index);
    Q_INVOKABLE void requestCloseOthers(int keepIndex);
    Q_INVOKABLE void requestCloseRight(int index);
    Q_INVOKABLE void requestCloseAll();
    Q_INVOKABLE void requestQuit();
    Q_INVOKABLE void saveChanges();
    Q_INVOKABLE void choosePath();
    Q_INVOKABLE bool acceptPath(const QUrl &);
    Q_INVOKABLE void discardChanges();
    Q_INVOKABLE void cancel();
signals:
    void changed();
    void loadingChanged();
    void openCancelled(const QString &name);
    void recentChanged();
    void quitApproved();
    void savePathRequested(const QUrl &suggested);
    void savePathDismissed();
    void blocked(const QString &reason);
private:
    void persistRecent();
    FileCommitQueue m_recentWrites;
    enum Operation { None, Save, Copy, Close, Quit, Revert, Loading, Export };
    Operation m_operation=None;
    QVector<int> m_targets,m_toSave;
    int m_original=-1,m_saving=-1;
    bool m_confirming=false,m_awaitingPath=false,m_retryPath=false;
    QString m_error;
    QString m_loadingStage;
    int m_loadingSeconds = 0;
    QStringList m_recent;
    std::function<QString(bool)> m_prepare;
    std::function<void()> m_refresh;
    std::function<QString(const QUrl &)> m_savePathGuard;
    std::function<bool(const QUrl &,bool)> m_rawHandler;
    static int indexOf(int id);
    QVector<int> saveTargets() const;
    bool begin(Operation operation,int index);
    bool beginClose(const QVector<int> &indexes);
    bool load(const QUrl &url,bool asLayers);
    bool loadWithProgress(const QString &name, bool asLayers, const std::function<int()> &read, bool raw=false);
    bool beginExport(int documentId,const QString &path,const QVariantMap &options);
    void finishExport();
    bool write(const QUrl &);
    void saveNext();
    void finish();
    void reset();
    void failure(const QString &);
};
