#include "canvasview.h"
#include "../core/openwork.h"
#include <QKeySequence>
#include <QScopeGuard>
#include <QTimer>
#include "shapelibrary.h"
#include "colourpipeline.h"
#include "graphicsruntime.h"
#include <oma/gpu/presentation.h>
#include <QTransform>
#include "../core/api/bridge.h"
#include "../core/api/omaprojection.h"
#include "../core/api/toolstack.h"
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QTabletEvent>
#include <QQuickWindow>
#include <QCoreApplication>
#include <QScopedValueRollback>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QCursor>
#include <QPixmapCache>
#include <QLineF>
#include <QFontMetricsF>
#include <cmath>
#include <cstring>
#include <vector>
#include <QtMath>
#include <QElapsedTimer>
#include <cstdlib>

class CanvasOverlay : public QQuickPaintedItem {
    CanvasView *m_canvas;
public:
    explicit CanvasOverlay(CanvasView *canvas):QQuickPaintedItem(canvas),m_canvas(canvas) {
        setAcceptedMouseButtons(Qt::NoButton);setZ(2);
    }
    void paint(QPainter *p) override {m_canvas->paintOverlays(p);}
};


void CanvasView::release()
{
    endMovePreview();
    m_gpuFrame.reset();m_image={};m_imageSize={};m_pendingDirty={};
    delete m_gpuCanvas;m_gpuCanvas=nullptr;
    delete m_canvasOverlay;m_canvasOverlay=nullptr;
    QQuickPaintedItem::update();
}

bool CanvasView::prepareGpuCanvas(bool reload)
{
    auto *colour=ColourPipeline::instance();auto *graphics=GraphicsRuntime::instance();
    // Use the processor’s timing report to choose a canvas path. Keep small documents and
    // inexpensive transforms on the painted path.
    const QString override=qEnvironmentVariable("OMA_GPU_CANVAS");
    const QVariantMap report=colour ? colour->previewCalibration(1024,1024) : QVariantMap{};
    const bool measured=report.value("ready").toBool() && report.value("preferred").toBool() &&
        report.value("cpuMs").toDouble()>report.value("gpuMs").toDouble()*1.25;
    // On the shared device the canvas copies the composite on the card: no
    // readback and no CPU colour, cheaper than the painted canvas for any
    // view (OMA_GPU_CANVAS_DEVICE=0: off).
    // Reference windows have their own Qt device. A VkImage from the main
    // window's device is invalid there, even if both devices use one card.
    const bool deviceWanted=graphics && graphics->sharedDeviceReady(window()) && qEnvironmentVariable("OMA_GPU_CANVAS_DEVICE")!="0";
    const bool admitted=override=="1" || (override.isEmpty() && (deviceWanted || (measured &&
        qint64(m_imageSize.width())*m_imageSize.height()>=1000000)));
    const bool allowed=window() && window()->rendererInterface()->graphicsApi()==QSGRendererInterface::Vulkan &&
        colour && colour->canvasProcessor() && graphics && graphics->preference()!="cpu" &&
        admitted && !m_gpuFailed &&
        quint64(m_imageSize.width())*m_imageSize.height()*20 + quint64(qCeil(width()))*qCeil(height())*12
            < oma::gpu::CanvasItem::memoryBudget()*15/16;
    if(!allowed) {
        if(graphics)graphics->retireComposite();
        oma_projection_set_mirroring(0);
        m_gpuFrame.reset();delete m_gpuCanvas;m_gpuCanvas=nullptr;
        delete m_canvasOverlay;m_canvasOverlay=nullptr;return false;
    }
    try {
        // Device tiles: the composite on the card, held for this frame.
        std::shared_ptr<oma::gpu::CanvasDeviceSource> device;
        if(deviceWanted) {
            oma_projection_set_mirroring(1);
            const quint64 doc=oma_doc_device_document();
            if(doc && oma_doc_device_sync())device=graphics->holdComposite(doc);
        } else oma_projection_set_mirroring(0);
        const bool wasDevice=m_gpuFrame && !m_gpuFrame->tiles.empty() && m_gpuFrame->tiles.front().device;
        if(bool(device)!=wasDevice)reload=true;   // the other kind of tile starts over
        auto frame=reload || !m_gpuFrame ? std::make_shared<oma::gpu::CanvasFrame>() : std::make_shared<oma::gpu::CanvasFrame>(*m_gpuFrame);
        frame->device=device;
        if(frame->size!=m_imageSize || frame->tiles.empty()) {
            frame->size=m_imageSize;frame->generation=++m_gpuGeneration;frame->tiles.clear();
            constexpr int tileSize=512;
            for(int y=0;y<m_imageSize.height();y+=tileSize)for(int x=0;x<m_imageSize.width();x+=tileSize) {
                oma::gpu::CanvasTile tile;
                tile.rect=QRect(x,y,qMin(tileSize,m_imageSize.width()-x),qMin(tileSize,m_imageSize.height()-y));
                tile.sourceRect=tile.rect.adjusted(-1,-1,1,1).intersected(QRect(QPoint(),m_imageSize));
                if(device)tile.device=true;
                else {tile.rgba=colour->readLinearRegion(tile.sourceRect);if(tile.rgba.isNull())throw std::bad_alloc();}
                tile.revision=++m_gpuRevision;frame->tiles.push_back(std::move(tile));
                if (!device && frame->tiles.size() % 8 == 0) oma::core::OpenWork::displayStep();
            }
        } else for(auto &tile:frame->tiles)if(m_pendingDirty.intersects(tile.sourceRect)) {
            const QRect changed=m_pendingDirty.boundingRect().intersected(tile.sourceRect);
            if(device) {   // no read: the renderer copies these pixels on the card
                tile.updated=changed.translated(-tile.sourceRect.topLeft());
                tile.previousRevision=tile.revision;tile.revision=++m_gpuRevision;
                continue;
            }
            const QImage patch=colour->readLinearRegion(changed);
            if(patch.isNull())throw std::bad_alloc();
            tile.updated=changed.translated(-tile.sourceRect.topLeft());
            tile.previousRevision=tile.revision;tile.revision=++m_gpuRevision;
            // Detach the CPU mirror before publishing the new snapshot.
            if(!tile.rgba.bits())throw std::bad_alloc();
            for(int y=0;y<patch.height();++y)
                std::memcpy(tile.rgba.scanLine(y+tile.updated.y())+tile.updated.x()*16,patch.constScanLine(y),size_t(patch.width())*16);
        }
        m_gpuFrame=std::move(frame);m_image={};
        if(!m_gpuCanvas) {
            m_gpuCanvas=new oma::gpu::CanvasItem(this);m_gpuCanvas->setZ(1);
            m_canvasOverlay=new CanvasOverlay(this);
            m_gpuCanvas->failed=[this](const QString &reason) {
                m_gpuFailed=true;m_gpuFailure=reason;
                qWarning("canvas: %s",qPrintable(reason));
                // The callback is already queued onto the document thread.
                // Refreshing here cannot re-enter a projection update signal.
                reloadImage();
            };
        }
        return true;
    } catch(const std::bad_alloc &) {
        m_gpuFailed=true;m_gpuFailure=QStringLiteral("Canvas allocation declined; using CPU display");
        m_gpuFrame.reset();delete m_gpuCanvas;m_gpuCanvas=nullptr;
        delete m_canvasOverlay;m_canvasOverlay=nullptr;return false;
    }
}

void CanvasView::syncGpuCanvas()
{
    if(!m_gpuCanvas || !m_gpuFrame)return;
    const auto *handle=ColourPipeline::instance()->canvasProcessor();if(!handle)return;
    const auto processor=*static_cast<const OCIO_NAMESPACE::ConstProcessorRcPtr *>(handle);
    QTransform transform=m_xf;transform.translate(m_pan.x(),m_pan.y());transform.scale(m_zoom,m_zoom);
    // Match QQuickPaintedItem's two rounding steps: logical size first,
    // then the DPR-scaled texture. Its painter uses their exact ratio.
    const qreal dpr=window() ? window()->effectiveDevicePixelRatio() : 1;
    const QSize logical(qRound(width()),qRound(height()));
    const QSize physical=logical*dpr;
    m_gpuCanvas->setSize(logical);
    m_gpuCanvas->setFixedColorBufferWidth(physical.width());
    m_gpuCanvas->setFixedColorBufferHeight(physical.height());
    m_canvasOverlay->setSize(size());
    // The proof table is copied once per change, not per frame.
    const float *nodes=nullptr;int edge=0;float alarm[3]={};bool warn=false;quint64 revision=0;
    if(auto *colour=ColourPipeline::instance();colour && colour->canvasProof(&nodes,&edge,alarm,&warn,&revision)) {
        if(!m_gpuProof || m_gpuProof->revision!=revision) {
            auto proof=std::make_shared<oma::gpu::CanvasProof>();
            proof->edge=edge;proof->nodes.assign(nodes,nodes+size_t(edge)*edge*edge*4);
            std::copy(alarm,alarm+3,proof->alarm);proof->warn=warn;proof->revision=revision;
            m_gpuProof=std::move(proof);
        }
    } else m_gpuProof.reset();
    m_gpuCanvas->submit(m_gpuFrame,processor,transform,m_zoom<2.0 || !m_xf.isIdentity(),m_gpuProof);
}

void CanvasView::update(const QRect &rect)
{
    syncGpuCanvas();
    // Qt accumulates partial updates in a rectangle. Give a full repaint
    // explicit bounds so later document damage cannot narrow it before paint.
    const QRect dirty = rect.isNull() ? boundingRect().toAlignedRect() : rect;
    if (m_canvasOverlay) m_canvasOverlay->update(dirty);
    QQuickPaintedItem::update(dirty);
}

const QImage &CanvasView::image() const
{
    if(m_image.isNull() && m_gpuFrame) {
        if(m_gpuFrame->device) {
            // Device tiles deliberately have no CPU QImage. Materialisation
            // is a document-thread diagnostic, separate from presentation.
            m_image=ColourPipeline::instance()->readRegion(0,0,m_imageSize.width(),m_imageSize.height());
            return m_image;
        }
        m_image=QImage(m_imageSize,QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&m_image);painter.setCompositionMode(QPainter::CompositionMode_Source);
        for(const auto &tile:m_gpuFrame->tiles) {
            // Diagnostic materialisation only; the display never takes this
            // path and the navigator asks for a small thumbnail instead.
            auto raw=tile.rgba;
            const QImage converted=ColourPipeline::instance()->render(reinterpret_cast<float *>(raw.bits()),raw.width(),raw.height(),-1);
            painter.drawImage(tile.rect.topLeft(),converted,QRect(tile.rect.topLeft()-tile.sourceRect.topLeft(),tile.rect.size()));
        }
    }
    return m_image;
}

QImage CanvasView::thumbnail(const QSize &size) const
{
    if(size.isEmpty())return {};
#ifdef OMAIMAGE_OWN_ENGINE
    if (!m_transformPreview.image.isNull()) {
        QImage shown = m_transformPreview.floating ? thumbnailBase(size) : QImage(size, QImage::Format_ARGB32_Premultiplied);
        if (shown.isNull()) return {};
        if (!m_transformPreview.floating) shown.fill(Qt::transparent);
        QPainter p(&shown);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.scale(double(size.width()) / m_imageSize.width(), double(size.height()) / m_imageSize.height());
        p.setTransform(m_transformPreview.map, true);
        p.drawImage(0, 0, m_transformPreview.image);
        return shown;
    }
#endif
    return thumbnailBase(size);
}

QImage CanvasView::thumbnailBase(const QSize &size) const
{
    if(!m_gpuFrame)return m_image.scaled(size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    // This runs during Navigator polish on the document thread. A device
    // frame owns Vulkan pixels, not tile.rgba; read a bounded projection
    // preview without allocating a full-resolution CPU canvas.
    if(m_gpuFrame->device)
        return ColourPipeline::instance()->documentThumbnail(size.width(),size.height()).scaled(
            size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    QImage linear(size,QImage::Format_RGBA32FPx4);
    if(linear.isNull())return {};
    // The source mirror is already current. Sampling it avoids another full
    // projection read or downloading the displayed canvas for the navigator.
    const int columns=(m_imageSize.width()+511)/512;
    for(int y=0;y<size.height();++y)for(int x=0;x<size.width();++x) {
        const int sx=qMin(m_imageSize.width()-1,int((x+.5)*m_imageSize.width()/size.width()));
        const int sy=qMin(m_imageSize.height()-1,int((y+.5)*m_imageSize.height()/size.height()));
        const auto &tile=m_gpuFrame->tiles[size_t(sy/512)*columns+sx/512];
        if(tile.rgba.isNull() || !tile.sourceRect.contains(sx,sy))return {};
        std::memcpy(linear.scanLine(y)+x*16,tile.rgba.constScanLine(sy-tile.sourceRect.y())+(sx-tile.sourceRect.x())*16,16);
    }
    return ColourPipeline::instance()->render(reinterpret_cast<float *>(linear.bits()),size.width(),size.height(),-1);
}


static QList<CanvasView *> &liveCanvases()
{
    static QList<CanvasView *> views;
    return views;
}

bool CanvasView::gestureActive() const
{
    return m_painting || m_movePreview.active || m_picking || m_gradDragging || m_penDragging ||
           m_penEditing || m_shapeDragging || m_textPressed || m_textDragging || m_pickDragging ||
           m_guideDragging || m_rotating || m_measuring;
}

bool CanvasView::anyGestureActive()
{
    for (const CanvasView *v : liveCanvases()) if (v->gestureActive()) return true;
    return false;
}

CanvasView::~CanvasView()
{
#ifdef OMAIMAGE_OWN_ENGINE
    oma_core_transform_preview_handler(nullptr, this);
#endif
    liveCanvases().removeAll(this);
}

CanvasView::CanvasView(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    liveCanvases().append(this);
    connect(this, &CanvasView::cursorGlyphChanged, this, &CanvasView::applyCursor);
    connect(this, &QQuickItem::activeFocusChanged, this, [this] {
        if (!hasActiveFocus()) resetTemporaryInput();
    });
    connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow *w) {
        if (w) w->installEventFilter(this);
    });
    if (auto *colour = ColourPipeline::instance())
        connect(colour, &ColourPipeline::changed, this, [this] {
#ifdef OMAIMAGE_OWN_ENGINE
            if (!m_reference && !m_transformPreview.image.isNull()) {
                m_transformPreview.image = {};
                oma_core_transform_preview_refresh();
            }
#endif
            if(m_gpuFrame && prepareGpuCanvas(false)) {update();emit contentChanged();}
            else reloadImage();
        });
    setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton);
    setClip(true);
    setOpaquePainting(true);
    setAcceptHoverEvents(true);
}

