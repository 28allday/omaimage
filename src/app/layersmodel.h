// omaimage layers panel model: a flattened view of the current
// document's layer tree (groups indent; collapsed groups hide their
// children). Rows hold legacy item ids only — the engine owns the tree,
// and the model rebuilds whenever the engine says layers changed.
#pragma once
#include <QAbstractListModel>
#include <QColor>
#include <QQuickImageProvider>
#include <QStringList>
#include <QVector>
#include <QVariantMap>
#include "../core/api/bridge.h"

class LayersModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int selectedRow READ selectedRow NOTIFY layersChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY layersChanged)
    Q_PROPERTY(bool hasGroups READ hasGroups NOTIFY layersChanged)
    Q_PROPERTY(bool selectedHasFilters READ selectedHasFilters NOTIFY layersChanged)
    Q_PROPERTY(bool filterRowSelected READ filterRowSelected NOTIFY layersChanged)
    Q_PROPERTY(bool selectedSharedFilterMask READ selectedSharedFilterMask NOTIFY layersChanged)
    Q_PROPERTY(bool selectedFilterMaskEnabled READ selectedFilterMaskEnabled WRITE setSelectedFilterMaskEnabled NOTIFY layersChanged)
    Q_PROPERTY(bool selectedFilterMaskLinked READ selectedFilterMaskLinked WRITE setSelectedFilterMaskLinked NOTIFY layersChanged)
    Q_PROPERTY(int selectedStyleCount READ selectedStyleCount NOTIFY layersChanged)
    Q_PROPERTY(double selectedOpacity READ selectedOpacity
               WRITE setSelectedOpacity NOTIFY layersChanged)
    Q_PROPERTY(double selectedFill READ selectedFill WRITE setSelectedFill NOTIFY layersChanged)
    Q_PROPERTY(QStringList blendModeNames READ blendModeNames CONSTANT)
    Q_PROPERTY(int selectedBlendIndex READ selectedBlendIndex
               WRITE setSelectedBlendIndex NOTIFY layersChanged)
    // bumps whenever pixels or structure may have changed; the panel puts
    // it in the thumbnail URL so stale previews reload
    Q_PROPERTY(int revision READ revision NOTIFY layersChanged)
    Q_PROPERTY(bool selectedHasMask READ selectedHasMask NOTIFY layersChanged)
    Q_PROPERTY(bool selectedMaskApply READ selectedMaskApply NOTIFY layersChanged)
    Q_PROPERTY(bool selectedMaskShow READ selectedMaskShow NOTIFY layersChanged)
    Q_PROPERTY(bool selectedIsVector READ selectedIsVector NOTIFY layersChanged)
    Q_PROPERTY(bool selectedIsGroup READ selectedIsGroup NOTIFY layersChanged)
    Q_PROPERTY(bool selectedIsAdjustment READ selectedIsAdjustment NOTIFY layersChanged)
    Q_PROPERTY(bool selectedIsSmart READ selectedIsSmart NOTIFY layersChanged)
    Q_PROPERTY(QString selectedSmartLink READ selectedSmartLink NOTIFY layersChanged)
    Q_PROPERTY(int selectedSmartStatus READ selectedSmartStatus NOTIFY layersChanged)
    Q_PROPERTY(bool selectedIsClipped READ selectedIsClipped NOTIFY layersChanged)
    // Search and colour labels (the reference editor’s layer filter row): a name
    // fragment and/or a label narrow the rows; groups stay when a
    // descendant matches, and fold state is ignored while filtering.
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterChanged)
    Q_PROPERTY(int filterTag READ filterTag WRITE setFilterTag NOTIFY filterChanged)
    Q_PROPERTY(bool filtering READ filtering NOTIFY filterChanged)
    Q_PROPERTY(int selectedColorTag READ selectedColorTag NOTIFY layersChanged)
    // several layers at once: Ctrl-click toggles, Shift-click spans
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY layersChanged)
    Q_PROPERTY(QStringList colorTagNames READ colorTagNames CONSTANT)
