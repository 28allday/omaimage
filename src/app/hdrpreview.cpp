#include "hdrpreview.h"
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPlatformSurfaceEvent>
#include <QScreen>
#include <QWindow>
extern "C" {
#include "../core/api/bridge.h"
}

#ifdef OMA_HDR_VULKAN
#include <QVulkanInstance>
#include <libplacebo/vulkan.h>
#include "hdroutput.h"

// The display surface belongs to Qt. Release its presentation resources before
// either the native window or its instance disappears, including on screen changes.
class HdrWindow final : public QWindow {
public:
    explicit HdrWindow(HdrPreview *controller) : preview(controller) {
        setSurfaceType(QSurface::VulkanSurface);
        setTitle(tr("OmaImage — HDR preview"));
        connect(this, &QWindow::screenChanged, this, [this] {
            release();
            if (isExposed()) requestUpdate();
        });
    }
    ~HdrWindow() override {
        release();
        destroy();
        setVulkanInstance(nullptr);
    }
    bool initialize() {
        if (!instance.supportedExtensions().contains(QByteArrayLiteral("VK_EXT_swapchain_colorspace"))) return false;
        instance.setExtensions({"VK_EXT_swapchain_colorspace"});
        instance.setApiVersion(QVersionNumber(1, 2));
        if (!instance.create()) return false;
        setVulkanInstance(&instance);
        return true;
    }
protected:
    bool event(QEvent *event) override {
        if (event->type() == QEvent::PlatformSurface &&
            static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
            release();
        if (event->type() == QEvent::UpdateRequest) {
            if (isExposed()) present();
            return true;
        }
        return QWindow::event(event);
    }
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) close();
        else if (event->key() == Qt::Key_F11) visibility() == QWindow::FullScreen ? showNormal() : showFullScreen();
        else QWindow::keyPressEvent(event);
    }
    void exposeEvent(QExposeEvent *) override { if (isExposed()) requestUpdate(); }
    void resizeEvent(QResizeEvent *) override { if (isExposed()) requestUpdate(); }
private:
    void release() {
        renderer.reset();
        if (swapchain) pl_swapchain_destroy(&swapchain);
        if (vk) pl_vulkan_destroy(&vk);
    }
    void fail(const QString &reason) {
        hide();
        release();
        emit preview->unavailable(reason);
    }
    bool setup() {
        const auto surface = QVulkanInstance::surfaceForWindow(this);
        if (!surface) return false;
        auto params = pl_vulkan_default_params;
        params.instance = instance.vkInstance();
        params.surface = surface;
        vk = pl_vulkan_create(nullptr, &params);
        if (!vk) return false;
        pl_vulkan_swapchain_params chain{};
        chain.surface = surface;
        chain.present_mode = VK_PRESENT_MODE_FIFO_KHR;
        swapchain = pl_vulkan_create_swapchain(vk, &chain);
        if (!swapchain) return false;
        pl_swapchain_colorspace_hint(swapchain, &pl_color_space_hdr10);
        renderer = std::make_unique<hdr::Renderer>(vk->gpu);
        return true;
    }
    void present() {
        if (!oma_doc_is_open()) { close(); return; }
        if (!swapchain && !setup()) return fail(tr("Could not create a Vulkan presentation surface on this display."));
        int w = qRound(width() * devicePixelRatio()), h = qRound(height() * devicePixelRatio());
        if (w < 1 || h < 1) return;
        if (!pl_swapchain_resize(swapchain, &w, &h)) return fail(tr("Could not resize the HDR preview."));
        const int maxW = qBound(1, w, 4096), maxH = qBound(1, h, 4096);
        QImage image(maxW, maxH, QImage::Format_RGBA32FPx4);
        int iw = 0, ih = 0;
        auto *data = reinterpret_cast<float *>(image.bits());
        if (!data || oma_doc_thumbnail_linear(maxW, maxH, data, &iw, &ih))
            return fail(tr("Could not read the document’s linear pixels."));
        pl_swapchain_frame frame{};
        if (!pl_swapchain_start_frame(swapchain, &frame)) return fail(tr("Could not acquire an HDR frame."));
        const bool hdr = hdr::Renderer::supported(frame);
        const bool drawn = hdr && renderer->draw(data, iw, ih, frame);
        const int bits = hdr ? frame.fbo->params.format->component_depth[0] : 0;
        const auto transfer = frame.color_space.transfer;
        if (!drawn) {
            pl_frame target{};
            pl_frame_from_swapchain(&target, &frame);
            const float black[3] = {};
            pl_frame_clear(vk->gpu, &target, black);
        }
        instance.presentAboutToBeQueued(this);
        const bool submitted = pl_swapchain_submit_frame(swapchain);
        instance.presentQueued(this);
        if (submitted) pl_swapchain_swap_buffers(swapchain);
        if (!hdr) return fail(tr("This screen is presenting in SDR. Enable HDR for the display and reopen HDR Preview."));
        if (!drawn || !submitted) return fail(tr("The display could not present the HDR frame."));
        const QString mode = transfer == PL_COLOR_TRC_PQ ? QStringLiteral("PQ") :
                             transfer == PL_COLOR_TRC_HLG ? QStringLiteral("HLG") : QStringLiteral("Linear");
        setTitle(tr("OmaImage — HDR preview (%1, %2-bit)").arg(mode).arg(bits));
        emit preview->presented(screen() ? screen()->name() : QString(), mode, bits);
    }
    HdrPreview *preview;
    QVulkanInstance instance;
    pl_vulkan vk = nullptr;
    pl_swapchain swapchain = nullptr;
    std::unique_ptr<hdr::Renderer> renderer;
};
#else
class HdrWindow final : public QWindow {};
#endif

HdrPreview::HdrPreview() = default;
HdrPreview::~HdrPreview() = default;

void HdrPreview::open(QWindow *owner) {
    if (!owner || !oma_doc_is_open()) return;
#ifdef OMA_HDR_VULKAN
    if (window && window->isVisible()) { window->raise(); window->requestActivate(); refresh(); return; }
    window = std::make_unique<HdrWindow>(this);
    if (QGuiApplication::platformName() != "offscreen" && window->initialize()) {
        window->setTransientParent(owner);
        window->setScreen(owner->screen());
        window->resize(owner->screen()->availableSize() * .8);
        window->show();
        return;
    }
    window.reset();
#endif
    emit unavailable(tr("HDR Preview requires Vulkan with HDR colour space support. The editing canvas remains in SDR."));
}

void HdrPreview::refresh() {
    if (window && window->isVisible()) window->requestUpdate();
}
