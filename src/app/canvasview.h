// omaimage canvas: renders the engine projection with zoom/pan and turns
// pointer input into brush strokes. A Vulkan child owns float canvas tiles;
// painted chrome/overlays and a complete CPU display remain available.
#pragma once
#include <QPixmap>
#include <QQuickPaintedItem>
#include <QImage>
#include <QRegion>
#include <QHash>
#include <QElapsedTimer>
#include <QVariant>
#include <QTransform>
#include <memory>
#ifdef OMAIMAGE_OWN_ENGINE
#include "../core/transformpreview.h"
#endif

namespace oma::gpu { class CanvasItem; struct CanvasFrame; struct CanvasProof; }
class CanvasOverlay;

class CanvasView : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    Q_PROPERTY(bool hasImage READ hasImage NOTIFY imageChanged)
    Q_PROPERTY(bool panMode READ panMode WRITE setPanMode NOTIFY panModeChanged)
    Q_PROPERTY(QString cursorGlyph MEMBER m_cursorGlyph NOTIFY cursorGlyphChanged)
    Q_PROPERTY(int cursorModifiers READ cursorModifiers NOTIFY cursorModifiersChanged)
    Q_PROPERTY(bool springLoaded MEMBER m_springLoaded)
    Q_PROPERTY(int springDelay MEMBER m_springDelay)
    // A reference view only looks: it follows the active document with its
    // own zoom and pan, takes no tool input (drag pans, the wheel zooms),
    // and never touches the tool stack's single viewport.
    Q_PROPERTY(bool reference READ reference WRITE setReference NOTIFY referenceChanged)
    // a filter dialog armed an eyedropper: the next click samples for it
    Q_PROPERTY(bool filterPick READ filterPick WRITE setFilterPick NOTIFY filterPickChanged)
    // view geometry for rulers, scrollbars and the navigator (view px)
    Q_PROPERTY(double panX READ panX NOTIFY viewChanged)
    Q_PROPERTY(double panY READ panY NOTIFY viewChanged)
    Q_PROPERTY(int imageWidth READ imageWidth NOTIFY imageChanged)
    Q_PROPERTY(int imageHeight READ imageHeight NOTIFY imageChanged)
    // ground colour behind the document; the chrome theme sets it
    Q_PROPERTY(QColor pasteboard READ pasteboard WRITE setPasteboard NOTIFY pasteboardChanged)
    Q_PROPERTY(QColor pathColor READ pathColor WRITE setPathColor NOTIFY pasteboardChanged)
    // transparency checkerboard (Preferences): size 0 small / 1 medium / 2 large, tone 0 light / 1 medium / 2 dark
    Q_PROPERTY(int checkerSize READ checkerSize WRITE setCheckerSize NOTIFY pasteboardChanged)
    Q_PROPERTY(int checkerTone READ checkerTone WRITE setCheckerTone NOTIFY pasteboardChanged)
    // the shape tool's rubber band: 0 rectangle, 1 ellipse, 2 rounded
    // rectangle, 3 polygon, 4 star, 5 line (drawn only; the parameters
    // mirror the Engine's so the band matches the shape to come)
    Q_PROPERTY(int shapeKind READ shapeKind WRITE setShapeKind NOTIFY shapeKindChanged)
    Q_PROPERTY(QVariantList customShape READ customShape WRITE setCustomShape NOTIFY shapeKindChanged)
    Q_PROPERTY(double shapeCornerRadius READ shapeCornerRadius WRITE setShapeCornerRadius NOTIFY shapeKindChanged)
    Q_PROPERTY(int shapeSides READ shapeSides WRITE setShapeSides NOTIFY shapeKindChanged)
    Q_PROPERTY(double shapeStarInner READ shapeStarInner WRITE setShapeStarInner NOTIFY shapeKindChanged)
    Q_PROPERTY(double shapeLineWeight READ shapeLineWeight WRITE setShapeLineWeight NOTIFY shapeKindChanged)
    // view transform: rotate/mirror the VIEW, never the pixels
    Q_PROPERTY(double viewRotation READ viewRotation WRITE setViewRotation NOTIFY viewChanged)
    Q_PROPERTY(bool viewMirror READ viewMirror WRITE setViewMirror NOTIFY viewChanged)
    // image guides (engine-owned): drawn, dragged from the rulers, locked
    Q_PROPERTY(bool showGuides READ showGuides WRITE setShowGuides NOTIFY guidesChanged)
    Q_PROPERTY(bool lockGuides READ lockGuides WRITE setLockGuides NOTIFY guidesChanged)
    Q_PROPERTY(QColor guideColor READ guideColor WRITE setGuideColor NOTIFY guidesChanged)
    // the image grid (engine-owned spacing/offset), drawn over the image
    Q_PROPERTY(bool showGrid READ showGrid WRITE setShowGrid NOTIFY gridChanged)
    Q_PROPERTY(QColor gridColor READ gridColor WRITE setGridColor NOTIFY gridChanged)
    // Measure tool (Shift+I): a ruler line in image space. Readouts are
    // the reference editor’s: X/Y of the start, W/H of the run, A counter-clockwise
    // from the horizontal, L the length — all in image px.
    // The pointer in image coordinates, for the Information panel, and the
    // colour sample points it lists (image coordinates, drawn as marks)
    Q_PROPERTY(double pointerX READ pointerX NOTIFY pointerChanged)
    Q_PROPERTY(double pointerY READ pointerY NOTIFY pointerChanged)
    Q_PROPERTY(bool pointerInside READ pointerInside NOTIFY pointerChanged)
    Q_PROPERTY(bool pointerDown READ pointerDown NOTIFY pointerDownChanged)   // a drag: readouts wait
    Q_PROPERTY(QVariantList samplePoints READ samplePoints WRITE setSamplePoints NOTIFY samplePointsChanged)
    Q_PROPERTY(bool measureActive READ measureActive NOTIFY measureChanged)
    Q_PROPERTY(double measureX READ measureX NOTIFY measureChanged)
    Q_PROPERTY(double measureY READ measureY NOTIFY measureChanged)
    Q_PROPERTY(double measureW READ measureW NOTIFY measureChanged)
    Q_PROPERTY(double measureH READ measureH NOTIFY measureChanged)
    Q_PROPERTY(double measureAngle READ measureAngle NOTIFY measureChanged)
    Q_PROPERTY(double measureLength READ measureLength NOTIFY measureChanged)
    Q_PROPERTY(double straightenAngle READ straightenAngle NOTIFY measureChanged)
