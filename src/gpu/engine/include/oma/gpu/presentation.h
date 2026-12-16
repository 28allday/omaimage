#pragma once
#include <OpenColorIO/OpenColorIO.h>
#include <QQuickItem>
#include <QImage>
#include <QTransform>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <functional>
#include <memory>
#include <vector>

namespace oma::gpu {
// Render-thread query of the actual swapchain, not QSurfaceFormat's request.
QString canvasSurfaceFormat(QQuickWindow *window);
// Immutable snapshots cross from the document thread to Qt's render thread.
// A tile has one pixel of neighbouring data for seamless display filtering.
// GPU resources and shaders belong exclusively to the render thread.
struct CanvasTile {
    QRect rect, sourceRect;
    QImage rgba; // RGBA32FPx4, straight linear working pixels; null for a device tile
    // A device tile takes its pixels from the frame's composite on the card
    // (CanvasFrame::device), not from rgba: `updated` (or the whole tile).
    bool device = false;
    quint64 revision = 0;
    quint64 previousRevision = 0;
    QRect updated; // local to sourceRect; usable only after previousRevision
};
// A document composite held on the shared device for the canvas to copy
// from. The render thread picks it up in sync and hands it back once the
// copies it recorded have finished (within the same frame); the engine thread
// retires it (no more picks, then waits for picked frames) before the
// compositor writes to the composite again.
class CanvasDeviceSource {
public:
    CanvasDeviceSource(quint64 image, int layout, QSize size, quint64 document)
        : image(image), document(document), size(size), m_layout(layout) {}
    const quint64 image, document;
    const QSize size;
    int layout() const { std::lock_guard lock(m_mutex); return m_layout; }
    bool pick();                            // render thread, in sync; false once retired
    void signalled(quint64 value, int layout);   // render thread: done with it (value 0: nothing to wait on)
    // Engine thread. False when a picked frame never reported (bounded wait).
    bool retire(int *layout, quint64 *value);
private:
    mutable std::mutex m_mutex;
    std::condition_variable m_done;
    bool m_retired = false;
    int m_pending = 0, m_layout;
    quint64 m_value = 0;
};
struct CanvasFrame {
    QSize size;
    std::vector<CanvasTile> tiles;
    quint64 generation = 0;
    std::shared_ptr<CanvasDeviceSource> device;   // for device tiles
};
// A soft proof applied after the view transform and before coverage is
// premultiplied: a cube of display-encoded RGB nodes, red fastest, whose
// fourth value is 1 where the proofed device cannot reach the colour. It is
// interpolated tetrahedrally from exact texels so the canvas agrees with the
// software display, which reads the same table. Immutable once submitted; a
// changed proof carries a new revision.
struct CanvasProof {
    int edge = 0;
    std::vector<float> nodes;   // edge^3 * 4
    float alarm[3] = {.5f,.5f,.5f};
    bool warn = false;
    quint64 revision = 0;
};
struct CanvasCounters {
    std::atomic<quint64> uploaded{0}, downloaded{0}, frames{0}, allocations{0}, converted{0};
    std::atomic<quint64> copied{0};   // bytes copied on the card from a device composite
};
class CanvasItem : public QQuickItem {
public:
    explicit CanvasItem(QQuickItem *parent = nullptr);
    void submit(std::shared_ptr<const CanvasFrame>, OCIO_NAMESPACE::ConstProcessorRcPtr,
                const QTransform &imageToItem, bool smooth, std::shared_ptr<const CanvasProof> proof = {});
    std::shared_ptr<CanvasCounters> counters() const { return m_counters; }
    // Delivered on the item's thread, never from inside the graphics callback.
    std::function<void(const QString &)> failed;
    std::function<void()> presented;
    void reportFailure(const QString &);
    void reportPresented();
    static quint64 memoryBudget();
    void setFixedColorBufferWidth(int value) {if(m_buffer.width()!=value) {m_buffer.setWidth(value);update();}}
    void setFixedColorBufferHeight(int value) {if(m_buffer.height()!=value) {m_buffer.setHeight(value);update();}}
    int fixedColorBufferWidth() const {return m_buffer.width();}
    int fixedColorBufferHeight() const {return m_buffer.height();}
protected:
    QSGNode *updatePaintNode(QSGNode *,UpdatePaintNodeData *) override;
private:
    friend class CanvasRenderer;
    std::shared_ptr<const CanvasFrame> m_frame;
    OCIO_NAMESPACE::ConstProcessorRcPtr m_processor;
    std::shared_ptr<const CanvasProof> m_proof;
    QTransform m_transform;
    QSize m_buffer;
    bool m_smooth = true;
    std::shared_ptr<CanvasCounters> m_counters = std::make_shared<CanvasCounters>();
};
}
