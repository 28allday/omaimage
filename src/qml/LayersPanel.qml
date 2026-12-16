import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// The layer stack: blend + opacity + locks above, dense rows, a footer of
// stack actions. Effect (smart filter) rows nest under their layer.
Item {
    id: panel

    function revealSelectedLayer() {
        const row = Layers.revealSelectedLayer()
        if (row >= 0) layersList.positionViewAtIndex(row, ListView.Contain)
    }

    // Preserve every action in a narrow floating panel. Let the hit areas
    // shrink only after the spare space between buttons has been used up.
    component PanelButton: IconButton {
        Layout.fillWidth: true
        Layout.minimumWidth: 20
        Layout.maximumWidth: Theme.szIconHit
    }

    implicitHeight: layersLayout.implicitHeight
    ColumnLayout {
        id: layersLayout
        anchors.fill: parent
        spacing: 0

        // ── search and label filter ─────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.s2
            Layout.leftMargin: Theme.s3
            spacing: Theme.s2
            SearchField {
                id: layerSearch
                objectName: "layerSearch"
                Layout.fillWidth: true
                height: Theme.hControl
                placeholder: width < 140 ? qsTr("Search…") : qsTr("Search layers…")
                accessibleName: qsTr("Search layers")
                text: Layers.filterText
                onTextChanged: Layers.filterText = text
            }
            ComboField {
                objectName: "layerTagFilter"
                Layout.preferredWidth: 104
                model: [qsTr("Any label")].concat(Layers.colorTagNames.slice(1))
                currentIndex: Layers.filterTag
                onActivated: (i) => Layers.filterTag = i
            }
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }

        // ── blend / opacity / locks ─────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.s2
            spacing: Theme.s1
            GridLayout {
                id: blendRow
                Layout.fillWidth: true
                columns: panel.width < 288 ? 2 : 3
                rowSpacing: Theme.s1
                columnSpacing: Theme.s1
                ComboField {
                    id: blendCombo
                    Layout.columnSpan: blendRow.columns === 2 ? 2 : 1
                    Layout.fillWidth: true
                    enabled: Layers.hasSelection
                    model: Layers.blendModeNames
                    onActivated: (i) => Layers.selectedBlendIndex = i
                    Component.onCompleted: currentIndex = Layers.selectedBlendIndex
                    Connections { target: Layers; function onLayersChanged() { blendCombo.currentIndex = Layers.selectedBlendIndex } }
                }
                Text {
                    Layout.fillWidth: blendRow.columns === 2
                    text: qsTr("Opacity"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textSecondary
                }
                ValueField {
                    objectName: "layerOpacityValue"
                    Layout.preferredWidth: 58
                    label: qsTr("Layer opacity"); enabled: Layers.hasSelection
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Layers.selectedOpacity * 100)
                    onEdited: (v) => Layers.selectedOpacity = v / 100
                    onEditingFinished: Layers.finishValueEdit()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: panel.width < 280 ? 2 : Theme.s1
                Text { text: qsTr("Lock:"); height: Theme.hControl; verticalAlignment: Text.AlignVCenter; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textSecondary }
                Repeater {
                    model: [
                        { which: 0, icon: "grid-2x2", tip: qsTr("Lock transparent pixels") },
                        { which: 1, icon: "paintbrush", tip: qsTr("Lock image pixels") },
                        { which: 2, icon: "move", tip: qsTr("Lock position") }
                    ]
                    PanelButton {
                        required property var modelData
                        objectName: "lockButton-" + modelData.which
                        iconName: modelData.icon
                        text: modelData.tip
                        checkable: true
                        checked: Layers.revision >= 0 && Layers.selectedLock(modelData.which)
                        enabled: Layers.hasSelection && !Layers.filterRowSelected
                        onToggled: Layers.setSelectedLock(modelData.which, checked)
                    }
                }
                PanelButton {
                    iconName: "lock"; text: qsTr("Lock all")
                    checkable: true
                    checked: Layers.revision >= 0 && Layers.selectedLock(0) && Layers.selectedLock(1) && Layers.selectedLock(2)
                    enabled: Layers.hasSelection && !Layers.filterRowSelected
                    onToggled: { for (let w = 0; w < 3; w++) Layers.setSelectedLock(w, checked) }
                }
                Item { Layout.fillWidth: true }
                Text { text: qsTr("Fill"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textSecondary }
                ValueField {
                    objectName: "layerFillValue"
                    Layout.preferredWidth: 58
                    label: qsTr("Layer fill"); enabled: Layers.hasSelection && !Layers.filterRowSelected
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Layers.selectedFill * 100)
                    onEdited: (v) => Layers.selectedFill = v / 100
                    onEditingFinished: Layers.finishValueEdit()
                }
            }
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }

        ToolButton {
            Layout.alignment: Qt.AlignHCenter
            visible: Layers.selectedCount > 0 && Layers.selectedRow < 0 && !Layers.filtering
            text: qsTr("Reveal Selected Layer")
            onClicked: panel.revealSelectedLayer()
        }

        // ── rows ────────────────────────────────────────────────────────
        ListView {
            id: layersList
            objectName: "layerStackList"
            Layout.minimumHeight: Theme.hLayerRow * 2
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: Layers
            activeFocusOnTab: true
            boundsBehavior: Flickable.StopAtBounds
            C.ScrollBar.vertical: ScrollBar {}
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && event.modifiers === Qt.ShiftModifier)) {
                    event.accepted = event.isAutoRepeat || layerContext.openSelected()
                }
            }
            // drag-to-reorder: the pressed row is dragFrom, the pointer
            // picks a drop slot (before dropRow, or into the group at dropRow)
            property int dragFrom: -1
            property int dropRow: -1
            property bool dropInto: false
            property real dropY: 0
            function dragTo(listY) {
                const cy = contentY + listY
                const idx = indexAt(1, cy)
                if (idx < 0) {
                    dropInto = false
                    dropRow = cy >= contentHeight ? count : 0
                    dropY = (cy >= contentHeight ? contentHeight : 0) - contentY
                    return
                }
                const it = itemAtIndex(idx)
                if (!it) return
                const local = cy - it.y
                if (it.layerIsGroup && !it.layerIsFilter && local > it.height * 0.3 && local < it.height * 0.7) {
                    dropInto = true; dropRow = idx; dropY = it.y - contentY
                } else if (local < it.height / 2) {
                    dropInto = false; dropRow = idx; dropY = it.y - contentY
                } else {
                    dropInto = false; dropRow = idx + 1; dropY = it.y + it.height - contentY
                }
            }
            function dropNow() {
                if (dragFrom >= 0 && dropRow >= 0) Layers.moveRow(dragFrom, dropRow, dropInto)
                dragFrom = -1; dropRow = -1; dropInto = false
            }
            Rectangle { // the insertion line
                objectName: "dropLine"
                visible: layersList.dragFrom >= 0 && layersList.dropRow >= 0 && !layersList.dropInto
                x: 0; width: layersList.width; height: 2
                y: layersList.dropY - 1
                color: Theme.accent
                z: 10
            }
            delegate: Item {
                id: layerRow
                objectName: "layerRow_" + layerId
                required property int index
                required property string layerName
                required property int layerDepth
                required property bool layerIsAdjustment
                required property bool layerIsSmart
                required property string layerSmartLink
                required property int layerSmartStatus
                required property bool layerIsGroup
                required property var layerThumbRevision
                required property bool layerVisible
                required property bool layerSelected
                required property bool layerExpanded
                required property int layerId
                required property bool layerIsFilter
                required property int layerFilterIndex
                required property int layerFxCount
                required property bool layerFxMask
                required property bool layerHasMask
                required property bool layerIsVector
                required property bool layerMaskEdit
                required property bool layerMaskApply
                required property bool layerMaskShow
                required property bool layerLockAlpha
                required property bool layerLockPixels
                required property bool layerLockPosition
                required property bool layerIsClipped
                required property bool layerIsClippingBase
                required property int layerColorTag
                property bool editing: false
                width: layersList.width
                height: layerIsFilter ? Theme.hEffectRow : Theme.hLayerRow

                function maskAt(point) {
                    return maskThumb.visible && maskThumb.contains(maskThumb.mapFromItem(layersList, point.x, point.y))
                }
                function beginRename() {
                    editing = true
                    nameEdit.text = layerName
                    nameEdit.forceActiveFocus()
                    nameEdit.selectAll()
                }

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: Theme.rControl
                    color: layerRow.layerSelected ? Theme.controlBg
                         : rowHover.hovered ? Theme.hovered(Theme.panelBg) : "transparent"
                    border.width: (layerRow.layerSelected || (layersList.dropInto && layersList.dropRow === layerRow.index)) ? Theme.hairline : 0
                    border.color: Theme.accent
                }
                Rectangle { // selection bar at the left edge, not colour alone
                    visible: layerRow.layerSelected
                    anchors.left: parent.left; anchors.leftMargin: 2
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.selectionRing; height: parent.height - 10
                    color: Theme.accent
                }
                HoverHandler { id: rowHover }
                MouseArea {
                    anchors.fill: parent
                    property real pressY: 0
                    property bool dragging: false
                    // Once a row is being carried the list must not take the drag for a scroll.
                    preventStealing: dragging
                    onPressed: (m) => { pressY = m.y; dragging = false }
                    onPositionChanged: (m) => {
                        // a filtered list has no meaningful drop slots
                        if (!pressed || layerRow.layerIsFilter || Layers.filtering) return
                        if (!dragging && Math.abs(m.y - pressY) > 6) {
                            dragging = true
                            layersList.dragFrom = layerRow.index
                        }
                        if (dragging) layersList.dragTo(mapToItem(layersList, m.x, m.y).y)
                    }
                    onReleased: { if (dragging) { dragging = false; layersList.dropNow() } }
                    onCanceled: { dragging = false; layersList.dragFrom = -1; layersList.dropRow = -1 }
                    onClicked: (m) => {
                        if (layersList.dragFrom >= 0) return
                        if ((m.modifiers & Qt.AltModifier) && !layerRow.layerIsFilter && m.y >= height - 6) {
                            Layers.select(layerRow.index)
                            Layers.toggleClipping()
                            return
                        }
                        Layers.select(layerRow.index, (m.modifiers & Qt.ControlModifier) ? 1 : (m.modifiers & Qt.ShiftModifier) ? 2 : 0)
                    }
                    onDoubleClicked: {
                        Layers.select(layerRow.index)
                        if (layerRow.layerIsFilter || layerRow.layerIsAdjustment) {
                            Engine.filterEditExisting(layerRow.layerId, layerRow.layerIsAdjustment ? 0 : layerRow.layerFilterIndex)
                            return
                        }
                        layerRow.beginRename()
                    }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.s2
                    anchors.rightMargin: Theme.s2
                    spacing: Theme.s2

                    IconButton { // visibility
                        iconName: layerRow.layerVisible ? "eye" : "eye-off"
                        iconColor: layerRow.layerVisible ? Theme.textSecondary : Theme.textMuted
                        text: layerRow.layerVisible ? qsTr("Hide") : qsTr("Show")
                        implicitWidth: 20; implicitHeight: 20
                        onClicked: Layers.setLayerVisible(layerRow.index, !layerRow.layerVisible)
                    }
                    Rectangle { // colour label
                        objectName: layerRow.layerSelected ? "layerTag" : ""
                        visible: layerRow.layerColorTag > 0
                        Layout.preferredWidth: 5; Layout.preferredHeight: parent.height - 12
                        radius: 2
                        color: Layers.colorTagColor(layerRow.layerColorTag)
                    }
                    Text { visible: layerRow.layerIsClipped; text: "↳"; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
                    Item { Layout.preferredWidth: layerRow.layerDepth * Theme.s3 + (layerRow.layerIsFilter ? Theme.s5 : 0); Layout.preferredHeight: 1 }
                    IconButton { // group fold
                        visible: layerRow.layerIsGroup
                        enabled: !Layers.filtering
                        iconName: layerRow.layerExpanded ? "chevron-down" : "chevron-right"
                        text: layerRow.layerExpanded ? qsTr("Collapse group") : qsTr("Expand group")
                        implicitWidth: 18; implicitHeight: 18
                        onClicked: Layers.toggleExpanded(layerRow.index)
                    }
                    Rectangle { // layer thumbnail well; the ring marks the paint target
                        objectName: layerRow.layerSelected ? "layerThumb" : ""
                        visible: !layerRow.layerIsFilter
                        Layout.preferredWidth: Theme.szThumb
                        Layout.preferredHeight: Theme.szThumb - 8
                        color: Theme.windowBg
                        radius: 2
                        border.width: layerRow.layerSelected && !layerRow.layerMaskEdit ? Theme.selectionRing : Theme.hairline
                        border.color: layerRow.layerSelected && !layerRow.layerMaskEdit ? Theme.accent : Theme.border
                        Image {
                            anchors.centerIn: parent
                            width: layerPreview.paintedWidth; height: layerPreview.paintedHeight
                            source: "ui/checkerboard.svg"; fillMode: Image.Tile; smooth: false
                        }
                        Image {
                            id: layerPreview
                            anchors.centerIn: parent
                            width: parent.width - 4; height: parent.height - 4
                            fillMode: Image.PreserveAspectFit
                            visible: !layerRow.layerIsGroup
                            source: layerRow.layerIsGroup ? "" : "image://layerthumb/" + layerRow.layerId + "?" + layerRow.layerThumbRevision + "-" + Colour.revision
                            cache: false
                            smooth: true
                        }
                        Icon { anchors.centerIn: parent; visible: layerRow.layerIsGroup; name: "folder"; color: Theme.textSecondary }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: Layers.setMaskEdit(layerRow.index, false)
                            onDoubleClicked: (m) => {
                                if (layerRow.layerIsSmart) Engine.smartEditContents(layerRow.layerId)
                                else if (Engine.fillKind(layerRow.layerId) > 0) Engine.fillBegin(layerRow.layerId)   // a fill layer's fill
                                else m.accepted = false
                            }
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: layerRow.layerIsSmart ? qsTr("Edit Smart Object contents") : qsTr("Edit layer pixels")
                        Accessible.onPressAction: {
                            if (layerRow.layerIsSmart) Engine.smartEditContents(layerRow.layerId)
                            else Layers.setMaskEdit(layerRow.index, false)
                        }
                    }
                    Rectangle { // mask thumbnail; click makes the mask the paint target
                        id: maskThumb
                        objectName: layerRow.layerSelected ? "maskThumb" : ""
                        visible: !layerRow.layerIsFilter && layerRow.layerHasMask
                        Layout.preferredWidth: Theme.szThumb
                        Layout.preferredHeight: Theme.szThumb - 8
                        color: Theme.windowBg
                        radius: 2
                        border.width: layerRow.layerMaskEdit ? Theme.selectionRing : Theme.hairline
                        border.color: layerRow.layerMaskEdit ? Theme.accent : Theme.border
                        Image {
                            anchors.centerIn: parent
                            width: parent.width - 4; height: parent.height - 4
                            fillMode: Image.PreserveAspectFit
                            source: layerRow.layerHasMask ? "image://layerthumb/m" + layerRow.layerId + "?" + layerRow.layerThumbRevision + "-" + Colour.revision : ""
                            cache: false
                            smooth: true
                            opacity: layerRow.layerMaskApply ? 1 : 0.5
                        }
                        Rectangle { // disabled mask: a red strike, not colour alone
                            visible: !layerRow.layerMaskApply
                            anchors.centerIn: parent
                            width: parent.width; height: 2
                            rotation: -30
                            color: Theme.danger
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: Layers.setMaskEdit(layerRow.index, true)
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: layerRow.layerMaskApply ? qsTr("Edit layer mask") : qsTr("Edit layer mask (disabled)")
                    }
                    Text { // effect row glyph
                        visible: layerRow.layerIsFilter
                        text: "fx"
                        color: Theme.textMuted
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsLabel; font.italic: true; font.bold: true
                    }
                    Text {
                        id: nameLabel
                        visible: !layerRow.editing
                        Layout.fillWidth: true
                        font.underline: layerRow.layerIsClippingBase
                        text: layerRow.layerName
                        textFormat: Text.PlainText
                        font.family: Theme.fontFamily
                        font.pixelSize: layerRow.layerIsFilter ? Theme.fsLabel : Theme.fsControl
                        color: layerRow.layerSelected ? Theme.textPrimary
                             : layerRow.layerIsFilter ? Theme.textSecondary : Theme.textSecondary
                        elide: Text.ElideRight
                        HoverHandler { id: nameHover }
                        Tip { visible: nameHover.hovered && nameLabel.truncated; text: nameLabel.text }
                    }
                    Rectangle {
                        visible: layerRow.editing
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.hControl - 2
                        radius: Theme.rControl
                        color: Theme.windowBg
                        border.width: Theme.hairline
                        border.color: Theme.accent
                        TextInput {
                            id: nameEdit
                            objectName: layerRow.editing ? "layerRenameInput" : ""
                            anchors.fill: parent
                            anchors.leftMargin: Theme.s1
                            anchors.rightMargin: Theme.s1
                            verticalAlignment: TextInput.AlignVCenter
                            color: Theme.textPrimary
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsControl
                            selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                            clip: true
                            selectByMouse: true
                            onAccepted: {
                                layerRow.editing = false
                                Layers.renameLayer(layerRow.index, text)
                            }
                            Keys.onEscapePressed: layerRow.editing = false
                            onActiveFocusChanged: if (!activeFocus) layerRow.editing = false
                        }
                    }
                    Icon { // filter-mask marker on a masked effect row
                        visible: layerRow.layerIsFilter && layerRow.layerFxMask
                        name: "square-dashed"; size: 14; color: Theme.textSecondary
                        Accessible.name: qsTr("Has a filter mask")
                        HoverHandler { id: hover3298 }
                        Tip { visible: hover3298.hovered; text: qsTr("This effect has a mask, so it only applies where the mask is white.") }
                    }
                    Icon {
                        visible: !layerRow.layerIsFilter && layerRow.layerIsAdjustment
                        name: "sliders-horizontal"; size: 14; color: Theme.textSecondary
                        Accessible.name: qsTr("Adjustment layer")
                        HoverHandler { id: adjustmentHover }
                        Tip { visible: adjustmentHover.hovered; text: qsTr("Adjusts the layers below. Double-click to edit its settings.") }
                    }
                    Icon { // shape (vector) layer marker
                        visible: !layerRow.layerIsFilter && layerRow.layerIsVector
                        name: "shapes"; size: 14; color: Theme.textSecondary
                        Accessible.name: qsTr("Shape layer")
                        HoverHandler { id: hover8095 }
                        Tip { visible: hover8095.hovered; text: qsTr("A shape layer: it stays editable and can be resized without going soft.") }
                    }
                    Icon {
                        visible: !layerRow.layerIsFilter && layerRow.layerIsSmart
                        name: layerRow.layerSmartStatus >= 3 ? "triangle-alert" : layerRow.layerSmartLink.length > 0 ? "link-2" : "image"
                        size: 14; color: layerRow.layerSmartStatus >= 2 ? Theme.warning : Theme.textSecondary
                        readonly property string sourceState: layerRow.layerSmartStatus === 3 ? qsTr("Source missing — cached artwork retained") :
                            layerRow.layerSmartStatus === 4 ? qsTr("Source could not be updated — cached artwork retained") :
                            layerRow.layerSmartStatus === 2 ? qsTr("Source modified") :
                            layerRow.layerSmartStatus === 0 ? qsTr("Checking source") : qsTr("Source up to date")
                        Accessible.name: layerRow.layerSmartLink.length > 0 ? qsTr("Linked Smart Object: %1").arg(sourceState) : qsTr("Embedded Smart Object")
                        HoverHandler { id: smartHover }
                        Tip { visible: smartHover.hovered; text: layerRow.layerSmartLink.length > 0 ? qsTr("%1\n%2\nUse Smart Objects to update or relink this source.").arg(parent.sourceState).arg(layerRow.layerSmartLink) : qsTr("Embedded Smart Object. Double-click the thumbnail to edit contents.") }
                    }
                    Icon { // lock marker
                        visible: !layerRow.layerIsFilter && (layerRow.layerLockAlpha || layerRow.layerLockPixels || layerRow.layerLockPosition)
                        name: "lock"; size: 14; color: Theme.textMuted
                        Accessible.name: qsTr("Locked")
                        HoverHandler { id: hover400 }
                        Tip { visible: hover400.hovered; text: qsTr("Something about this layer is locked. The lock menu in this panel says what.") }
                    }
                    Rectangle { // fx badge on a layer that carries effects
                        visible: !layerRow.layerIsFilter && layerRow.layerFxCount > 0
                        Layout.preferredWidth: 22; Layout.preferredHeight: 16
                        radius: 2
                        color: Theme.controlBg; border.width: Theme.hairline; border.color: Theme.border
                        Text {
                            anchors.centerIn: parent
                            text: "fx"
                            color: Theme.textPrimary
                            font.family: Theme.fontFamily
                            font.pixelSize: 9; font.italic: true; font.bold: true
                        }
                    }
                }
            }
        }

        // ── footer ──────────────────────────────────────────────────────
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.hDockHeader
            Layout.leftMargin: Theme.s2; Layout.rightMargin: Theme.s2
            spacing: Math.max(0, Math.min(Theme.s1, Math.floor((panel.width - 2 * Theme.s2) / 9) - Theme.szIconHit))
            PanelButton { iconName: "plus"; text: qsTr("New Layer"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+N")); enabled: Engine.hasImage; onClicked: Layers.newLayer() }
            PanelButton { iconName: "folder-plus"; text: qsTr("Group Layer"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+G")); enabled: Layers.hasSelection; onClicked: Layers.groupSelected() }
            PanelButton { objectName: "dupButton"; iconName: "copy"; text: qsTr("Duplicate Layer"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("duplicate-layer")); enabled: Layers.hasSelection && !Layers.filterRowSelected; onClicked: Layers.duplicateSelected() }
            PanelButton { objectName: "fxButton"; iconName: "sparkles"; text: qsTr("Add a layer style"); enabled: Layers.hasSelection && !Layers.selectedIsAdjustment && !Engine.filterActive && !Engine.styleActive; onClicked: fxMenu.popup() }
            PanelButton { iconName: "square-dashed"; text: qsTr("Add Layer Mask (reveal all)"); enabled: Layers.hasSelection && !Layers.filterRowSelected && !Layers.selectedHasMask; onClicked: Layers.maskAdd(0) }
            PanelButton { iconName: "arrow-up"; text: qsTr("Bring Forward"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+]")); enabled: Layers.hasSelection; onClicked: Layers.raiseSelected() }
            PanelButton { iconName: "arrow-down"; text: qsTr("Send Backward"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+[")); enabled: Layers.hasSelection; onClicked: Layers.lowerSelected() }
            PanelButton {
                iconName: "trash-2"
                text: Layers.filterRowSelected ? qsTr("Delete Effect") : qsTr("Delete Layer")
                iconColor: hovered ? Theme.danger : Theme.textSecondary
                enabled: Layers.hasSelection; onClicked: Layers.removeSelected()
            }
            Item { Layout.fillWidth: true }
            PanelButton { iconName: "ellipsis-vertical"; text: qsTr("Layer menu"); onClicked: layerMenu.popup() }
        }
    }

    LayerContextMenus { id: layerContext; list: layersList }
    LayerStyleMenu { id: fxMenu }

    StyledMenu {
        id: layerMenu
        SMenuItem {
            objectName: "collapseGroupsMenuItem"
            text: qsTr("Collapse All Groups")
            enabled: Layers.hasGroups && !Layers.filtering
            onTriggered: Layers.setAllGroupsExpanded(false)
        }
        SMenuItem {
            objectName: "expandGroupsMenuItem"
            text: qsTr("Expand All Groups")
            enabled: Layers.hasGroups && !Layers.filtering
            onTriggered: Layers.setAllGroupsExpanded(true)
        }
        SMenuItem {
            objectName: "revealLayerMenuItem"
            text: qsTr("Reveal Selected Layer")
            enabled: Layers.selectedCount > 0 && !Layers.filtering
            onTriggered: panel.revealSelectedLayer()
        }
        MenuSep {}
        SMenuItem { objectName:"newArtboardLayerMenuItem"; text:qsTr("New Artboard…"); enabled:Engine.hasImage && !Engine.busy && !Engine.filterActive && !Engine.styleActive && !Engine.textEditing && !Documents.active; onTriggered:Engine.requestDialog("new-artboard") }
        LayerFillMenu {}
        LayerAdjustmentMenu {}
        SmartObjectMenu {}
        MenuSep {}
        SMenuItem { text: qsTr("Duplicate Layer"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("duplicate-layer")); enabled: Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.duplicateSelected() }
        SMenuItem { text: qsTr("Add Alpha Channel"); enabled: Layers.hasSelection; onTriggered: Layers.addAlphaToSelected() }
        StyledMenu {
            title: qsTr("Colour Label")
            Repeater {
                model: Layers.colorTagNames
                SMenuItem {
                    required property int index
                    required property string modelData
                    text: modelData; checkable: true
                    checked: Layers.revision >= 0 && Layers.selectedColorTag === index
                    enabled: Layers.hasSelection && !Layers.filterRowSelected
                    onTriggered: Layers.setSelectedColorTag(index)
                }
            }
        }
        MenuSep {}
        LayerMaskMenu {}
        ShapeLayerMenu {}
        LayerStyleMenu {}
        LayerAlignMenu {}
        LayerDistributeMenu {}
        SMenuItem { text: qsTr("Merge Smart Filters"); enabled: Layers.selectedHasFilters && !Layers.selectedIsAdjustment && !Engine.filterActive; onTriggered: Layers.mergeFilters() }
        MenuSep {}
        SMenuItem { text: qsTr("Set Filter Mask from Selection"); enabled: Layers.filterRowSelected && !Engine.filterActive; onTriggered: Layers.maskSelectedFromSelection() }
        SMenuItem { text: qsTr("Delete Filter Mask"); enabled: Layers.filterRowSelected && !Engine.filterActive; onTriggered: Layers.maskSelectedClear() }
        SMenuItem { text: qsTr("Enable Smart Filter Mask"); visible: Layers.selectedSharedFilterMask; enabled: !Engine.filterActive; checkable: true; checked: Layers.selectedFilterMaskEnabled; onTriggered: Layers.selectedFilterMaskEnabled = !Layers.selectedFilterMaskEnabled }
        SMenuItem { text: qsTr("Link Smart Filter Mask"); visible: Layers.selectedSharedFilterMask; enabled: !Engine.filterActive; checkable: true; checked: Layers.selectedFilterMaskLinked; onTriggered: Layers.selectedFilterMaskLinked = !Layers.selectedFilterMaskLinked }
    }
}
