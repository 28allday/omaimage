#include "layersmodel.h"
#include "colourpipeline.h"
#include "../core/api/bridge.h"
#include "../core/api/toolstack.h"
#include <algorithm>
#include <QMetaObject>
#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

QVariantMap LayersModel::layerComps() const
{
    char *text=oma_layer_comps_json();
    auto result=QJsonDocument::fromJson(QByteArray(text)).object().toVariantMap();
    result["documentId"]=oma_docs_id(oma_docs_current());
    oma_free(text);return result;
}

QString LayersModel::applyLayerComp(quint32 id)
{
    char *message=nullptr;const int failed=oma_layer_comp_apply(id,&message);
    const QString error=failed ? (message ? QString::fromUtf8(message):tr("Could not apply the layer comp.")):QString{};
    oma_free(message);return error;
}

QString LayersModel::restoreLayerCompState()
{
    char *message=nullptr;const int failed=oma_layer_comp_restore_last(&message);
    const QString error=failed ? (message ? QString::fromUtf8(message):tr("Could not restore Last Document State.")):QString{};
    oma_free(message);return error;
}

QString LayersModel::editLayerComp(quint32 id,const QString &name,const QString &comment)
{
    char *message=nullptr;const int failed=oma_layer_comp_edit(id,name.toUtf8().constData(),comment.toUtf8().constData(),&message);
    const QString error=failed ? (message ? QString::fromUtf8(message):tr("Could not edit the layer comp.")):QString{};
    oma_free(message);return error;
}

QString LayersModel::removeLayerComp(quint32 id)
{
    char *message=nullptr;const int failed=oma_layer_comp_remove(id,&message);
    const QString error=failed ? (message ? QString::fromUtf8(message):tr("Could not delete the layer comp.")):QString{};
    oma_free(message);return error;
}

QVariantMap LayersModel::createLayerComp(const QString &name,const QString &comment,quint32 captured)
{
    char *message=nullptr;unsigned int id=0;
    const int failed=oma_layer_comp_create(name.toUtf8().constData(),comment.toUtf8().constData(),captured,&id,&message);
    const QString error=failed ? (message ? QString::fromUtf8(message):tr("Could not create the layer comp.")):QString{};
    oma_free(message);return {{"id",id},{"error",error}};
}

QString LayersModel::updateLayerComp(quint32 id)
{
    char *message=nullptr;const int failed=oma_layer_comp_update(id,&message);
    const QString error=failed ? (message ? QString::fromUtf8(message):tr("Could not update the layer comp.")):QString{};
    oma_free(message);return error;
}

static void layersChangedThunk(void *self)
{
    // Fires from inside engine signals — only queue, never re-enter.
    QMetaObject::invokeMethod(static_cast<LayersModel *>(self),
                              "scheduleRebuild", Qt::QueuedConnection);
}

LayersModel::LayersModel(QObject *parent) : QAbstractListModel(parent)
{
    oma_layers_set_changed_handler(&layersChangedThunk, this);
    rebuild();
}

int LayersModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QHash<int, QByteArray> LayersModel::roleNames() const
{
    // "layer" prefixes keep the names clear of Item.visible etc. in QML.
    return {
        { LayerNameRole,     "layerName" },
        { LayerDepthRole,    "layerDepth" },
        { LayerIsGroupRole,  "layerIsGroup" },
        { LayerVisibleRole,  "layerVisible" },
        { LayerOpacityRole,  "layerOpacity" },
        { LayerSelectedRole, "layerSelected" },
        { LayerExpandedRole, "layerExpanded" },
        { LayerIdRole,       "layerId" },
        { LayerIsFilterRole,    "layerIsFilter" },
        { LayerFilterIndexRole, "layerFilterIndex" },
        { LayerFxCountRole,     "layerFxCount" },
        { LayerFxMaskRole,      "layerFxMask" },
        { LayerHasMaskRole,     "layerHasMask" },
        { LayerMaskEditRole,    "layerMaskEdit" },
        { LayerMaskApplyRole,   "layerMaskApply" },
        { LayerMaskShowRole,    "layerMaskShow" },
        { LayerLockAlphaRole,   "layerLockAlpha" },
        { LayerLockPixelsRole,  "layerLockPixels" },
        { LayerLockPositionRole, "layerLockPosition" },
        { LayerIsVectorRole,    "layerIsVector" },
        { LayerColorTagRole,    "layerColorTag" },
        { LayerIsClippedRole, "layerIsClipped" },
        { LayerIsClippingBaseRole, "layerIsClippingBase" },
        { LayerIsAdjustmentRole, "layerIsAdjustment" },
        { LayerIsSmartRole, "layerIsSmart" },
        { LayerSmartLinkRole, "layerSmartLink" },
        { LayerThumbRevisionRole, "layerThumbRevision" },
        { LayerSmartStatusRole, "layerSmartStatus" },
    };
}

QVariant LayersModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size()) return {};
    const Row &r = m_rows[index.row()];
    if (r.fx >= 0) {   // a layer effect row
        switch (role) {
        case LayerNameRole:        return QString::fromUtf8(oma_layer_filter_name(r.id, r.fx));
        case LayerDepthRole:       return r.depth;
        case LayerIsGroupRole:     return false;
        case LayerVisibleRole:     return oma_layer_filter_get_visible(r.id, r.fx) != 0;
        case LayerOpacityRole:     return oma_layer_filter_get_opacity(r.id, r.fx);
        case LayerSelectedRole:    return filterRowSelected() && r.id == m_fxLayer && r.fx == m_fxIndex;
        case LayerExpandedRole:    return false;
        case LayerIdRole:          return r.id;
        case LayerIsFilterRole:    return true;
        case LayerFilterIndexRole: return r.fx;
        case LayerFxCountRole:     return 0;
        case LayerFxMaskRole:      return oma_layer_filter_has_mask(r.id, r.fx) != 0;
        case LayerHasMaskRole: case LayerMaskEditRole: case LayerMaskApplyRole:
        case LayerMaskShowRole: case LayerLockAlphaRole: case LayerLockPixelsRole:
        case LayerLockPositionRole: case LayerIsVectorRole:
        case LayerIsClippedRole: case LayerIsClippingBaseRole: case LayerIsAdjustmentRole: case LayerIsSmartRole: return false;
        case LayerSmartLinkRole: return QString{};
        case LayerSmartStatusRole: return OMA_SMART_LINK_EMBEDDED;
        case LayerThumbRevisionRole: return 0;
        case LayerColorTagRole:    return 0;
        }
        return {};
    }
    switch (role) {
    case LayerIsFilterRole:    return false;
    case LayerIsAdjustmentRole: return oma_layer_is_adjustment(r.id) != 0;
    case LayerIsSmartRole: return oma_layer_is_smart(r.id) != 0;
    case LayerSmartLinkRole: return QString::fromUtf8(oma_smart_link_path(r.id));
    // Groups show a folder icon. Their mask preview follows panel refreshes
    // without hashing the pixels of every layer inside the group.
    case LayerThumbRevisionRole: return r.group ? qulonglong(m_revision) : qulonglong(oma_layer_content_revision(r.id));
    case LayerSmartStatusRole: return oma_smart_link_status(r.id);
    case LayerFilterIndexRole: return -1;
    case LayerFxCountRole:     return oma_layer_is_adjustment(r.id) ? 0 : oma_layer_filter_count(r.id);
    case LayerNameRole:     return QString::fromUtf8(oma_layer_name(r.id));
    case LayerDepthRole:    return r.depth;
    case LayerIsGroupRole:  return r.group;
    case LayerVisibleRole:  return oma_layer_get_visible(r.id) != 0;
    case LayerOpacityRole:  return oma_layer_get_opacity(r.id);
    case LayerSelectedRole: return oma_layer_is_selected(r.id) != 0;
    case LayerExpandedRole: return r.group && (filtering() || !oma_layer_group_collapsed(r.id));
    case LayerIdRole:       return r.id;
    case LayerFxMaskRole:   return false;
    case LayerHasMaskRole:  return oma_layer_has_mask(r.id) != 0;
    case LayerMaskEditRole: return oma_layer_mask_get_edit(r.id) != 0;
    case LayerMaskApplyRole: return oma_layer_mask_get_apply(r.id) != 0;
    case LayerMaskShowRole: return oma_layer_mask_get_show(r.id) != 0;
    case LayerLockAlphaRole:    return oma_layer_get_lock(r.id, 0) != 0;
    case LayerLockPixelsRole:   return oma_layer_get_lock(r.id, 1) != 0;
    case LayerLockPositionRole: return oma_layer_get_lock(r.id, 2) != 0;
    case LayerIsVectorRole:     return oma_layer_is_vector(r.id) != 0;
    case LayerColorTagRole:     return oma_layer_get_color_tag(r.id);
    case LayerIsClippedRole: return oma_layer_is_clipped(r.id) != 0;
    case LayerIsClippingBaseRole: return oma_layer_is_clipping_base(r.id) != 0;
    }
    return {};
}

