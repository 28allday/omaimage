#pragma once
#include <functional>

#include <QImage>
#include <QObject>
#include <QUrl>
#include <QVariantList>

// The timeline is a companion file. Its undo history is independent of document
// history, and playback renders frames without changing visibility or selection.
class FrameTimeline final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList frames READ frames NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
public:
    void setFileWriteGuard(std::function<QString(const QUrl &)> guard) { m_fileWriteGuard=std::move(guard); }
    QVariantList frames() const { return sequence; }
    QString message() const { return status; }
    bool canUndo() const { return !undoStack.empty(); }
    bool canRedo() const { return !redoStack.empty(); }
    Q_INVOKABLE bool build(bool comps);
    Q_INVOKABLE bool edit(int frame, const QString &operation, int value = 0);
    Q_INVOKABLE bool undo(bool forward);
    Q_INVOKABLE QString preview(int frame);
    Q_INVOKABLE bool load(const QUrl &url);
    Q_INVOKABLE bool save(const QUrl &url);
    Q_INVOKABLE bool exportWebp(const QUrl &url);
    Q_INVOKABLE void checkDocument();
signals:
    void changed();
private:
    std::function<QString(const QUrl &)> m_fileWriteGuard;
    int document = -1;
    QVariantList sequence;
    QList<QVariantList> undoStack, redoStack;
    QString status;
    bool fail(const QString &message);
    void replace(const QVariantList &rows);
    QImage render(int index);
    bool current() const;
    bool available() const;
};
