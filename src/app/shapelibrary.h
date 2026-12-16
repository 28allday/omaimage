#pragma once
#include <QObject>
#include <QVariantList>
#include <QPainterPath>
#include <QQuickImageProvider>

class ShapeLibrary : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
    Q_PROPERTY(QString currentId READ currentId NOTIFY changed)
    Q_PROPERTY(QString currentName READ currentName NOTIFY changed)
    Q_PROPERTY(QVariantList currentGeometry READ currentGeometry NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY changed)
public:
    explicit ShapeLibrary(QObject *parent=nullptr);
    QVariantList entries() const;
    QString currentId() const { return m_current; }
    QString currentName() const;
    QVariantList currentGeometry() const;
    QString error() const { return m_error; }
    int revision() const { return m_revision; }
    QString filePath() const { return m_file; }
    Q_INVOKABLE bool select(const QString &id);
    Q_INVOKABLE bool capture(const QString &name,const QString &group,bool fromLayer);
    // Value-owned geometry survives source changes and document closure.
    Q_INVOKABLE QVariantMap captureSources();
    Q_INVOKABLE QVariantMap entryDraft(const QString &id) const;
    Q_INVOKABLE bool validDraft(const QVariantMap &draft) const;
    Q_INVOKABLE bool saveDraft(const QVariantMap &draft,const QString &name,const QString &group);
    Q_INVOKABLE bool rename(const QString &id,const QString &name,const QString &group);
    Q_INVOKABLE bool duplicate(const QString &id,const QString &name,const QString &group);
    Q_INVOKABLE bool remove(const QString &id);
    int place(double x,double y,double w,double h,bool fill,bool stroke,double strokeWidth);
    QImage preview(const QString &id) const;
    static QPainterPath path(const QVariantList &contours);
signals:
    void changed();
private:
    QVariantList m_entries;
    QString m_current,m_file,m_error;
    bool m_loadFailed=false;
    int m_revision=0;
    QVariantMap entry(const QString &id) const;
    bool save(const QVariantList &entries,const QString &selected);
    bool fail(const QString &error);
    bool validName(const QString &name,const QString &group,const QString &except={});
    static bool validGeometry(const QVariantList &contours);
    QVariantMap captureGeometry(bool fromLayer,QString &error) const;
};

class ShapeThumbProvider : public QQuickImageProvider {
public:
    explicit ShapeThumbProvider(ShapeLibrary *library) : QQuickImageProvider(Image),m_library(library) {}
    QImage requestImage(const QString &id,QSize *size,const QSize &) override {
        QImage result=m_library->preview(id.section('?',0,0));if(size)*size=result.size();return result;
    }
private:
    ShapeLibrary *m_library;
};