QStringList LayersModel::colorTagNames() const
{
    return { tr("None"), tr("Blue"), tr("Green"), tr("Yellow"), tr("Orange"),
             tr("Brown"), tr("Red"), tr("Violet"), tr("Gray") };
}

QColor LayersModel::colorTagColor(int tag) const
{
    // the engine's own label colours, so a document reads
    // the same in either application
    static const QColor colours[] = { QColor(), QColor(84, 102, 159), QColor(111, 143, 48),
        QColor(225, 182, 41), QColor(224, 107, 30), QColor(120, 78, 42),
        QColor(199, 46, 42), QColor(119, 58, 156), QColor(120, 120, 120) };
    return tag > 0 && tag <= 8 ? colours[tag] : QColor();
}

void LayersModel::setColorTag(int row, int tag)
{
    const int id = idAt(row);
    if (id < 0 || (row >= 0 && row < m_rows.size() && m_rows[row].fx >= 0)) return;
    oma_layer_set_color_tag(id, tag);
}

void LayersModel::setFilterText(const QString &text)
{
    if (m_filterText == text) return;
    m_filterText = text;
    emit filterChanged();
    rebuild();
}

void LayersModel::setFilterTag(int tag)
{
    const int clamped = qBound(0, tag, 8);
    if (m_filterTag == clamped) return;
    m_filterTag = clamped;
    emit filterChanged();
    rebuild();
}

bool LayersModel::rowMatches(const Row &r) const
{
    if (r.fx >= 0) return false;
    if (m_filterTag > 0 && oma_layer_get_color_tag(r.id) != m_filterTag) return false;
    return m_filterText.isEmpty() ||
           QString::fromUtf8(oma_layer_name(r.id)).contains(m_filterText, Qt::CaseInsensitive);
}

void LayersModel::duplicateSelected()
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_duplicate(id);
}

bool LayersModel::selectedLock(int which) const
{
    const int id = idAt(selectedRow());
    return id >= 0 && oma_layer_get_lock(id, which) != 0;
}

void LayersModel::setSelectedLock(int which, bool on)
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_set_lock(id, which, on ? 1 : 0);
}

bool LayersModel::selectedHasMask() const
{
    const int id = idAt(selectedRow());
    return id >= 0 && oma_layer_has_mask(id) != 0;
}

QColor LayersModel::vectorColor(int which) const
{
    const int id = idAt(selectedRow());
    double r = 0, g = 0, b = 0;
    if (id < 0 || oma_vector_get_color(id, which, &r, &g, &b) != 0) return QColor();
    return QColor::fromRgbF(r, g, b);
}

