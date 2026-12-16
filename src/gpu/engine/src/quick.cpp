#include <oma/gpu/quick.h>
#include <QGuiApplication>
#include <QProcess>
#include <QQuickWindow>
#include <QQuickRenderControl>
#include <QQuickGraphicsConfiguration>
#include <QSurfaceFormat>
#include <QDebug>
#include <QFile>
#include <atomic>
#include <memory>
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#define OMA_QUICK_VULKAN 1
#include <QVulkanInstance>
#else
#define OMA_QUICK_VULKAN 0
#endif
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif
namespace oma::gpu {
namespace {
// How long this process has been running, capped; 0 where unknown.
int processAgeMs() {
#ifdef Q_OS_LINUX
    QFile stat(QStringLiteral("/proc/self/stat")), uptime(QStringLiteral("/proc/uptime"));
    if (!stat.open(QIODevice::ReadOnly) || !uptime.open(QIODevice::ReadOnly)) return 0;
    const QByteArray line = stat.readAll();
    const int close = line.lastIndexOf(')');   // the command name may hold spaces
    if (close < 0) return 0;
    const QList<QByteArray> fields = line.mid(close + 2).split(' ');
    if (fields.size() < 20) return 0;           // starttime is field 22; this list starts at field 3
    bool ok = false;
    const double started = fields[19].toDouble(&ok) / sysconf(_SC_CLK_TCK);
    const double now = uptime.readAll().split(' ').value(0).toDouble();
    if (!ok || now <= started) return 0;
    return int(qMin(60000.0, (now - started) * 1000.0));
#else
    return 0;
#endif
}
}
int quickProbeMain(QGuiApplication &app) {
    if (!app.arguments().contains(QStringLiteral("--oma-gpu-quick-probe"))) return -1;
#if OMA_QUICK_VULKAN
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    QVulkanInstance instance;
    instance.setExtensions(QQuickGraphicsConfiguration::preferredInstanceExtensions());
    instance.setApiVersion(QVersionNumber(1, 1));
    if (!instance.create()) return 1;
    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setVulkanInstance(&instance);
    bool error = false;
    QObject::connect(&window, &QQuickWindow::sceneGraphError, &window,
        [&](QQuickWindow::SceneGraphError, const QString &) { error = true; }, Qt::DirectConnection);
    const bool ready = control.initialize();
    control.invalidate();
    return ready && !error ? 0 : 1;
#else
    return 1;
#endif
}
QString selectQuickBackend(QGuiApplication &app) {
    const auto preference = qgetenv("OMA_GPU_UI").toLower();
    const auto qtBackend = qgetenv("QT_QUICK_BACKEND").toLower();
    const auto rhi = qgetenv("QSG_RHI_BACKEND").toLower();
    QString reason;
    if (preference == "software" || qtBackend == "software") reason = QStringLiteral("Software interface requested");
    else if (!qtBackend.isEmpty() || (!rhi.isEmpty() && rhi != "vulkan"))
        return QStringLiteral("Using the explicitly selected Qt interface backend");
    else if (preference != "vulkan" && (app.platformName() == "offscreen" || app.platformName() == "minimal"))
        reason = QStringLiteral("Software interface for the headless platform");
    else {
        QProcess probe;
        probe.setProcessChannelMode(QProcess::MergedChannels);
        probe.start(app.applicationFilePath(), {QStringLiteral("--oma-gpu-quick-probe")});
        // The probe is this binary again and pays this process's own
        // start-up before it reaches the device. A sanitized build spends
        // seconds there (a GPU driver's library constructors run under the
        // sanitizer's interceptors) and outran a flat 4 s, so a working
        // Vulkan device was reported unavailable. Allow for it.
        const int deadline = 4000 + processAgeMs();
        const bool finished = probe.waitForStarted(1000) && probe.waitForFinished(deadline);
        if (finished && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0) {
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
            // On Wayland, FIFO swapchains block QRhi::endFrame on wl_surface.frame;
            // compositors that stop callbacks to occluded windows without sending
            // xdg_toplevel::suspended (such as Cage) can deadlock a threaded render
            // loop when a second top-level window opens. Request NoVSync so Qt picks
            // MAILBOX_KHR (still tear-free on Wayland and event-driven when idle).
            if (app.platformName().startsWith(QStringLiteral("wayland")) && qgetenv("OMA_VULKAN_FIFO") != "1") {
                QSurfaceFormat format = QSurfaceFormat::defaultFormat();
                format.setSwapInterval(0);
                QSurfaceFormat::setDefaultFormat(format);
            }
            return QStringLiteral("Vulkan interface; Qt device initialisation passed");
        }
        if (!finished) { probe.kill(); probe.waitForFinished(1000); }
        reason = QStringLiteral("Vulkan interface unavailable; using software rendering");
    }
    QQuickWindow::setSceneGraphBackend(QStringLiteral("software"));
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    return reason;
}
void guardQuickWindow(QQuickWindow *window) {
    if (!window) return;
    auto requested = std::make_shared<std::atomic_bool>(false);
    QObject::connect(window, &QQuickWindow::sceneGraphError, window,
        [requested](QQuickWindow::SceneGraphError, const QString &reason) {
            if (requested->exchange(true)) return;
            qWarning().noquote() << "Qt interface renderer failed:" << reason;
            const bool software = QQuickWindow::sceneGraphBackend() == QStringLiteral("software") || qgetenv("OMA_GPU_UI") == "software";
            QMetaObject::invokeMethod(qApp, [software] { QCoreApplication::exit(software ? 1 : QuickSoftwareRestart); }, Qt::QueuedConnection);
        }, Qt::DirectConnection);
}
int restartQuickSoftware(int argc, char **argv) {
    Q_UNUSED(argc);
    qputenv("OMA_GPU_UI", "software");
    qputenv("QT_QUICK_BACKEND", "software");
    qunsetenv("QSG_RHI_BACKEND");
#ifdef Q_OS_UNIX
    execvp(argv[0], argv);
    qWarning("Could not restart the interface with software rendering");
    return 1;
#else
    QStringList args;
    for (int i=1;i<argc;++i) args << QString::fromLocal8Bit(argv[i]);
    return QProcess::startDetached(QString::fromLocal8Bit(argv[0]), args) ? 0 : 1;
#endif
}
}
