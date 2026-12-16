#pragma once
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <memory>
#include "../gpu/backend.h"

class QQuickWindow;
namespace oma::gpu { class CanvasDeviceSource; }
namespace OmaPreview { struct Request; }
class GraphicsRuntime : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString preference READ preference WRITE setPreference NOTIFY preferenceChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString interfaceBackend READ interfaceBackend NOTIFY statusChanged)
public:
    explicit GraphicsRuntime(QObject *parent=nullptr);
    ~GraphicsRuntime() override;
    static GraphicsRuntime *instance();
    QString preference() const {return m_preference;}
    QString status() const {return m_status;}
    QString interfaceBackend() const {return m_interface;}
    void setPreference(const QString &);
    void selectQuickBackend(); // before creating any QQuickWindow
    // One Vulkan device for the compositor and the interface (after
    // selectQuickBackend, before the main window exists): true when the main
    // window should be created hidden and handed to configureWindow first.
    bool prepareSharedDevice();
    // Only the configured window owns this VkDevice. Other windows may use
    // another logical device, even when they are on the same graphics card.
    bool sharedDeviceReady(QQuickWindow *) const;
    void configureWindow(QQuickWindow *);   // before the window is first shown
    // The document composite handed to the canvas (after oma_doc_device_sync):
    // any earlier hold is retired first. Null when it cannot be held.
    std::shared_ptr<oma::gpu::CanvasDeviceSource> holdComposite(quint64 document);
    // Back to the compositor once the frames that read it are done.
    void retireComposite();
    void attach(QQuickWindow *);
    // Connected outputs and what each one reports about itself. Read at call
    // time: monitors are hot-plugged.
    Q_INVOKABLE QVariantList displays() const;
    // What was asked of the surface and what the platform actually gave back,
    // confirmed after the scene graph exists rather than assumed from the
    // request. Falling back to SDR is a normal outcome, not a failure.
    Q_INVOKABLE QVariantMap surface() const;
    int decision(const void *processor,int w,int h);
    void warmup(const void *processor,const float *rgba,int w,int h);
    bool transform(const void *processor,const float *rgba,int w,int h,float *out,OmaGpuStats *stats,int mode=0);
    // Display bytes from the engine (BGRA premultiplied); what the canvas uses.
    bool transformPacked(const void *processor,const float *rgba,int w,int h,uint8_t *out,OmaGpuStats *stats,int mode=0);
    // The engine's Gaussian blur hook: 0 = blurred in place on the device,
    // 1 = not this one (no device, CPU preferred, not admitted yet, too big).
    // The first tile of a new size queues the measurement and answers 1.
    int blur(float *rgba,int w,int h,double sigmaX,double sigmaY,int right,int bottom);
    int planBlur(int w,int h,int *tileWidth,int *tileHeight);
    int blurDecision(int w,int h);    // 0 untried, 1 CPU, 2 Vulkan, 3 being measured
    // Observing these counters does not load the device or start a calibration.
    struct BlurStats {
        quint64 requests=0,queued=0,warming=0,cpuPreferred=0,unavailable=0,refused=0;
        quint64 gpuTiles=0,gpuMicros=0;
    };
    BlurStats blurStats() const { return m_blurStats; }
    static bool blurEnabled();
    static void setBlurEnabled(bool);
    void setPreviewProcessor(const QString &cacheId);
    int previewDecision(const void *processor,const QString &cacheId,int w,int h);
    void warmPreview(const OmaPreview::Request &);
    QVariantMap previewCalibration(const QString &cacheId,int w,int h) const;
    Q_INVOKABLE QVariantMap information();
signals:
    void preferenceChanged();
    void statusChanged();
    void previewReady(const QString &cacheId);
private:
    struct State;
    std::unique_ptr<State> m_state;
    QString m_preference="auto",m_status,m_interface="Pending";
    QString m_hdrPreference="sdr",m_surfaceRequested="sRGB",m_surfaceObtained,m_surfaceReason;
    BlurStats m_blurStats;
    void status(const QString &);
    bool loadLibrary();
    bool load();
    static GraphicsRuntime *s_instance;
};
