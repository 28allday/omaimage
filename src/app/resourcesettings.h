#pragma once
#include <QObject>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

// Memory applies to engine image tiles; the disk target covers reusable
// Smart Object/RAW sources, never live tile swap or recovery snapshots.
class ResourceSettings : public QObject {
    Q_OBJECT
    Q_PROPERTY(int systemMemoryMiB READ systemMemoryMiB CONSTANT)
    Q_PROPERTY(int maximumMemoryMiB READ maximumMemoryMiB CONSTANT)
    Q_PROPERTY(int automaticMemoryMiB READ automaticMemoryMiB CONSTANT)
    Q_PROPERTY(int memoryMiB READ memoryMiB NOTIFY memoryChanged)
    Q_PROPERTY(int effectiveMemoryMiB READ effectiveMemoryMiB NOTIFY memoryChanged)
    Q_PROPERTY(int diskCacheGiB READ diskCacheGiB NOTIFY cacheChanged)
    Q_PROPERTY(QString cachePath READ cachePath CONSTANT)
    Q_PROPERTY(QString cacheUsage READ cacheUsage NOTIFY cacheChanged)
    Q_PROPERTY(QString cacheStatus READ cacheStatus NOTIFY cacheChanged)
    Q_PROPERTY(bool cacheBusy READ cacheBusy NOTIFY cacheChanged)
    Q_PROPERTY(QStringList scratchFolders READ scratchFolders NOTIFY scratchChanged)
public:
    explicit ResourceSettings(QObject *parent=nullptr);
    ~ResourceSettings();
    int systemMemoryMiB() const;
    int maximumMemoryMiB() const;
    int automaticMemoryMiB() const;
    int memoryMiB() const {return m_memoryMiB;}
    int effectiveMemoryMiB() const;
    int diskCacheGiB() const {return m_diskGiB;}
    QString cachePath() const;
    QString cacheUsage() const;
    QString cacheStatus() const {return m_status;}
    bool cacheBusy() const {return m_busy;}
    QStringList scratchFolders() const {return m_scratch;}
    Q_INVOKABLE QString scratchFolder(const QUrl &url) const;
    Q_INVOKABLE QString scratchInfo(const QString &folder) const;
    Q_INVOKABLE QString setScratchFolders(const QStringList &folders);
    Q_INVOKABLE void apply(int memoryMiB,int diskGiB);
    Q_INVOKABLE void refreshCache();
    Q_INVOKABLE void clearCache();
    Q_INVOKABLE void revealCache();
    void startMaintenance();
signals:
    void memoryChanged();
    void cacheChanged();
    void scratchChanged();
private:
    QStringList m_scratch;
    void configureScratch();
    void maintain(bool clear);
    int m_memoryMiB=0,m_diskGiB=4;
    qint64 m_used=-1,m_free=-1;
    bool m_busy=false,m_again=false,m_clearPending=false;
    QString m_status;
    QThreadPool m_pool;
    QTimer m_timer;
};
