#include "navigatorview.h"
#include <QPainter>
#include <QMouseEvent>

NavigatorView::NavigatorView(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setAcceptedMouseButtons(Qt::LeftButton);
    m_coalesce.setSingleShot(true);
    m_coalesce.setInterval(150);
    connect(&m_coalesce, &QTimer::timeout, this, [this] { m_thumbStale = true; polish(); update(); });
}

void NavigatorView::setCanvas(CanvasView *c)
{
    if (c == m_canvas) return;
    if (m_canvas) disconnect(m_canvas, nullptr, this, nullptr);
    m_canvas = c;
    if (m_canvas) {
        connect(m_canvas, &CanvasView::imageChanged, this, [this] { m_thumbStale = true; polish(); update(); });
        connect(m_canvas, &CanvasView::viewChanged, this, [this] { update(); });
        connect(m_canvas, &CanvasView::contentChanged, this, [this] { m_coalesce.start(); });
    }
    m_thumbStale = true;
    polish();
    update();
    emit canvasChanged();
}

void NavigatorView::geometryChange(const QRectF &n, const QRectF &o)
{
    QQuickPaintedItem::geometryChange(n, o);
    m_thumbStale = true;
    polish();
}

QRectF NavigatorView::thumbRect() const
{
    if (!m_canvas || !m_canvas->hasImage() || width() <= 0 || height() <= 0) return QRectF();
    const QSize is = m_canvas->imageSize();
    const double s = qMin(width() / is.width(), height() / is.height());
    const double w = is.width() * s, h = is.height() * s;
    return QRectF((width() - w) / 2, (height() - h) / 2, w, h);
}

void NavigatorView::updatePolish()
{
    const QRectF tr = thumbRect();
    if (tr.isEmpty()) { m_thumb={};return; }
    if (m_thumbStale || m_thumb.size() != tr.size().toSize()) {
        m_thumb = m_canvas->thumbnail(tr.size().toSize());
        m_thumbStale = false;
    }
    update();
}

void NavigatorView::paint(QPainter *p)
{
    const QRectF tr = thumbRect();
    if (tr.isEmpty()) return;
    // The GUI/document thread published this snapshot in updatePolish().
    // Never touch projection buffers or colour processors on QSGRenderThread.
    p->drawImage(tr.topLeft(), m_thumb);
    // viewport: the canvas's visible rect mapped into thumbnail space
    const double z = m_canvas->zoom();
    const QSize is = m_canvas->imageSize();
    const double sx = tr.width() / is.width(), sy = tr.height() / is.height();
    QRectF view(-m_canvas->panX() / z, -m_canvas->panY() / z,
                m_canvas->width() / z, m_canvas->height() / z);
    view = view & QRectF(0, 0, is.width(), is.height());
    QRectF vr(tr.x() + view.x() * sx, tr.y() + view.y() * sy,
              view.width() * sx, view.height() * sy);
    p->setRenderHint(QPainter::Antialiasing, false);
    p->setPen(QPen(m_frame, 1));
    p->setBrush(Qt::NoBrush);
    p->drawRect(vr.adjusted(0.5, 0.5, -0.5, -0.5));
}

void NavigatorView::jumpTo(const QPointF &pos)
{
    const QRectF tr = thumbRect();
    if (tr.isEmpty()) return;
    const QSize is = m_canvas->imageSize();
    const double ix = (pos.x() - tr.x()) / tr.width() * is.width();
    const double iy = (pos.y() - tr.y()) / tr.height() * is.height();
    m_canvas->centerOn(ix, iy);
}

void NavigatorView::mousePressEvent(QMouseEvent *e) { jumpTo(e->position()); e->accept(); }
void NavigatorView::mouseMoveEvent(QMouseEvent *e)  { jumpTo(e->position()); e->accept(); }
