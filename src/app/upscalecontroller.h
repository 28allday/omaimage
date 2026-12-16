#pragma once
#include <QObject>
#include <QQuickImageProvider>
#include <QRectF>
#include <memory>

class QQuickWindow;

class UpscaleController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int width READ width NOTIFY changed)
    Q_PROPERTY(int height READ height NOTIFY changed)
    Q_PROPERTY(int factor READ factor NOTIFY changed)
    Q_PROPERTY(bool allowFour READ allowFour NOTIFY changed)
    Q_PROPERTY(int strength READ strength NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool enlarging READ enlarging NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QString backend READ backend NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString effect READ effect NOTIFY changed)
    Q_PROPERTY(QString overview READ overview NOTIFY changed)
    Q_PROPERTY(QString before READ before NOTIFY changed)
    Q_PROPERTY(QString after READ after NOTIFY changed)
    Q_PROPERTY(QRectF region READ region NOTIFY changed)

  public:
    explicit UpscaleController(QObject *parent = nullptr);
    ~UpscaleController() override;
    int width() const;
    int height() const;
    int factor() const;
    int strength() const;
    bool allowFour() const;
    bool running() const;
    bool enlarging() const;
    bool ready() const;
    double progress() const;
    QString backend() const;
    QString error() const;
    QString effect() const;
    QString overview() const;
    QString before() const;
    QString after() const;
    QRectF region() const;
    QImage image(const QString &id) const;
    Q_INVOKABLE void begin();
    void beginFull(int factor, int strength);
    QString lastBackend() const;
    Q_INVOKABLE void setFactor(int factor);
    Q_INVOKABLE void setStrength(int percent);
    Q_INVOKABLE void focusAt(double x, double y);
    Q_INVOKABLE void preview();
    Q_INVOKABLE void apply();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void cancel();

  signals:
    void changed();
    void applied();

  private:
    struct State;
    std::unique_ptr<State> state;
    void start(bool full);
    void prepare(int factor, int strength, bool full);
    void sendTile();
    void receive();
    void fail(const QString &reason);
};

class UpscaleImages final : public QQuickImageProvider {
    UpscaleController *controller;
  public:
    explicit UpscaleImages(UpscaleController *controller) : QQuickImageProvider(Image), controller(controller) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override {
        auto result = controller->image(id);
        if (size) *size = result.size();
        return result;
    }
};
