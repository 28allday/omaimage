#pragma once
#include <functional>
#include <QUrl>
#include <QObject>
#include <QVariantMap>
#include <QVariantList>
class EditingWorkspace:public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap selection READ selection NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    void setFileWriteGuard(std::function<QString(const QUrl &)> guard) { m_fileWriteGuard=std::move(guard); }
    explicit EditingWorkspace(QObject *parent=nullptr):QObject(parent){}
    QVariantMap selection() const;
    QString error() const{return m_error;}
    Q_INVOKABLE void refresh(){emit changed();}
    Q_INVOKABLE bool set(int document,int layer,const QString &key,const QVariant &value);
    Q_INVOKABLE bool createArtboard(int document,const QVariantMap &settings);
    Q_INVOKABLE QVariantMap printJob(const QVariantMap &settings);
    Q_INVOKABLE bool photoStack(int mode);
    Q_INVOKABLE QVariantMap deformPhoto(const QVariantMap &request);
    Q_INVOKABLE bool perform(const QString &operation);
    bool execute(const QVariantMap &command);
    static bool validCommand(const QVariantMap &command);
signals:
    void changed();
    void edited();
    void performed(const QVariantMap &command);
private:
    std::function<QString(const QUrl &)> m_fileWriteGuard;
    QString m_error;
    bool fail(const QString &message){m_error=message;emit changed();return false;}
};
