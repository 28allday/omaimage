#pragma once
#include <QObject>
#include <QVariantList>
#include <QProcess>
#include <QSet>
#include <QQuickImageProvider>
#include <QUrl>
#include <functional>

class FontLibrary : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList families READ families NOTIFY changed)
    Q_PROPERTY(QVariantList staged READ staged NOTIFY changed)
    Q_PROPERTY(QVariantList missing READ missing NOTIFY missingChanged)
    Q_PROPERTY(int missingPrompt READ missingPrompt NOTIFY changed)
    Q_PROPERTY(QVariantMap selected READ selected NOTIFY changed)
    Q_PROPERTY(QStringList collections READ collections NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString libraryRoot READ libraryRoot CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    Q_PROPERTY(QString specimen READ specimen WRITE setSpecimen NOTIFY changed)
    Q_PROPERTY(int specimenSize READ specimenSize WRITE setSpecimenSize NOTIFY changed)
public:
    explicit FontLibrary(QObject *parent=nullptr);
    QVariantList families() const { return m_families; }
    QVariantList staged() const { return m_staged; }
    QVariantList missing() const { return m_missing; }
    QVariantMap selected() const { return m_selected; }
    QStringList collections() const;
    QString status() const { return m_status; }
    QString libraryRoot() const;
    bool busy() const { return m_process.state()!=QProcess::NotRunning; }
    int revision() const { return m_revision; }
    QString specimen() const { return m_specimen; }
    int specimenSize() const { return m_size; }
    void setSpecimen(const QString &text);
    void setSpecimenSize(int size);
    void setGuard(std::function<QString()> guard) { m_guard=std::move(guard); }
    int missingPrompt() const;
    Q_INVOKABLE void offerMissing();
    Q_INVOKABLE void dismissMissing(int document);
    Q_INVOKABLE void prepareReplacement();
    Q_INVOKABLE QVariantMap suggestedReplacement(const QString &required) const;
    Q_INVOKABLE void open();
    Q_INVOKABLE bool refresh();
    Q_INVOKABLE void select(const QVariantMap &face);
    Q_INVOKABLE bool stage(const QList<QUrl> &urls);
    Q_INVOKABLE bool install();
    Q_INVOKABLE bool cancelStage();
    Q_INVOKABLE bool changeFile(const QString &action);
    Q_INVOKABLE bool replaceMissing(const QString &required);
    Q_INVOKABLE void favourite(const QString &family,bool on);
    Q_INVOKABLE bool addCollection(const QString &name);
    Q_INVOKABLE bool removeCollection(const QString &name);
    Q_INVOKABLE bool inCollection(const QString &family,const QString &name) const;
    Q_INVOKABLE void collect(const QString &family,const QString &name,bool on);
    void updateUsage();
    QImage preview(const QSize &size) const;
signals:
    void changed();
    void missingChanged();
    void refreshed();
    void documentChanged();
    void favouritesChanged();
private:
    QVariantList m_families,m_staged,m_disabled,m_missing;
    QSet<int> m_pendingFonts;
    QVariantMap m_selected;
    QString m_status,m_token,m_action,m_specimen;
    int m_revision=0,m_size=36;
    QProcess m_process;
    std::function<QString()> m_guard;
    bool request(const QVariantMap &request,bool mutation=false);
    bool fail(const QString &text);
    void rebuild();
    void finished(int code,QProcess::ExitStatus status);
};
class FontPreviewProvider : public QQuickImageProvider {
public:
    explicit FontPreviewProvider(FontLibrary *library):QQuickImageProvider(Image),m_library(library){}
    QImage requestImage(const QString &,QSize *size,const QSize &requested) override {
        QImage result=m_library->preview(requested);if(size)*size=result.size();return result;
    }
private:
    FontLibrary *m_library;
};