void CanvasView::componentComplete()
{
    QQuickPaintedItem::componentComplete();
    applyCursor();
    // the one editing view owns the tool stack's overlay; a reference view
    // must not take it over
    if (oma_ts_enabled() && !m_reference) {
        // item invalidation may fire from inside engine signals; update()
        // only schedules a repaint, which is all the law allows there
        oma_ts_set_overlay_handler(
            [](void *self) { static_cast<CanvasView *>(self)->update(); },
            this);
#ifdef OMAIMAGE_OWN_ENGINE
        oma_core_transform_preview_handler([](const OmaCoreTransformPreview *preview, void *self) {
            auto *owner = static_cast<CanvasView *>(self);
            if (!owner->updateTransformPreview(preview)) return 0;
            // Reference views share the captured pixels, but use their own
            // zoom and pan. They must not show the temporarily empty backdrop.
            for (CanvasView *v : liveCanvases()) {
                if (v->m_reference) v->m_transformPreview = owner->m_transformPreview;
                v->update();
                emit v->contentChanged();
            }
            return 1;
        }, this);
#endif
    }
#ifdef OMAIMAGE_OWN_ENGINE
    if (m_reference)
        for (const CanvasView *v : liveCanvases())
            if (!v->m_reference) m_transformPreview = v->m_transformPreview;
#endif
}

bool CanvasView::eventFilter(QObject *watched, QEvent *event)
{
    if (!m_reference && watched == window()) {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)
            updateModifiers(static_cast<QKeyEvent *>(event));
        // Quick also emits hover events when the scene changes under a
        // stationary pointer. Their old modifiers must not undo a key-up.
        if (event->type() == QEvent::MouseMove)
            setCursorModifiers(static_cast<QMouseEvent *>(event)->modifiers());
        if (event->type() == QEvent::MouseButtonPress) emit numericEntryInterrupted();
        if (event->type() == QEvent::ShortcutOverride) {
            auto *key = static_cast<QKeyEvent *>(event);
            if ((key->key() < Qt::Key_0 || key->key() > Qt::Key_9 ||
                 (key->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier))) &&
                key->key() != Qt::Key_Shift) emit numericEntryInterrupted();
        }
        if (event->type() == QEvent::WindowDeactivate) {
            if (m_pointerDown) mouseUngrabEvent();
            resetTemporaryInput();
        }
        if (event->type() == QEvent::KeyRelease) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (!key->isAutoRepeat() && key->key() == Qt::Key_Space) setPanMode(false);
            if (!key->isAutoRepeat() && m_toolKey && key->key() == m_toolKey) finishToolKey();
        }
    }
    if (!m_reference && watched == window() && (event->type() == QEvent::TabletPress ||
        event->type() == QEvent::TabletMove || event->type() == QEvent::TabletRelease)) {
        auto *pen = static_cast<QTabletEvent *>(event);
        const auto type = event->type() == QEvent::TabletPress ? QEvent::MouseButtonPress
                        : event->type() == QEvent::TabletRelease ? QEvent::MouseButtonRelease
                        : QEvent::MouseMove;
        QScopedValueRollback<double> pressure(m_pointerPressure, pen->pressure());
        QScopedValueRollback<bool> eraser(m_pointerEraser, pen->pointingDevice()->pointerType() == QPointingDevice::PointerType::Eraser);
        QScopedValueRollback<double> tiltX(m_pointerTiltX,qBound(-1.,pen->xTilt()/60.,1.));
        QScopedValueRollback<double> tiltY(m_pointerTiltY,qBound(-1.,pen->yTilt()/60.,1.));
        QMouseEvent mouse(type, pen->position(), pen->position(), pen->globalPosition(),
                          pen->button(), pen->buttons(), pen->modifiers(),
                          Qt::MouseEventSynthesizedByApplication, pen->pointingDevice());
        mouse.setTimestamp(pen->timestamp());
        QCoreApplication::sendEvent(watched, &mouse);
        event->accept(); // prevent a second, pressure-less synthesized stroke
        return true;
    }
    return QQuickPaintedItem::eventFilter(watched, event);
}

// Restore neutral axes after dispatch, including early returns/fallbacks.
struct PointerAxesScope {~PointerAxesScope(){oma_pointer_axes_set(0,0,0,0);}};

void CanvasView::pushPointerAxes(const QPointF &point,quint64 timestamp,bool begin)
{
    if(!m_pointerClock.isValid())m_pointerClock.start();
    const qint64 now=timestamp ? qint64(timestamp) : m_pointerClock.elapsed();
    if(begin) {m_pointerDirection=0;m_pointerVelocity=0;}
    else {
        const QPointF delta=point-m_pointerPrevious;const double distance=std::hypot(delta.x(),delta.y());
        if(distance>0) {
            double direction=std::atan2(-delta.y(),delta.x())/(2*M_PI);
            m_pointerDirection=direction-std::floor(direction);
            // Screen pixels/ms, normalized at 3 px/ms like native motion input.
            m_pointerVelocity=qBound(0.,distance*m_zoom/(3.*qMax(qint64(1),now-m_pointerPreviousTime)),1.);
        }
    }
    m_pointerPrevious=point;m_pointerPreviousTime=now;
    const QPointF tilt=m_xfInv.map(QPointF(m_pointerTiltX,m_pointerTiltY))-m_xfInv.map(QPointF());
    oma_pointer_axes_set(m_pointerDirection,m_pointerVelocity,tilt.x(),tilt.y());
}

void CanvasView::reloadImage()
{
#ifdef OMAIMAGE_OWN_ENGINE
    // A tab change ends the previous document's display preview before this
    // canvas adopts the new document. Same-document reloads retain it.
    if (!m_reference && m_viewDocId != oma_docs_id(oma_docs_current())) oma_core_transform_preview_refresh();
#endif
    if (m_viewDocId != oma_docs_id(oma_docs_current())) resetTemporaryInput();
    if (m_selectionDoc != oma_docs_id(oma_docs_current())) cancelSelectionGesture();
    endMovePreview();
    m_pendingDirty = QRegion();
    if (!oma_doc_is_open()) { release(); m_fitPending=false; m_viewDocId = -1; update(); emit imageChanged(); return; }
    const int w = oma_doc_width(), h = oma_doc_height();
    // Each document keeps its own view: a tab switch stores the outgoing
    // one and restores the incoming one (first sight of a document fits).
    // Within a document, fit again only when its size changes.
    const int docId = oma_docs_id(oma_docs_current());
    const bool switched = docId != m_viewDocId;
    if (switched) m_dragRefreshMs = 0;   // a new document has not proved slow yet
    if (switched && m_viewDocId >= 0 && !!hasImage())
        m_viewMemo.insert(m_viewDocId, {m_zoom, m_pan, m_viewRotation, m_viewMirror});
    const bool refit = !switched && (!hasImage() || m_imageSize.width() != w || m_imageSize.height() != h);
    m_imageSize=QSize(w,h);
    if(!prepareGpuCanvas(true))m_image = ColourPipeline::instance()->readRegion(0, 0, w, h);
    if (switched) {
        m_viewDocId = docId;
        const auto memo = m_viewMemo.constFind(docId);
        if (memo != m_viewMemo.constEnd()) {
            m_zoom = memo->zoom; m_pan = memo->pan; m_viewRotation = memo->rotation; m_viewMirror = memo->mirror;
            rebuildTransform(); clampPan(); pushViewport(); emit zoomChanged(); emit viewChanged();
        } else {
            m_viewRotation = 0; m_viewMirror = false; rebuildTransform(); emit viewChanged();
            zoomFit();
        }
    } else {
        refit ? zoomFit() : clampPan();
    }
    update();
    emit imageChanged();
}

void CanvasView::updateRegion(int x, int y, int w, int h)
{
    if (!hasImage() || w <= 0 || h <= 0) return;
    // Clip in 64 bits, before there is a QRect to overflow. A QRect keeps its
    // far edge as x + w - 1, so a width the engine reports near INT_MAX blows
    // up in the constructor and the intersection below is already nonsense —
    // and nothing notices until QRect::width() is asked for it during the
    // polish, where it aborts the application (2026-09-20, the menu walk on
    // two layered PSDs, intermittently).
    const qint64 x1 = qMax<qint64>(x, 0), y1 = qMax<qint64>(y, 0);
    const qint64 x2 = qMin<qint64>(qint64(x) + w, m_imageSize.width());
    const qint64 y2 = qMin<qint64>(qint64(y) + h, m_imageSize.height());
    if (x2 <= x1 || y2 <= y1) return;
    const QRect r(int(x1), int(y1), int(x2 - x1), int(y2 - y1));
    // Never read the projection here: this runs inside the engine's
    // "update" signal (see the header). Queue it for updatePolish().
    m_pendingDirty += r;
    requestPolish();
}

/* A dirty rect, brought inside the image without asking a QRect for a width
 * it cannot express. QRect keeps its far edges, and width() is right - left +
 * 1 under a checked int: a rect that reaches the end of the range aborts the
 * application when anything asks how wide it is. Do the arithmetic in 64 bits
 * and hand back something that fits, saying so the first time. */
QRect CanvasView::withinImage(const QRect &r) const
{
    const qint64 x1 = qMax<qint64>(r.left(), 0), y1 = qMax<qint64>(r.top(), 0);
    const qint64 x2 = qMin<qint64>(qint64(r.right()) + 1, m_imageSize.width());
    const qint64 y2 = qMin<qint64>(qint64(r.bottom()) + 1, m_imageSize.height());
    if (x2 <= x1 || y2 <= y1) return {};
    const QRect fitted(int(x1), int(y1), int(x2 - x1), int(y2 - y1));
    if (fitted.left() != r.left() || fitted.top() != r.top() ||
        fitted.right() != r.right() || fitted.bottom() != r.bottom()) {
        static bool said = false;
        if (!said) {
            said = true;
            qWarning("canvas: a dirty rect %lld,%lld..%lld,%lld does not fit the %dx%d image; using %d,%d %dx%d",
                     qint64(r.left()), qint64(r.top()), qint64(r.right()), qint64(r.bottom()),
                     m_imageSize.width(), m_imageSize.height(),
                     fitted.x(), fitted.y(), fitted.width(), fitted.height());
        }
    }
    return fitted;
}

/* A polish, asked for from wherever it is safe to ask from. */
void CanvasView::requestPolish()
{
    if (!m_polishing) { polish(); return; }
    if (m_polishQueued) return;
    m_polishQueued = true;
    QTimer::singleShot(0, this, [this] { m_polishQueued = false; polish(); });
}

void CanvasView::flushPendingMotion()
{
    m_motionScheduled = false;
    endMovePreview();   // the layers go back into the composite before the tool moves them
    if (!m_pendingMotion.valid) return;
    const PendingMotion m = m_pendingMotion;
    m_pendingMotion.valid = false;
    // The release path has already dropped m_painting when it flushes, and
    // the tool is still active until its release: deliver on the stack flag.
    if (m_viaToolStack) {
        oma_ts_motion_pressure(m.image.x(), m.image.y(), m.pressure, m.time, m.state);
        m_engineMotion = m.image;
    }
}

static int movePreviewPolicy()
{
    const QString v = qEnvironmentVariable("OMA_MOVE_PREVIEW");
    return v == QLatin1String("1") ? 1 : v == QLatin1String("0") ? -1 : v == QLatin1String("2") ? 2 : 0;
}

