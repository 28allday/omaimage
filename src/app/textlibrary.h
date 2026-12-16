#pragma once
#include "typography.h"
#include "savedpresets.h"
class TextLibrary:public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList styles READ styles NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString linkedStyle READ linkedStyle NOTIFY linkChanged)
public:
    explicit TextLibrary(Typography &type,QObject *parent=nullptr);
    QVariantList styles() const{return m_saved.rows;}
    QString error() const{return m_error.isEmpty()?m_saved.error:m_error;}
    Q_INVOKABLE bool save(const QString &name,bool paragraph,bool replace=false);
    Q_INVOKABLE bool apply(int index);
    Q_INVOKABLE bool remove(int index);
    QString linkedStyle() const;
    Q_INVOKABLE bool link(int index);
    Q_INVOKABLE bool unlink();
    Q_INVOKABLE bool updateLinked(int index);
    Q_INVOKABLE QVariantList glyphs(const QString &font,int block,const QString &search);
    bool applyPreset(const QVariantMap &preset);
    static bool validPreset(const QVariantMap &preset);
signals:
    void changed();
    void linkChanged();
    void performed(const QVariantMap &command);
private:
    bool formatLinked(const QVariantMap &preset,const QList<int> &ids,const QVariantList *replacement=nullptr);
    Typography &m_type;
    SavedPresets m_saved;
    QString m_error,m_glyphKey;
    QVariantList m_glyphs;
    bool fail(const QString &s){m_error=s;emit changed();return false;}
};