void LayersModel::maskAdd(int type)
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_mask_add(id, type);
}

void LayersModel::maskRemove(bool apply)
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_mask_remove(id, apply ? 1 : 0);
}

void LayersModel::setMaskEdit(int row, bool on)
{
    const int id = idAt(row);
    if (id < 0 || m_rows[row].fx >= 0) return;
    select(row);
    oma_layer_mask_set_edit(id, on ? 1 : 0);
}

void LayersModel::toggleMaskApply()
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_mask_set_apply(id, oma_layer_mask_get_apply(id) ? 0 : 1);
}

void LayersModel::toggleMaskShow()
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_mask_set_show(id, oma_layer_mask_get_show(id) ? 0 : 1);
}

int LayersModel::idAt(int row) const
{
    return row >= 0 && row < m_rows.size() ? m_rows[row].id : -1;
}

int LayersModel::rowForLayer(int id) const
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].id == id && m_rows[i].fx < 0) return i;
    return -1;
}

int LayersModel::selectedRow() const
{
    for (int i = 0; i < m_rows.size(); i++)
        if (m_rows[i].fx < 0 && oma_layer_is_selected(m_rows[i].id)) return i;
    return -1;
}

bool LayersModel::selectedHasFilters() const
{
    const int id = idAt(selectedRow());
    return id >= 0 && oma_layer_filter_count(id) > 0;
}

bool LayersModel::filterRowSelected() const
{
    return m_fxLayer >= 0 && m_fxIndex >= 0 &&
           oma_layer_selected_id() == m_fxLayer && oma_layers_selected_count() == 1 &&
           m_fxIndex < oma_layer_filter_count(m_fxLayer);
}

void LayersModel::mergeFilters()
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_filter_merge_all(id);
}

void LayersModel::maskSelectedFromSelection()
{
    if (filterRowSelected()) oma_layer_filter_mask_from_selection(m_fxLayer, m_fxIndex);
}

void LayersModel::maskSelectedClear()
{
    if (filterRowSelected()) oma_layer_filter_mask_clear(m_fxLayer, m_fxIndex);
}

// The header's blend / opacity controls act on the current effect row
// when one is chosen (the reference editor’s smart-filter blending options), else
// on the selected layer.
double LayersModel::selectedOpacity() const
{
    if (filterRowSelected()) return oma_layer_filter_get_opacity(m_fxLayer, m_fxIndex);
    const int id = idAt(selectedRow());
    return id >= 0 ? oma_layer_get_opacity(id) : 1.0;
}

void LayersModel::setSelectedOpacity(double opacity)
{
    if (filterRowSelected()) { oma_layer_filter_set_opacity(m_fxLayer, m_fxIndex, opacity); return; }
    const int id = idAt(selectedRow());
    if (id < 0) return;
    oma_layer_set_opacity(id, opacity);
}

QStringList LayersModel::blendModeNames() const
{
    QStringList names;
    const int n = oma_blend_mode_count();
    for (int i = 0; i < n; i++)
        names << QString::fromUtf8(oma_blend_mode_name(i));
    return names;
}

int LayersModel::selectedBlendIndex() const
{
    if (filterRowSelected()) return oma_layer_filter_get_blend_index(m_fxLayer, m_fxIndex);
    const int id = idAt(selectedRow());
    // an exotic legacy mode (from an XCF) reports -1; the combo shows blank
    return id >= 0 ? oma_layer_get_blend_index(id) : 0;
}

void LayersModel::setSelectedBlendIndex(int i)
{
    if (filterRowSelected()) {
        if (i >= 0 && i != oma_layer_filter_get_blend_index(m_fxLayer, m_fxIndex))
            oma_layer_filter_set_blend_index(m_fxLayer, m_fxIndex, i);
        return;
    }
    const int id = idAt(selectedRow());
    if (id < 0 || i < 0) return;
    if (i == oma_layer_get_blend_index(id)) return;
    oma_layer_set_blend_index(id, i);
}

