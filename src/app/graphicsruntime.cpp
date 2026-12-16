#include "graphicsruntime.h"
#include "../core/api/bridge.h"
#include "previewrenderer.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QPointer>
#include <QQuickGraphicsDevice>
#include <QQuickGraphicsConfiguration>
#include <QVulkanInstance>
#include <QProcess>
#include <QProcessEnvironment>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QSettings>
#include <QElapsedTimer>
#include <QScreen>
#include <QSurfaceFormat>
#include <QColorSpace>
#include <OpenColorIO/OpenColorIO.h>
#include <oma/gpu/quick.h>
#include <oma/gpu/presentation.h>
#include <QDateTime>
#include <QElapsedTimer>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

GraphicsRuntime *GraphicsRuntime::s_instance=nullptr;
namespace {
// OMA_GPU_TRACE only: which branch sent each tile to the CPU, dumped at exit.
struct Tally { quint64 unmeasured=0,calibrating=0,refused=0,sharedUntried=0,sharedCpu=0,sharedVulkan=0; };
Tally g_tally;
}
struct GraphicsRuntime::State {
    struct Job {
        QString key, processorId;
        quint64 ticket;
        int width,height;              // the subsample the parity rounds use
        int fullWidth,fullHeight;      // the tile size the display actually asks for
        std::vector<float> pixels,full;
        OCIO_NAMESPACE::ConstProcessorRcPtr processor;
        OCIO_NAMESPACE::ConstCPUProcessorRcPtr cpu;
        std::shared_ptr<std::atomic_bool> cancel;
    };
    struct Entry { quint64 ticket; QVariantMap report; };
    // Guarded by mutex, not confined to the GUI thread. A whole-image render
    // occupies the GUI thread for seconds at a time, so a verdict delivered
    // through the event loop could never reach the render that asked for it:
    // the calibration lands here from the worker instead, and the queued call
    // that follows only carries the status text and signals. At most 128.
    std::map<QString,Entry> previews;
    QString currentProcessor;
    quint64 nextTicket=0;
    QVariantMap lastPreview;
    std::atomic_bool unavailable{false}; // Set by the worker, read by both threads.
    std::mutex mutex;
    std::condition_variable ready;
    std::optional<Job> pending;
    std::shared_ptr<std::atomic_bool> activeCancel;
    std::thread worker;
    bool stop=false;
    QLibrary library;
    const OmaColourGpuApi *api=nullptr;
    void *context=nullptr,*projectionContext=nullptr;
    std::optional<bool> projectionDeviceAvailable;
    bool attempted=false,libraryAttempted=false,sharedAttempted=false;
    // The shared device's instance as Qt sees it. Declared after nothing the
    // window needs: the QML engine (and its window) goes before this object.
    std::unique_ptr<QVulkanInstance> sharedInstance;
    QPointer<QQuickWindow> sharedWindow;
    OmaSharedDevice shared;
    QString sharedReason;
    std::shared_ptr<oma::gpu::CanvasDeviceSource> hold;   // engine thread only
    quint64 holdTimeouts=0;
    quint64 gpuTiles=0,cpuTiles=0,uploaded=0,downloaded=0,allocations=0;
    quint64 blurTiles=0,blurRefused=0,blurMicros=0;
    quint64 memoryBudget=0;
    int (*blurQualification)(void *,int,int)=nullptr;
    int blurTextureLimit=0; // cached capability; querying again would wait on calibration
    void cancelPending() {
        std::lock_guard lock(mutex);
        if(activeCancel)activeCancel->store(true);
        pending.reset();
        for(auto it=previews.begin();it!=previews.end();) {
            if(!it->second.report.value("ready").toBool())it=previews.erase(it);else ++it;
        }
    }
    QVariantMap calibrate(const Job &job) {
        using namespace OmaPreview;
        QVariantMap report{{"ready",true},{"passed",false},{"preferred",false}};
        auto fail=[&](const QString &reason) {report.insert("reason",reason);return report;};
        try {
            if(cancelled(job.cancel.get()))return fail("Cancelled");
            OmaGpuInfo caps;
            if(api->info(context,&caps) || !caps.available) {
                report.insert("unavailable",true);return fail(QString::fromUtf8(caps.reason));
            }
            // Timing is size sensitive and parity is not. The shared library
            // admits a tile size, so it is benchmarked at the size the display
            // will ask for; the parity rounds below run on a subsample.
            const View whole{job.full.data(),job.fullWidth,job.fullHeight,job.fullWidth*4};
            Scratch wholeScratch;
            if(!prepare(whole,wholeScratch,job.cancel.get()))return fail("Cancelled");
            OmaGpuStats shared;
            if(api->benchmark(context,&job.processor,wholeScratch.input.data(),job.fullWidth,job.fullHeight,size_t(job.fullWidth)*16,&shared) || !shared.passed)
                return fail(QString::fromUtf8(shared.reason));
            const View source{job.pixels.data(),job.width,job.height,job.width*4};
            Scratch scratch;
            if(!prepare(source,scratch,job.cancel.get()))return fail("Cancelled");
            report.insert("enginePreferred",bool(shared.preferred));
            report.insert("engineCpuMs",shared.cpuMs);report.insert("engineGpuMs",shared.gpuMs);
            report.insert("engineMaxError",shared.maxError);
            std::vector<double> cpuTimes,gpuTimes;
            int maximum=0;
            for(int i=-1;i<3;++i) {
                if(cancelled(job.cancel.get()))return fail("Cancelled");
                QElapsedTimer time;time.start();
                QImage reference(job.width,job.height,QImage::Format_ARGB32_Premultiplied);
                if(reference.isNull() || !OmaPreview::cpu(source,job.cpu,reference,0,0,job.cancel.get()))return fail("Cancelled or allocation failed");
                const double cpuMs=time.nsecsElapsed()/1e6;
                time.restart();
                QImage candidate(job.width,job.height,QImage::Format_ARGB32_Premultiplied);
                OmaGpuStats stats;
                const auto transform=[&](const float *input,uint8_t *output) {
                    return !api->transformPacked(context,&job.processor,input,job.width,job.height,size_t(job.width)*16,1,output,&stats) && stats.usedVulkan;
                };
                if(candidate.isNull() || !gpuPacked(source,scratch,transform,candidate,0,0,job.cancel.get()))return fail("Vulkan preview unavailable or cancelled");
                const double gpuMs=time.nsecsElapsed()/1e6;
                // Scan lines, not pixel(x,y): the accessor costs more here
                // than the conversion it is checking, and this calibration
                // is the window in which a first render is stuck on the CPU.
                for(int y=0;y<job.height;++y) {
                    const auto *ar=reinterpret_cast<const QRgb *>(reference.constScanLine(y));
                    const auto *br=reinterpret_cast<const QRgb *>(candidate.constScanLine(y));
                    for(int x=0;x<job.width;++x) {
                        const auto a=ar[x],b=br[x];
                        if(a==b)continue;
                        if(qAlpha(a)!=qAlpha(b))return fail("Vulkan changed preview coverage");
                        maximum=std::max({maximum,std::abs(qRed(a)-qRed(b)),std::abs(qGreen(a)-qGreen(b)),std::abs(qBlue(a)-qBlue(b))});
                    }
                }
                if(maximum>1)return fail("Vulkan preview exceeded byte parity tolerance");
                if(i>=0) {cpuTimes.push_back(cpuMs);gpuTimes.push_back(gpuMs);}
            }
            std::sort(cpuTimes.begin(),cpuTimes.end());std::sort(gpuTimes.begin(),gpuTimes.end());
            // The CPU reference is banded across every core, so a render
            // running beside this calibration slows it far more than it slows
            // the one-thread GPU candidate. Judge the GPU against the CPU's
            // best round: the CPU is the reference and the GPU has to earn it.
            const bool preferred=shared.preferred && gpuTimes[1]<cpuTimes[0]*0.85;
            report.insert("passed",true);report.insert("preferred",preferred);
            report.insert("cpuMs",cpuTimes[0]);report.insert("gpuMs",gpuTimes[1]);report.insert("maxByteError",maximum);
            report.insert("reason",preferred ? "Vulkan passed full preview parity and timing" : "CPU preferred including complete preview conversion");
            return report;
        } catch(const std::exception &e) {return fail(QString::fromUtf8(e.what()));}
        catch(...) {return fail("Preview calibration failed");}
    }
    ~State() {
        {std::lock_guard lock(mutex);stop=true;pending.reset();if(activeCancel)activeCancel->store(true);}
        ready.notify_one();if(worker.joinable())worker.join();
        if(context)api->destroy(context);
        if(projectionContext)api->projectionDestroy(projectionContext);
    }
};
GraphicsRuntime::GraphicsRuntime(QObject *parent):QObject(parent),m_state(std::make_unique<State>()) {
    s_instance=this;
    const QString requested=qEnvironmentVariable("OMA_GPU_BACKEND",QSettings().value("performance/gpu","auto").toString()).toLower();
    m_preference=requested=="cpu" ? "cpu" : "auto";
    status(m_preference=="cpu" ? tr("CPU processing") : tr("CPU until GPU processing passes its benchmark"));
    oma_projection_set_hooks([](void *p) {
        auto *self=static_cast<GraphicsRuntime *>(p);
        if (self->m_preference=="cpu" || !self->load()) return 0;
        auto &s=*self->m_state;
        if (!s.projectionDeviceAvailable) {
            OmaGpuInfo info{};
            s.projectionDeviceAvailable=s.projectionContext && !s.api->info(s.context,&info) && info.available;
        }
        return int(*s.projectionDeviceAvailable);
    },[](void *p,const OmaProjectionLayer *layers,int count,int x,int y,int w,int h,uint64_t *revisions) {
        auto &s=*static_cast<GraphicsRuntime *>(p)->m_state;
        return s.api->projectionCached(s.projectionContext,layers,count,x,y,w,h,revisions);
    },[](void *p,const OmaProjectionLayer *layers,int count,int x,int y,int w,int h,float *out,uint64_t *uploaded,uint64_t *downloaded) {
        auto &s=*static_cast<GraphicsRuntime *>(p)->m_state;
        return s.api->projectionRender(s.projectionContext,layers,count,x,y,w,h,out,uploaded,downloaded);
    },this);
    // The composite the canvas copies from: every write goes after the
    // canvas's frames that read it (retireComposite waits for them).
    oma_projection_set_device_hooks([](void *p,uint64_t doc,int iw,int ih,int x,int y,int w,int h,const float *pixels,size_t stride) {
        auto *self=static_cast<GraphicsRuntime *>(p);auto &s=*self->m_state;
        if(!s.api || !s.projectionContext)return 1;
        if(s.hold && s.hold->document==doc)self->retireComposite();
        return s.api->projectionMirror(s.projectionContext,doc,iw,ih,x,y,w,h,pixels,stride);
    },[](void *p,uint64_t doc) {
        auto *self=static_cast<GraphicsRuntime *>(p);auto &s=*self->m_state;
        if(!s.api || !s.projectionContext)return;
        if(s.hold && s.hold->document==doc)self->retireComposite();
        s.api->projectionDrop(s.projectionContext,doc);
    },[](void *p,uint64_t doc,int x,int y,int w,int h,float *pixels,size_t stride) {
        auto *self=static_cast<GraphicsRuntime *>(p);auto &s=*self->m_state;
        if(!s.api || !s.projectionContext)return 1;
        if(s.hold && s.hold->document==doc)self->retireComposite();
        return s.api->projectionRead(s.projectionContext,doc,x,y,w,h,pixels,stride);
    });
}
std::shared_ptr<oma::gpu::CanvasDeviceSource> GraphicsRuntime::holdComposite(quint64 document) {
    auto &s=*m_state;
    // Two canvases can request the same pixels before either reaches scene
    // graph sync. A mirror update retires this hold before writing new pixels.
    if(s.hold && s.hold->document==document)return s.hold;
    retireComposite();
    if(!s.api || !s.projectionContext || !s.sharedInstance)return {};
    uint64_t image=0;int layout=0,w=0,h=0;
    if(s.api->projectionHold(s.projectionContext,document,&image,&layout,&w,&h))return {};
    s.hold=std::make_shared<oma::gpu::CanvasDeviceSource>(image,layout,QSize(w,h),document);
    return s.hold;
}
void GraphicsRuntime::retireComposite() {
    auto &s=*m_state;
    if(!s.hold)return;
    auto hold=std::move(s.hold);s.hold.reset();
    int layout=0;quint64 value=0;
    if(!hold->retire(&layout,&value)) {
        ++s.holdTimeouts;
        qWarning("gpu: a canvas frame never reported reading the composite; releasing after the last frame signal");
    }
    // The canvas's copies finished before it handed the composite back.
    s.api->projectionRelease(s.projectionContext,hold->document,layout,0,value);
}
GraphicsRuntime::~GraphicsRuntime() {
    oma_projection_set_hooks(nullptr,nullptr,nullptr,nullptr);
    s_instance=nullptr;
    if(qEnvironmentVariableIsSet("OMA_GPU_TRACE"))
        qInfo("gpu: tile decisions -> unmeasured %llu, calibrating %llu, refused %llu, "
              "engine untried %llu, engine cpu %llu, engine vulkan %llu",
              g_tally.unmeasured,g_tally.calibrating,g_tally.refused,
              g_tally.sharedUntried,g_tally.sharedCpu,g_tally.sharedVulkan);
}
GraphicsRuntime *GraphicsRuntime::instance() {return s_instance;}
void GraphicsRuntime::status(const QString &value) {if(m_status!=value) {m_status=value;emit statusChanged();}}
void GraphicsRuntime::setPreference(const QString &value) {
    if(value!="auto" && value!="cpu")return;
    QSettings().setValue("performance/gpu",value);
    const QString effective=qEnvironmentVariableIsSet("OMA_GPU_BACKEND") ? (qEnvironmentVariable("OMA_GPU_BACKEND").toLower()=="cpu" ? "cpu" : "auto") : value;
    if(m_preference==effective)return;
    m_preference=effective;
    if(effective=="cpu")m_state->cancelPending();
    status(effective=="cpu" ? tr("CPU processing") : tr("Automatic processing"));emit preferenceChanged();
}
bool GraphicsRuntime::loadLibrary() {
    auto &s=*m_state;
    if(s.libraryAttempted)return s.api;
    s.libraryAttempted=true;
    s.library.setFileName(qEnvironmentVariable("OMAIMAGE_GPU_PLUGIN",QCoreApplication::applicationDirPath()+"/omaimage-colour-gpu"));
    auto entry=reinterpret_cast<OmaColourGpuEntry>(s.library.resolve("oma_colour_gpu_api"));
    if(!entry || !(s.api=entry()) || (s.api->abi!=OMA_COLOUR_GPU_ABI && s.api->abi!=11) || QString::fromUtf8(s.api->ocioVersion)!=QString::fromUtf8(OCIO_NAMESPACE::GetVersion())) {
        s.api=nullptr;status(tr("CPU processing · GPU module unavailable or incompatible"));return false;
    }
    // ABI 11 contains the complete prefix, including its tile timing query.
    s.blurQualification=s.api->abi==11 || !s.api->blurQualification ? s.api->blurDecision : s.api->blurQualification;
    return true;
}
bool GraphicsRuntime::prepareSharedDevice() {
    auto &s=*m_state;
    if(s.sharedAttempted)return s.sharedInstance!=nullptr;
    s.sharedAttempted=true;
    if(m_preference=="cpu" || qEnvironmentVariable("OMA_GPU_SHARED")=="0" || QQuickWindow::graphicsApi()!=QSGRendererInterface::Vulkan) {
        s.sharedReason=tr("Not requested");return false;
    }
    if(!loadLibrary()) {s.sharedReason=tr("GPU module unavailable");return false;}
    // What Qt needs to present on this instance: the platform's surface
    // extensions, and Qt Quick's own (colour spaces, surface capabilities).
    QByteArrayList wanted{"VK_KHR_surface","VK_KHR_wayland_surface","VK_KHR_xcb_surface","VK_KHR_xlib_surface"};
    for(const auto &e:QQuickGraphicsConfiguration::preferredInstanceExtensions())if(!wanted.contains(e))wanted.append(e);
    std::vector<const char *> names;for(const auto &e:wanted)names.push_back(e.constData());
    if(s.api->sharedDevice(qEnvironmentVariable("OMA_GPU_DEVICE").toUtf8().constData(),names.data(),int(names.size()),&s.shared)) {
        s.sharedReason=QString::fromUtf8(s.shared.reason);
        if(qEnvironmentVariableIsSet("OMA_GPU_TRACE"))qInfo("gpu: no shared device: %s",qPrintable(s.sharedReason));
        return false;
    }
    auto instance=std::make_unique<QVulkanInstance>();
    instance->setVkInstance(static_cast<VkInstance>(s.shared.instance));
    if(!instance->create()) {s.sharedReason=tr("Qt could not adopt the shared Vulkan instance");return false;}
    s.sharedInstance=std::move(instance);
    s.sharedReason=tr("Shared with the compositor on %1").arg(QString::fromUtf8(s.shared.name));
    if(qEnvironmentVariableIsSet("OMA_GPU_TRACE"))qInfo("gpu: shared device %s, interface on queue family %u index %u",s.shared.name,s.shared.queueFamily,s.shared.queueIndex);
    return true;
}
bool GraphicsRuntime::sharedDeviceReady(QQuickWindow *window) const {
    return window && m_state->sharedInstance && m_state->sharedWindow==window;
}
void GraphicsRuntime::configureWindow(QQuickWindow *window) {
    auto &s=*m_state;
    if(!window || !s.sharedInstance)return;
    window->setVulkanInstance(s.sharedInstance.get());
    window->setGraphicsDevice(QQuickGraphicsDevice::fromDeviceObjects(static_cast<VkPhysicalDevice>(s.shared.physicalDevice),
        static_cast<VkDevice>(s.shared.device),int(s.shared.queueFamily),int(s.shared.queueIndex)));
    s.sharedWindow=window;
}
bool GraphicsRuntime::load() {
    auto &s=*m_state;if(s.attempted)return s.context;
    s.attempted=true;
    if(!loadLibrary())return false;
    bool ok=false;const quint64 mb=qEnvironmentVariable("OMA_GPU_BUDGET_MB").toULongLong(&ok);
    const quint64 budget=(ok ? qBound(quint64(1),mb,quint64(4096)) : 512)*1024*1024;
    s.memoryBudget=budget;
    s.context=s.api->create(qEnvironmentVariable("OMA_GPU_DEVICE").toUtf8().constData(),budget);
    // The resident document lives on the card: sources at their own extents, two
    // intermediates. OMA_GPU_PROJECTION_MB sets it; the default assumes a
    // discrete card and leaves the rest of its memory to the display and effects.
    bool pok=false;const quint64 pmb=qEnvironmentVariable("OMA_GPU_PROJECTION_MB").toULongLong(&pok);
    const quint64 projectionBudget=pok ? qBound(quint64(1),pmb,quint64(12288))*1024*1024 : ok ? budget : 4096ULL*1024*1024;
    s.projectionContext=s.api->projectionCreate(qEnvironmentVariable("OMA_GPU_DEVICE").toUtf8().constData(),projectionBudget);
    if(!s.context)status(tr("CPU processing · GPU initialization failed"));
    return s.context;
}
QVariantList GraphicsRuntime::displays() const {
    QVariantList out;
    const auto *primary=QGuiApplication::primaryScreen();
    for(auto *screen:QGuiApplication::screens()) {
        if(!screen)continue;
        const QRect g=screen->geometry();
        QVariantMap entry{{"name",screen->name()},{"manufacturer",screen->manufacturer()},
            {"model",screen->model()},{"serial",screen->serialNumber()},
            {"x",g.x()},{"y",g.y()},{"width",g.width()},{"height",g.height()},
            {"refreshHz",screen->refreshRate()},{"devicePixelRatio",screen->devicePixelRatio()},
            {"physicalWidthMm",screen->physicalSize().width()},{"physicalHeightMm",screen->physicalSize().height()},
            {"depth",screen->depth()},{"primary",screen==primary}};
        // depth() is bits per pixel, so the ordinary 8-bit cases are 24 and
        // 32; 30 is 10:10:10 and anything above 32 is wider still. Reporting
        // 32 as deep colour would be plainly wrong.
        const int bpp=screen->depth();
        entry.insert("deepColour",bpp==30 || bpp>32);
        out.append(entry);
    }
    return out;
}
QVariantMap GraphicsRuntime::surface() const {
    return {{"preference",m_hdrPreference},{"requested",m_surfaceRequested},
            {"obtained",m_surfaceObtained.isEmpty() ? tr("Not created yet") : m_surfaceObtained},
            {"hdr",m_surfaceObtained=="scRGB"},{"reason",m_surfaceReason}};
}
void GraphicsRuntime::selectQuickBackend() {
    if(m_preference=="cpu")qputenv("OMA_GPU_UI","software");
    // The display conversion still emits SDR bytes. A QSurfaceFormat colour
    // space is not Qt's HDR swapchain request, and reporting it as scRGB
    // concealed that no extended-range output was actually implemented.
    m_hdrPreference=QSettings().value("graphics/hdr","sdr").toString();
    const QString override=qEnvironmentVariable("OMA_GPU_HDR");
    if(override=="on" || override=="off")m_hdrPreference=override=="on" ? "auto" : "sdr";
    m_surfaceRequested="sRGB";
    m_surfaceReason=m_hdrPreference=="auto"
        ? tr("HDR output is not available yet; using the SDR display conversion.")
        : tr("Standard dynamic range: the display conversion is SDR.");
    m_interface=oma::gpu::selectQuickBackend(*qobject_cast<QGuiApplication *>(QCoreApplication::instance()));
}
void GraphicsRuntime::attach(QQuickWindow *window) {
    auto previous=std::make_shared<QString>();
    connect(window,&QQuickWindow::beforeRendering,this,[this,window,previous] {
        const auto api=window->rendererInterface()->graphicsApi();
        const QString name=api==QSGRendererInterface::Vulkan ? "Vulkan" : api==QSGRendererInterface::Software ? "Software" : api==QSGRendererInterface::OpenGL ? "OpenGL" : "Qt hardware renderer";
        // QSurfaceFormat may echo a request even when Qt creates an SDR
        // swapchain. Ask the renderer after creation, on its owning thread.
        const QString obtained=oma::gpu::canvasSurfaceFormat(window);
        if(*previous==name+obtained)return;
        *previous=name+obtained;
        QMetaObject::invokeMethod(this,[this,name,obtained]{
            m_interface=name;m_surfaceObtained=obtained;
            if(m_surfaceRequested=="scRGB" && obtained!="scRGB")
                m_surfaceReason=tr("The platform did not provide an extended-range surface; using SDR.");
            emit statusChanged();
        },Qt::QueuedConnection);
    },Qt::DirectConnection);
}
bool GraphicsRuntime::transform(const void *processor,const float *rgba,int w,int h,float *out,OmaGpuStats *stats,int mode) {
    if((mode==0 && m_preference=="cpu") || !load())return false;
    auto &s=*m_state;
    if(s.api->transform(s.context,processor,rgba,w,h,size_t(w)*16,mode,out,stats)) {
        status(tr("CPU processing · %1").arg(QString::fromUtf8(stats->reason)));return false;
    }
    stats->usedVulkan ? ++s.gpuTiles : ++s.cpuTiles;
    s.uploaded+=stats->uploaded;s.downloaded+=stats->downloaded;s.allocations+=stats->allocations;
    if(stats->usedVulkan)status(tr("Vulkan colour processing"));
    else if(stats->reason[0])status(tr("CPU processing · %1").arg(QString::fromUtf8(stats->reason)));
    else status(tr("Automatic · CPU processing for this preview"));
    return true;
}
bool GraphicsRuntime::transformPacked(const void *processor,const float *rgba,int w,int h,uint8_t *out,OmaGpuStats *stats,int mode) {
    if((mode==0 && m_preference=="cpu") || !load())return false;
    auto &s=*m_state;
    if(s.api->transformPacked(s.context,processor,rgba,w,h,size_t(w)*16,mode,out,stats)) {
        status(tr("CPU processing · %1").arg(QString::fromUtf8(stats->reason)));return false;
    }
    stats->usedVulkan ? ++s.gpuTiles : ++s.cpuTiles;
    s.uploaded+=stats->uploaded;s.downloaded+=stats->downloaded;s.allocations+=stats->allocations;
    if(stats->usedVulkan)status(tr("Vulkan colour processing"));
    else if(stats->reason[0])status(tr("CPU processing · %1").arg(QString::fromUtf8(stats->reason)));
    else status(tr("Automatic · CPU processing for this preview"));
    return true;
}
static bool g_blurEnabled=!qEnvironmentVariableIsSet("OMA_GPU_BLUR") || qEnvironmentVariable("OMA_GPU_BLUR")!="0";
bool GraphicsRuntime::blurEnabled() {return g_blurEnabled;}
void GraphicsRuntime::setBlurEnabled(bool on) {g_blurEnabled=on;}
int GraphicsRuntime::blurDecision(int w,int h) {
    if(!g_blurEnabled || m_preference=="cpu" || !load())return 1;
    return m_state->blurQualification(m_state->context,w,h);
}
int GraphicsRuntime::planBlur(int w,int h,int *tileWidth,int *tileHeight) {
    *tileWidth=*tileHeight=0;
    if(!g_blurEnabled || m_preference=="cpu" || !load()) {++m_blurStats.unavailable;return 1;}
    auto &s=*m_state;
    if(!s.blurTextureLimit) {
        OmaGpuInfo caps{};
        s.blurTextureLimit=!s.api->info(s.context,&caps) && caps.available ? caps.maxTextureSize : -1;
    }
    // The engine reserves eight images' worth of device memory. Keep host
    // input at most 64 MiB too, the calibration worker's existing limit.
    // Smaller than 256 brings excessive overlap and round trips; use CPU.
    int edge=2048;
    while(edge>=256 && (edge>s.blurTextureLimit ||
          quint64(qMin(w,edge))*qMin(h,edge)*16>s.memoryBudget/8))edge/=2;
    if(edge<256) {++m_blurStats.unavailable;return 1;}
    // Aim for roughly 1024 pixels of output per axis, then share the overlap
    // evenly. Fixed 1024-square jobs can nearly double their count when the
    // halo no longer fits at the last edge; 2048-square jobs lose locality.
    // Plan for the largest supported kernel so dragging the radius keeps one
    // calibration size (three times ceil(32) on each side).
    const auto extent=[edge](int length) {
        const int halo=192;
        const int count=qMax((length+1023)/1024,qMax(1,(length-halo+edge-halo-1)/(edge-halo)));
        return int((qint64(length)+qint64(halo)*(count-1)+count-1)/count);
    };
    *tileWidth=extent(w);*tileHeight=extent(h);
    const int verdict=s.blurQualification(s.context,*tileWidth,*tileHeight);
    if(verdict==1 || verdict==3) {
        if(verdict==3)++m_blurStats.warming;else ++m_blurStats.cpuPreferred;
        return 1;
    }
    // Untried tiles stage one input for the background parity check. Once
    // admitted, the engine compares complete jobs including all halo tiles.
    return verdict == 2 ? OMA_GPU_BLUR_COMPARE : 0;
}
int GraphicsRuntime::blur(float *rgba,int w,int h,double sigmaX,double sigmaY,int right,int bottom) {
    ++m_blurStats.requests;
    if(!g_blurEnabled || m_preference=="cpu" || !load()) {++m_blurStats.unavailable;return 1;}
    auto &s=*m_state;
    const int verdict=s.blurQualification(s.context,w,h);
    if(verdict==0) {s.api->blurWarmup(s.context,rgba,w,h,size_t(w)*16);++m_blurStats.queued;return 1;}
    if(verdict!=2) {
        if(verdict==3)++m_blurStats.warming;else ++m_blurStats.cpuPreferred;
        return 1;
    }
    OmaGpuStats stats;
    QElapsedTimer t;t.start();
    if(s.api->blur(s.context,rgba,w,h,size_t(w)*16,sigmaX,sigmaY,right,bottom,&stats) || !stats.usedVulkan) {++s.blurRefused;++m_blurStats.refused;return 1;}
    const quint64 micros=t.nsecsElapsed()/1000;
    ++s.blurTiles;s.blurMicros+=micros;
    ++m_blurStats.gpuTiles;m_blurStats.gpuMicros+=micros;
    s.uploaded+=stats.uploaded;s.downloaded+=stats.downloaded;s.allocations+=stats.allocations;
    return 0;
}
int GraphicsRuntime::decision(const void *processor,int w,int h) {
    if(m_preference=="cpu" || !load())return 1;
    return m_state->api->decision(m_state->context,processor,w,h);
}
void GraphicsRuntime::warmup(const void *processor,const float *rgba,int w,int h) {
    if(m_preference!="cpu" && load())m_state->api->warmup(m_state->context,processor,rgba,w,h,size_t(w)*16);
}
void GraphicsRuntime::setPreviewProcessor(const QString &id) {
    if(m_state->currentProcessor==id)return;
    m_state->cancelPending();m_state->currentProcessor=id;
    if(m_preference!="cpu")status(tr("Automatic processing"));
}
int GraphicsRuntime::previewDecision(const void *processor,const QString &id,int w,int h) {
    if(m_preference=="cpu" || !load())return 1;
    auto &s=*m_state;const QString &key=id; // One verdict per processor, any tile size.
    QVariantMap report;
    {
        // Taken fresh on every tile so a calibration that finishes part way
        // through a long render is honoured by the tiles that follow it.
        std::lock_guard lock(s.mutex);
        if(s.unavailable)return 1;
        const auto found=s.previews.find(key);
        if(found==s.previews.end()) {++g_tally.unmeasured;return 0;}
        report=found->second.report;
    }
    if(!report.value("ready").toBool()) {++g_tally.calibrating;status(tr("CPU processing · Calibrating this preview"));return 1;}
    if(!report.value("preferred").toBool()) {++g_tally.refused;status(tr("CPU processing · %1").arg(report.value("reason").toString()));return 1;}
    // The shared library admits each tile size separately. Untried means it
    // wants this size measured, which warmPreview() supplies on the next pass.
    const int shared=s.api->decision(s.context,processor,w,h);
    ++(shared==0 ? g_tally.sharedUntried : shared==2 ? g_tally.sharedVulkan : g_tally.sharedCpu);
    return shared;
}
QVariantMap GraphicsRuntime::previewCalibration(const QString &id,int,int) const {
    std::lock_guard lock(m_state->mutex);
    const auto found=m_state->previews.find(id);
    return found==m_state->previews.end() ? QVariantMap{} : found->second.report;
}
void GraphicsRuntime::warmPreview(const OmaPreview::Request &request) {
    auto &s=*m_state;const auto &v=request.image;
    if(m_preference=="cpu" || !request.processor || !request.cpu || !v.rgba || v.width<1 || v.height<1 ||
       v.width>1024 || v.height>1024 || v.stride<v.width*4 || !load() || s.unavailable)return;
    // The display pads an edge tile up to the standard tile before it reaches
    // the GPU, so what has to be admitted is the padded size, not this one.
    const int fw=request.admitWidth>0 ? request.admitWidth : v.width;
    const int fh=request.admitHeight>0 ? request.admitHeight : v.height;
    if(fw<v.width || fh<v.height || fw>1024 || fh>1024)return;
    const QString id=QString::fromUtf8(request.processor->getCacheID()),key=id;
    if(id!=s.currentProcessor)return;
    int known=0; // 0 unmeasured, 1 measured and refused, 2 measured and preferred
    {
        std::lock_guard lock(s.mutex);
        const auto found=s.previews.find(key);
        if(found!=s.previews.end())known=found->second.report.value("preferred").toBool() ? 2 : 1;
    }
    // Parity and the CPU/GPU ratio belong to the processor, so one calibration
    // serves every tile size. What stays size specific is the shared library's
    // own admission: hand it this tile and let its worker measure, rather than
    // spending another four seconds re-proving a processor already proven here.
    if(known) {
        if(known!=2)return;
        if(fw==v.width && fh==v.height) {
            s.api->warmup(s.context,&request.processor,v.rgba,v.width,v.height,size_t(v.stride)*4);
            return;
        }
        std::vector<float> padded(size_t(fw)*fh*4,0.f);
        for(int y=0;y<v.height;++y)std::memcpy(padded.data()+size_t(y)*fw*4,v.row(y),size_t(v.width)*16);
        s.api->warmup(s.context,&request.processor,padded.data(),fw,fh,size_t(fw)*16);
        return;
    }
    try {
        std::lock_guard lock(s.mutex);
        if(s.pending)return; // One active snapshot plus one pending, each at most 16 MiB.
        // Subsample for parity rather than crop. A display conversion is
        // pointwise, so every fourth pixel proves it over the tile's whole
        // colour range while the worker converts a quarter of them — and this
        // runs beside a first render that stays on the CPU until it finishes.
        // The full tile is carried too, for the size-sensitive timing above.
        const int step=std::max(1,(std::max(v.width,v.height)+511)/512);
        const int sw=(v.width+step-1)/step,sh=(v.height+step-1)/step;
        State::Job job{key,id,++s.nextTicket,sw,sh,fw,fh,{},{},request.processor,request.cpu,std::make_shared<std::atomic_bool>(false)};
        job.full.assign(size_t(fw)*fh*4,0.f);
        for(int y=0;y<v.height;++y)std::memcpy(job.full.data()+size_t(y)*fw*4,v.row(y),size_t(v.width)*16);
        job.pixels.resize(size_t(sw)*sh*4);
        for(int y=0;y<sh;++y) {
            const float *row=v.row(y*step);
            float *out=job.pixels.data()+size_t(y)*sw*4;
            for(int x=0;x<sw;++x)std::memcpy(out+size_t(x)*4,row+size_t(x)*step*4,16);
        }
        if(s.previews.size()>=128) {
            auto oldest=s.previews.end();
            for(auto it=s.previews.begin();it!=s.previews.end();++it)
                if(it->second.report.value("ready").toBool() && (oldest==s.previews.end() || it->second.ticket<oldest->second.ticket))oldest=it;
            if(oldest!=s.previews.end())s.previews.erase(oldest);
        }
        s.previews[key]={job.ticket,{{"ready",false},{"preferred",false}}};
        if(qEnvironmentVariableIsSet("OMA_GPU_TRACE"))
            qInfo("gpu: %lld queued calibration of %dx%d",
                  QDateTime::currentMSecsSinceEpoch()%100000,job.fullWidth,job.fullHeight);
        s.pending=std::move(job);
        if(!s.worker.joinable())s.worker=std::thread([this,state=&s] {
            auto &s=*state;
            for(;;) {
                std::optional<State::Job> job;
                {
                    std::unique_lock lock(s.mutex);s.ready.wait(lock,[&]{return s.stop || s.pending.has_value();});
                    if(s.stop)return;
                    job=std::move(s.pending);s.pending.reset();s.activeCancel=job->cancel;
                }
                QElapsedTimer calibrationTime;calibrationTime.start();
                const auto report=s.calibrate(*job);
                if(qEnvironmentVariableIsSet("OMA_GPU_TRACE"))
                    qInfo("gpu: %lld calibrated %s in %lld ms, preferred=%d",QDateTime::currentMSecsSinceEpoch()%100000,
                          qPrintable(job->key),calibrationTime.elapsed(),int(report.value("preferred").toBool()));
                bool applied=false;
                {
                    std::lock_guard lock(s.mutex);
                    s.activeCancel.reset();
                    // Publish here rather than on the GUI thread: a render in
                    // progress asks previewDecision() per tile and would never
                    // reach the event loop to collect a queued verdict.
                    const auto found=s.previews.find(job->key);
                    // A cancelled old view must not overwrite a newer job, even
                    // when switching away and back to the same processor.
                    if(!job->cancel->load() && found!=s.previews.end() && found->second.ticket==job->ticket) {
                        found->second.report=report;s.lastPreview=report;
                        if(report.value("unavailable").toBool())s.unavailable=true;
                        applied=true;
                    }
                }
                if(!applied)continue;
                QMetaObject::invokeMethod(this,[this,id=job->processorId,report] {
                    auto &state=*m_state;
                    emit statusChanged();
                    if(m_preference!="cpu" && id==state.currentProcessor) {
                        if(report.value("preferred").toBool())emit previewReady(id);
                        else status(tr("CPU processing · %1").arg(report.value("reason").toString()));
                    }
                },Qt::QueuedConnection);
            }
        });
        s.ready.notify_one();
    } catch(...) {
        s.previews.erase(key); // Allocation or thread creation refusal keeps the fast CPU path.
        std::lock_guard lock(s.mutex);s.pending.reset();
    }
}
QVariantMap GraphicsRuntime::information() {
    OmaProjectionStats projection{};oma_projection_stats(&projection);
    QVariantMap out{{"interface",m_interface},{"preference",m_preference},{"status",m_status},
        {"sharedDevice",m_state->sharedInstance!=nullptr},{"sharedDeviceReason",m_state->sharedReason},
        {"compositeHoldTimeouts",m_state->holdTimeouts},
        {"engineVersion","0.1.0"},{"gpuTiles",m_state->gpuTiles},{"cpuTiles",m_state->cpuTiles},
        {"uploadedBytes",m_state->uploaded},{"downloadedBytes",m_state->downloaded},{"imageAllocations",m_state->allocations},
        {"blurTiles",m_state->blurTiles},{"blurRefused",m_state->blurRefused},{"blurMicros",m_state->blurMicros}};
    out.insert("projection",QVariantMap{{"gpuBlocks",qulonglong(projection.gpu_blocks)},
        {"cpuBlocks",qulonglong(projection.cpu_blocks)},{"uploadedBytes",qulonglong(projection.uploaded)},
        {"downloadedBytes",qulonglong(projection.downloaded)},{"cpuMs",projection.cpu_ms},
        {"gpuMs",projection.gpu_ms},{"maxError",projection.max_error},{"admitted",bool(projection.admitted)}});
    {
        std::lock_guard lock(m_state->mutex);
        out.insert("previewJobs",int(bool(m_state->activeCancel))+int(m_state->pending.has_value()));
        out.insert("previewCacheEntries",int(m_state->previews.size()));
        out.insert("previewBenchmark",m_state->lastPreview);
    }
    if(m_preference=="cpu") {
        out.insert("vulkan",false);out.insert("reason",tr("CPU explicitly selected"));return out;
    }
    if(load()) {
        OmaGpuInfo caps;if(!m_state->api->info(m_state->context,&caps)) {
            out.insert("vulkan",bool(caps.available));out.insert("device",QString::fromUtf8(caps.device));out.insert("reason",QString::fromUtf8(caps.reason));
            out.insert("maxTextureSize",caps.maxTextureSize);
        }
        OmaGpuStats b;if(!m_state->api->lastBenchmark(m_state->context,&b) && b.reason[0]) {
            out.insert("benchmarkPassed",bool(b.passed));out.insert("benchmarkPreferred",bool(b.preferred));
            out.insert("benchmarkCpuMs",b.cpuMs);out.insert("benchmarkGpuMs",b.gpuMs);out.insert("benchmarkReason",QString::fromUtf8(b.reason));
        }
    }
    out.insert("displays",displays());
    out.insert("surface",surface());
    out.insert("status",m_status);return out;
}
