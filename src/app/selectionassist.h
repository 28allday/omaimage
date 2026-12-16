#pragma once
#include <QObject>
#include <QQuickImageProvider>
#include <QVariantList>
#include <memory>

class SelectionAssist final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(int areaCount READ areaCount NOTIFY changed)
    Q_PROPERTY(int activeArea READ activeArea NOTIFY changed)
    Q_PROPERTY(bool areaReady READ areaReady NOTIFY changed)
    Q_PROPERTY(int areaLimit READ areaLimit NOTIFY changed)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY changed)
    Q_PROPERTY(bool keepSelection READ keepSelection NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString preview READ preview NOTIFY changed)
    Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY changed)
    Q_PROPERTY(QString backend READ backend NOTIFY changed)
    Q_PROPERTY(bool sam3Installed READ sam3Installed NOTIFY changed)
    Q_PROPERTY(bool useSam3 READ useSam3 WRITE setUseSam3 NOTIFY changed)
    Q_PROPERTY(bool sam3Fallback READ sam3Fallback NOTIFY changed)
    Q_PROPERTY(bool refining READ refining NOTIFY changed)
    Q_PROPERTY(int edgeRadius READ edgeRadius NOTIFY changed)
    Q_PROPERTY(double edgeShift READ edgeShift NOTIFY changed)
    Q_PROPERTY(double feather READ feather NOTIFY changed)
    Q_PROPERTY(bool hasEdgeBrush READ hasEdgeBrush NOTIFY changed)
    Q_PROPERTY(int previewMode READ previewMode WRITE setPreviewMode NOTIFY changed)
    Q_PROPERTY(bool canCleanDelete READ canCleanDelete NOTIFY changed)
    Q_PROPERTY(int deleteMargin READ deleteMargin WRITE setDeleteMargin NOTIFY changed)
    Q_PROPERTY(QString description READ description NOTIFY changed)
    Q_PROPERTY(QVariantList points READ points NOTIFY changed)
    Q_PROPERTY(QVariantList boxes READ boxes NOTIFY changed)

  public:
    explicit SelectionAssist(QObject *parent = nullptr);
    ~SelectionAssist() override;
    bool running() const;
    bool ready() const;
    bool canUndo() const;
    int areaCount() const;
    int activeArea() const;
    bool areaReady() const;
    int areaLimit() const;
    bool hasSelection() const;
    bool keepSelection() const;
    QString error() const;
    QString preview() const;
    QSize sourceSize() const;
    QString backend() const;
    bool sam3Installed() const;
    bool useSam3() const;
    void setUseSam3(bool enabled);
    bool sam3Fallback() const;
    bool refining() const;
    int edgeRadius() const;
    double edgeShift() const;
    double feather() const;
    bool hasEdgeBrush() const;
    int previewMode() const;
    void setPreviewMode(int mode);
    bool canCleanDelete() const;
    int deleteMargin() const;
    void setDeleteMargin(int pixels);
    QString description() const;
    QVariantList points() const;
    QVariantList boxes() const;
    QImage image() const;
    QImage detail(const QRect &region) const;
    // Headless jobs choose the model before the first automatic prediction.
    void beginBatch(const QString &action, bool preferSam3);
    bool loadMask(const QImage &mask);
    QImage combinedMask(bool removal) const;
    Q_INVOKABLE void begin(const QString &action);
    Q_INVOKABLE void refreshModels();
    Q_INVOKABLE void addArea();
    Q_INVOKABLE void selectArea(int index);
    Q_INVOKABLE void removeArea();
    Q_INVOKABLE void setKeepSelection(bool keep);
    Q_INVOKABLE void detect();
    Q_INVOKABLE void describe(const QString &text);
    Q_INVOKABLE void point(double x, double y, bool exclude);
    Q_INVOKABLE void box(double x0, double y0, double x1, double y1);
    Q_INVOKABLE void stroke(const QVariantList &path, double radius, bool exclude, bool smart, bool edge = false);
    Q_INVOKABLE void refine();
    Q_INVOKABLE void adjustEdges(int radius, double shift, double feather);
    Q_INVOKABLE void resetEdges();
    Q_INVOKABLE void invert();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void clear();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool apply();

  signals:
    void changed();
    void edited();

  private:
    struct State;
    std::unique_ptr<State> state;
    void open(const QString &action, bool warmup);
    void issue(const QString &operation);
    void updateEdges();
    void finishArea(QImage mask);
    void receive(bool fromSam3);
    void fallback();
    QImage render(QImage photo, const QRect &region = {}) const;
    void display(bool clearError = true);
    void fail(const QString &message);
};

class SelectionPreview final : public QQuickImageProvider {
    SelectionAssist *controller;

  public:
    explicit SelectionPreview(SelectionAssist *controller) : QQuickImageProvider(Image), controller(controller) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override;
};
