#pragma once
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

// Only the installed, per-user runtime can launch. The model, helper and
// photograph paths never come from a document, a prompt or provider settings.
class Sam3Worker final : public QProcess {
  public:
    Sam3Worker();
    ~Sam3Worker() override;
    static bool installed();
    bool prepare();
    bool request(const QString &photo, const QByteArray &line);
    QString resultPath() const;
    void releasePhoto();
    void shutdown();

  private:
    std::unique_ptr<QTemporaryDir> directory;
    QTimer idle;
    bool hasPhoto = false;
};