public:
    Q_INVOKABLE QVariantMap layerComps() const;
    Q_INVOKABLE QString applyLayerComp(quint32 id);
    Q_INVOKABLE QString restoreLayerCompState();
    Q_INVOKABLE QString editLayerComp(quint32 id, const QString &name, const QString &comment);
    Q_INVOKABLE QString removeLayerComp(quint32 id);
    Q_INVOKABLE QVariantMap createLayerComp(const QString &name, const QString &comment, quint32 captured);
    Q_INVOKABLE QString updateLayerComp(quint32 id);
    QString filterText() const { return m_filterText; }
    void setFilterText(const QString &text);
    int filterTag() const { return m_filterTag; }
    void setFilterTag(int tag);
    bool filtering() const { return !m_filterText.isEmpty() || m_filterTag > 0; }
    int selectedColorTag() const { const int id = idAt(selectedRow()); return id >= 0 ? oma_layer_get_color_tag(id) : 0; }
    QStringList colorTagNames() const;
    Q_INVOKABLE QColor colorTagColor(int tag) const;
    Q_INVOKABLE void setColorTag(int row, int tag);
    Q_INVOKABLE void setSelectedColorTag(int tag) { setColorTag(selectedRow(), tag); }
    enum Roles {
        LayerNameRole = Qt::UserRole + 1,
        LayerDepthRole,
        LayerIsGroupRole,
        LayerVisibleRole,
        LayerOpacityRole,
        LayerSelectedRole,
        LayerExpandedRole,
        LayerIdRole,
        LayerIsFilterRole,      // row is a layer effect under its layer
        LayerFilterIndexRole,   // effect index on that layer (-1 for layers)
        LayerFxCountRole,       // effects on this layer (0 for effect rows)
        LayerFxMaskRole,        // effect row carries a non-empty filter mask
        LayerHasMaskRole,       // layer carries a layer mask
        LayerMaskEditRole,      // the mask is the paint target
        LayerMaskApplyRole,     // mask enabled
        LayerMaskShowRole,      // mask viewed alone
        LayerLockAlphaRole,
        LayerLockPixelsRole,
        LayerLockPositionRole,
        LayerIsVectorRole,      // live shape (vector) layer
        LayerColorTagRole,      // colour label, 0 none
        LayerIsClippedRole,
        LayerIsClippingBaseRole,
        LayerIsAdjustmentRole,
        LayerIsSmartRole,
        LayerSmartLinkRole,
        LayerSmartStatusRole,
        LayerThumbRevisionRole, // the layer's content revision: thumbnails key on it
    };

    explicit LayersModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int selectedRow() const;
    bool hasSelection() const { return selectedRow() >= 0; }
    double selectedOpacity() const;
    void setSelectedOpacity(double opacity);
    Q_INVOKABLE void finishValueEdit() { oma_history_finish_merge(); }
    double selectedFill() const { return oma_layer_get_fill(idAt(selectedRow())); }
    void setSelectedFill(double fill) { if (!filterRowSelected()) oma_layers_set_fill(fill); }
    QStringList blendModeNames() const;
    int selectedBlendIndex() const;
    void setSelectedBlendIndex(int i);

    // mode 0 replaces the selection, 1 toggles the row (Ctrl), 2 selects
    // every layer between the last plain click and this row (Shift)
    Q_INVOKABLE void select(int row, int mode = 0);
    Q_INVOKABLE int selectedContextRow() const;
    Q_INVOKABLE QVariantMap prepareContextRow(int row);
    Q_INVOKABLE void selectStep(int direction, bool extend = false);
    int selectedCount() const { return oma_layers_selected_count(); }
    // Layer ▸ Align / Distribute; edge as in oma_layers_align
    Q_INVOKABLE int alignSelected(int edge) { return oma_layers_align(edge); }
    Q_INVOKABLE int distributeSelected(int edge) { return oma_layers_distribute(edge); }
    Q_INVOKABLE void setLayerVisible(int row, bool visible);
    bool hasGroups() const;
    Q_INVOKABLE void toggleExpanded(int row);
    Q_INVOKABLE void setAllGroupsExpanded(bool expanded);
    Q_INVOKABLE int revealSelectedLayer();
    Q_INVOKABLE void newLayer();
    // Layer ▸ New Fill Layer: 0 solid colour, 1 gradient, 2 pattern
    Q_INVOKABLE void newFillLayer(int kind) { oma_layer_new_fill(kind); }
    Q_INVOKABLE void removeSelected();
    Q_INVOKABLE void addAlphaToSelected();
    Q_INVOKABLE void renameLayer(int row, const QString &name);
    Q_INVOKABLE int idAt(int row) const;
    // Drag-reorder in the panel: drop the layer at fromRow BEFORE row
    // toRow (toRow == rowCount drops it under everything), or INTO the
    // group at toRow as its first child. Effect rows never move.
    Q_INVOKABLE bool moveRow(int fromRow, int toRow, bool into);
    // the reference editor’s Bring to Front / Send to Back: the ends of the layer's
    // own group (one undo step through oma_layer_reorder)
    Q_INVOKABLE void toFrontSelected();
    Q_INVOKABLE void toBackSelected();
    Q_INVOKABLE void raiseSelected();
    Q_INVOKABLE void lowerSelected();
    Q_INVOKABLE void groupSelected();
    bool selectedIsClipped() const { return oma_layer_is_clipped(idAt(selectedRow())) != 0; }
    Q_INVOKABLE void toggleClipping() { if (!filterRowSelected()) oma_layer_toggle_clipping(); }
    Q_INVOKABLE void ungroupSelected() { if (!filterRowSelected()) oma_layer_ungroup_selected(); }
    Q_INVOKABLE void layerViaCopy(bool cut) { if (!filterRowSelected()) oma_layer_via_selection(cut); }
    Q_INVOKABLE void mergeSelected() { if (!filterRowSelected()) oma_layer_merge_selected(); }
    Q_INVOKABLE void mergeVisible() { oma_layer_merge_visible(); }
    Q_INVOKABLE void stampSelected() { if (!filterRowSelected()) oma_layer_stamp_selected(); }
    Q_INVOKABLE void stampVisible() { oma_layer_stamp_visible(); }
    Q_INVOKABLE void duplicateSelected();
    // locks of the selected layer: which 0 transparency, 1 pixels, 2 position
    Q_INVOKABLE bool selectedLock(int which) const;
    Q_INVOKABLE void setSelectedLock(int which, bool on);
    // layer mask of the selected layer (PSD Layer ▸ Layer Mask)
    bool selectedHasMask() const;
    bool selectedMaskApply() const { const int id = idAt(selectedRow()); return id >= 0 && oma_layer_mask_get_apply(id) != 0; }
    bool selectedMaskShow() const { const int id = idAt(selectedRow()); return id >= 0 && oma_layer_mask_get_show(id) != 0; }
    Q_INVOKABLE void maskAdd(int type);            // 0 reveal, 1 hide, 2 selection, 3 alpha
    Q_INVOKABLE void maskRemove(bool apply);
    Q_INVOKABLE void setMaskEdit(int row, bool on); // click the mask / layer thumbnail
    Q_INVOKABLE void toggleMaskApply();
    Q_INVOKABLE void toggleMaskShow();
    // shape (vector) layer options of the selected layer
    bool selectedIsVector() const { const int id = idAt(selectedRow()); return id >= 0 && oma_layer_is_vector(id) != 0; }
    bool selectedIsGroup() const { const int id = idAt(selectedRow()); return id >= 0 && oma_layer_is_group(id) != 0 && !oma_layer_is_adjustment(id) && !oma_layer_is_smart(id); }
    bool selectedIsAdjustment() const { return oma_layer_is_adjustment(idAt(selectedRow())) != 0; }
    bool selectedIsSmart() const { return oma_layer_is_smart(idAt(selectedRow())) != 0; }
    QString selectedSmartLink() const { return QString::fromUtf8(oma_smart_link_path(idAt(selectedRow()))); }
    int selectedSmartStatus() const { return oma_smart_link_status(idAt(selectedRow())); }
    Q_INVOKABLE bool vectorFill() const { const int id = idAt(selectedRow()); return id >= 0 && oma_vector_get_fill(id) != 0; }
    Q_INVOKABLE bool vectorStroke() const { const int id = idAt(selectedRow()); return id >= 0 && oma_vector_get_stroke(id) != 0; }
    Q_INVOKABLE double vectorStrokeWidth() const { const int id = idAt(selectedRow()); return id >= 0 ? oma_vector_get_stroke_width(id) : 0; }
    Q_INVOKABLE QColor vectorColor(int which) const;
    Q_INVOKABLE void setVectorFill(bool on) { const int id = idAt(selectedRow()); if (id >= 0) oma_vector_set_fill(id, on ? 1 : 0); }
    Q_INVOKABLE void setVectorStroke(bool on) { const int id = idAt(selectedRow()); if (id >= 0) oma_vector_set_stroke(id, on ? 1 : 0); }
    Q_INVOKABLE void setVectorStrokeWidth(double px) { const int id = idAt(selectedRow()); if (id >= 0) oma_vector_set_stroke_width(id, px); }
    Q_INVOKABLE void setVectorColor(int which, const QColor &c) { const int id = idAt(selectedRow()); if (id >= 0) oma_vector_set_color(id, which, c.redF(), c.greenF(), c.blueF()); }
    Q_INVOKABLE void rasterizeSelected() { const int id = idAt(selectedRow()); if (id >= 0) oma_vector_rasterize(id); }
    // layer effects (non-destructive filters shown as rows under a layer)
    bool selectedHasFilters() const;
    bool filterRowSelected() const;
    int selectedStyleCount() const { const int id = idAt(selectedRow()); return id >= 0 ? oma_style_count(id) : 0; }
    Q_INVOKABLE void mergeFilters();
    // filter mask of the chosen effect row (PSD Smart Filter mask)
    Q_INVOKABLE void maskSelectedFromSelection();
    Q_INVOKABLE void maskSelectedClear();
    bool selectedSharedFilterMask() const { return filterRowSelected() && oma_layer_filter_mask_get_enabled(m_fxLayer, m_fxIndex) >= 0; }
    bool selectedFilterMaskEnabled() const { return selectedSharedFilterMask() && oma_layer_filter_mask_get_enabled(m_fxLayer, m_fxIndex) > 0; }
    bool selectedFilterMaskLinked() const { return selectedSharedFilterMask() && oma_layer_filter_mask_get_linked(m_fxLayer, m_fxIndex) > 0; }
    void setSelectedFilterMaskEnabled(bool on) { if (filterRowSelected()) oma_layer_filter_mask_set_enabled(m_fxLayer, m_fxIndex, on); }
    void setSelectedFilterMaskLinked(bool on) { if (filterRowSelected()) oma_layer_filter_mask_set_linked(m_fxLayer, m_fxIndex, on); }
    int revision() const { return m_revision; }
    // after a stroke: pixels changed but no layer signal fired
    Q_INVOKABLE void touchThumbnails();

