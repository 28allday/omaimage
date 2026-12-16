import QtQuick
import "ui"

Item {
    id: menus
    required property Item list
    parent: list
    anchors.fill: parent
    z: 5
    readonly property bool available: Engine.hasImage && !Engine.busy && !Engine.filterActive
                                      && !Engine.styleActive && !Engine.textEditing && !Documents.active
                                      && list.dragFrom < 0
    property var rowInfo: ({})
    property var activeMenu: null
    property int selectedCount: 0
    property int document: -1

    function openAt(p, keyboardRow) {
        if (!available) return false
        const point = list.mapToItem(list.contentItem, p.x, p.y)
        const row = keyboardRow === undefined ? list.indexAt(point.x, point.y) : keyboardRow
        const delegate = row >= 0 ? list.itemAtIndex(row) : null
        if (delegate && delegate.editing) return false
        const mask = delegate && keyboardRow === undefined && delegate.maskAt(p)
        const info = row >= 0 ? Layers.prepareContextRow(row) : {}
        if (row >= 0 && info.layerId === undefined) return false
        rowInfo = info
        document = Engine.currentDoc
        selectedCount = Layers.selectedCount
        activeMenu = row < 0 ? emptyMenu : info.filterHeader ? filterHeaderMenu : info.filter >= 0 ? effectMenu
                     : selectedCount > 1 ? multiMenu : mask ? maskMenu : layerMenu
        // Open away from the selected row. Let the menu clamp to the host
        // window if neither side fits in a small floating Layers panel.
        const scene = list.mapToItem(null, p.x, p.y)
        const host = list.Window.window
        const left = scene.x + activeMenu.width + 2 * Theme.s1 > host.width
        const above = scene.y + activeMenu.height + 2 * Theme.s1 > host.height
        const x = p.x + (left ? -activeMenu.width - Theme.s1 : Theme.s1)
        const y = p.y + (above ? -activeMenu.height - Theme.s1 : Theme.s1)
        activeMenu.popup(list, Math.round(x), Math.round(y))
        return true
    }
    function openSelected() {
        if (!available) return false
        const row = Layers.selectedContextRow()
        if (row >= 0) list.positionViewAtIndex(row, ListView.Contain)
        const item = row >= 0 ? list.itemAtIndex(row) : null
        return openAt(item ? item.mapToItem(list, item.width / 2, item.height / 2)
                           : Qt.point(list.width / 2, list.height / 2), row)
    }
    function rename(row, id) {
        const item = list.itemAtIndex(row)
        if (item && item.layerId === id && !item.layerIsFilter && Layers.selectedRow === row)
            item.beginRename()
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        enabled: menus.available
        onTapped: point => menus.openAt(point.position)
    }
    onAvailableChanged: if (!available && activeMenu) activeMenu.close()
    Connections {
        target: Layers
        enabled: !!menus.activeMenu && menus.activeMenu.visible
        function onModelAboutToBeReset() { menus.activeMenu.close() }
        function onLayersChanged() {
            const info = menus.rowInfo
            if (info.layerId === undefined) return
            if (menus.document !== Engine.currentDoc || Layers.selectedCount !== menus.selectedCount
                || Layers.idAt(info.row) !== info.layerId || Layers.filterRowSelected !== (info.filter >= 0)
                || (menus.selectedCount === 1 && Layers.selectedContextRow() !== info.row))
                menus.activeMenu.close()
        }
    }

    component ContextMenu: StyledMenu {
        modal: true
        dim: false
        margins: Theme.s1
    }
    component NewLayer: SMenuItem {
        text: qsTr("New Layer")
        shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+N"))
        onTriggered: Layers.newLayer()
    }
    component GroupLayers: SMenuItem {
        text: qsTr("Group Layers")
        enabled: !!menus.rowInfo.canGroup
        shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+G"))
        onTriggered: Layers.groupSelected()
    }

    ContextMenu {
        id: emptyMenu
        objectName: "layerEmptyMenu"
        NewLayer { objectName: "contextNewLayer" }
        LayerFillMenu {}
        LayerAdjustmentMenu {}
        SMenuItem { text: qsTr("New Artboard…"); onTriggered: Engine.requestDialog("new-artboard") }
        MenuSep {}
        SMenuItem { text: qsTr("Expand All Groups"); enabled: Layers.hasGroups && !Layers.filtering; onTriggered: Layers.setAllGroupsExpanded(true) }
        SMenuItem { text: qsTr("Collapse All Groups"); enabled: Layers.hasGroups && !Layers.filtering; onTriggered: Layers.setAllGroupsExpanded(false) }
    }
    ContextMenu {
        id: layerMenu
        objectName: "layerContextMenu"
        NewLayer {}
        SMenuItem {
            objectName: "contextDuplicateLayer"
            text: qsTr("Duplicate Layer")
            shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("duplicate-layer"))
            onTriggered: Layers.duplicateSelected()
        }
        SMenuItem {
            objectName: "contextRenameLayer"
            text: qsTr("Rename Layer…")
            onTriggered: Qt.callLater(menus.rename, menus.rowInfo.row, menus.rowInfo.layerId)
        }
        SMenuItem {
            objectName: "contextLayerVisibility"
            text: menus.rowInfo.shown ? qsTr("Hide Layer") : qsTr("Show Layer")
            onTriggered: Layers.setLayerVisible(menus.rowInfo.row, !menus.rowInfo.shown)
        }
        SMenuItem {
            objectName: "contextUnlockBackground"
            visible: !!menus.rowInfo.background
            height: visible ? implicitHeight : 0
            text: qsTr("Unlock Background")
            onTriggered: Layers.setSelectedLock(2, false)
        }
        SMenuItem {
            visible: Layers.selectedIsAdjustment
            height: visible ? implicitHeight : 0
            text: qsTr("Edit Adjustment…")
            onTriggered: Engine.filterEditExisting(menus.rowInfo.layerId, 0)
        }
        MenuSep {}
        StyledMenu {
            title: qsTr("Arrange")
            enabled: !!menus.rowInfo.canRaise || !!menus.rowInfo.canLower
            SMenuItem { text: qsTr("Bring to Front"); enabled: !!menus.rowInfo.canRaise; onTriggered: Layers.toFrontSelected() }
            SMenuItem { text: qsTr("Bring Forward"); enabled: !!menus.rowInfo.canRaise; onTriggered: Layers.raiseSelected() }
            SMenuItem { text: qsTr("Send Backward"); enabled: !!menus.rowInfo.canLower; onTriggered: Layers.lowerSelected() }
            SMenuItem { objectName: "contextToBack"; text: qsTr("Send to Back"); enabled: !!menus.rowInfo.canLower; onTriggered: Layers.toBackSelected() }
        }
        GroupLayers {}
        SMenuItem {
            text: qsTr("Ungroup Layers")
            shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+G"))
            visible: Layers.selectedIsGroup
            height: visible ? implicitHeight : 0
            onTriggered: Layers.ungroupSelected()
        }
        SMenuItem {
            text: Layers.selectedIsClipped ? qsTr("Release Clipping Mask") : qsTr("Create Clipping Mask")
            shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+G"))
            enabled: Layers.selectedIsClipped || !!menus.rowInfo.hasBelow
            onTriggered: Layers.toggleClipping()
        }
        LayerMaskMenu {}
        LayerStyleMenu { enabled: !Layers.selectedIsAdjustment }
        SmartObjectMenu {}
        MenuSep {}
        SMenuItem {
            objectName: "contextMergeLayer"
            text: Layers.selectedIsGroup ? qsTr("Merge Group") : qsTr("Merge Down")
            shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+E"))
            enabled: Layers.selectedIsGroup || !!menus.rowInfo.hasBelow
            onTriggered: Layers.mergeSelected()
        }
        SMenuItem {
            objectName: "contextDeleteLayer"
            text: qsTr("Delete Layer")
            enabled: !!menus.rowInfo.canDelete
            onTriggered: Layers.removeSelected()
        }
    }
    ContextMenu {
        id: multiMenu
        objectName: "layerMultiMenu"
        SMenuItem {
            objectName: "contextCopyLayers"
            text: Engine.selectionPresent ? qsTr("Layer via Copy") : qsTr("Duplicate Layers")
            shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+J"))
            onTriggered: Layers.layerViaCopy(false)
        }
        GroupLayers { objectName: "contextGroupLayers" }
        SMenuItem { text: qsTr("Merge Layers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+E")); onTriggered: Layers.mergeSelected() }
        SMenuItem { text: qsTr("Stamp Layers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+E")); onTriggered: Layers.stampSelected() }
        MenuSep {}
        LayerAlignMenu {}
        LayerDistributeMenu { enabled: Layers.selectedCount >= 3 }
        MenuSep {}
        SMenuItem { objectName: "contextOnlyLayer"; text: qsTr("Select Only This Layer"); onTriggered: Layers.select(menus.rowInfo.row) }
    }
    ContextMenu {
        id: maskMenu
        objectName: "layerMaskContextMenu"
        SMenuItem { text: qsTr("Edit Layer Mask"); onTriggered: Layers.setMaskEdit(menus.rowInfo.row, true) }
        SMenuItem { text: qsTr("Edit Layer Pixels"); onTriggered: Layers.setMaskEdit(menus.rowInfo.row, false) }
        MenuSep {}
        SMenuItem {
            objectName: "contextMaskEnable"
            text: Layers.selectedMaskApply ? qsTr("Disable Layer Mask") : qsTr("Enable Layer Mask")
            onTriggered: Layers.toggleMaskApply()
        }
        SMenuItem { text: qsTr("Show Mask"); checkable: true; checked: Layers.selectedMaskShow; onTriggered: Layers.toggleMaskShow() }
        MenuSep {}
        SMenuItem {
            text: qsTr("Apply Layer Mask")
            enabled: !Layers.selectedIsAdjustment && !Layers.selectedIsSmart
            onTriggered: Layers.maskRemove(true)
        }
        SMenuItem { text: qsTr("Delete Layer Mask"); onTriggered: Layers.maskRemove(false) }
    }
    ContextMenu {
        id: filterHeaderMenu
        objectName: "layerFilterHeaderMenu"
        SMenuItem {
            objectName: "contextStackVisibility"
            text: menus.rowInfo.shown ? qsTr("Hide Smart Filters") : qsTr("Show Smart Filters")
            onTriggered: Layers.setLayerVisible(menus.rowInfo.row, !menus.rowInfo.shown)
        }
        MenuSep {}
        SMenuItem { text: qsTr("Enable Filter Mask"); enabled: !!menus.rowInfo.filterMask; checkable: true; checked: Layers.selectedFilterMaskEnabled; onTriggered: Layers.selectedFilterMaskEnabled = !Layers.selectedFilterMaskEnabled }
        SMenuItem { text: qsTr("Link Filter Mask"); enabled: !!menus.rowInfo.filterMask; checkable: true; checked: Layers.selectedFilterMaskLinked; onTriggered: Layers.selectedFilterMaskLinked = !Layers.selectedFilterMaskLinked }
        SMenuItem { objectName: "contextSetFilterMask"; text: qsTr("Set Filter Mask from Selection"); enabled: Engine.selectionPresent; onTriggered: Layers.maskSelectedFromSelection() }
        SMenuItem { text: qsTr("Delete Filter Mask"); enabled: !!menus.rowInfo.filterMask; onTriggered: Layers.maskSelectedClear() }
    }
    ContextMenu {
        id: effectMenu
        objectName: "layerEffectContextMenu"
        SMenuItem {
            text: menus.rowInfo.style ? qsTr("Edit Layer Effect…") : qsTr("Edit Smart Filter…")
            onTriggered: Engine.filterEditExisting(menus.rowInfo.layerId, menus.rowInfo.filter)
        }
        SMenuItem {
            objectName: "contextFilterVisibility"
            text: menus.rowInfo.style ? (menus.rowInfo.shown ? qsTr("Hide Layer Effect") : qsTr("Show Layer Effect"))
                                      : (menus.rowInfo.shown ? qsTr("Hide Smart Filter") : qsTr("Show Smart Filter"))
            onTriggered: Layers.setLayerVisible(menus.rowInfo.row, !menus.rowInfo.shown)
        }
        SMenuItem {
            text: qsTr("Move Filter Up")
            visible: !menus.rowInfo.style; height: visible ? implicitHeight : 0
            enabled: !!menus.rowInfo.canRaise
            onTriggered: Layers.raiseSelected()
        }
        SMenuItem {
            text: qsTr("Move Filter Down")
            visible: !menus.rowInfo.style; height: visible ? implicitHeight : 0
            enabled: !!menus.rowInfo.canLower
            onTriggered: Layers.lowerSelected()
        }
        MenuSep {}
        SMenuItem {
            objectName: "contextDeleteFilter"
            text: menus.rowInfo.style ? qsTr("Delete Layer Effect") : qsTr("Delete Smart Filter")
            onTriggered: Layers.removeSelected()
        }
    }
}