bool CanvasView::startMovePreview()
{
    int ids[64];
    const int n = oma_ts_move_items(ids, 64);
    if (n <= 0 || !hasImage()) return false;
    // A blend mode, a Fill or a clip only exists against what lies beneath;
    // a sprite would drag it as an opaque picture until release.
    for (int i = 0; i < n; i++) if (!oma_layer_previews_flat(ids[i])) return false;
    auto *colour = ColourPipeline::instance();
    // A layer can be far larger than the canvas. Keep what a drag of half
    // the canvas in any direction can bring into view, within a pixel
    // budget; past it the coalesced live drag is still there.
    const int kw = m_imageSize.width() / 2, kh = m_imageSize.height() / 2;
    const QRect keep = QRect(QPoint(), m_imageSize).adjusted(-kw, -kh, kw, kh);
    qint64 budget = 64LL << 20;
    QVector<MoveSprite> sprites;
    for (int i = 0; i < n; i++) {
        int x, y, w, h;
        if (oma_layer_render_bounds(ids[i], &x, &y, &w, &h)) continue;
        MoveSprite s; s.id = ids[i]; s.box = QRect(x, y, w, h) & keep;
        if (!s.box.isEmpty()) {   // nothing in reach still leaves the composite
            budget -= qint64(s.box.width()) * s.box.height();
            if (budget < 0) return false;
            s.image = QImage(s.box.size(), QImage::Format_ARGB32_Premultiplied);
            if (s.image.isNull()) return false;
            constexpr int rows = 256;   // a 36 MP layer must not need 600 MB of floats at once
            std::vector<float> band(size_t(s.box.width()) * rows * 4);
            for (int y0 = 0; y0 < s.box.height(); y0 += rows) {
                const int bh = qMin(rows, s.box.height() - y0);
                if (oma_layer_render_linear(s.id, s.box.x(), s.box.y() + y0, s.box.width(), bh, band.data())) return false;
                const QImage shown = colour->render(band.data(), s.box.width(), bh);
                if (shown.isNull()) return false;
                for (int r = 0; r < bh; r++)
                    memcpy(s.image.scanLine(y0 + r), shown.constScanLine(r), size_t(s.box.width()) * 4);
            }
        }
        sprites.push_back(std::move(s));
    }
    // Out of the composite they go (a layer already hidden stays as it is
    // and moves unseen), and the composite without them is read now: the
    // backdrop the sprites move over.
    QVector<MoveSprite> held;
    for (auto &s : sprites) if (oma_layer_set_composited(s.id, 0) == 0) held.push_back(std::move(s));
    if (held.isEmpty()) return false;
    m_movePreview.active = true;
    m_movePreview.sprites = std::move(held);
    m_movePreview.from = m_movePreview.to = m_engineMotion;
    m_movePreview.constrain = false;
    // The engine renders a change from its idle; the backdrop is wanted now,
    // before the first sprite frame, or the layer lingers at its old place.
    oma_doc_sync();
    updatePolish();
    return true;
}

void CanvasView::endMovePreview()
{
    if (!m_movePreview.active) return;
    for (const auto &s : m_movePreview.sprites) oma_layer_set_composited(s.id, 1);
    m_movePreview = MovePreview();
    update();
}

QPoint CanvasView::movePreviewDelta() const
{
    QPointF d = m_movePreview.to - m_movePreview.from;
    if (m_movePreview.constrain && !d.isNull()) {   // Shift: the tool's 45-degree constraint
        const double step = M_PI / 4, a = std::round(std::atan2(d.y(), d.x()) / step) * step;
        const QPointF u(std::cos(a), std::sin(a));
        d = u * (d.x() * u.x() + d.y() * u.y());
    }
    return QPoint(qRound(d.x()), qRound(d.y()));
}


void CanvasView::paintMovePreview(QPainter *p)
{
    const QPoint d = movePreviewDelta();
    p->save();
    p->setTransform(m_xf, true);
    p->setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 2.0 || !m_xf.isIdentity());
    p->setClipRect(QRectF(m_pan.x(), m_pan.y(), m_imageSize.width() * m_zoom, m_imageSize.height() * m_zoom));
    for (const auto &s : m_movePreview.sprites) {
        if (s.image.isNull()) continue;
        const QRect b = s.box.translated(d);
        p->drawImage(QRectF(m_pan.x() + b.x() * m_zoom, m_pan.y() + b.y() * m_zoom,
                            b.width() * m_zoom, b.height() * m_zoom), s.image);
    }
    p->restore();
}

#ifdef OMAIMAGE_OWN_ENGINE
bool CanvasView::updateTransformPreview(const OmaCoreTransformPreview *preview)
{
    if (!preview) {
        m_transformPreview = {};
        return true;
    }
    const auto &p = *preview;
    if (p.document != oma_docs_id(oma_docs_current()) || p.width <= 0 || p.height <= 0 ||
        qint64(p.width) * p.height > (64LL << 20)) return false;
    QPolygonF source, target;
    source << QPointF(0, 0) << QPointF(p.width, 0) << QPointF(p.width, p.height) << QPointF(0, p.height);
    for (int i : {0, 1, 3, 2}) target << QPointF(p.quad[i * 2], p.quad[i * 2 + 1]);
    QTransform map;
    if (!QTransform::quadToQuad(source, target, map)) return false;
    if (m_transformPreview.document != p.document || m_transformPreview.layer != p.layer || m_transformPreview.image.isNull()) {
        QImage captured(p.width, p.height, QImage::Format_ARGB32_Premultiplied);
        if (captured.isNull()) return false;
        auto *colour = ColourPipeline::instance();
        if (!colour) return false;
        constexpr int rows = 256;
        std::vector<float> band(size_t(p.width) * qMin(rows, p.height) * 4);
        for (int y = 0; y < p.height; y += rows) {
            const int height = qMin(rows, p.height - y);
            if (oma_core_transform_preview_read(p.x, p.y + y, p.width, height, band.data())) return false;
            const QImage shown = colour->render(band.data(), p.width, height);
            if (shown.isNull()) return false;
            for (int row = 0; row < height; ++row)
                memcpy(captured.scanLine(y + row), shown.constScanLine(row), size_t(p.width) * 4);
        }
        m_transformPreview.document = p.document;
        m_transformPreview.layer = p.layer;
        m_transformPreview.floating = p.floating;
        m_transformPreview.image = std::move(captured);
    }
    m_transformPreview.map = map;
    return true;
}

void CanvasView::paintTransformPreview(QPainter *p)
{
    if (m_transformPreview.image.isNull()) return;
    p->save();
    p->setTransform(m_xf, true);
    p->translate(m_pan);
    p->scale(m_zoom, m_zoom);
    p->setClipRect(QRectF(QPointF(), m_imageSize));
    p->setTransform(m_transformPreview.map, true);
    p->setRenderHint(QPainter::SmoothPixmapTransform, true);
    p->drawImage(0, 0, m_transformPreview.image);
    p->restore();
}
#endif

void CanvasView::updatePolish()
{
    if (!hasImage() || m_pendingDirty.isEmpty()) { m_pendingDirty = QRegion(); return; }
    // Walk a copy. Reading the projection flushes the engine, and the flush
    // can report an update straight back into updateRegion(), whose += would
    // reallocate the region under a range-for still walking it (a
    // use-after-free in the menu walk, 2026-10-12). The copy shares the
    // rects until that += detaches the member.
    const QRegion dirty = m_pendingDirty;
    m_polishing = true;
    const auto polishing = qScopeGuard([this] { m_polishing = false; });
    QElapsedTimer refresh; refresh.start();
    const auto timed = qScopeGuard([this, &refresh] {
        if (m_painting && m_viaToolStack) m_dragRefreshMs = refresh.nsecsElapsed() / 1e6;
    });

    if (m_gpuFrame) {
        if (!prepareGpuCanvas(false))
            m_image = ColourPipeline::instance()->readRegion(0, 0, m_imageSize.width(), m_imageSize.height());
    } else if (dirty.rectCount() == 1 && withinImage(dirty.boundingRect()).size() == m_imageSize) {
        // A complete read already owns the painted canvas's premultiplied image.
        // Keep the last displayed image if the engine cannot provide this frame.
        QImage frame = ColourPipeline::instance()->readRegion(0, 0, m_imageSize.width(), m_imageSize.height());
        if (!frame.isNull()) m_image = std::move(frame);
    } else {
        auto *colour = ColourPipeline::instance();
        for (const QRect &r : dirty) {
            const QRect safe = withinImage(r);
            if (!safe.isEmpty()) colour->readRegionInto(safe, m_image, safe.topLeft());
        }
    }

    // repaint just the affected view rects
    for (const QRect &raw : dirty) {
        const QRect r = withinImage(raw);
        if (r.isEmpty()) continue;
        const QRectF vr = m_xf.mapRect(QRectF(m_pan.x() + r.x() * m_zoom, m_pan.y() + r.y() * m_zoom,
                                              r.width() * m_zoom + 2, r.height() * m_zoom + 2));
        update(vr.toAlignedRect().adjusted(-1, -1, 1, 1));
    }
    // Only what this polish read is done. Dirt reported while it ran, outside
    // that, waits for the polish requestPolish() has already queued.
    m_pendingDirty -= dirty;
    emit contentChanged();
}

void CanvasView::paint(QPainter *p)
{
    p->fillRect(boundingRect(), m_pasteboard);
    if (!hasImage()) return;

    QRectF target(m_pan.x(), m_pan.y(),
                  m_imageSize.width() * m_zoom, m_imageSize.height() * m_zoom);
    const bool xformed = !m_xf.isIdentity();
    if (xformed) { p->save(); p->setTransform(m_xf, true); }

    // checkerboard under alpha: size and tone from Preferences
    const int key = m_checkerSize * 3 + m_checkerTone;
    if (m_checker.isNull() || m_checkerKey != key) {
        static const int   sizes[3] = { 8, 16, 32 };
        static const char *dark[3]  = { "#c8c8cc", "#303034", "#101014" };
        static const char *light[3] = { "#ffffff", "#3c3c40", "#202024" };
        const int cs = sizes[m_checkerSize], half = cs / 2;
        m_checker = QPixmap(cs, cs);
        m_checker.fill(QColor(dark[m_checkerTone]));
        QPainter cp(&m_checker);
        cp.fillRect(0, 0, half, half, QColor(light[m_checkerTone]));
        cp.fillRect(half, half, half, half, QColor(light[m_checkerTone]));
        m_checkerKey = key;
    }
    p->fillRect(target, QBrush(m_checker));

    p->setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 2.0 || xformed);
    if(!m_gpuFrame)p->drawImage(target, m_image);
    p->setPen(QColor("#000000"));
    p->drawRect(target.adjusted(-1, -1, 0, 0));
    if (xformed) p->restore();

    if(!m_gpuFrame)paintOverlays(p);
}

void CanvasView::paintOverlays(QPainter *p)
{
    if(!hasImage())return;
    const bool xformed=!m_xf.isIdentity();
    // tool-stack overlay: brush outline, line preview, rectangle,
    // marching ants. Items read the shell's
    // transform at draw time, so keep it current — zoom/pan can change
    // without a press or hover in between.
    if (m_movePreview.active) paintMovePreview(p);
#ifdef OMAIMAGE_OWN_ENGINE
    paintTransformPreview(p);
#endif
    if (oma_ts_enabled() && !m_reference && !m_movePreview.active && oma_ts_overlay_count() > 0) {
        pushViewport();
        // the shell's display space is the unrotated view's bounding box
        const QRectF uv = uview();
        const QSize vs(qCeil(uv.width()), qCeil(uv.height()));
        if (m_overlay.size() != vs)
            m_overlay = QImage(vs, QImage::Format_ARGB32_Premultiplied);
        m_overlay.fill(Qt::transparent);
        if (oma_ts_overlay_render(m_overlay.bits(), m_overlay.width(),
                                  m_overlay.height(),
                                  (int) m_overlay.bytesPerLine()) > 0) {
            if (xformed) { p->save(); p->setTransform(m_xf, true); p->drawImage(uv.topLeft(), m_overlay); p->restore(); }
            else p->drawImage(0, 0, m_overlay);
        }
    }

    paintGrid(p);
    paintGuides(p);
    paintPaths(p);
    if (oma_tool_get() == OMA_TOOL_PEN) paintPenOverlay(p);
    if (!m_reference && m_pointerInside && !m_panMode && !m_panning && m_selectionPoints.isEmpty() &&
        (oma_tool_get()==OMA_TOOL_REMOVE || oma_tool_get()==OMA_TOOL_QUICKSELECT)) {
        const QPointF at=imageToView(m_pointerImage);
        const double radius=qBound(1.,oma_brush_get_size(),1000.)*m_zoom/2;
        p->save();p->setBrush(Qt::NoBrush);p->setRenderHint(QPainter::Antialiasing,true);
        p->setPen(QPen(Qt::black,2));p->drawEllipse(at,radius,radius);
        p->setPen(QPen(Qt::white,1));p->drawEllipse(at,radius,radius);p->restore();
    }
    if (!m_selectionPoints.isEmpty()) {
        p->save();
        QPen pen(QColor(60,190,255,200),m_selectionTool!=OMA_TOOL_OBJECTSELECT ? m_selectionDiameter*m_zoom : 1.5);
        pen.setCapStyle(Qt::RoundCap); pen.setJoinStyle(Qt::RoundJoin);
        p->setRenderHint(QPainter::Antialiasing,true);p->setPen(pen);p->setBrush(Qt::NoBrush);
        if(m_selectionTool==OMA_TOOL_OBJECTSELECT) {
            const QPointF a=m_selectionPoints.first(),b=m_selectionPoints.last();
            QPolygonF box;box<<imageToView(a)<<imageToView(QPointF(b.x(),a.y()))
                             <<imageToView(b)<<imageToView(QPointF(a.x(),b.y()))<<imageToView(a);
            p->drawPolyline(box);
        } else {
            QPolygonF path;for(const auto &point:m_selectionPoints)path<<imageToView(point);
            if(path.size()==1)p->drawPoint(path.first());else p->drawPolyline(path);
        }
        p->restore();
    }
    if (m_shapeDragging || m_textDragging) {   // shape / text-box rubber band
        const QRectF b = shapeBox();
        const QRectF v(m_pan.x() + b.x() * m_zoom, m_pan.y() + b.y() * m_zoom,
                       b.width() * m_zoom, b.height() * m_zoom);
        QPen pen(m_pathColor, 1.0);
        pen.setCosmetic(true);
        p->save();
        p->setTransform(m_xf, true);
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(pen);
        p->setBrush(Qt::NoBrush);
        if (m_textDragging) p->drawRect(v); else p->drawPath(shapeOutline(v));
        p->restore();
    }
    if (m_measHas && oma_tool_get() == OMA_TOOL_MEASURE) paintMeasureOverlay(p);
    paintSamplePoints(p);
    if (m_rotating) paintRotateOverlay(p);
}

