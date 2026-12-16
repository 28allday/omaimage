#pragma once
#include "savedpresets.h"
#include "editingworkspace.h"
#include "textlibrary.h"
class Actions:public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList presets READ presets NOTIFY changed)
    Q_PROPERTY(QVariantList steps READ steps NOTIFY changed)
    Q_PROPERTY(bool recording READ recording NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    Actions(EditingWorkspace &workspace,Typography &type,TextLibrary &library,QObject *parent=nullptr);
    QVariantList presets() const{return m_saved.rows;}
    QVariantList steps() const{return m_steps;}
    bool recording() const{return m_recording;}
    bool running() const{return m_running;}
    QString error() const{return m_error.isEmpty()?m_saved.error:m_error;}
    Q_INVOKABLE bool start();
    Q_INVOKABLE void stop(){m_recording=false;emit changed();}
    Q_INVOKABLE bool save(const QString &name,bool replace=false);
    Q_INVOKABLE bool remove(int index);
    Q_INVOKABLE bool removeStep(int index);
    Q_INVOKABLE bool play(int index,bool allOpen=false);
    bool playPreset(const QVariantMap &preset,bool allOpen=false);
    Q_INVOKABLE QString describe(const QVariantMap &command) const;
    void record(const QVariantMap &command);
    void observe();
    bool execute(const QVariantMap &command);
    static bool validCommand(const QVariantMap &command);
    static bool validPreset(const QVariantMap &preset);
signals:
    void changed();
    void edited();
private:
    EditingWorkspace &m_workspace;Typography &m_type;TextLibrary &m_library;SavedPresets m_saved;
    int m_document=-1,m_layer=-1,m_history=0;
    quint64 m_historyToken=0;
    QString m_pendingText;
    QVariantList m_steps;bool m_recording=false,m_running=false;QString m_error;
    bool fail(const QString &s){m_error=s;emit changed();return false;}
};