void LayersModel::selectStep(int direction, bool extend)
{
    if (!direction || m_rows.isEmpty() || oma_ts_edit_pending()) return;
    const int step = direction < 0 ? -1 : 1;
    int row = selectedRow();
    if (extend) for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].fx < 0 && oma_layer_is_selected(m_rows[i].id))
            row = row < 0 ? i : step < 0 ? qMin(row, i) : qMax(row, i);
    for (int next = row + step; next >= 0 && next < m_rows.size(); next += step)
        if (m_rows[next].fx < 0) { select(next, extend ? 2 : 0); return; }
}

void LayersModel::select(int row, int mode)
{
    const int id = idAt(row);
    if (id < 0) return;
    if (mode != 0 && m_rows[row].fx < 0) {
        // Ctrl toggles this layer in the set; Shift selects the span of
        // layer rows between the anchor and here. Effect rows never join.
        QVector<int> ids;
        if (mode == 1) {
            for (int i = 0; i < oma_layers_selected_count(); i++) ids.append(oma_layers_selected_at(i));
            if (ids.contains(id)) { if (ids.size() > 1) ids.removeAll(id); }
            else ids.append(id);
        } else {
            int from = rowForLayer(m_anchorLayer);
            if (from < 0) from = selectedRow();
            if (from < 0) from = row;
            for (int i = qMin(from, row); i <= qMax(from, row); i++)
                if (m_rows[i].fx < 0) ids.append(m_rows[i].id);
        }
        m_fxLayer = m_fxIndex = -1; oma_layer_filter_mask_edit_clear();
        if (!ids.isEmpty()) oma_layers_set_selected(ids.constData(), ids.size());
        return;
    }
    if (m_rows[row].fx < 0) m_anchorLayer = id;
    if (m_rows[row].fx >= 0) {
        // an effect row: its layer becomes the selected layer (as in
        // PSD) and the row is remembered for delete / merge
        m_fxLayer = id; m_fxIndex = m_rows[row].fx;
        oma_layer_filter_mask_edit_set(id, m_fxIndex);   // paint target = this mask
        if (!oma_layer_is_selected(id) || oma_layers_selected_count() > 1) oma_layer_select(id);   // rebuilds
        else { emit dataChanged(index(0), index(m_rows.size() - 1)); emit layersChanged(); }
        return;
    }
    const bool hadFx = m_fxLayer >= 0;
    m_fxLayer = m_fxIndex = -1; oma_layer_filter_mask_edit_clear();
    // a plain click on one of several selected layers narrows to it
    if (!oma_layer_is_selected(id) || oma_layers_selected_count() > 1) oma_layer_select(id);
    else if (hadFx) { emit dataChanged(index(0), index(m_rows.size() - 1)); emit layersChanged(); }
}

int LayersModel::selectedContextRow() const
{
    if (!filterRowSelected()) return selectedRow();
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].id == m_fxLayer && m_rows[i].fx == m_fxIndex) return i;
    return -1;
}