// Rotate View drag: a compass at the view centre whose needle points to
// the image's top, and the angle under it (the reference editor’s gesture).
void CanvasView::paintRotateOverlay(QPainter *p)
{
    const double r = 36;
    const double a = qDegreesToRadians(m_viewRotation);
    const QPointF c = m_rotCentre;
    const QPointF north = c + QPointF(std::sin(a), -std::cos(a)) * r;
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    QPen pen(m_pathColor, 1.5);
    p->setPen(pen);
    p->setBrush(QColor(0, 0, 0, 110));
    p->drawEllipse(c, r, r);
    p->setBrush(Qt::NoBrush);
    p->drawLine(c + QPointF(-r, 0), c + QPointF(r, 0));
    p->drawLine(c + QPointF(0, -r), c + QPointF(0, r));
    pen.setColor(QColor("#FF4D4D")); pen.setWidthF(2.5);
    p->setPen(pen);
    p->drawLine(c, north);
    p->setBrush(QColor("#FF4D4D"));
    p->drawEllipse(north, 3.5, 3.5);
    QFont f = p->font(); f.setPixelSize(12); p->setFont(f);
    p->setPen(QColor("#FFFFFF"));
    const QString label = QString::number(m_viewRotation, 'f', 1) + QString::fromUtf8("°");
    p->drawText(QRectF(c.x() - 60, c.y() + r + 6, 120, 18), Qt::AlignHCenter | Qt::AlignTop, label);
    p->restore();
}

// Measure: the ruler line with a dot at each end, the length and angle
// beside the far end. Drawn in view space so the line stays a hairline
// at any zoom and follows the view rotation with the pixels.
void CanvasView::paintMeasureOverlay(QPainter *p)
{
    const QPointF a = imageToView(m_measA), b = imageToView(m_measB);
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    QPen pen(QColor(0, 0, 0, 160), 3.0);
    p->setPen(pen);
    p->drawLine(a, b);
    pen.setColor(m_pathColor); pen.setWidthF(1.5);
    p->setPen(pen);
    p->drawLine(a, b);
    p->setBrush(m_pathColor);
    p->drawEllipse(a, 3.5, 3.5);
    p->drawEllipse(b, 3.5, 3.5);
    QFont f = p->font(); f.setPixelSize(12); p->setFont(f);
    const QString label = QString::number(measureLength(), 'f', 1) + " px  "
                        + QString::number(measureAngle(), 'f', 1) + QString::fromUtf8("°");
    const QFontMetricsF fm(f);
    QRectF box(b.x() + 10, b.y() - 9, fm.horizontalAdvance(label) + 10, 18);
    if (box.right() > width()) box.moveRight(b.x() - 10);
    if (box.bottom() > height()) box.moveBottom(height() - 2);
    if (box.top() < 0) box.moveTop(2);
    p->setPen(Qt::NoPen);
    p->setBrush(QColor(0, 0, 0, 150));
    p->drawRoundedRect(box, 3, 3);
    p->setPen(QColor("#FFFFFF"));
    p->drawText(box, Qt::AlignCenter, label);
    p->restore();
}

double CanvasView::measureAngle() const
{
    if (!m_measHas) return 0;
    const double dx = m_measB.x() - m_measA.x(), dy = m_measB.y() - m_measA.y();
    if (dx == 0 && dy == 0) return 0;
    return qRadiansToDegrees(std::atan2(-dy, dx));   // y-down image space → CCW positive
}

double CanvasView::measureLength() const
{
    if (!m_measHas) return 0;
    return std::hypot(m_measB.x() - m_measA.x(), m_measB.y() - m_measA.y());
}

double CanvasView::straightenAngle() const
{
    if (!m_measHas || measureLength() < 1) return 0;
    // clockwise screen angle of the line, in (-180, 180]
    double t = -measureAngle();
    // the nearest of 0, 90, -90, 180 is where the line should land
    const double target = std::round(t / 90.0) * 90.0;
    double d = target - t;
    while (d > 180) d -= 360;
    while (d <= -180) d += 360;
    return d;
}

void CanvasView::clearMeasure()
{
    if (!m_measHas && !m_measuring) return;
    m_measHas = false; m_measuring = false;
    update();
    emit measureChanged();
}

// Move the dragged endpoint to the pointer; Shift constrains the line to
// 45° steps about the other endpoint.
void CanvasView::measureTo(const QPointF &viewPos, Qt::KeyboardModifiers mods)
{
    QPointF ip = viewToImage(viewPos);
    const QPointF &pivot = m_measEnd == 0 ? m_measB : m_measA;
    if (mods & Qt::ShiftModifier) {
        const double dx = ip.x() - pivot.x(), dy = ip.y() - pivot.y();
        const double len = std::hypot(dx, dy);
        if (len > 0) {
            const double a = std::round(std::atan2(dy, dx) / (M_PI / 4)) * (M_PI / 4);
            ip = pivot + QPointF(std::cos(a), std::sin(a)) * len;
        }
    }
    if (m_measEnd == 0) m_measA = ip; else m_measB = ip;
    update();
    emit measureChanged();
}

double CanvasView::screenAngle(const QPointF &v) const
{
    return qRadiansToDegrees(std::atan2(v.y() - m_rotCentre.y(), v.x() - m_rotCentre.x()));
}

QPointF CanvasView::snapped(const QPointF &ip) const
{
    double tx, ty;
    if (oma_snap_point(ip.x(), ip.y(), 8.0 / m_zoom, &tx, &ty)) return QPointF(tx, ty);
    return ip;
}

QPointF CanvasView::viewToImage(const QPointF &v) const
{
    const QPointF u = m_xfInv.map(v);
    return QPointF((u.x() - m_pan.x()) / m_zoom, (u.y() - m_pan.y()) / m_zoom);
}

QPointF CanvasView::imageToView(const QPointF &i) const
{
    return m_xf.map(QPointF(m_pan.x() + i.x() * m_zoom, m_pan.y() + i.y() * m_zoom));
}

// screen = m_xf(unrotated): rotate about the view centre, mirror across
// its vertical axis. Identity at 0°/no mirror, so the plain path is
// untouched to the pixel.
void CanvasView::rebuildTransform()
{
    QTransform t;
    const QPointF c(width() / 2, height() / 2);
    t.translate(c.x(), c.y());
    t.rotate(m_viewRotation);
    if (m_viewMirror) t.scale(-1, 1);
    t.translate(-c.x(), -c.y());
    m_xf = t;
    m_xfInv = t.inverted();
}

QRectF CanvasView::uview() const
{
    return m_xfInv.mapRect(boundingRect());
}

void CanvasView::setViewRotation(double deg)
{
    deg = std::fmod(deg, 360.0);
    if (deg > 180) deg -= 360; else if (deg <= -180) deg += 360;
    if (qAbs(deg) < 1e-9) deg = 0;
    if (qFuzzyCompare(deg + 1, m_viewRotation + 1)) return;
    m_viewRotation = deg;
    rebuildTransform();
    clampPan(); pushViewport(); update();
}

void CanvasView::setViewMirror(bool on)
{
    if (on == m_viewMirror) return;
    m_viewMirror = on;
    rebuildTransform();
    clampPan(); pushViewport(); update();
}

// Mirror the viewport into the tool-stack shell so its transforms agree
// with viewToImage to the pixel (offset = -pan, upstream's sign). Under a
// rotated view the shell sees the unrotated bounding box of the view.
void CanvasView::pushViewport()
{
    if (!oma_ts_enabled() || m_reference) return;
    const QRectF uv = uview();
    oma_ts_viewport(m_zoom, -(m_pan.x() - uv.x()), -(m_pan.y() - uv.y()),
                    qCeil(uv.width()), qCeil(uv.height()));
}

static unsigned tsState(Qt::KeyboardModifiers mods, bool button1)
{
    unsigned s = 0;
    if (mods & Qt::ShiftModifier)   s |= OMA_TS_SHIFT;
    // PSD selection gestures: Shift adds, Alt subtracts, both
    // intersect. legacy uses Control for subtraction; translate only in the
    // selection tools so cloning, transforms and all other tools keep
    // their own modifier handling.
    const int tool=oma_tool_get();
    const bool selection=tool==OMA_TOOL_RECTSELECT || tool==OMA_TOOL_ELLIPSESELECT || tool==OMA_TOOL_LASSO || tool==OMA_TOOL_MAGNETIC;
    if (mods & Qt::ControlModifier) s |= selection?OMA_TS_ALT:OMA_TS_CONTROL;
    if (mods & Qt::AltModifier)     s |= selection?OMA_TS_CONTROL:OMA_TS_ALT;
    if (button1)                    s |= OMA_TS_BUTTON1;
    return s;
}

void CanvasView::updateModifiers(QKeyEvent *event)
{
    if (event->isAutoRepeat() || (!hasActiveFocus() && !m_pointerDown)) return;
    Qt::KeyboardModifier flag;
    switch (event->key()) {
    case Qt::Key_Shift: flag = Qt::ShiftModifier; break;
    case Qt::Key_Control: flag = Qt::ControlModifier; break;
    case Qt::Key_Alt: flag = Qt::AltModifier; break;
    default: return;
    }
    auto mods = event->modifiers();
    if (mods & Qt::GroupSwitchModifier) return;
    if (event->type() == QEvent::KeyPress) mods |= flag; else mods &= ~flag;
    setCursorModifiers(mods);
    if ((m_painting && m_viaToolStack) || (!m_painting && oma_ts_select_tool(oma_tool_get()) == 0)) {
        const unsigned state = tsState(mods, false);
        if (state != m_lastMods) {
            if (m_movePreview.active) {   // the tool learns the constraint now, and moves on release
                m_pendingMotion.state = tsState(mods, true);
                m_movePreview.constrain = mods & Qt::ShiftModifier;
            } else flushPendingMotion();
            oma_ts_modifiers(state); m_lastMods = state; update(); emit toolStackChanged();
        }
    }
    if (m_shapeDragging || m_textDragging) { shapeTrack(m_pointerView, mods); update(); }
    if (m_rotating) {
        double angle = m_rotStartRotation + screenAngle(m_pointerView) - m_rotStartAngle;
        if (mods & Qt::ShiftModifier) angle = std::round(angle / 15.0) * 15.0;
        setViewRotation(angle);
    }
}

void CanvasView::clampPan()
{
    if (!hasImage()) return;
    const double iw = m_imageSize.width() * m_zoom, ih = m_imageSize.height() * m_zoom;
    const QRectF uv = uview();   // == boundingRect() when unrotated
    // center when smaller than view; clamp edges when larger
    if (iw <= uv.width())  m_pan.setX(uv.x() + (uv.width()  - iw) / 2);
    else m_pan.setX(qBound(uv.right()  - iw - 40.0, m_pan.x(), uv.x() + 40.0));
    if (ih <= uv.height()) m_pan.setY(uv.y() + (uv.height() - ih) / 2);
    else m_pan.setY(qBound(uv.bottom() - ih - 40.0, m_pan.y(), uv.y() + 40.0));
    emit viewChanged();
}

// Visible paths as interpolated polylines, in view space, 1 px, drawn
// over everything so the geometry reads at any zoom.
void CanvasView::shapeTrack(const QPointF &viewPos, Qt::KeyboardModifiers mods)
{
    m_shapeCur = snapped(viewToImage(viewPos));
    if ((mods & Qt::ShiftModifier) && m_shapeKind == 5) {   // a line snaps to 45°
        const QPointF d = m_shapeCur - m_shapeStart;
        const double len = std::hypot(d.x(), d.y());
        if (len > 0) {
            const double a = std::round(std::atan2(d.y(), d.x()) / (M_PI / 4)) * (M_PI / 4);
            m_shapeCur = m_shapeStart + QPointF(len * std::cos(a), len * std::sin(a));
        }
    } else if (mods & Qt::ShiftModifier) {   // square / circle
        const QPointF d = m_shapeCur - m_shapeStart;
        const double side = qMax(qAbs(d.x()), qAbs(d.y()));
        m_shapeCur = m_shapeStart + QPointF(d.x() < 0 ? -side : side,
                                            d.y() < 0 ? -side : side);
    }
}

// Anchor squares on every stroke of the pen's path, plus the handle line
// of the anchor being placed.
void CanvasView::paintPenOverlay(QPainter *p)
{
    const int id = oma_pen_path();
    if (id < 0) return;
    static QVector<double> xy(2 * 1024);
    QPen pen(m_pathColor, 1.0);
    pen.setCosmetic(true);
    p->setRenderHint(QPainter::Antialiasing, false);
    p->setPen(pen);
    p->setBrush(QBrush(m_pasteboard));
    const int strokes = oma_path_stroke_count(id);
    for (int s = 0; s < strokes; s++) {
        const int n = oma_path_anchors(id, s, xy.data(), 1024);
        for (int k = 0; k < n; k++) {
            const QPointF v(imageToView(QPointF(xy[k * 2], xy[k * 2 + 1])));
            p->drawRect(QRectF(v.x() - 3, v.y() - 3, 6, 6));
        }
    }
    double h[6];
    auto V = [&](double x, double y) { return imageToView(QPointF(x, y)); };
    auto handles = [&](const double *hh) {
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setBrush(QBrush(m_pathColor));
        // a handle sitting on its anchor is a corner: nothing to show
        if (qAbs(hh[0] - hh[2]) > 0.01 || qAbs(hh[1] - hh[3]) > 0.01) {
            p->drawLine(V(hh[2], hh[3]), V(hh[0], hh[1]));
            p->drawEllipse(V(hh[0], hh[1]), 2.5, 2.5);
        }
        if (qAbs(hh[4] - hh[2]) > 0.01 || qAbs(hh[5] - hh[3]) > 0.01) {
            p->drawLine(V(hh[2], hh[3]), V(hh[4], hh[5]));
            p->drawEllipse(V(hh[4], hh[5]), 2.5, 2.5);
        }
    };
    if (m_penDragging && oma_pen_handles(h)) {
        handles(h);
    } else if (!oma_pen_active() && oma_pen_selected(h)) {
        // the selected anchor draws filled, with its handles
        p->setRenderHint(QPainter::Antialiasing, false);
        p->setBrush(QBrush(m_pathColor));
        const QPointF v = V(h[2], h[3]);
        p->drawRect(QRectF(v.x() - 3, v.y() - 3, 6, 6));
        handles(h);
    }
}

