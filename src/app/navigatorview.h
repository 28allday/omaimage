// Navigator: a thumbnail of the canvas's composite with the visible
// viewport outlined; click or drag re-centres the canvas there.
#pragma once
#include <QQuickPaintedItem>
#include <QImage>
#include <QTimer>
#include "canvasview.h"

class NavigatorView : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(CanvasView *canvas READ canvas WRITE setCanvas NOTIFY canvasChanged)
    Q_PROPERTY(QColor frameColor READ frameColor WRITE setFrameColor NOTIFY frameColorChanged)
public:
    explicit NavigatorView(QQuickItem *parent = nullptr);
    void paint(QPainter *p) override;
    CanvasView *canvas() const { return m_canvas; }
    void setCanvas(CanvasView *c);
    QColor frameColor() const { return m_frame; }
    void setFrameColor(const QColor &c) { if (c == m_frame) return; m_frame = c; update(); emit frameColorChanged(); }
signals:
    void canvasChanged();
    void frameColorChanged();
protected:
    void updatePolish() override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void geometryChange(const QRectF &n, const QRectF &o) override;
private:
    QRectF thumbRect() const;      // where the thumbnail sits in the item
    void jumpTo(const QPointF &pos);
    CanvasView *m_canvas = nullptr;
    QImage m_thumb;                // scaled composite, rebuilt lazily
    bool   m_thumbStale = true;
    QTimer m_coalesce;             // strokes dirty the thumb many times a second
    QColor m_frame = QColor("#27C2FF");
};
