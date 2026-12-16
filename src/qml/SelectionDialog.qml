import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

C.Popup {
    id: dlg
    objectName: "selectionDialog"
    modal: true
    focus: true
    dim: true
    padding: 16
    closePolicy: C.Popup.CloseOnEscape
    width: Math.min(960, parent ? parent.width - 24 : 960)
    height: Math.min(780, parent ? parent.height - 24 : 780)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    property string action: ""
    signal setupRequested()
    property int mode: 0
    property real sizePercent: 3
    readonly property bool available: Engine.hasImage && !Engine.busy && !Engine.quickMask &&
                                      !Engine.filterActive && !Engine.styleActive && !Engine.textEditing && !Documents.active
    readonly property bool interactive: available && !LocalSelection.running && LocalSelection.preview !== ""
    readonly property bool multiple: LocalSelection.areaCount > 1
    readonly property bool atLimit: LocalSelection.areaCount >= LocalSelection.areaLimit
    readonly property bool narrow: availableWidth < 640
    readonly property bool inspecting: LocalSelection.areaReady && LocalSelection.previewMode !== 0
    readonly property string heading: ({subject: qsTr("Select Subject"), people: qsTr("Select People"),
                                        sky: qsTr("Select Sky"), animal: qsTr("Select Animal"),
                                        object: qsTr("Select Object")})[action] || ""
    function show(operation) {
        if (!available || visible) return
        action = operation
        mode = 0
        viewport.fit()
        open()
        LocalSelection.begin(operation)
        if (operation === "object" && LocalSelection.useSam3) description.forceActiveFocus(Qt.OtherFocusReason)
    }
    function findObjects() {
        if (!find.enabled || !LocalSelection.useSam3 || description.inputMethodComposing) return
        mode = 0
        contentItem.forceActiveFocus(Qt.OtherFocusReason)
        LocalSelection.describe(description.text)
    }
    onClosed: {
        LocalSelection.cancel()
        description.clear()
    }
    Connections {
        target: LocalSelection
        function onChanged() {
            if (!dlg.visible || LocalSelection.running) return
            if (!LocalSelection.areaReady && dlg.mode === 3) dlg.mode = 0
            if (LocalSelection.error) status.Accessible.announce(LocalSelection.error)
            else if (LocalSelection.areaCount > 0)
                status.Accessible.announce(qsTr("Area %1 of %2. ").arg(LocalSelection.activeArea + 1).arg(LocalSelection.areaCount) + status.text)
        }
    }

    component Caption: Text {
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        textFormat: Text.PlainText
        color: Theme.textSecondary
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    component Mode: DlgButton {
        required property int choice
        enabled: dlg.interactive
        primary: dlg.mode === choice
        Accessible.role: Accessible.RadioButton
        Accessible.checked: primary
        onClicked: dlg.mode = choice
    }
    component EdgeField: SliderField {
        required property real applied
        property real candidate: NaN
        property bool deleteOnly: false
        Layout.fillWidth: true
        value: isNaN(candidate) ? applied : candidate
        origin: 0
        suffix: " px"
        readoutWidth: 66
        stepSize: 0.1
        deferReadoutCommit: true
        onEdited: v => candidate = Number(v.toFixed(decimals))
        onEditingFinished: {
            if (isNaN(candidate)) return
            const r = edgeRadius.value, s = shift.value, f = feather.value, v = candidate
            candidate = NaN
            if (!enabled) return
            if (deleteOnly) LocalSelection.deleteMargin = v
            else LocalSelection.adjustEdges(r, s, f)
        }
        onEnabledChanged: if (!enabled) candidate = NaN
    }
    background: Rectangle {
        color: Theme.panelBg
        radius: Theme.rPanel
        border.color: Theme.borderStrong
    }
    contentItem: ColumnLayout {
        spacing: 10
        Component.onCompleted: parent.Accessible.name = Qt.binding(() => dlg.heading)
        Keys.onPressed: event => {
            if (!description.activeFocus && event.matches(StandardKey.Undo)) {
                if (!input.pressed) LocalSelection.undo()
                event.accepted = true
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Caption {
                text: dlg.heading
                color: Theme.textPrimary
                font.pixelSize: Theme.fsTitle
                font.bold: true
                Layout.fillWidth: true
            }
            Caption {
                visible: !dlg.narrow
                text: qsTr("On this computer")
                    + (LocalSelection.sam3Installed ? "" : "  ·  SAM 2.1")
                    + (LocalSelection.backend ? "  ·  " + LocalSelection.backend : "")
            }
            DlgButton {
                objectName: "setupSelectionModel"
                visible: dlg.action === "object" && !LocalSelection.sam3Installed
                enabled: dlg.interactive && !input.pressed
                label: qsTr("Set Up SAM 3…")
                tooltip: qsTr("Add text selection with the optional SAM 3 model.")
                onClicked: dlg.setupRequested()
            }
            DarkCombo {
                objectName: "selectionModel"
                visible: LocalSelection.sam3Installed
                enabled: dlg.interactive && !input.pressed
                Layout.preferredWidth: 116
                Accessible.name: qsTr("Selection model")
                model: ["SAM 3", "SAM 2.1"]
                currentIndex: LocalSelection.useSam3 ? 0 : 1
                tooltip: qsTr("SAM 3 supports descriptions, clicks and boxes. SAM 2.1 uses clicks and boxes.")
                onActivated: index => LocalSelection.useSam3 = index === 0
            }
            Caption {
                Layout.leftMargin: 12
                text: qsTr("View")
            }
            DarkCombo {
                id: view
                objectName: "selectionView"
                Layout.preferredWidth: 122
                enabled: dlg.interactive && LocalSelection.areaReady && !input.pressed
                Accessible.name: qsTr("Selection preview")
                model: [qsTr("Overlay"), qsTr("Mask"), qsTr("On black"), qsTr("On white"), qsTr("Delete mask")]
                currentIndex: LocalSelection.areaReady ? LocalSelection.previewMode : 0
                tooltip: qsTr("Check the selection on black or white. Delete mask shows the area used by Delete and AI Fill.")
                onActivated: index => LocalSelection.previewMode = index
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            visible: LocalSelection.sam3Installed
            Layout.minimumHeight: Theme.hControl
            Caption {
                visible: LocalSelection.useSam3
                text: qsTr("Select by text")
            }
            EntryField {
                id: description
                objectName: "selectionDescription"
                Layout.fillWidth: true
                Layout.minimumWidth: 96
                visible: LocalSelection.useSam3
                enabled: dlg.interactive && !input.pressed
                placeholderText: qsTr("Describe what to select, e.g. red car or sky")
                placeholderTextColor: Theme.textMuted
                color: Theme.textPrimary
                selectionColor: Theme.accent
                selectedTextColor: Theme.accentText
                maximumLength: 128
                selectByMouse: true
                Accessible.name: qsTr("Object description")
                Accessible.description: qsTr("Enter a short phrase and press Return to select matches in this area.")
                background: Rectangle {
                    color: Theme.controlBg
                    radius: Theme.rControl
                    border.color: description.activeFocus ? Theme.accent : Theme.border
                }
                readonly property string applied: LocalSelection.description
                readonly property int area: LocalSelection.activeArea
                onAppliedChanged: text = applied
                onAreaChanged: text = applied
                onAccepted: dlg.findObjects()
                Keys.onEscapePressed: dlg.close()
            }
            DlgButton {
                id: find
                objectName: "selectionFind"
                visible: LocalSelection.useSam3
                enabled: description.enabled && description.text.trim().length > 0
                label: qsTr("Find objects")
                tooltip: qsTr("Find all matching objects in this area. Use Add area first to keep the current mask.")
                onClicked: dlg.findObjects()
            }
            Caption {
                Layout.fillWidth: true
                visible: !LocalSelection.useSam3
                color: LocalSelection.sam3Fallback ? Theme.warning : Theme.textSecondary
                text: LocalSelection.sam3Fallback
                    ? qsTr("Using SAM 2.1 for clicks and boxes. Choose SAM 3 to retry.")
                    : qsTr("SAM 2.1 uses clicks and boxes. Choose SAM 3 to select by text.")
            }
        }
        RowLayout {
            id: areas
            Layout.fillWidth: true
            spacing: 6
            enabled: dlg.interactive && !input.pressed
            readonly property bool compact: LocalSelection.areaCount > 5 ||
                LocalSelection.areaCount * 86 + addArea.implicitWidth + removeArea.implicitWidth +
                (keep.visible ? keep.implicitWidth : 0) + 40 > width
            DlgButton {
                id: addArea
                objectName: "selectionAddArea"
                label: qsTr("+ Add area")
                enabled: LocalSelection.areaReady && !dlg.atLimit
                tooltip: dlg.atLimit ? qsTr("This image supports up to %1 areas. Remove an area to add another.").arg(LocalSelection.areaLimit)
                       : qsTr("Keep the existing areas and start a separate AI selection.")
                onClicked: {
                    LocalSelection.addArea()
                    if (dlg.mode === 2) dlg.mode = 0
                    input.forceActiveFocus(Qt.OtherFocusReason)
                }
            }
            Repeater {
                model: areas.compact ? 0 : LocalSelection.areaCount
                DlgButton {
                    required property int index
                    objectName: "selectionArea" + index
                    label: qsTr("Area %1").arg(index + 1)
                    primary: index === LocalSelection.activeArea
                    Accessible.role: Accessible.RadioButton
                    Accessible.checked: primary
                    tooltip: qsTr("Edit just this area. Apply combines all areas.")
                    onClicked: LocalSelection.selectArea(index)
                }
            }
            DarkCombo {
                objectName: "selectionAreaList"
                visible: areas.compact
                Layout.preferredWidth: 140
                Layout.minimumWidth: 88
                Accessible.name: qsTr("Area to edit")
                model: Array.from({length:LocalSelection.areaCount}, (_, i) =>
                    qsTr("Area %1 of %2").arg(i + 1).arg(LocalSelection.areaCount))
                currentIndex: LocalSelection.activeArea
                onActivated: index => LocalSelection.selectArea(index)
            }
            DlgButton {
                id: removeArea
                objectName: "selectionRemoveArea"
                visible: dlg.multiple
                label: qsTr("Remove area")
                tooltip: qsTr("Remove the active area. Undo restores it.")
                onClicked: {
                    // Removing the second area hides this button and destroys
                    // its tab. Keep Ctrl+Z inside the preview.
                    LocalSelection.removeArea()
                    input.forceActiveFocus(Qt.OtherFocusReason)
                }
            }
            Item { Layout.fillWidth: true }
            Toggle {
                id: keep
                objectName: "selectionKeep"
                visible: LocalSelection.hasSelection
                label: qsTr("Keep current selection")
                tooltip: qsTr("Include the selection already on the canvas. It stays in amber while you select new areas.")
                Accessible.description: tooltip
                checked: LocalSelection.keepSelection
                onToggled: LocalSelection.setKeepSelection(checked)
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Mode {
                objectName: "selectionPointMode"
                choice: 0
                label: qsTr("Point / box")
                tooltip: qsTr("Click to include. Right-click to exclude. A new box replaces just the active area.")
            }
            Mode {
                objectName: "selectionObjectBrush"
                choice: 1
                label: qsTr("Object brush")
                tooltip: qsTr("Paint inside an object to let SAM find its outline.")
            }
            Mode {
                objectName: "selectionPaint"
                choice: 2
                label: qsTr("Paint mask")
                tooltip: qsTr("Add or erase exactly where you paint.")
            }
            Mode {
                objectName: "selectionRefineBrush"
                choice: 3
                enabled: dlg.interactive && LocalSelection.areaReady
                label: qsTr("Refine brush")
                tooltip: qsTr("Brush across a tricky edge to search farther for fine detail. Right-drag to remove that extra refinement.")
            }
            SliderField {
                objectName: "selectionBrushSize"
                tooltip: qsTr("Brush diameter as a percentage of the longer side of the image.")
                visible: dlg.mode !== 0
                enabled: dlg.interactive
                Layout.leftMargin: dlg.narrow ? 0 : 8
                Layout.fillWidth: true
                Layout.maximumWidth: 260
                label: qsTr("Size")
                labelWidth: dlg.narrow ? 0 : 30
                readoutWidth: 64
                value: dlg.sizePercent
                from: 0.2
                to: 24
                stepSize: 0.1
                decimals: 1
                suffix: "%"
                onEdited: value => dlg.sizePercent = value
            }
            Item { Layout.fillWidth: true }
            Toggle {
                id: guides
                label: qsTr("Guides")
                checked: true
                enabled: dlg.interactive && !dlg.inspecting
                tooltip: qsTr("Show points and boxes in Overlay view.")
            }
            DlgButton {
                objectName: "selectionFit"
                label: qsTr("Fit")
                tooltip: qsTr("Scroll to zoom. Middle-drag to pan. Fit shows the entire image.")
                enabled: viewport.zoom > 1
                onClicked: viewport.fit()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            enabled: dlg.interactive && !input.pressed && LocalSelection.areaReady
            EdgeField {
                id: edgeRadius
                objectName: "selectionEdgeRadius"
                label: qsTr("Edge radius")
                labelWidth: 68
                applied: LocalSelection.edgeRadius
                to: 32
                decimals: 0
                stepSize: 1
                tooltip: qsTr("How far to search on each side of the original outline. Smaller values protect crisp edges. Zero turns off the global search.")
            }
            EdgeField {
                id: shift
                objectName: "selectionEdgeShift"
                label: qsTr("Shift edge")
                labelWidth: 59
                applied: LocalSelection.edgeShift
                from: -8
                to: 8
                tooltip: qsTr("Use a negative shift to trim a background fringe. Positive values expand the selection.")
            }
            EdgeField {
                id: feather
                objectName: "selectionFeather"
                label: qsTr("Feather")
                labelWidth: 46
                applied: LocalSelection.feather
                to: 8
                tooltip: qsTr("Soften the edge by this many image pixels. Leave at zero for a sharp outline.")
            }
            DlgButton {
                objectName: "selectionRefine"
                label: qsTr("Fine detail")
                tooltip: qsTr("Use the recommended edge radius for hair or fur across the active area.")
                onClicked: LocalSelection.refine()
            }
            DlgButton {
                objectName: "selectionResetEdges"
                label: qsTr("Reset edges")
                enabled: LocalSelection.edgeRadius !== 0 || LocalSelection.edgeShift !== 0 ||
                         LocalSelection.feather !== 0 || LocalSelection.hasEdgeBrush
                tooltip: qsTr("Restore the original outline and keep your paint strokes. Undo brings the refinements back.")
                onClicked: LocalSelection.resetEdges()
            }
        }
        Caption {
            Layout.fillWidth: true
            text: dlg.mode === 0 ? qsTr("Click to include. Right-click to exclude. Drag a box to replace just the active area.")
                : dlg.mode === 1 ? qsTr("Brush inside an object to select it. Right-drag to exclude from the active area.")
                : dlg.mode === 3 ? qsTr("Brush across hair or fur to refine just that edge. Right-drag to remove the extra refinement.")
                : qsTr("Paint to add to the active area. Right-drag to erase. Scroll to zoom in on details.")
        }

        Rectangle {
            id: viewport
            objectName: "selectionViewport"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 100
            color: Theme.pasteboard
            clip: true
            radius: Theme.rControl
            property real zoom: 1
            property real panX: 0
            property real panY: 0
            function fit() { zoom = 1; panX = 0; panY = 0 }
            function pan(dx, dy) {
                const mx = Math.max(0, (target.width - width) / 2)
                const my = Math.max(0, (target.height - height) / 2)
                panX = Math.min(mx, Math.max(-mx, dx))
                panY = Math.min(my, Math.max(-my, dy))
            }
            onWidthChanged: fit()
            onHeightChanged: fit()
            Item {
                id: target
                objectName: "selectionTarget"
                readonly property size pixels: LocalSelection.sourceSize
                readonly property real fitScale: Math.min(viewport.width / Math.max(1, pixels.width),
                                                          viewport.height / Math.max(1, pixels.height))
                readonly property real pixelScale: fitScale * viewport.zoom
                x: (viewport.width - width) / 2 + viewport.panX
                y: (viewport.height - height) / 2 + viewport.panY
                width: pixels.width * pixelScale
                height: pixels.height * pixelScale
                clip: true
                Image {
                    id: photo
                    objectName: "selectionImage"
                    // Read a bounded crop at inspection zoom. Keep the same
                    // coordinate system for the picture, brush and guides.
                    readonly property rect crop: {
                        const p = target.pixels, scale = target.pixelScale
                        const full = Qt.rect(0, 0, p.width, p.height)
                        if (viewport.zoom <= 1 || scale <= 0 || (p.width <= 1600 && p.height <= 1200))
                            return full
                        const l = Math.max(0, Math.floor(-target.x / scale) - 1)
                        const t = Math.max(0, Math.floor(-target.y / scale) - 1)
                        const r = Math.min(p.width, Math.ceil((viewport.width - target.x) / scale) + 1)
                        const b = Math.min(p.height, Math.ceil((viewport.height - target.y) / scale) + 1)
                        if (r <= l || b <= t || r - l > 2048 || b - t > 1600) return full
                        return Qt.rect(l, t, r - l, b - t)
                    }
                    readonly property bool cropped: crop.width !== target.pixels.width || crop.height !== target.pixels.height
                    x: crop.x * target.pixelScale
                    y: crop.y * target.pixelScale
                    width: crop.width * target.pixelScale
                    height: crop.height * target.pixelScale
                    source: !LocalSelection.preview || !cropped ? LocalSelection.preview
                        : LocalSelection.preview + "/" + [crop.x, crop.y, crop.width, crop.height].join("/")
                    cache: false
                    smooth: target.pixelScale < 3
                    Accessible.role: Accessible.Graphic
                    Accessible.name: dlg.inspecting ? qsTr("Combined selection. %1.").arg(view.currentText)
                        : qsTr("Selection preview. The active area is cyan and other selected areas are amber.")
                }
                Repeater {
                    model: guides.checked && !dlg.inspecting ? LocalSelection.boxes : []
                    delegate: Rectangle {
                        required property var modelData
                        x: modelData[0] * target.width
                        y: modelData[1] * target.height
                        width: (modelData[2] - modelData[0]) * target.width
                        height: (modelData[3] - modelData[1]) * target.height
                        color: "transparent"
                        border.color: "#aae4f8ff"
                    }
                }
                Repeater {
                    model: guides.checked && !dlg.inspecting ? LocalSelection.points : []
                    delegate: Rectangle {
                        required property var modelData
                        x: modelData[0] * target.width - width / 2
                        y: modelData[1] * target.height - height / 2
                        width: 14
                        height: 14
                        radius: 7
                        color: modelData[2] ? "#117957" : "#b32c42"
                        border.color: "white"
                        Text {
                            anchors.centerIn: parent
                            text: parent.modelData[2] ? "+" : "−"
                            font.bold: true
                            font.pixelSize: 12
                            color: "white"
                        }
                    }
                }
                Rectangle {
                    visible: input.pressed && !input.panning && dlg.mode === 0 && !input.exclude
                    x: Math.min(input.startX, input.mouseX)
                    y: Math.min(input.startY, input.mouseY)
                    width: Math.abs(input.startX - input.mouseX)
                    height: Math.abs(input.startY - input.mouseY)
                    color: Theme.selectionFill
                    border.color: "white"
                }
                Rectangle {
                    visible: dlg.mode !== 0 && input.containsMouse && input.enabled && !input.panning
                    width: input.diameter
                    height: width
                    radius: width / 2
                    x: input.mouseX - radius
                    y: input.mouseY - radius
                    color: "transparent"
                    border.color: "white"
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 1
                        color: "transparent"
                        border.color: "#bb111111"
                        radius: width / 2
                    }
                }
                MouseArea {
                    id: input
                    objectName: "selectionInput"
                    anchors.fill: parent
                    enabled: dlg.interactive
                    acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                    cursorShape: panning ? Qt.ClosedHandCursor : enabled ? Qt.CrossCursor : Qt.BusyCursor
                    preventStealing: true
                    hoverEnabled: true
                    property bool panning: false
                    property bool exclude: false
                    property real startX: 0
                    property real startY: 0
                    property point startPan
                    property var samples: []
                    readonly property real diameter: Math.max(2, dlg.sizePercent / 100 * Math.max(width, height))
                    function unit(x) { return Math.max(0, Math.min(1, x)) }
                    function append(x, y) {
                        if (samples.length < 4096) samples.push([unit(x / width), unit(y / height)])
                        if (dlg.mode !== 0) ink.requestPaint()
                    }
                    onPressed: mouse => {
                        forceActiveFocus(Qt.MouseFocusReason)
                        panning = mouse.button === Qt.MiddleButton
                        exclude = mouse.button === Qt.RightButton || !!(mouse.modifiers & Qt.AltModifier)
                        startX = mouse.x
                        startY = mouse.y
                        startPan = mapToItem(viewport, mouse.x, mouse.y)
                        samples = []
                        if (!panning) append(mouse.x, mouse.y)
                    }
                    onPositionChanged: mouse => {
                        if (!pressed) return
                        if (panning) {
                            const pos = mapToItem(viewport, mouse.x, mouse.y)
                            viewport.pan(viewport.panX + pos.x - startPan.x, viewport.panY + pos.y - startPan.y)
                            startPan = pos
                        } else if (dlg.mode !== 0) append(mouse.x, mouse.y)
                    }
                    onReleased: mouse => {
                        if (panning) { panning = false; return }
                        if (!samples.length) return
                        const x = unit(mouse.x / width)
                        const y = unit(mouse.y / height)
                        if (dlg.mode !== 0) {
                            append(mouse.x, mouse.y)
                            LocalSelection.stroke(samples, dlg.sizePercent / 200, exclude, dlg.mode === 1, dlg.mode === 3)
                        } else if (!exclude && Math.abs(mouse.x - startX) >= 4 && Math.abs(mouse.y - startY) >= 4) {
                            LocalSelection.box(samples[0][0], samples[0][1], x, y)
                        } else LocalSelection.point(x, y, exclude)
                        samples = []
                        ink.requestPaint()
                    }
                    onCanceled: { panning = false; samples = []; ink.requestPaint() }
                    onWheel: wheel => {
                        if (pressed) return
                        const pos = mapToItem(viewport, wheel.x, wheel.y)
                        const x = wheel.x / width - .5
                        const y = wheel.y / height - .5
                        const limit = Math.min(128, Math.max(8, 2 / target.fitScale))
                        viewport.zoom = Math.min(limit, Math.max(1, viewport.zoom * Math.pow(1.2, wheel.angleDelta.y / 120)))
                        viewport.pan(pos.x - viewport.width / 2 - x * width, pos.y - viewport.height / 2 - y * height)
                    }
                }
            }
            // Paint just the visible part of a gesture, even at 8x zoom.
            Canvas {
                id: ink
                anchors.fill: parent
                visible: dlg.mode !== 0 && input.pressed && !input.panning
                opacity: .5
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (!input.samples.length) return
                    ctx.beginPath()
                    ctx.lineWidth = input.diameter
                    ctx.lineJoin = "round"
                    ctx.lineCap = "round"
                    ctx.strokeStyle = input.exclude ? "#ff3c59" : "#00caff"
                    for (let i = 0; i < input.samples.length; ++i) {
                        const p = input.samples[i]
                        const x = target.x + p[0] * target.width
                        const y = target.y + p[1] * target.height
                        if (i === 0) ctx.moveTo(x, y)
                        else ctx.lineTo(x, y)
                    }
                    ctx.stroke()
                }
            }
            Rectangle {
                visible: LocalSelection.running
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 12
                color: Theme.panelRaised
                border.color: Theme.borderStrong
                radius: Theme.rControl
                width: progress.implicitWidth + 24
                height: progress.implicitHeight + 12
                Caption {
                    id: progress
                    anchors.centerIn: parent
                    color: Theme.textPrimary
                    text: LocalSelection.refining ? qsTr("Refining edges…")
                        : LocalSelection.useSam3 && !LocalSelection.backend ? qsTr("Preparing SAM 3…") : qsTr("Updating selection…")
                }
            }
        }

        Caption {
            id: status
            objectName: "selectionStatus"
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            elide: Text.ElideNone
            maximumLineCount: 3
            Accessible.role: Accessible.StaticText
            color: LocalSelection.error ? Theme.warning : Theme.textSecondary
            text: LocalSelection.error || (dlg.inspecting && LocalSelection.previewMode === 4
                ? LocalSelection.canCleanDelete && LocalSelection.deleteMargin > 0
                    ? qsTr("White shows what Delete and AI Fill cover. Set Delete margin to 0 px for the exact selection.")
                    : qsTr("Delete and AI Fill follow the selection. White is fully covered, grey partially and black stays.")
                : dlg.inspecting
                ? qsTr("Showing all areas together. Use a negative Shift edge to trim a fringe. Scroll to zoom in.")
                : dlg.atLimit
                ? qsTr("This image supports %1 areas. Remove one to add another, or apply them together.").arg(LocalSelection.areaLimit)
                : LocalSelection.keepSelection || dlg.multiple
                ? (LocalSelection.areaReady
                    ? qsTr("Cyan is the active area. Amber shows the other areas. Apply combines them into one selection.")
                    : qsTr("Click or draw a box for the new area. The areas in amber stay selected."))
                : LocalSelection.areaReady && LocalSelection.useSam3 && LocalSelection.edgeRadius > 0
                    ? qsTr("Edges refined. Try Refine brush on hair or fur, or check the outline on black and white in View.")
                : LocalSelection.ready
                    ? qsTr("Choose Add area to select another object. Apply replaces the current selection.")
                    : qsTr("Scroll to zoom. Middle-drag to pan. Escape cancels the preview."))
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            DlgButton {
                objectName: "selectionAuto"
                visible: dlg.action !== "object"
                label: dlg.narrow ? qsTr("Detect") : qsTr("Detect again")
                enabled: dlg.interactive
                tooltip: qsTr("Run automatic detection again for just the active area.")
                onClicked: LocalSelection.detect()
            }
            DlgButton {
                objectName: "selectionUndo"
                label: qsTr("Undo")
                tooltip: qsTr("Undo the last change to this preview.")
                tooltipShortcut: "Ctrl+Z"
                enabled: dlg.interactive && LocalSelection.canUndo
                onClicked: LocalSelection.undo()
            }
            DlgButton {
                objectName: "selectionClear"
                label: dlg.multiple && !dlg.narrow ? qsTr("Clear area") : qsTr("Clear")
                tooltip: qsTr("Clear the mask and guides for the active area.")
                enabled: dlg.interactive && (LocalSelection.areaReady || LocalSelection.error !== "")
                onClicked: LocalSelection.clear()
            }
            DlgButton {
                objectName: "selectionInvert"
                label: qsTr("Invert")
                enabled: dlg.interactive && LocalSelection.areaReady
                tooltip: qsTr("Invert only the active area.")
                onClicked: LocalSelection.invert()
            }
            EdgeField {
                objectName: "selectionDeleteMargin"
                visible: LocalSelection.canCleanDelete
                enabled: dlg.interactive && !input.pressed
                Layout.leftMargin: 8
                Layout.preferredWidth: 240
                Layout.maximumWidth: 280
                label: qsTr("Delete margin")
                labelWidth: 86
                readoutWidth: 58
                deleteOnly: true
                applied: LocalSelection.deleteMargin
                from: 0
                to: 8
                decimals: 0
                stepSize: 1
                tooltip: qsTr("Include extra pixels around objects in Delete and AI Fill to remove a fringe. Check View > Delete mask. Zero keeps the exact selection.")
            }
            Item { Layout.fillWidth: true }
            DlgButton {
                objectName: "selectionCancel"
                label: LocalSelection.running ? qsTr("Stop") : qsTr("Cancel")
                tooltip: LocalSelection.running ? qsTr("Stop the calculation and keep the previous preview.")
                          : qsTr("Discard the preview and keep the selection on the canvas.")
                onClicked: if (LocalSelection.running) LocalSelection.stop(); else dlg.close()
            }
            DlgButton {
                objectName: "selectionApply"
                label: qsTr("Apply")
                enabled: dlg.interactive && LocalSelection.ready
                primary: true
                tooltip: qsTr("Apply all areas as one selection in a single undo step.")
                onClicked: if (LocalSelection.apply()) dlg.close()
            }
        }
    }
}