public slots:
    // The engine's layers-changed callback lands here (queued): rebuilds
    // are never run from inside an engine signal.
    void scheduleRebuild();
    void rebuild();

signals:
    void layersChanged();
    void filterChanged();

private:
    struct Row { int id; int depth; bool group; int fx; int parent; int pos; };   // fx: -1 layer, else effect index; parent -1 = top; pos = index in parent

    void appendTree(QVector<Row> &out, int id, int depth, int parent = -1, int pos = 0);

    QVector<Row> m_rows;
    int          m_fxLayer = -1;  // the "current" effect row (panel selection)
    int          m_fxIndex = -1;
    bool         m_rebuildQueued = false;
    int          m_nameCounter   = 0;
    int          m_revision      = 0;
public:
private:
    int rowForLayer(int id) const;
    int          m_anchorLayer   = -1;   // the last plain click, for Shift ranges
    QString      m_filterText;
    int          m_filterTag     = 0;
    bool rowMatches(const Row &r) const;
};

// Serves "image://layerthumb/<layerId>?<revision>" for the panel.
// Requests stay on the GUI thread: that is Qt's default for Image
// providers, and no Image in the panel may ever set asynchronous: true —
// the engine is single-threaded and must not be called from a loader
// thread.
class LayerThumbProvider : public QQuickImageProvider {
public:
    LayerThumbProvider();
    QImage requestImage(const QString &id, QSize *size,
                        const QSize &requestedSize) override;
};