QRectF CanvasView::shapeBox() const
{
    return QRectF(m_shapeStart, m_shapeCur).normalized();
}

// The rubber band's outline for the current shape kind, in view space
// (v = the drag box in view px). Mirrors the bridge's geometry.
QPainterPath CanvasView::shapeOutline(const QRectF &v) const
{
    QPainterPath path;
    switch (m_shapeKind) {
    case 6: { QTransform transform;transform.translate(v.x(),v.y());transform.scale(v.width(),v.height());path=transform.map(ShapeLibrary::path(m_customShape));break; }
    case 1: path.addEllipse(v); break;
    case 2: {
        const double r = qMin(m_shapeCornerRadius * m_zoom, qMin(v.width(), v.height()) / 2);
        path.addRoundedRect(v, r, r);
        break;
    }
    case 3: case 4: {
        const int n = m_shapeKind == 4 ? m_shapeSides * 2 : m_shapeSides;
        const QPointF c = v.center();
        const double rx = v.width() / 2, ry = v.height() / 2;
        QPolygonF poly;
        for (int i = 0; i < n; i++) {
            const double a = -M_PI / 2 + 2 * M_PI * i / n;
            const double f = (m_shapeKind == 4 && (i & 1)) ? m_shapeStarInner : 1.0;
            poly << QPointF(c.x() + rx * f * std::cos(a), c.y() + ry * f * std::sin(a));
        }
        path.addPolygon(poly); path.closeSubpath();
        break;
    }
    case 5: {
        const QPointF a = m_pan + m_shapeStart * m_zoom, b = m_pan + m_shapeCur * m_zoom;
        const QPointF d = b - a;
        const double len = std::hypot(d.x(), d.y());
        if (len < 0.5) break;
        const QPointF nrm(-d.y() / len * m_shapeLineWeight * m_zoom / 2, d.x() / len * m_shapeLineWeight * m_zoom / 2);
        path.addPolygon(QPolygonF() << a + nrm << b + nrm << b - nrm << a - nrm); path.closeSubpath();
        break;
    }
    default: path.addRect(v);
    }
    return path;
}

void CanvasView::paintPaths(QPainter *p)
{
    const int n = oma_path_count();
    if (n <= 0) return;
    static QVector<double> xy(2 * 4096);
    p->setRenderHint(QPainter::Antialiasing, true);
    QPen pen(m_pathColor, 1.0);
    pen.setCosmetic(true);
    for (int i = 0; i < n; i++) {
        const int id = oma_path_at(i);
        if (!oma_path_get_visible(id)) continue;
        pen.setStyle(oma_path_is_selected(id) ? Qt::SolidLine : Qt::DashLine);
        p->setPen(pen);
        const int strokes = oma_path_stroke_count(id);
        for (int s = 0; s < strokes; s++) {
            int closed = 0;
            const int np = oma_path_stroke_points(id, s, xy.data(), 4096, &closed);
            if (np < 2) continue;
            QPainterPath path;
            path.moveTo(imageToView(QPointF(xy[0], xy[1])));
            for (int k = 1; k < np; k++)
                path.lineTo(imageToView(QPointF(xy[k * 2], xy[k * 2 + 1])));
            if (closed) path.closeSubpath();
            p->drawPath(path);
        }
    }
}

// The image grid over the image rectangle: lines every spacing px from
// the offset. When lines would land closer than 6 screen px only every
// k-th one is drawn, so a zoomed-out view never turns to moiré.
void CanvasView::paintGrid(QPainter *p)
{
    if (!m_showGrid || !hasImage()) return;
    double xs = 0, ys = 0, xo = 0, yo = 0;
    if (oma_grid_get(&xs, &ys, &xo, &yo) != 0 || xs < 1 || ys < 1) return;
    const double w = m_imageSize.width(), h = m_imageSize.height();
    p->save();
    p->setTransform(m_xf, true);
    p->setRenderHint(QPainter::Antialiasing, false);
    // lines across the image at a spacing, thinned to every k-th when
    // they would crowd under 6 screen px (no moiré)
    auto lines = [&](double sx, double sy, const QColor &c) {
        const double kx = qMax(1.0, std::ceil(6.0 / (sx * m_zoom)));
        const double ky = qMax(1.0, std::ceil(6.0 / (sy * m_zoom)));
        sx *= kx; sy *= ky;
        QPen pen(c, 1.0);
        pen.setCosmetic(true);
        p->setPen(pen);
        const double x0 = std::fmod(xo, sx), y0 = std::fmod(yo, sy);
        for (double x = x0 <= 0 ? x0 + sx : x0; x < w; x += sx) {
            const double vx = m_pan.x() + x * m_zoom;
            p->drawLine(QPointF(vx, m_pan.y()), QPointF(vx, m_pan.y() + h * m_zoom));
        }
        for (double y = y0 <= 0 ? y0 + sy : y0; y < h; y += sy) {
            const double vy = m_pan.y() + y * m_zoom;
            p->drawLine(QPointF(m_pan.x(), vy), QPointF(m_pan.x() + w * m_zoom, vy));
        }
    };
    // subdivisions: fainter minor lines between the gridlines, only
    // while they have room (under 6 screen px apart they would just
    // thin back onto the major lines)
    const int sub = oma_grid_get_subdiv();
    if (sub > 1 && (xs / sub) * m_zoom >= 6.0 && (ys / sub) * m_zoom >= 6.0) {
        QColor minor = m_gridColor;
        minor.setAlphaF(m_gridColor.alphaF() * 0.45);
        lines(xs / sub, ys / sub, minor);
    }
    lines(xs, ys, m_gridColor);
    p->restore();
}

// Guides: engine-owned lines at image x (vertical) or y (horizontal),
// drawn edge to edge across the unrotated view so they stay straight
// under a rotated view. A guide being dragged in from a ruler draws
// dashed until it lands.
void CanvasView::paintGuides(QPainter *p)
{
    if (!m_showGuides || !hasImage()) return;
    static QVector<int> ids(256), vert(256), pos(256);
    const int n = oma_guides(ids.data(), vert.data(), pos.data(), 256);
    if (n == 0 && !m_guideDragging) return;
    const QRectF uv = uview().adjusted(-2, -2, 2, 2);
    p->save();
    p->setTransform(m_xf, true);
    p->setRenderHint(QPainter::Antialiasing, false);
    QPen pen(m_guideColor, 1.0);
    pen.setCosmetic(true);
    p->setPen(pen);
    auto line = [&](bool vertical, double ipos) {
        if (vertical) { const double x = m_pan.x() + ipos * m_zoom; p->drawLine(QPointF(x, uv.top()), QPointF(x, uv.bottom())); }
        else          { const double y = m_pan.y() + ipos * m_zoom; p->drawLine(QPointF(uv.left(), y), QPointF(uv.right(), y)); }
    };
    for (int i = 0; i < n; i++) {
        // A drag is a preview. Leave the guide and its history alone until release.
        const bool moving = m_guideDragging && ids[i] == m_guideId;
        line(vert[i] != 0, moving ? qBound(0, qRound(m_guidePos), vert[i] ? imageWidth() : imageHeight()) : pos[i]);
    }
    if (m_guideDragging && m_guideId < 0 && m_guideInside && m_guidePos > -1e8) {
        pen.setStyle(Qt::DashLine);
        p->setPen(pen);
        line(m_guideVertical, m_guidePos);
    }
    p->restore();
}

int CanvasView::guideHit(const QPointF &view, double tol) const
{
    if (!hasImage()) return -1;
    static QVector<int> ids(256), vert(256), pos(256);
    const int n = oma_guides(ids.data(), vert.data(), pos.data(), 256);
    const QPointF u = m_xfInv.map(view);   // rotation/mirror keep distances
    int best = -1; double bestD = tol;
    for (int i = 0; i < n; i++) {
        const double d = vert[i] ? qAbs(u.x() - (m_pan.x() + pos[i] * m_zoom))
                                 : qAbs(u.y() - (m_pan.y() + pos[i] * m_zoom));
        if (d <= bestD) { bestD = d; best = ids[i]; }
    }
    return best;
}

void CanvasView::guideDragBegin(bool vertical)
{
    if (!hasImage() || !m_showGuides || m_lockGuides) return;
    forceActiveFocus(Qt::MouseFocusReason);
    m_guideDragging = true;
    m_guideId = -1;
    m_guideVertical = vertical;
    m_guidePos = -1e9;
    m_guideInside = false;
    update();
}

void CanvasView::guideDragTo(double x, double y)
{
    if (!m_guideDragging) return;
    const QPointF ip = viewToImage(QPointF(x, y));
    m_guidePos = m_guideVertical ? ip.x() : ip.y();
    m_guideInside = boundingRect().contains(QPointF(x, y));
    update();
}

// Release: a new guide lands when the pointer is over the view; an
// existing one dragged off the view is removed (the reference editor’s gesture).
void CanvasView::guideDragEnd()
{
    if (!m_guideDragging) return;
    m_guideDragging = false;
    if (m_guideId < 0) {
        if (m_guideInside && m_guidePos > -1e8) oma_guide_add(m_guideVertical ? 1 : 0, qRound(m_guidePos));
    } else if (!m_guideInside) {
        oma_guide_remove(m_guideId);
    } else {
        oma_guide_move(m_guideId, qRound(m_guidePos));
    }
    m_guideId = -1;
    update();
    emit guidesEdited();
}

void CanvasView::setPan(double x, double y)
{
    m_pan = QPointF(x, y);
    clampPan(); pushViewport(); update();
}

void CanvasView::centerOn(double ix, double iy)
{
    m_pan = QPointF(width() / 2 - ix * m_zoom, height() / 2 - iy * m_zoom);
    clampPan(); pushViewport(); update();
}

void CanvasView::setZoom(double z)
{
    if (!std::isfinite(z)) return;
    m_fitPending=false;
    z = qBound(1.0 / 64.0, z, 64.0);
    if (qFuzzyCompare(z, m_zoom)) return;
    m_zoom = z;
    clampPan(); update(); emit zoomChanged();
}

void CanvasView::zoomBy(double factor)
{
    if (!std::isfinite(factor) || factor<=0) return;
    m_fitPending=false;
    // zoom around view centre
    const QPointF centre(width() / 2, height() / 2);
    const QPointF ic = viewToImage(centre);
    m_zoom = qBound(1.0 / 64.0, m_zoom * factor, 64.0);
    m_pan = centre - ic * m_zoom;
    clampPan(); update(); emit zoomChanged();
}

void CanvasView::zoomFit()
{
    if (!hasImage()) return;
    // Wayland can expose a window before its layout has usable dimensions.
    // Keep a valid transform and finish the requested fit once geometry lands.
    m_fitPending=true;
    if (!std::isfinite(width()) || !std::isfinite(height()) || width()<=48 || height()<=48) return;
    // the image's bounding box after the view rotation must fit
    const double a = qDegreesToRadians(m_viewRotation);
    const double bw = m_imageSize.width() * qAbs(std::cos(a)) + m_imageSize.height() * qAbs(std::sin(a));
    const double bh = m_imageSize.width() * qAbs(std::sin(a)) + m_imageSize.height() * qAbs(std::cos(a));
    const double zx = (width() - 48.0) / bw;
    const double zy = (height() - 48.0) / bh;
    m_zoom = qMin(qMin(zx, zy), 1.0);
    m_fitPending=false;
    clampPan(); pushViewport(); update(); emit zoomChanged();
}

void CanvasView::zoomActual() { setZoom(1.0); clampPan(); update(); }

// Use the dock's bundled SVG paths. A light stroke with a dark outer stroke
// stays readable over the image. The gap at (7,7) leaves the target visible.
static QCursor toolCursor(const QString &glyph, const QString &badge, int scale)
{
    if (glyph.isEmpty()) return QCursor(Qt::CrossCursor);
    const QString key = QStringLiteral("omaimage-cursor-%1:").arg(scale) + glyph + badge;
    QPixmap pixmap;
    if (!QPixmapCache::find(key, &pixmap)) {
        const QString drawing = QStringLiteral(
            "<path d='M1.5 7.5h3m6 0h3M7.5 1.5v3m0 6v3'/>"
            "<g transform='translate(10 10) scale(.875)'>%1</g>%2").arg(glyph, badge);
        const QString svg = QStringLiteral(
            "<svg xmlns='http://www.w3.org/2000/svg' width='%1' height='%1' viewBox='0 0 32 32'"
            " fill='none' stroke-linecap='round' stroke-linejoin='round'>"
            "<g stroke='#101010' stroke-width='4'>%2</g>"
            "<g stroke='white' stroke-width='1.8'>%2</g></svg>").arg(32 * scale).arg(drawing);
        pixmap = QPixmap::fromImage(QImage::fromData(svg.toUtf8(), "SVG"));
        if (pixmap.isNull()) return QCursor(Qt::CrossCursor);
        pixmap.setDevicePixelRatio(scale);
        QPixmapCache::insert(key, pixmap);
    }
    return QCursor(pixmap, 7, 7);
}

void CanvasView::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickPaintedItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged) applyCursor();
}

void CanvasView::setCursorModifiers(Qt::KeyboardModifiers modifiers)
{
    modifiers &= Qt::ShiftModifier | Qt::AltModifier;
    if (m_cursorModifiers == modifiers) return;
    m_cursorModifiers = modifiers;
    emit cursorModifiersChanged();
    applyCursor();
}