public:
    explicit CanvasView(QQuickItem *parent = nullptr);
    ~CanvasView() override;
    // A press this canvas is still carrying through (a stroke, a drag, a
    // handle). Asked instead of QGuiApplication::mouseButtons(), which a
    // compositor-driven window move can leave reporting a button held
    // forever -- and which then refused every close, save and recovery.
    bool gestureActive() const;
    static bool anyGestureActive();

    void paint(QPainter *p) override;
    void update(const QRect &rect = QRect());
    double zoom() const { return m_zoom; }
    void setZoom(double z);
    bool hasImage() const { return !m_imageSize.isEmpty(); }
    QSize imageSize() const { return m_imageSize; }
    bool panMode() const { return m_panMode; }
    void setPanMode(bool on);
    Q_INVOKABLE void toolShortcut(int tool, const QString &binding);
    Q_INVOKABLE void resetTemporaryInput();
    double panX() const { return m_pan.x(); }
    double panY() const { return m_pan.y(); }
    int imageWidth() const { return m_imageSize.width(); }
    int imageHeight() const { return m_imageSize.height(); }
    QColor pasteboard() const { return m_pasteboard; }
    void setPasteboard(const QColor &c) { if (c == m_pasteboard) return; m_pasteboard = c; update(); emit pasteboardChanged(); }
    const QImage &image() const; // lazy CPU reference for diagnostics
    QImage thumbnail(const QSize &size) const;
    QColor pathColor() const { return m_pathColor; }
    void setPathColor(const QColor &c) { if (c == m_pathColor) return; m_pathColor = c; update(); emit pasteboardChanged(); }
    int checkerSize() const { return m_checkerSize; }
    void setCheckerSize(int s) { s = qBound(0, s, 2); if (s == m_checkerSize) return; m_checkerSize = s; update(); emit pasteboardChanged(); }
    int checkerTone() const { return m_checkerTone; }
    void setCheckerTone(int t) { t = qBound(0, t, 2); if (t == m_checkerTone) return; m_checkerTone = t; update(); emit pasteboardChanged(); }
    Q_INVOKABLE void repaint() { update(); }          // overlay-only changes (paths)
    int shapeKind() const { return m_shapeKind; }
    QVariantList customShape() const { return m_customShape; }
    void setCustomShape(const QVariantList &s) { m_customShape=s;update();emit shapeKindChanged(); }
    void setShapeKind(int k) { if (k == m_shapeKind) return; m_shapeKind = k; update(); emit shapeKindChanged(); }
    double shapeCornerRadius() const { return m_shapeCornerRadius; }
    void setShapeCornerRadius(double r) { m_shapeCornerRadius = r; update(); emit shapeKindChanged(); }
    int shapeSides() const { return m_shapeSides; }
    void setShapeSides(int n) { m_shapeSides = n; update(); emit shapeKindChanged(); }
    double shapeStarInner() const { return m_shapeStarInner; }
    void setShapeStarInner(double r) { m_shapeStarInner = r; update(); emit shapeKindChanged(); }
    double shapeLineWeight() const { return m_shapeLineWeight; }
    void setShapeLineWeight(double w) { m_shapeLineWeight = w; update(); emit shapeKindChanged(); }
    double viewRotation() const { return m_viewRotation; }
    void setViewRotation(double deg);
    bool viewMirror() const { return m_viewMirror; }
    void setViewMirror(bool on);
    Q_INVOKABLE void rotateView(double deltaDeg) { setViewRotation(m_viewRotation + deltaDeg); }
    Q_INVOKABLE void resetView() { m_viewMirror = false; setViewRotation(0); emit viewChanged(); }
    bool showGuides() const { return m_showGuides; }
    void setShowGuides(bool on) { if (on == m_showGuides) return; m_showGuides = on; update(); emit guidesChanged(); }
    bool lockGuides() const { return m_lockGuides; }
    void setLockGuides(bool on) { if (on == m_lockGuides) return; m_lockGuides = on; emit guidesChanged(); }
    QColor guideColor() const { return m_guideColor; }
    bool showGrid() const { return m_showGrid; }
    void setShowGrid(bool on) { if (on == m_showGrid) return; m_showGrid = on; update(); emit gridChanged(); }
    QColor gridColor() const { return m_gridColor; }
    void setGridColor(const QColor &c) { if (c == m_gridColor) return; m_gridColor = c; update(); emit gridChanged(); }
    void setGuideColor(const QColor &c) { if (c == m_guideColor) return; m_guideColor = c; update(); emit guidesChanged(); }
    double pointerX() const { return m_pointerImage.x(); }
    double pointerY() const { return m_pointerImage.y(); }
    bool pointerDown() const { return m_pointerDown; }
    bool pointerInside() const { return m_pointerInside; }
    QVariantList samplePoints() const { return m_samplePoints; }
    void setSamplePoints(const QVariantList &points) { m_samplePoints = points; update(); emit samplePointsChanged(); }
    bool measureActive() const { return m_measHas; }
    double measureX() const { return m_measA.x(); }
    double measureY() const { return m_measA.y(); }
    double measureW() const { return m_measB.x() - m_measA.x(); }
    double measureH() const { return m_measB.y() - m_measA.y(); }
    double measureAngle() const;       // degrees, CCW positive (screen sense)
    double measureLength() const;
    // the layer rotation (clockwise degrees) that lays the line on the
    // nearer axis: horizontal within 45°, vertical beyond
    double straightenAngle() const;
    Q_INVOKABLE void clearMeasure();
    // a guide drag started on a ruler: the ruler forwards positions in
    // THIS item's coordinates; the guide lands on release inside the view
    Q_INVOKABLE void guideDragBegin(bool vertical);
    Q_INVOKABLE void guideDragTo(double x, double y);
    Q_INVOKABLE void guideDragEnd();
    int  guideHit(const QPointF &view, double tol) const;
    Q_INVOKABLE QPointF imageToViewPoint(double x, double y) const { return imageToView(QPointF(x, y)); }
    Q_INVOKABLE void cancelSelectionGesture();
    Q_INVOKABLE void cancelCanvasTool();
    Q_INVOKABLE bool hasPendingTool() const;
    Q_INVOKABLE void applyPendingTool();
    Q_INVOKABLE QPointF viewToImagePoint(double x, double y) const { return viewToImage(QPointF(x, y)); }
    Q_INVOKABLE void setPan(double x, double y);      // clamped
    Q_INVOKABLE void centerOn(double ix, double iy);  // image coords

    bool reference() const { return m_reference; }
    void setReference(bool on) { if (m_reference == on) return; m_reference = on; applyCursor(); emit referenceChanged(); }
    Q_INVOKABLE void release(); // a hidden view drops CPU and GPU copies
    Q_INVOKABLE void reloadImage();          // full re-pull from engine
    Q_INVOKABLE void updateRegion(int x, int y, int w, int h);
    Q_INVOKABLE void zoomFit();
    Q_INVOKABLE void zoomActual();
    Q_INVOKABLE void zoomBy(double factor);
    Q_INVOKABLE void refreshCursor();        // after a tool change
    int cursorModifiers() const { return int(m_cursorModifiers); }


