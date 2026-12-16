#pragma once
#include "textruns.h"
#include <QObject>
#include <QPointer>
#include <QTextDocument>
#include <QVariantMap>
#include <QColor>

// Selection and insertion formatting for the native Pango text layer.
// The Qt document supplies exact edit positions, including repeated letters.
class Typography : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap style READ style NOTIFY changed)
    Q_PROPERTY(QVariantMap shape READ shape NOTIFY changed)
    Q_PROPERTY(QString shapeError READ shapeError NOTIFY changed)
    Q_PROPERTY(QVariantMap base READ base NOTIFY changed)
    Q_PROPERTY(QString scope READ scope NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool rich READ rich NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
public:
    explicit Typography(QObject *parent=nullptr):QObject(parent){}
    Q_INVOKABLE void attach(QObject *quickDocument,QObject *editor);
    Q_INVOKABLE void sync();
    Q_INVOKABLE void select(int cursor,int start,int end);
    Q_INVOKABLE bool set(const QString &property,const QVariant &value);
    Q_INVOKABLE bool reset();
    Q_INVOKABLE bool setFeature(const QString &tag,int state);
    Q_INVOKABLE int feature(const QString &tag) const;
    Q_INVOKABLE QVariantList fontAxes() const;
    Q_INVOKABLE bool insert(const QString &text);
    Q_INVOKABLE bool applyValues(const QVariantMap &values);
    // Format a whole layer without moving the live caret or layer selection.
    static bool formatLayer(int id,const QVariantMap &values);
    QVariantMap captureValues() const;
    static bool validValues(const QVariantMap &values);
    Q_INVOKABLE double indent() const;
    Q_INVOKABLE bool setIndent(double pixels);
    Q_INVOKABLE QVariantMap draft() const;
    static bool validTypingState(const QVariantMap &draft);
    Q_INVOKABLE bool validDraft(const QVariantMap &draft) const {return validTypingState(draft);}
    Q_INVOKABLE bool restoreDraft(const QVariantMap &draft);
    Q_INVOKABLE QVariantMap caret() const;
    bool setText(const QString &plain);
    QVariantMap style() const;
    QVariantMap shape() const;
    QString shapeError() const {return m_shapeError;}
    Q_INVOKABLE bool setShape(int kind,double bend);
    QVariantMap base() const;
    QString scope() const;
    QString error() const{return m_error;}
    bool rich() const{return !m_markup.isEmpty();}
    bool available() const{return m_id>=0 && m_error.isEmpty();}
    bool selectionFormatting() const;
    bool applyBasic(const QString &key,const QVariant &value);
    Q_INVOKABLE void repaint();
signals:
    void changed();
    void edited(const QString &plain);
    void formatted();
    void selectionChanged();
    void performed(const QVariantMap &command);
private:
    QString m_shapeError;
    void loadLayer(int selected);
    QPointer<QTextDocument> m_document;
    QPointer<QObject> m_editor;
    TextRuns m_runs;
    QString m_markup,m_error;
    int m_id=-1,m_cursor=0,m_start=0,m_end=0;
    bool m_guard=false,m_active=false,m_typingSet=false;
    TextRuns::Attributes m_typing;
    double resolution() const;
    QVariantMap resolved(const TextRuns::Attributes &attributes) const;
    TextRuns::Attributes attributes(const QString &key,const QVariant &value) const;
    bool write(const TextRuns &next);
    void contentsChanged(int position,int removed,int added);
    void paint();
};