void CanvasView::applyCursor()
{
    const int tool = oma_tool_get();
    if (m_panning) { setCursor(QCursor(Qt::ClosedHandCursor)); return; }
    if (m_reference || m_panMode || (tool == OMA_TOOL_HAND && !m_filterPick)) {
        setCursor(QCursor(Qt::OpenHandCursor)); return;
    }
    if (!m_filterPick && tool == OMA_TOOL_TEXT && !(m_cursorModifiers & Qt::AltModifier)) {
        setCursor(QCursor(Qt::IBeamCursor)); return;
    }
    if (!m_filterPick && tool == OMA_TOOL_MOVE) { setCursor(QCursor(Qt::SizeAllCursor)); return; }

    QString badge;
    if (!m_filterPick) {
        const bool add = m_cursorModifiers & Qt::ShiftModifier;
        const bool subtract = m_cursorModifiers & Qt::AltModifier;
        if (tool == OMA_TOOL_WAND || tool == OMA_TOOL_RECTSELECT || tool == OMA_TOOL_ELLIPSESELECT ||
            tool == OMA_TOOL_LASSO || tool == OMA_TOOL_MAGNETIC || tool == OMA_TOOL_OBJECTSELECT ||
            tool == OMA_TOOL_QUICKSELECT || tool == OMA_TOOL_SINGLE_ROW || tool == OMA_TOOL_SINGLE_COLUMN) {
            if (add && subtract) badge = QStringLiteral("<path d='M21 3l6 6m0-6l-6 6'/>");
            else if (subtract) badge = QStringLiteral("<path d='M20 6h8'/>");
            else if (add || tool == OMA_TOOL_QUICKSELECT) badge = QStringLiteral("<path d='M20 6h8m-4-4v8'/>");
        } else if (tool == OMA_TOOL_REMOVE) {
            badge = QStringLiteral("<path d='M20 6h8'/>");
        } else if (tool == OMA_TOOL_BACKGROUND_ERASER && !subtract) {
            badge = QStringLiteral("<path d='M20 2h3v3h-3zM25 7h3v3h-3z'/>");
        }
    }
    const int scale = window() ? qCeil(window()->effectiveDevicePixelRatio()) : 1;
    setCursor(toolCursor(m_cursorGlyph, badge, qBound(1, scale, 4)));
}

void CanvasView::refreshCursor() { applyCursor(); }

void CanvasView::setPanMode(bool on)
{
    if (m_panMode == on) return;
    m_panMode = on;
    applyCursor();
    emit panModeChanged();
}

void CanvasView::toolShortcut(int tool, const QString &binding)
{
    // A key cannot end an in-progress stroke, transform, crop or Pen path.
    // Those tools retain Enter/Escape and Space navigation while pending.
    if (m_pointerDown || oma_ts_edit_pending() || oma_pen_active()) return;
    m_toolKey = 0; m_restoreTool = false;
    const QKeySequence sequence(binding);
    if (m_springLoaded && hasActiveFocus() && sequence.count() == 1) {
        m_toolKey = int(sequence[0].key());
        m_primaryTool = oma_tool_get(); m_heldTool = tool;
        m_toolDoc = oma_docs_id(oma_docs_current());
        m_toolKeyTime.start();
    }
    emit shortcutToolRequested(tool);
}

void CanvasView::finishToolKey(bool lostFocus)
{
    if (!m_toolKey) return;
    m_restoreTool = lostFocus || m_toolKeyTime.elapsed() >= qBound(50, m_springDelay, 2000);
    m_toolKey = 0;
    if (!m_pointerDown) restoreTemporaryTool();
}

void CanvasView::restoreTemporaryTool()
{
    if (!m_restoreTool) return;
    if (oma_tool_get() == m_heldTool && (oma_ts_edit_pending() || oma_pen_active())) return;
    m_restoreTool = false;
    if (oma_tool_get() == m_heldTool) emit shortcutToolRequested(m_primaryTool);
}

void CanvasView::resetTemporaryInput()
{
    emit numericEntryInterrupted();
    setCursorModifiers(Qt::NoModifier);
    setPanMode(false);
    finishToolKey(true);
    if (!m_pointerDown) { m_panning = false; applyCursor(); }
}

void CanvasView::restoreTabletTool()
{
    const int tool = m_tabletTool; m_tabletTool = -1;
    if (tool >= 0 && oma_tool_get() == OMA_TOOL_ERASER) emit shortcutToolRequested(tool);
}

void CanvasView::geometryChange(const QRectF &n, const QRectF &o)
{
    QQuickPaintedItem::geometryChange(n, o);
    rebuildTransform();
    if(m_fitPending)zoomFit();else clampPan();
    update();
}

void CanvasView::mousePressEvent(QMouseEvent *e)
{
    // A second button can reach the grabber during a stroke. Only the
    // drawing and panning buttons participate in the canvas gesture.
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton) { e->ignore(); return; }
    emit numericEntryInterrupted();
    if (!m_reference && !m_filterPick && oma_text_edit_current() < 0)
        forceActiveFocus(Qt::MouseFocusReason);
    setCursorModifiers(e->modifiers());
    m_pointerDown = true; emit pointerDownChanged();
    if (qEnvironmentVariableIsSet("OMA_DEBUG_INPUT"))
        fprintf(stderr, "[input] canvas press %.1f,%.1f tool=%d btn=%d\n",
                e->position().x(), e->position().y(),
                oma_tool_get(), (int) e->button());
    if (!hasImage()) return;
    trackPointer(e->position(), true);
    if (m_reference) {   // a reference view pans on any button
        m_panning = true;
        m_panButton = e->button();
        m_panStart = e->position(); m_panOrigin = m_pan;
        applyCursor();
        return;
    }
    if (m_pointerEraser && e->button() == Qt::LeftButton && !m_filterPick &&
        (oma_tool_get() == OMA_TOOL_BRUSH || oma_tool_get() == OMA_TOOL_PENCIL || oma_tool_get() == OMA_TOOL_AIRBRUSH)) {
        m_tabletTool = oma_tool_get(); emit shortcutToolRequested(OMA_TOOL_ERASER);
    }
    // Guides: the hand (Space) or the Move tool picks one up within 5 px
    if (e->button() == Qt::LeftButton && !m_filterPick && m_showGuides && !m_lockGuides &&
        (m_panMode || oma_tool_get() == OMA_TOOL_MOVE)) {
        const int gid = guideHit(e->position(), 5.0);
        if (gid >= 0) {
            static QVector<int> ids(256), vert(256), pos(256);
            const int n = oma_guides(ids.data(), vert.data(), pos.data(), 256);
            for (int i = 0; i < n; i++) if (ids[i] == gid) {
                m_guideDragging = true; m_guideId = gid; m_guideVertical = vert[i] != 0;
                m_guidePos = pos[i]; m_guideInside = true;
                oma_guide_drag_begin(gid);
                update();
                return;
            }
        }
    }
    if (e->button() == Qt::MiddleButton ||
        (e->button() == Qt::LeftButton && (m_panMode || (!m_filterPick && oma_tool_get()==OMA_TOOL_HAND)))) {
        m_panning = true;
        m_panButton = e->button();
        m_panStart = e->position(); m_panOrigin = m_pan;
        applyCursor();
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if(oma_tool_get()==OMA_TOOL_ZOOM && !m_filterPick) {
        // Preserve the image point under the pointer while zooming.
        const QPointF before=viewToImage(e->position());
        setZoom(m_zoom*((e->modifiers() & Qt::AltModifier)?0.8:1.25));
        const QPointF after=viewToImage(e->position());
        m_pan+=(after-before)*m_zoom;
        clampPan();pushViewport();update();return;
    }

    // Rotate View: the drag turns the view about its centre; nothing
    // reaches the engine (Alt keeps the eyedropper below)
    if (oma_tool_get() == OMA_TOOL_ROTATE_VIEW && !m_filterPick &&
        !(e->modifiers() & Qt::AltModifier)) {
        m_rotating = true;
        m_rotCentre = QPointF(width() / 2, height() / 2);
        m_rotStartAngle = screenAngle(e->position());
        m_rotStartRotation = m_viewRotation;
        update();
        return;
    }

    // Measure: a press near an endpoint of the ruler line picks that end
    // up, anywhere else starts a new line; the engine never hears it
    // (Alt keeps the eyedropper below)
    if (oma_tool_get() == OMA_TOOL_MEASURE && !m_filterPick &&
        !(e->modifiers() & Qt::AltModifier)) {
        const QPointF ip0 = viewToImage(e->position());
        m_measuring = true;
        if (m_measHas && QLineF(e->position(), imageToView(m_measA)).length() <= 8.0)
            m_measEnd = 0;
        else if (m_measHas && QLineF(e->position(), imageToView(m_measB)).length() <= 8.0)
            m_measEnd = 1;
        else {
            m_measA = m_measB = ip0;
            m_measEnd = 1;
            m_measHas = true;
        }
        update();
        emit measureChanged();
        return;
    }

    const QPointF ip = viewToImage(e->position());
    // A filter dialog's eyedropper is armed (Levels black/grey/white
    // point): the click samples for it and never reaches a tool.
    if (m_filterPick) {
        emit filterPickRequested(qFloor(ip.x()), qFloor(ip.y()));
        // Curves' targeted adjustment: the drag that follows moves the
        // picked point's output (the engine ignores it for Levels).
        m_pickDragging = true;
        m_pickDragStart = e->position();
        return;
    }
    if (oma_tool_get()==OMA_TOOL_QUICKSELECT || oma_tool_get()==OMA_TOOL_OBJECTSELECT || oma_tool_get()==OMA_TOOL_REMOVE) {
        if(oma_ts_edit_pending() || oma_filter_active() || oma_quick_mask_get())return;
        trackPointer(e->position(),true);
        m_selectionTool=oma_tool_get();m_selectionDoc=oma_docs_id(oma_docs_current());
        m_selectionPoints={ip};m_selectionDiameter=qBound(1.,oma_brush_get_size(),1000.);
        const bool add=e->modifiers()&Qt::ShiftModifier,subtract=e->modifiers()&Qt::AltModifier;
        m_selectionOperation=add?(subtract?3:1):(subtract?2:m_selectionTool==OMA_TOOL_QUICKSELECT?1:0);
        update();return;
    }
    if (oma_tool_get() == OMA_TOOL_WAND ||
        (oma_tool_get() >= OMA_TOOL_MAGIC_ERASER && oma_tool_get() <= OMA_TOOL_SINGLE_COLUMN)) {
        const bool add = e->modifiers() & Qt::ShiftModifier;
        const bool subtract = e->modifiers() & Qt::AltModifier;
        const int op = add ? (subtract ? 3 : 1) : (subtract ? 2 : 0);
        const auto click = oma_tool_get() == OMA_TOOL_WAND ? oma_sel_color : oma_tool_click;
        if (!click(qFloor(ip.x()), qFloor(ip.y()), op)) {
            update(); emit strokeFinished();
        }
        return;
    }
    // Stack-only tools (rect select, move) never pick, never paint, and
    // keep their modifiers: shift/ctrl are selection ops, alt is theirs.
    const bool stackOnly = (oma_tool_get() >= OMA_TOOL_RECTSELECT &&
                            oma_tool_get() <= OMA_TOOL_PERSPECTIVE) ||
                           (oma_tool_get() >= OMA_TOOL_MAGNETIC && oma_tool_get() <= OMA_TOOL_EXTEND) ||
                           oma_tool_get() == OMA_TOOL_FGSELECT;
    // Paint Bucket is a bridge-level click tool: plain click fills at
    // the seed, alt-click stays the temporary eyedropper below.
    if (oma_tool_get() == OMA_TOOL_BUCKET &&
        !(e->modifiers() & Qt::AltModifier)) {
        int mode = oma_bucket_get_fill_mode();   // 0 fg, 1 bg, 2 pattern
        if (mode < 2 && (e->modifiers() & Qt::ControlModifier)) mode = 1 - mode;
        if (oma_bucket_fill(ip.x(), ip.y(), mode) == 0) emit strokeFinished();
        return;
    }
    // Gradient drags press → release; the fill happens on release.
    if (oma_tool_get() == OMA_TOOL_GRADIENT &&
        !(e->modifiers() & Qt::AltModifier)) {
        m_gradDragging = true;
        m_gradStart = snapped(ip);
        return;
    }
    // Pen with no stroke open: a press on an existing anchor, handle or
    // segment edits the path (Ctrl-click deletes an anchor, Alt-drag
    // converts it). Alt on nothing stays the eyedropper below.
    if (oma_tool_get() == OMA_TOOL_PEN && !oma_pen_active()) {
        const double tol = 8.0 / m_zoom;
        // a plain press on an end anchor of an open stroke picks the pen
        // up there (Shift-drag moves that anchor instead)
        if (!(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier)) &&
            oma_pen_continue_at(ip.x(), ip.y(), tol) == 0) {
            m_penDragging = true;
            update(); emit pathsEdited(); return;
        }
        if (e->modifiers() & Qt::ControlModifier) {
            if (oma_pen_delete_at(ip.x(), ip.y(), tol) == 0) {
                update(); emit pathsEdited(); return;
            }
        } else {
            const int mode = (e->modifiers() & Qt::AltModifier) ? 1 : 0;
            const int kind = oma_pen_edit_begin(ip.x(), ip.y(), tol, mode);
            if (kind) {
                m_penEditing = true;
                m_penEditMoved = false;
                m_penEditKind = kind;
                update(); emit pathsEdited(); return;
            }
            if (!mode) oma_pen_deselect();
        }
    }
    // Pen: a press on the open stroke's first anchor closes it, any other
    // press adds an anchor and the drag that follows pulls its handles.
    if (oma_tool_get() == OMA_TOOL_PEN &&
        !(e->modifiers() & Qt::AltModifier)) {
        if (oma_pen_active() && oma_pen_hit_first(ip.x(), ip.y(), 8.0 / m_zoom))
            oma_pen_close();
        else {
            const QPointF sp = snapped(ip);
            if (oma_pen_press(sp.x(), sp.y()) == 0) m_penDragging = true;
        }
        update();
        emit pathsEdited();
        return;
    }
    // Shape drags press → release; the layer is added on release.
    if (oma_tool_get() == OMA_TOOL_SHAPE &&
        !(e->modifiers() & Qt::AltModifier)) {
        m_shapeDragging = true;
        m_shapeStart = m_shapeCur = snapped(ip);
        update();
        return;
    }
    // Type tool: the press arms, the release decides — a drag of 4+ view
    // px draws a paragraph text box (textBoxRequested), anything shorter
    // is a click that creates or selects point text (textRequested, pick
    // tolerance 8 screen px in image space).
    if (oma_tool_get() == OMA_TOOL_TEXT &&
        !(e->modifiers() & Qt::AltModifier)) {
        m_textPressed = true;
        m_textDragging = false;
        m_textPressView = e->position();
        m_shapeStart = m_shapeCur = snapped(ip);
        return;
    }
    // Alt with the clone stamp sets the source, PSD-style; with any
    // other paint tool it is the temporary eyedropper.
    if ((oma_tool_get() == OMA_TOOL_CLONE || oma_tool_get() == OMA_TOOL_HEAL) &&
        (e->modifiers() & Qt::AltModifier)) {
        oma_clone_set_source(ip.x(), ip.y());
        return;
    }
    const bool pick = !stackOnly &&
                      (oma_tool_get() == OMA_TOOL_PICKER ||
                       (e->modifiers() & Qt::AltModifier));
    if (pick) {
        // Shift with the picker places a colour sample point instead
        if (oma_tool_get() == OMA_TOOL_PICKER && (e->modifiers() & Qt::ShiftModifier)) {
            emit sampleRequested(qFloor(ip.x()), qFloor(ip.y()));
            return;
        }
        m_picking = true;
        emit pickRequested(qFloor(ip.x()), qFloor(ip.y()));
        return;
    }
    // Tool-stack path (OMA_TOOL_STACK=1): tools the shim has registered ride the upstream
    // Tool dispatch; everything else falls back to the direct-core path. A Smart-Filter
    // mask as the paint target rides the direct path even with the tool stack on:
    // PaintCore silently paints nothing on a DrawableFilterMask (see NOTES,
    // paint-on-mask), while the direct oma_stroke_* path writes it. Stack-only tools
    // (selections, crop, transforms) do not paint, so they stay on the stack.
    const bool maskTarget = !stackOnly && oma_layer_filter_mask_edit_active();
    PointerAxesScope axes;pushPointerAxes(ip,e->timestamp(),true);
    const int tsTook = (oma_ts_enabled() && !maskTarget) ? oma_ts_select_tool(oma_tool_get()) : -1;
    if (qEnvironmentVariableIsSet("OMA_DEBUG_INPUT"))
        fprintf(stderr, "[input] stack tool=%d select=%d stackOnly=%d maskTarget=%d\n",
                oma_tool_get(), tsTook, stackOnly, maskTarget);
    if (tsTook == 0) {
        pushViewport();
        const int took = oma_ts_button_press_pressure(ip.x(), ip.y(), m_pointerPressure, (unsigned) e->timestamp(),
                                tsState(e->modifiers(), false));
        if (qEnvironmentVariableIsSet("OMA_DEBUG_INPUT"))
            fprintf(stderr, "[input] stack press at %.1f,%.1f took=%d\n", ip.x(), ip.y(), took);
        if (took == 0) {
            m_painting = true;
            m_viaToolStack = true;
            m_pendingMotion.valid = false; m_engineMotion = ip;
            m_lastMods = tsState(e->modifiers(), false);
            return;
        }
    }
    if (stackOnly)   // no direct-path fallback exists for these
        return;
    if (oma_stroke_begin(ip.x(), ip.y(), m_pointerPressure) == 0) {
        m_painting = true;
        m_viaToolStack = false;
    }
}