signals:
    void cursorGlyphChanged();
    void cursorModifiersChanged();
    void shortcutToolRequested(int tool);
    void numericEntryInterrupted();
    void zoomChanged();
    void referenceChanged();
    void viewChanged();        // pan or zoom or viewport size
    void pasteboardChanged();
    void contentChanged();     // pixels changed (after dirty rects landed)
    void imageChanged();
    void panModeChanged();
    void strokeFinished();
    void removeRequested(const QVariantList &coordinates,double diameter);
    // picker hit: the engine owns colour state, so Main.qml routes this
    // back through Engine rather than the canvas setting it directly.
    void pickRequested(int x, int y);
    void sampleRequested(int x, int y);   // Shift-click with the picker: a sample point
    void pointerChanged();
    void pointerDownChanged();
    void samplePointsChanged();
    void filterPickRequested(int x, int y);
    void filterPickDragged(double dy);   // view px from the pick press
    void filterPickChanged();
    void textRequested(double x, double y, double pad);
    // Type tool drag finished: image-space box for paragraph text
    void textBoxRequested(double x, double y, double w, double h);
    // shape tool drag finished: image-space box (already normalised)
    void shapeRequested(double x, double y, double w, double h);
    // a Line drag finished: image-space start and end (direction kept)
    void shapeLineRequested(double x0, double y0, double x1, double y1);
    void pathsEdited();        // the pen changed a path (panel refresh)
    void shapeKindChanged();
    void guidesChanged();      // show/lock/colour
    void gridChanged();        // show/colour (spacing lives in the engine)
    void guidesEdited();       // a guide was added, moved or removed here
    void measureChanged();     // the ruler line moved or went away
    void toolStackChanged();   // a stack tool took a release or a key (its state may have moved)

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void updatePolish() override;
    void requestPolish();
    QRect withinImage(const QRect &r) const;
    void componentComplete() override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseUngrabEvent() override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void geometryChange(const QRectF &n, const QRectF &o) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void hoverMoveEvent(QHoverEvent *e) override;
    void hoverLeaveEvent(QHoverEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void keyReleaseEvent(QKeyEvent *e) override;

private:
    friend class CanvasOverlay;
    void paintOverlays(QPainter *p);
    bool prepareGpuCanvas(bool reload);
    void syncGpuCanvas();
    QSize m_imageSize;
    oma::gpu::CanvasItem *m_gpuCanvas = nullptr;
    CanvasOverlay *m_canvasOverlay = nullptr;
    std::shared_ptr<const oma::gpu::CanvasFrame> m_gpuFrame;
    std::shared_ptr<const oma::gpu::CanvasProof> m_gpuProof;
    bool m_gpuFailed = false;
    QString m_gpuFailure;
    quint64 m_gpuGeneration = 0, m_gpuRevision = 0;
public:
    QPointF viewToImage(const QPointF &v) const;
    QPointF imageToView(const QPointF &i) const;
    bool filterPick() const { return m_filterPick; }
    void setFilterPick(bool on) { if (on == m_filterPick) return; m_filterPick = on; emit filterPickChanged(); applyCursor(); }
private:
    int m_checkerSize = 1, m_checkerTone = 1, m_checkerKey = -1;
    QPixmap m_checker;

    void pushViewport();
    void updateModifiers(QKeyEvent *event);
    void restoreTabletTool();
    void clampPan();
    void rebuildTransform();
    QRectF uview() const;        // the view rect in unrotated (pan/zoom) space
    QString m_cursorGlyph;
    Qt::KeyboardModifiers m_cursorModifiers = Qt::NoModifier;
    void setCursorModifiers(Qt::KeyboardModifiers modifiers);
    void applyCursor();

    // Dirty rects arrive from inside the engine's projection "update"
    // signal. Reading there re-enters the projection flush, which
    // destroys the region it is still iterating — so we only ever
    // accumulate here and do the read from updatePolish(), one frame later.
    QRegion m_pendingDirty;
    // updatePolish() reads the projection, and that read flushes the engine,
    // and the flush can hand back an "update" — so a polish can end up asking
    // for another polish from inside itself, which is the one thing Qt's
    // polish loop is counting. Dirt that arrives while a polish is running is
    // still collected; it just asks for the next polish through the event loop
    // rather than from inside this one.
    // NB this is defence, not the fix for the crash of 2026-09-20: that was a
    // dirty rect starting at INT_MIN, and it is guarded in withinImage() and
    // headed off in Engine::onDirty. This guard was written while that was
    // still the suspicion, and is kept because the recursion is real.
    bool m_polishing = false;
    bool m_polishQueued = false;

    mutable QImage m_image;
    QImage  m_overlay;          // tool-stack canvas items, view coords
    double  m_zoom  = 1.0;
    bool    m_fitPending = false; // first fit may precede the compositor's geometry
    QPointF m_pan;              // top-left of image in view coords
    bool    m_painting = false;
    bool    m_reference = false;
    // zoom, pan, rotation and mirror per open document, restored on a tab switch
    struct ViewMemo { double zoom; QPointF pan; double rotation; bool mirror; };
    QHash<int, ViewMemo> m_viewMemo;
    int     m_viewDocId = -1;
    double  m_pointerPressure = 1.0; // raw pen pressure during routed events; mouse defaults to 1
    bool m_pointerEraser = false;
    int m_tabletTool = -1;
    double m_pointerTiltX=0,m_pointerTiltY=0,m_pointerDirection=0,m_pointerVelocity=0;
    QPointF m_pointerPrevious;
    qint64 m_pointerPreviousTime=0;
    QElapsedTimer m_pointerClock;
    void pushPointerAxes(const QPointF &imagePoint,quint64 timestamp,bool begin);
    bool    m_viaToolStack = false; // current stroke rides the tool stack
    unsigned m_lastMods = 0;        // modifier set at last stack dispatch
    // A drag whose composite is slow must not queue one engine motion per
    // pointer event: each would wait its turn and the layer trails the hand
    // by seconds. Tools that only need the latest position keep just that.
    struct PendingMotion { QPointF image; double pressure = 1; unsigned time = 0, state = 0; bool valid = false; };
    PendingMotion m_pendingMotion;
    bool   m_motionScheduled = false;
    double m_dragRefreshMs = 0;     // cost of the last canvas refresh on this document
    void flushPendingMotion();
    // Move-drag preview. A slow composite cannot follow
    // the hand; the canvas draws the dragged layers itself, as sprites over
    // a composite rendered without them, and the engine moves them once,
    // on release, by the pending motion.
    struct MoveSprite { int id = -1; QRect box; QImage image; };
    struct MovePreview { bool active = false; QPointF from, to; bool constrain = false; QVector<MoveSprite> sprites; };
    MovePreview m_movePreview;
    QPointF m_engineMotion;         // the last image point the tool was given
    bool startMovePreview();
    void endMovePreview();
    QPoint movePreviewDelta() const;
    void paintMovePreview(QPainter *p);
#ifdef OMAIMAGE_OWN_ENGINE
    struct TransformPreview {
        int document = -1, layer = -1;
        bool floating = false;
        QImage image;
        QTransform map;
    };
    TransformPreview m_transformPreview;
    bool updateTransformPreview(const OmaCoreTransformPreview *preview);
    void paintTransformPreview(QPainter *p);
#endif
    QImage thumbnailBase(const QSize &size) const;
    bool    m_picking  = false; // eyedropper drag (samples continuously)
    bool    m_gradDragging = false; // gradient press→release drag
    QPointF m_gradStart;
    bool    m_penDragging = false;   // pen press→release pulls handles
    bool    m_penEditing  = false;   // pen drag of an existing anchor/handle
    bool    m_penEditMoved = false;  // the edit drag actually moved
    int     m_penEditKind = 0;       // bridge hit kind of the edit (4 = convert)
    bool    m_shapeDragging = false; // shape tool press→release drag
    QVector<QPointF> m_selectionPoints;
    int m_selectionTool = -1, m_selectionDoc = -1, m_selectionOperation = 0;
    double m_selectionDiameter = 30;
    bool    m_textPressed  = false;  // Type press armed; release decides click vs box
    bool    m_textDragging = false;  // Type drag past the threshold: a text box
    QPointF m_textPressView;         // view coords of the Type press
    QPointF m_shapeStart, m_shapeCur; // image coords
    int     m_shapeKind = 0;
    QVariantList m_customShape;
    double  m_shapeCornerRadius = 10.0, m_shapeStarInner = 0.5, m_shapeLineWeight = 4.0;
    int     m_shapeSides = 6;
    QPainterPath shapeOutline(const QRectF &v) const;   // the band in view space
    QRectF  shapeBox() const;        // normalised image-space box of the drag
    void    shapeTrack(const QPointF &viewPos, Qt::KeyboardModifiers mods);
    bool    m_panning  = false;
    Qt::MouseButton m_panButton = Qt::NoButton;   // the button the pan began with
    bool    m_panMode  = false;
    bool m_springLoaded = true, m_pointerDown = false, m_restoreTool = false;
    int m_springDelay = 200, m_toolKey = 0, m_primaryTool = -1, m_heldTool = -1, m_toolDoc = -1;
    QElapsedTimer m_toolKeyTime;
    void finishToolKey(bool lostFocus = false);
    void restoreTemporaryTool();
    bool m_filterPick = false; // space held
    bool    m_pickDragging = false; // armed-dropper press→release drag
    QPointF m_pickDragStart;        // view coords of that press
    QPointF m_panStart, m_panOrigin;
    QColor  m_pasteboard = QColor("#0B0E13");
    QColor  m_pathColor  = QColor("#27C2FF");
    // view transform: screen = m_xf(unrotated view), unrotated = pan + image*zoom
    double     m_viewRotation = 0;
    bool       m_viewMirror = false;
    QTransform m_xf, m_xfInv;
    // guides
    bool    m_showGuides = true;
    bool    m_lockGuides = false;
    QColor  m_guideColor = QColor("#1FD0FF");
    bool    m_guideDragging = false;
    int     m_guideId = -1;          // -1: a new guide from a ruler
    bool    m_guideVertical = false;
    double  m_guidePos = -1e9;       // image px along the guide's axis
    bool    m_guideInside = false;   // the pointer is over the view
    void    paintGuides(QPainter *p);
    bool    m_showGrid = false;
    QColor  m_gridColor = QColor(255, 255, 255, 64);
    void    paintGrid(QPainter *p);
    void    guideFinish();
    // Rotate View tool (R): a drag turns the view about its centre
    bool    m_rotating = false;
    QPointF m_rotCentre;             // view coords
    double  m_rotStartAngle = 0;     // screen angle of the press, degrees
    double  m_rotStartRotation = 0;  // viewRotation at the press (Esc restores it)
    double  screenAngle(const QPointF &v) const;
    void    paintRotateOverlay(QPainter *p);
    // Measure tool: two image-space endpoints; a press near one drags it
    bool    m_measHas = false;
    bool    m_measuring = false;
    int     m_measEnd = 1;           // which endpoint the drag moves (0 = A, 1 = B)
    QPointF m_measA, m_measB;        // image coords
    void    measureTo(const QPointF &viewPos, Qt::KeyboardModifiers mods);
    void    paintMeasureOverlay(QPainter *p);
    void paintSamplePoints(QPainter *p);
    void trackPointer(const QPointF &view, bool inside);
    QPointF m_pointerImage;
    QPointF m_pointerView;
    bool m_pointerInside = false;
    QVariantList m_samplePoints;
    // View > Snap: a point pulled onto a nearby guide (image coords)
    QPointF snapped(const QPointF &ip) const;
    void paintPaths(QPainter *p);
    void paintPenOverlay(QPainter *p);
};