QVariantMap LayersModel::prepareContextRow(int row)
{
    if (row < 0 || row >= m_rows.size()) return {};
    // Selection can rebuild the model. Keep the identity, not a delegate or
    // reference into m_rows. A filter and its owning layer share a layer ID.
    const Row r = m_rows[row];
    const bool effect = r.fx >= 0;
    if (effect || filterRowSelected() || !oma_layer_is_selected(r.id))
        select(row);
    if (idAt(row) != r.id || m_rows[row].fx != r.fx || !oma_layer_is_selected(r.id) ||
        (effect && (!filterRowSelected() || m_fxIndex != r.fx))) return {};

    // Search hides siblings and collapsed groups hide children. Availability
    // follows the underlying stack, not the number of rows on screen.
    const int count = effect ? oma_layer_filter_count(r.id)
                             : r.parent < 0 ? oma_layer_top_count() : oma_layer_child_count(r.parent);
    // Effects are listed as styles, the shared Smart Filters mask, then
    // individual filters. Only the last set can be reordered.
    const int styles = effect ? oma_style_count(r.id) : 0;
    const bool style = effect && r.fx < styles;
    const bool header = effect && r.fx == styles;
    const int position = effect ? r.fx : r.pos;
    const int background = effect || r.parent >= 0 ? -1 : oma_layer_background_id();
    const int movableCount = count - (background >= 0 ? 1 : 0);
    return {{QStringLiteral("row"), row}, {QStringLiteral("layerId"), r.id}, {QStringLiteral("filter"), r.fx},
            {QStringLiteral("shown"), data(index(row), LayerVisibleRole)},
            {QStringLiteral("style"), style}, {QStringLiteral("filterHeader"), header},
            {QStringLiteral("filterMask"), header && oma_layer_filter_has_mask(r.id, r.fx)},
            {QStringLiteral("background"), r.id == background},
            {QStringLiteral("canGroup"), !effect && oma_layer_can_group_selected()},
            {QStringLiteral("hasBelow"), !effect && position + 1 < count},
            {QStringLiteral("canRaise"), r.id != background && position > (effect ? styles + 1 : 0)},
            {QStringLiteral("canLower"), !style && !header && position + 1 < movableCount},
            {QStringLiteral("canDelete"), effect ? !header : r.parent >= 0 || count > 1}};
}

void LayersModel::setLayerVisible(int row, bool visible)
{
    const int id = idAt(row);
    if (id < 0) return;
    if (m_rows[row].fx >= 0) { oma_layer_filter_set_visible(id, m_rows[row].fx, visible ? 1 : 0); return; }
    oma_layer_set_visible(id, visible ? 1 : 0);
}

bool LayersModel::hasGroups() const
{
    return std::any_of(m_rows.cbegin(), m_rows.cend(), [](const Row &row) { return row.group; });
}

void LayersModel::toggleExpanded(int row)
{
    const int id = idAt(row);
    if (id < 0 || !m_rows[row].group || filtering()) return;
    oma_layer_set_group_expanded(id, oma_layer_group_collapsed(id));
    rebuild();
}

void LayersModel::setAllGroupsExpanded(bool expanded)
{
    if (filtering()) return;
    oma_layer_set_group_expanded(-1, expanded);
    rebuild();
}

int LayersModel::revealSelectedLayer()
{
    if (filtering()) return -1;
    const int id = oma_layer_selected_id();
    oma_layer_reveal_in_panel(id);
    rebuild();
    return rowForLayer(id);
}

void LayersModel::newLayer()
{
    const QByteArray name = "Layer " + QByteArray::number(++m_nameCounter);
    oma_layer_new(name.constData());
}

void LayersModel::removeSelected()
{
    if (filterRowSelected()) {   // a current effect row: delete the effect
        const int l = m_fxLayer, i = m_fxIndex;
        m_fxLayer = m_fxIndex = -1; oma_layer_filter_mask_edit_clear();
        oma_layer_filter_remove(l, i);
        return;
    }
    // PSD greys out deleting the only layer; do the same.
    const int row = selectedRow();
    if (row < 0 || (m_rows[row].parent < 0 && oma_layer_top_count() <= 1)) return;
    const int id = idAt(row);
    if (id >= 0) oma_layer_remove(id);
}

void LayersModel::addAlphaToSelected()
{
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_add_alpha(id);
}

void LayersModel::renameLayer(int row, const QString &name)
{
    const int id = idAt(row);
    const QString trimmed = name.trimmed();
    if (id < 0 || trimmed.isEmpty()) return;
    oma_layer_rename(id, trimmed.toUtf8().constData());
}