void CanvasView::trackPointer(const QPointF &view, bool inside)
{
    m_pointerView = view;
    const QPointF ip = viewToImage(view);
    if (inside == m_pointerInside && ip == m_pointerImage) return;
    m_pointerImage = ip; m_pointerInside = inside && !!hasImage();
    if(oma_tool_get()==OMA_TOOL_REMOVE || oma_tool_get()==OMA_TOOL_QUICKSELECT)update();
    emit pointerChanged();
}

void CanvasView::paintSamplePoints(QPainter *p)
{
    if (m_samplePoints.isEmpty()) return;
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    QPen pen(m_pathColor, 1.0); pen.setCosmetic(true);
    p->setPen(pen);
    for (int i = 0; i < m_samplePoints.size(); i++) {
        const auto pt = m_samplePoints[i].toMap();
        const QPointF v = m_xf.map(QPointF(m_pan.x() + (pt["x"].toDouble() + 0.5) * m_zoom,
                                           m_pan.y() + (pt["y"].toDouble() + 0.5) * m_zoom));
        p->drawEllipse(v, 6, 6);
        p->drawLine(v + QPointF(-10, 0), v + QPointF(-3, 0));
        p->drawLine(v + QPointF(3, 0), v + QPointF(10, 0));
        p->drawLine(v + QPointF(0, -10), v + QPointF(0, -3));
        p->drawLine(v + QPointF(0, 3), v + QPointF(0, 10));
        p->drawText(v + QPointF(8, -8), QString::number(i + 1));
    }
    p->restore();
}

void CanvasView::cancelSelectionGesture()
{
    m_selectionPoints.clear();m_selectionTool=-1;m_selectionDoc=-1;update();
}

bool CanvasView::hasPendingTool() const
{
    return hasImage() && !m_reference && !m_pointerDown && !m_filterPick &&
           ((oma_tool_get() == OMA_TOOL_PEN && oma_pen_active()) ||
            (oma_ts_enabled() && oma_ts_edit_pending()));
}

void CanvasView::applyPendingTool()
{
    if (!hasPendingTool() || oma_filter_active() || oma_text_edit_current() >= 0) return;
    // Take the same path as Return, including pen, transform and crop updates.
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    keyPressEvent(&enter);
}

void CanvasView::cancelCanvasTool()
{
    if (m_reference || m_filterPick || oma_filter_active() || oma_text_edit_current() >= 0) return;

    // Discard queued motion before discarding the engine preview. A later
    // mouse/tablet release or shortcut key-up must not replay the gesture.
    m_pendingMotion.valid = false;
    m_toolKey = 0;
    m_restoreTool = false;
    m_tabletTool = -1;
    endMovePreview();
    const bool nativePending = oma_ts_enabled() && oma_ts_edit_pending();
    if (m_painting && !m_viaToolStack) oma_stroke_cancel();
    if (nativePending) oma_ts_key(1, OMA_TS_KEY_ESCAPE, 0);
    const bool refresh = m_painting || nativePending;
    m_painting = m_viaToolStack = false;

    if (m_penEditing) oma_pen_edit_cancel();
    if (oma_tool_get() == OMA_TOOL_PEN) {
        if (oma_pen_active()) oma_pen_cancel();
        oma_pen_deselect();
        emit pathsEdited();
    }
    m_penDragging = m_penEditing = false;
    m_shapeDragging = m_textPressed = m_textDragging = false;
    m_guideDragging = m_gradDragging = m_picking = m_pickDragging = false;
    cancelSelectionGesture();
    if (m_rotating) setViewRotation(m_rotStartRotation);
    m_rotating = false;
    clearMeasure();
    if (m_panning) setPan(m_panOrigin.x(), m_panOrigin.y());
    m_panning = false;
    setPanMode(false);
    if (m_pointerDown) { m_pointerDown = false; emit pointerDownChanged(); }
    emit numericEntryInterrupted();

    // Rollback can restore a mask (for example, Transform Selection).
    // Deselect afterwards, as one ordinary, undoable Ctrl+D operation.
    const bool deselected = oma_sel_bounds(nullptr, nullptr, nullptr, nullptr) && !oma_sel_none();
    // Move is unavailable in direct mode. Hand is its non-painting fallback.
    emit shortcutToolRequested(oma_ts_enabled() ? OMA_TOOL_MOVE : OMA_TOOL_HAND);
    if (refresh || deselected) { emit toolStackChanged(); emit strokeFinished(); }
    applyCursor();
    update();
}

void CanvasView::mouseUngrabEvent()
{
    if (!m_pointerDown) { QQuickPaintedItem::mouseUngrabEvent(); return; }
    cancelSelectionGesture();
    if (m_penDragging) oma_pen_release();
    if (m_penEditing) oma_pen_edit_end();
    if (m_rotating) setViewRotation(m_rotStartRotation);
    m_penDragging = m_penEditing = m_shapeDragging = m_textPressed = m_textDragging = false;
    m_gradDragging = m_rotating = m_measuring = m_guideDragging = m_picking = m_pickDragging = false;
    // An interrupted grab must not leave a native stroke or held Hand armed.
    if (m_painting) {
        m_painting = false;
        endMovePreview();
        if (m_viaToolStack) {
            oma_ts_button_release_pressure(m_pointerImage.x(), m_pointerImage.y(), 1, 0, 0);
            m_viaToolStack = false; emit toolStackChanged();
        } else oma_stroke_end();
        emit strokeFinished();
    }
    m_pointerDown = false; m_panning = false; emit pointerDownChanged();
    restoreTabletTool();
    resetTemporaryInput(); restoreTemporaryTool();
    QQuickPaintedItem::mouseUngrabEvent();
}

void CanvasView::mouseMoveEvent(QMouseEvent *e)
{
    trackPointer(e->position(), true);
    if (!m_selectionPoints.isEmpty()) {
        if(oma_tool_get()!=m_selectionTool || oma_docs_id(oma_docs_current())!=m_selectionDoc) {cancelSelectionGesture();return;}
        const QPointF point=viewToImage(e->position());
        if(m_selectionTool==OMA_TOOL_OBJECTSELECT) {
            if(m_selectionPoints.size()==1)m_selectionPoints.append(point);else m_selectionPoints.last()=point;
        } else if(QLineF(m_selectionPoints.last(),point).length()>=.5 && m_selectionPoints.size()<10000)m_selectionPoints.append(point);
        update();return;
    }
    if (m_guideDragging) {
        guideDragTo(e->position().x(), e->position().y());
        return;
    }
    if (m_panning) {
        m_pan = m_panOrigin + (m_xfInv.map(e->position()) - m_xfInv.map(m_panStart));
        clampPan(); update();
        return;
    }
    if (m_rotating) {
        double rot = m_rotStartRotation + screenAngle(e->position()) - m_rotStartAngle;
        if (e->modifiers() & Qt::ShiftModifier) rot = std::round(rot / 15.0) * 15.0;
        setViewRotation(rot);
        update();   // the compass redraws even when the angle did not change
        return;
    }
    if (m_pickDragging) {
        emit filterPickDragged(e->position().y() - m_pickDragStart.y());
        return;
    }
    if (m_measuring) {
        measureTo(e->position(), e->modifiers());
        return;
    }
    if (m_penDragging) {
        const QPointF ip = viewToImage(e->position());
        oma_pen_drag(ip.x(), ip.y());
        update();
        return;
    }
    if (m_penEditing) {
        const QPointF ip = viewToImage(e->position());
        m_penEditMoved = true;
        oma_pen_edit_drag(ip.x(), ip.y(), (e->modifiers() & Qt::ShiftModifier) ? 1 : 0);
        update();
        return;
    }
    if (m_shapeDragging) {
        shapeTrack(e->position(), e->modifiers());
        update();
        return;
    }
    if (m_textPressed) {
        if (!m_textDragging &&
            (e->position() - m_textPressView).manhattanLength() >= 4.0)
            m_textDragging = true;
        if (m_textDragging) { shapeTrack(e->position(), e->modifiers()); update(); }
        return;
    }
    if (m_picking) {
        const QPointF ip = viewToImage(e->position());
        emit pickRequested(qFloor(ip.x()), qFloor(ip.y()));
        return;
    }
    if (m_painting) {
        const QPointF ip = viewToImage(e->position());
        PointerAxesScope axes;pushPointerAxes(ip,e->timestamp(),false);
        if (m_viaToolStack) {
            const unsigned mods = tsState(e->modifiers(), false);
            if (mods != m_lastMods) {   // mid-drag Shift/Ctrl/Alt changes
                flushPendingMotion();
                oma_ts_modifiers(mods);
                m_lastMods = mods;
            }
            const int tool = oma_tool_get();
            const bool latestOnly = tool == OMA_TOOL_MOVE || tool == OMA_TOOL_CROP || tool == OMA_TOOL_RECTSELECT ||
                tool == OMA_TOOL_ELLIPSESELECT || tool == OMA_TOOL_HANDLE ||
                (tool >= OMA_TOOL_TRANSFORM && tool <= OMA_TOOL_PERSPECTIVE);
            // OMA_MOTION_COALESCE=0 delivers every event, for measuring the difference.
            static const bool coalesce = qEnvironmentVariable("OMA_MOTION_COALESCE") != QLatin1String("0");
            const int policy = movePreviewPolicy();
            const bool slow = policy == 2 ? m_dragRefreshMs > 0 : coalesce && m_dragRefreshMs > 24.0;
            const bool preview = tool == OMA_TOOL_MOVE &&
                (m_movePreview.active || ((policy == 1 || (policy >= 0 && slow)) && startMovePreview()));
            if (preview) {   // the sprites follow; the tool gets this motion on release
                m_pendingMotion = {ip, m_pointerPressure, (unsigned) e->timestamp(), tsState(e->modifiers(), true), true};
                m_movePreview.to = ip;
                m_movePreview.constrain = e->modifiers() & Qt::ShiftModifier;
                update();
            } else if (coalesce && latestOnly && m_dragRefreshMs > 24.0) {
                m_pendingMotion = {ip, m_pointerPressure, (unsigned) e->timestamp(), tsState(e->modifiers(), true), true};
                if (!m_motionScheduled) {
                    m_motionScheduled = true;
                    // a preview that starts before this fires keeps its motion for release
                    QTimer::singleShot(1, this, [this] { if (m_movePreview.active) m_motionScheduled = false; else flushPendingMotion(); });
                }
            } else {
                flushPendingMotion();
                oma_ts_motion_pressure(ip.x(), ip.y(), m_pointerPressure, (unsigned) e->timestamp(),
                              tsState(e->modifiers(), true));
                m_engineMotion = ip;   // a preview that starts later measures from here
            }
        } else {
            oma_stroke_motion(ip.x(), ip.y(), m_pointerPressure);
        }
    }
}

