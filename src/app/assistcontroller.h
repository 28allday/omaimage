#pragma once
#include <QObject>
#include <QVariant>
#include <memory>

class AssistController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString preview READ preview NOTIFY changed)
    Q_PROPERTY(QString provider READ provider NOTIFY changed)
    Q_PROPERTY(QVariantList models READ models NOTIFY catalogChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY catalogChanged)
    Q_PROPERTY(QString catalogMessage READ catalogMessage NOTIFY catalogChanged)
    Q_PROPERTY(QString progress READ progress NOTIFY changed)

  public:
    explicit AssistController(QObject *parent = nullptr);
    ~AssistController() override;
    bool running() const;
    bool ready() const;
    QString error() const;
    QString preview() const;
    QString provider() const;
    QVariantList models() const;
    bool searching() const;
    QString catalogMessage() const;
    bool catalogSucceeded() const;
    void verifyRecipe(const QString &id);
    void startProvider(const QString &action, const QString &path, const QString &prompt, bool remember);
    QString progress() const;
    Q_INVOKABLE void discover(const QString &install = {});
    Q_INVOKABLE QString thumbnail();
    Q_INVOKABLE void startLocal(const QString &action, const QString &recipe, const QString &prompt,
                                const QVariantMap &options);
    Q_INVOKABLE void start(const QString &action, const QString &path, const QString &prompt);
    Q_INVOKABLE void cancel();
    void cancelAndWait();
    Q_INVOKABLE bool apply();

  signals:
    void changed();
    void catalogChanged();
    void edited();

  private:
    struct State;
    std::unique_ptr<State> state;
    void query(const QStringList &arguments);
    void runLocal(bool cpu);
    void publish();
    void finish(bool success, QString message);
};