bool LayersModel::moveRow(int fromRow, int toRow, bool into)
{
    if (fromRow < 0 || fromRow >= m_rows.size() || m_rows[fromRow].fx >= 0) return false;
    if (toRow < 0 || toRow > m_rows.size()) return false;
    const Row src = m_rows[fromRow];
    int parent, index;
    if (into) {
        if (toRow >= m_rows.size() || !m_rows[toRow].group || m_rows[toRow].fx >= 0) return false;
        parent = m_rows[toRow].id; index = 0;
    } else if (toRow == m_rows.size()) {
        parent = -1; index = oma_layer_top_count();
    } else {
        const Row &t = m_rows[toRow];
        parent = t.parent; index = t.pos;
        if (t.id == src.id) return false;
    }
    // the index is the final slot: leaving the same parent from above
    // the target shifts everything below it up by one
    if (parent == src.parent && src.pos < index) index--;
    if (parent == src.parent && index == src.pos) return false;
    if (oma_layer_reorder(src.id, parent, index) != 0) return false;
    oma_layer_select(src.id);
    rebuild();
    return true;
}

void LayersModel::toFrontSelected()
{
    const int row = selectedRow();
    if (row < 0 || filterRowSelected()) return;
    const Row &r = m_rows[row];
    if (oma_layer_reorder(r.id, r.parent, 0) == 0) rebuild();
}

void LayersModel::toBackSelected()
{
    const int row = selectedRow();
    if (row < 0 || filterRowSelected()) return;
    const Row &r = m_rows[row];
    // The lowest movable slot is immediately above a protected Background.
    const int n = r.parent < 0 ? oma_layer_top_count() - (oma_layer_background_id() >= 0 ? 1 : 0)
                               : oma_layer_child_count(r.parent);
    if (r.pos >= n - 1) return;
    if (oma_layer_reorder(r.id, r.parent, n - 1) == 0) rebuild();
}

void LayersModel::raiseSelected()
{
    if (filterRowSelected()) {   // effect row: up the list; the row index follows it
        if (oma_layer_filter_raise(m_fxLayer, m_fxIndex) == 0) m_fxIndex--;
        return;
    }
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_raise(id);
}

void LayersModel::lowerSelected()
{
    if (filterRowSelected()) {
        if (oma_layer_filter_lower(m_fxLayer, m_fxIndex) == 0) m_fxIndex++;
        return;
    }
    const int id = idAt(selectedRow());
    if (id >= 0) oma_layer_lower(id);
}

void LayersModel::groupSelected()
{
    if (hasSelection() && !filterRowSelected()) oma_layer_group_selected();
}

void LayersModel::scheduleRebuild()
{
    if (m_rebuildQueued) return;
    m_rebuildQueued = true;
    QMetaObject::invokeMethod(this, "rebuild", Qt::QueuedConnection);
}


void LayersModel::appendTree(QVector<Row> &out, int id, int depth, int parent, int pos)
{
    const bool adjustment = oma_layer_is_adjustment(id) != 0;
    const bool group = oma_layer_is_group(id) != 0 && !adjustment && !oma_layer_is_smart(id);
    out.append({ id, depth, group, -1, parent, pos });
    if (group && !filtering() && oma_layer_group_collapsed(id)) return;
    // effect rows for every layer, groups included (the engine applies
    // Smart Filters to a group's composite): they sit right under the
    // layer's own row, above a group's children
    const int nfx = adjustment ? 0 : oma_layer_filter_count(id);
    for (int i = 0; i < nfx; i++) out.append({ id, depth, false, i, parent, pos });
    if (group) {
        const int n = oma_layer_child_count(id);
        for (int i = 0; i < n; i++)
            appendTree(out, oma_layer_child_at(id, i), depth + 1, id, i);
    }
}

void LayersModel::touchThumbnails()
{
    m_revision++;
    emit layersChanged();
}