void CanvasView::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton) { e->ignore(); return; }
    const auto released = qScopeGuard([this] { m_pointerDown = false; emit pointerDownChanged(); restoreTabletTool(); restoreTemporaryTool(); });
    if (!m_selectionPoints.isEmpty()) {
        trackPointer(e->position(),true);
        const int tool=m_selectionTool,doc=m_selectionDoc,op=m_selectionOperation;
        const double diameter=m_selectionDiameter;
        auto points=m_selectionPoints;
        if(tool==OMA_TOOL_OBJECTSELECT)points={points.first(),viewToImage(e->position())};
        else if(points.size()<10000)points.append(viewToImage(e->position()));
        cancelSelectionGesture();
        if(oma_tool_get()!=tool || oma_docs_id(oma_docs_current())!=doc)return;
        QVector<double> coordinates;coordinates.reserve(points.size()*2);
        for(const auto &p:points) {coordinates.append(p.x());coordinates.append(p.y());}
        if(tool==OMA_TOOL_REMOVE) {
            QVariantList stroke;stroke.reserve(coordinates.size());
            for(double coordinate:coordinates)stroke.append(coordinate);
            emit removeRequested(stroke,qBound(1.,diameter,1000.));
        } else if(!oma_sel_segment(coordinates.constData(),points.size(),qBound(1.,diameter,1000.),tool==OMA_TOOL_OBJECTSELECT,op))emit strokeFinished();
        update();return;
    }
    if (m_guideDragging) {
        guideDragTo(e->position().x(), e->position().y());
        guideDragEnd();
        return;
    }
    // The pan ends with the button that began it: another button released meanwhile (a stroke
    // under way when the pan started) ends its own gesture below.
    if (m_panning && (e->button() == m_panButton || !(e->buttons() & m_panButton))) {
        m_panning = false;
        applyCursor();
        return;
    }
    if (m_rotating) { m_rotating = false; update(); return; }
    if (m_measuring) {
        measureTo(e->position(), e->modifiers());
        m_measuring = false;
        // a click without a drag leaves nothing behind
        if (measureLength() < 0.5) { m_measHas = false; update(); emit measureChanged(); }
        return;
    }
    if (m_pickDragging) { m_pickDragging = false; return; }
    if (m_picking) { m_picking = false; return; }
    if (m_penDragging) {
        m_penDragging = false;
        oma_pen_release();
        update();
        emit pathsEdited();
        return;
    }
    if (m_penEditing) {
        m_penEditing = false;
        if (m_penEditKind == 4 && !m_penEditMoved) oma_pen_edit_retract();   // Alt-click: corner
        m_penEditKind = 0;
        oma_pen_edit_end();
        update();
        emit pathsEdited();
        return;
    }
    if (m_shapeDragging) {
        m_shapeDragging = false;
        shapeTrack(e->position(), e->modifiers());   // the release point ends the box
        const QRectF b = shapeBox();
        update();
        if (m_shapeKind == 5) {   // a line keeps its direction
            if (QLineF(m_shapeStart, m_shapeCur).length() >= 1)
                emit shapeLineRequested(m_shapeStart.x(), m_shapeStart.y(), m_shapeCur.x(), m_shapeCur.y());
        } else if (b.width() >= 1 && b.height() >= 1)
            emit shapeRequested(b.x(), b.y(), b.width(), b.height());
        return;
    }
    if (m_textPressed) {
        m_textPressed = false;
        if (m_textDragging) {
            m_textDragging = false;
            shapeTrack(e->position(), e->modifiers());
            const QRectF b = shapeBox();
            update();
            if (b.width() >= 1 && b.height() >= 1)
                emit textBoxRequested(b.x(), b.y(), b.width(), b.height());
        } else {
            const QPointF ip = viewToImage(m_textPressView);
            emit textRequested(ip.x(), ip.y(), 8.0 / m_zoom);
        }
        return;
    }
    if (m_gradDragging) {
        m_gradDragging = false;
        QPointF end = snapped(viewToImage(e->position()));
        if (e->modifiers() & Qt::ShiftModifier) {   // constrain to 45°
            const QPointF d = end - m_gradStart;
            const double len = std::hypot(d.x(), d.y());
            if (len > 0) {
                const double step = M_PI / 4.0;
                const double ang = std::round(std::atan2(d.y(), d.x()) / step) * step;
                end = m_gradStart + QPointF(std::cos(ang), std::sin(ang)) * len;
            }
        }
        if (end != m_gradStart) {
            oma_gradient_draw(m_gradStart.x(), m_gradStart.y(),
                              end.x(), end.y());
            emit strokeFinished();
        }
        return;
    }
    if (m_painting) {
        m_painting = false;
        PointerAxesScope axes;pushPointerAxes(viewToImage(e->position()),e->timestamp(),false);
        if (m_viaToolStack) {
            flushPendingMotion();
            const QPointF ip = viewToImage(e->position());
            oma_ts_button_release_pressure(ip.x(), ip.y(), m_pointerPressure, (unsigned) e->timestamp(),
                                  tsState(e->modifiers(), false));
            m_viaToolStack = false;
            emit toolStackChanged();
        } else {
            oma_stroke_end();
        }
        emit strokeFinished();
    }
}

void CanvasView::hoverMoveEvent(QHoverEvent *e)
{
    trackPointer(e->position(), true);
    if (m_reference) return;
    if (!hasImage() || m_painting || m_panning || m_panMode || m_picking)
        return;
    if (!oma_ts_enabled() || oma_ts_select_tool(oma_tool_get()) != 0)
        return;
    pushViewport();
    const QPointF ip = viewToImage(e->position());
    oma_ts_hover(ip.x(), ip.y(), tsState(e->modifiers(), false), 1);
}

void CanvasView::hoverLeaveEvent(QHoverEvent *e)
{
    trackPointer(e->position(), false);
    if (!oma_ts_enabled() || m_reference)
        return;
    oma_ts_hover(0, 0, 0, 0);
}

// Enter/Backspace/arrows go to the tool stack (widget
// confirm/reset, arrow nudge). QML's Keys handler eats Space (pan)
// before this runs; everything unconsumed falls through to Qt.
static unsigned tsKeyval(int qtKey)
{
    switch (qtKey) {
    case Qt::Key_Return:
    case Qt::Key_Enter:     return OMA_TS_KEY_RETURN;
    case Qt::Key_Backspace: return OMA_TS_KEY_BACKSPACE;
    case Qt::Key_Left:      return OMA_TS_KEY_LEFT;
    case Qt::Key_Up:        return OMA_TS_KEY_UP;
    case Qt::Key_Right:     return OMA_TS_KEY_RIGHT;
    case Qt::Key_Down:      return OMA_TS_KEY_DOWN;
    default:                return 0;
    }
}

void CanvasView::keyPressEvent(QKeyEvent *e)
{
    const auto finished = qScopeGuard([this] { if (!m_pointerDown) restoreTemporaryTool(); });
    if (m_reference) { QQuickPaintedItem::keyPressEvent(e); return; }
    if (e->key() == Qt::Key_Escape) {
        if (m_filterPick || oma_filter_active() || oma_text_edit_current() >= 0) {
            e->ignore();
            return;
        }
        if (!e->isAutoRepeat()) cancelCanvasTool();
        e->accept();
        return;
    }
    if (m_painting && m_viaToolStack && oma_tool_get() >= OMA_TOOL_TRANSFORM && oma_tool_get() <= OMA_TOOL_PERSPECTIVE &&
        (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)) {
        flushPendingMotion();
        if (oma_ts_key(1, tsKeyval(e->key()), tsState(e->modifiers(), false))) {
            m_painting = false; m_viaToolStack = false; update(); emit toolStackChanged(); e->accept(); return;
        }
    }
    if (!m_pointerDown && oma_tool_get() == OMA_TOOL_PEN && oma_pen_path() >= 0 &&
        (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && (e->modifiers() & Qt::ControlModifier)) {
        if (oma_pen_active()) oma_pen_finish();
        const bool add = e->modifiers() & Qt::ShiftModifier, subtract = e->modifiers() & Qt::AltModifier;
        oma_path_to_selection_mode(oma_pen_path(), add ? (subtract ? 3 : 1) : (subtract ? 2 : 0));
        update(); emit pathsEdited(); emit strokeFinished(); e->accept(); return;
    }
    if (!m_pointerDown && !oma_ts_edit_pending() && e->key() >= Qt::Key_Left && e->key() <= Qt::Key_Down &&
        !(e->modifiers() & (Qt::AltModifier | Qt::MetaModifier | Qt::GroupSwitchModifier))) {
        const int step = (e->modifiers() & Qt::ShiftModifier) ? 10 : 1;
        const int dx = e->key() == Qt::Key_Left ? -step : e->key() == Qt::Key_Right ? step : 0;
        const int dy = e->key() == Qt::Key_Up ? -step : e->key() == Qt::Key_Down ? step : 0;
        if (oma_tool_get() == OMA_TOOL_PEN) {
            oma_pen_nudge(dx, dy, (e->modifiers() & Qt::ControlModifier) != 0);
            update(); emit pathsEdited(); e->accept(); return;
        }
        if (oma_tool_get() == OMA_TOOL_MOVE && !oma_sel_bounds(nullptr,nullptr,nullptr,nullptr)) {
            oma_layers_nudge(dx, dy); update(); emit strokeFinished(); e->accept(); return;
        }
    }
    if (qEnvironmentVariableIsSet("OMA_DEBUG_INPUT"))
        fprintf(stderr, "[key] canvas key=%x tool=%d\n",
                e->key(), oma_tool_get());
    // Tab is the shell's canvas-only toggle (a window Shortcut); never let
    // it walk the focus chain out of the canvas
    if (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab) { e->accept(); return; }
    if (oma_tool_get() == OMA_TOOL_PEN && !oma_pen_active() && !m_penEditing &&
        (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace)) {
        double sel[6];
        if (oma_pen_selected(sel)) {
            oma_pen_delete_selected();
            update(); emit pathsEdited(); e->accept(); return;
        }
    }
    // While drawing a path, Enter finishes it and Backspace removes its last anchor.
    if (oma_tool_get() == OMA_TOOL_PEN && oma_pen_active() && !m_penDragging) {
        bool handled = true;
        switch (e->key()) {
        case Qt::Key_Return: case Qt::Key_Enter: oma_pen_finish(); break;
        case Qt::Key_Backspace:                  oma_pen_delete_last(); break;
        default: handled = false;
        }
        if (handled) {
            update();
            emit pathsEdited();
            e->accept();
            return;
        }
    }
    if (oma_ts_enabled() && !m_painting && !m_panning &&
        oma_ts_select_tool(oma_tool_get()) == 0) {
        const unsigned kv = tsKeyval(e->key());
        if (kv) {
            pushViewport();
            if (oma_ts_key(1, kv, tsState(e->modifiers(), false))) {
                e->accept();
                update();
                emit toolStackChanged();
                return;
            }
        }
    }
    // PS fill/clear keys, only once the stack has passed on them
    // (a pending widget consumes Backspace as reset above).
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
        int rc;
        if (e->modifiers() & Qt::AltModifier)
            rc = oma_edit_fill(0);
        else if (e->modifiers() & Qt::ControlModifier)
            rc = oma_edit_fill(1);
        else
            rc = oma_edit_clear();
        if (rc == 0) {
            emit strokeFinished();   // the document's unsaved state changed, as after a stroke
            e->accept();
            return;
        }
    }
    QQuickPaintedItem::keyPressEvent(e);
}

void CanvasView::keyReleaseEvent(QKeyEvent *e)
{
    if (oma_ts_enabled() && !e->isAutoRepeat()) {
        const unsigned kv = tsKeyval(e->key());
        if (kv && oma_ts_select_tool(oma_tool_get()) == 0) {
            oma_ts_key(0, kv, tsState(e->modifiers(), false));
            e->accept();
            return;
        }
    }
    QQuickPaintedItem::keyReleaseEvent(e);
}

void CanvasView::wheelEvent(QWheelEvent *e)
{
    const double steps = e->angleDelta().y() / 120.0;
    if (steps == 0) return;
    // zoom at cursor
    const QPointF ic = viewToImage(e->position());
    m_zoom = qBound(1.0 / 64.0, m_zoom * std::pow(1.2, steps), 64.0);
    m_pan = m_xfInv.map(e->position()) - ic * m_zoom;
    clampPan(); update(); emit zoomChanged();
}