void LayersModel::rebuild()
{
    m_rebuildQueued = false;
    m_revision++;
    QVector<Row> rows;
    const int n = oma_layer_top_count();
    for (int i = 0; i < n; i++)
        appendTree(rows, oma_layer_top_at(i), 0, -1, i);
    if (filtering()) {
        // keep a matching layer, its effect rows, and every group above a
        // kept row; drop the rest
        QVector<bool> keep(rows.size(), false);
        for (int i = 0; i < rows.size(); i++) {
            if (rows[i].fx >= 0 || !rowMatches(rows[i])) continue;
            keep[i] = true;
            for (int j = i + 1; j < rows.size() && rows[j].fx >= 0 && rows[j].id == rows[i].id; j++) keep[j] = true;
            int depth = rows[i].depth;
            for (int j = i - 1; j >= 0 && depth > 0; j--)
                if (rows[j].fx < 0 && rows[j].group && rows[j].depth < depth) { keep[j] = true; depth = rows[j].depth; }
        }
        QVector<Row> kept;
        for (int i = 0; i < rows.size(); i++) if (keep[i]) kept.append(rows[i]);
        rows = kept;
    }
    // Engine actions (New Layer, canvas selection, undo) can change the
    // selection without going through select(). An effect belongs to the
    // header controls only while its owner is the sole selected layer.
    if (m_fxLayer >= 0 && !filterRowSelected()) {
        m_fxLayer = m_fxIndex = -1; oma_layer_filter_mask_edit_clear();
    }
    // The same rows in the same order (an opacity, visibility, selection,
    // name or move change) refresh in place: a reset would recreate every
    // delegate and re-render every thumbnail on the interface thread.
    bool same = rows.size() == m_rows.size();
    for (int i = 0; same && i < rows.size(); i++) {
        const Row &a = rows[i], &b = m_rows[i];
        same = a.id == b.id && a.depth == b.depth && a.group == b.group && a.fx == b.fx && a.parent == b.parent && a.pos == b.pos;
    }
    if (same) {
        if (!m_rows.isEmpty()) emit dataChanged(index(0), index(m_rows.size() - 1));
    } else {
        beginResetModel();
        m_rows = rows;
        endResetModel();
    }
    emit layersChanged();
}

LayerThumbProvider::LayerThumbProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage LayerThumbProvider::requestImage(const QString &id, QSize *size,
                                        const QSize &requestedSize)
{
    Q_UNUSED(requestedSize);
    static constexpr int MAXW = 64, MAXH = 44;   // 2x the on-screen well
    QString key = id.section(QLatin1Char('?'), 0, 0);
    const bool mask = key.startsWith(QLatin1Char('m'));
    if (mask) key.remove(0, 1);
    const int layerId = key.toInt();

    if (!mask) {
        // a group shows a folder: rendering its composite
        // for a well is a whole graph walk, tile by tile, on this thread
        QImage image = oma_layer_is_group(layerId) && !oma_layer_is_smart(layerId) && !oma_layer_is_adjustment(layerId)
            ? QImage() : ColourPipeline::instance()->layerThumbnail(layerId, MAXW, MAXH);
        if (image.isNull()) { image = QImage(1,1,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent); }
        if (size) *size = image.size();
        return image;
    }
    QByteArray buf(MAXW * MAXH * 4, 0);
    int w = 0, h = 0;
    QImage img;
    auto *dest = reinterpret_cast<unsigned char *>(buf.data());
    const int rc = mask ? oma_layer_mask_thumbnail(layerId, MAXW, MAXH, dest, &w, &h)
                        : oma_layer_thumbnail(layerId, MAXW, MAXH, dest, &w, &h);
    if (rc == 0 && w > 0 && h > 0) {
        img = QImage(reinterpret_cast<const uchar *>(buf.constData()),
                     w, h, w * 4, QImage::Format_ARGB32_Premultiplied).copy();
    } else {
        img = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
    }
    if (size) *size = img.size();
    return img;
}
