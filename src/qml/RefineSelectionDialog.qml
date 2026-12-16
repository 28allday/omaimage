import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "refineSelectionDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: 16
    width: Math.min(1140, parent ? parent.width - 24 : 1140)
    height: Math.min(680, parent ? parent.height - 24 : 680)
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property real feather: 0
    property int shift: 0
    property real contrast: 0
    property int edgeRadius: 0
    property int smoothRadius: 0
    property real cleanup: 0
    property int colorRadius: 16
    property int viewMode: 0
    property real overlayOpacity: 0.5
    property bool showOriginal: false
    property int brushMode: 2
    property real brushSize: 24
    property var draft: []
    readonly property string preview: SelectMask.preview
    readonly property string error: SelectMask.error

    function show() {
        feather = 0; shift = 0; contrast = 0; edgeRadius = 0; smoothRadius = 0
        cleanup = 0; colorRadius = 16; output.currentIndex = 0
        viewMode = 0; overlayOpacity = 0.5; showOriginal = false; draft = []
        SelectMask.begin()
        open(); refresh(); featherField.forceActiveFocus()
    }
    function refresh() {
        if (!visible) return false
        return SelectMask.update(edgeRadius, smoothRadius, shift, feather, contrast, cleanup, colorRadius)
    }
    function refreshView() { SelectMask.setView(viewMode, overlayOpacity, showOriginal) }
    function ok() {
        refreshTimer.stop()
        if (refresh() && SelectMask.apply(output.currentIndex)) close()
    }
    function cancel() {
        if (draft.length) { draft = []; brushDraft.requestPaint(); return }
        if (SelectMask.busy) SelectMask.cancel(); else close()
    }
    function appendPoint(x, y) {
        const w = previewImage.paintedWidth, h = previewImage.paintedHeight
        if (w <= 0 || h <= 0 || draft.length >= 20000) return
        const px = (x-(previewImage.width-w)/2)/w, py = (y-(previewImage.height-h)/2)/h
        if (px < 0 || px >= 1 || py < 0 || py >= 1) return
        draft.push(px, py); brushDraft.requestPaint()
    }
    onFeatherChanged: if (visible) refreshTimer.restart()
    onShiftChanged: if (visible) refreshTimer.restart()
    onContrastChanged: if (visible) refreshTimer.restart()
    onEdgeRadiusChanged: if (visible) refreshTimer.restart()
    onSmoothRadiusChanged: if (visible) refreshTimer.restart()
    onCleanupChanged: if (visible) { if (cleanup > 0) output.currentIndex = 2; refreshTimer.restart() }
    onColorRadiusChanged: if (visible) refreshTimer.restart()
    onViewModeChanged: refreshView()
    onOverlayOpacityChanged: refreshView()
    onShowOriginalChanged: refreshView()
    onClosed: { refreshTimer.stop(); draft = []; SelectMask.cancel() }
    Timer { id: refreshTimer; interval: 200; onTriggered: dlg.refresh() }
    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 10
        Keys.onEscapePressed: dlg.cancel()
        Keys.onShortcutOverride: (event) => {
            if (event.key === Qt.Key_Z && (event.modifiers & Qt.ControlModifier)) event.accepted = true
        }
        Keys.onPressed: (event) => {
            if (event.key === Qt.Key_Z && (event.modifiers & Qt.ControlModifier)) {
                if (!SelectMask.busy) SelectMask.undoBrush()
                event.accepted = true
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Select and Mask"); color: Theme.textPrimary; font.pixelSize: Theme.fsHeading; font.bold: true }
            Item { Layout.fillWidth: true }
            Toggle { objectName: "selectMaskOriginal"; label: qsTr("Show original"); checked: dlg.showOriginal
                onToggled: dlg.showOriginal = checked }
        }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 16
            Rectangle {
                objectName: "refinePreviewFrame"
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumWidth: 200
                color: "#20242b"; border.color: Theme.border
                Image {
                    id: previewImage; objectName: "refineMaskPreview"
                    anchors.fill: parent; anchors.margins: 8
                    source: dlg.preview; fillMode: Image.PreserveAspectFit; smooth: true
                    MouseArea {
                        id: brush; objectName: "selectMaskBrush"
                        anchors.fill: parent; enabled: !SelectMask.busy && !!dlg.preview && !dlg.showOriginal
                        cursorShape: Qt.CrossCursor
                        onPressed: (mouse) => { brush.forceActiveFocus(); refreshTimer.stop(); dlg.draft = []; dlg.appendPoint(mouse.x, mouse.y) }
                        onPositionChanged: (mouse) => { if (pressed) dlg.appendPoint(mouse.x, mouse.y) }
                        onReleased: (mouse) => {
                            if (!dlg.draft.length) return
                            dlg.appendPoint(mouse.x, mouse.y)
                            const points = dlg.draft; dlg.draft = []; brushDraft.requestPaint()
                            const mode = (mouse.modifiers & Qt.AltModifier) ? 1 : dlg.brushMode
                            dlg.refresh(); SelectMask.stroke(points, dlg.brushSize, mode)
                        }
                        onCanceled: { dlg.draft = []; brushDraft.requestPaint() }
                    }
                    Canvas {
                        id: brushDraft; anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d"); ctx.reset()
                            const pts = dlg.draft
                            if (pts.length < 2) return
                            const w = previewImage.paintedWidth, h = previewImage.paintedHeight
                            const ox = (width-w)/2, oy = (height-h)/2
                            ctx.strokeStyle = "#80bce9"; ctx.fillStyle = "#80bce9"; ctx.globalAlpha = 0.6
                            ctx.lineWidth = Math.max(1, dlg.brushSize*w/Math.max(1, SelectMask.imageWidth))
                            ctx.lineCap = "round"; ctx.lineJoin = "round"
                            ctx.beginPath(); ctx.moveTo(ox+pts[0]*w, oy+pts[1]*h)
                            for (let i = 2; i < pts.length; i += 2) ctx.lineTo(ox+pts[i]*w, oy+pts[i+1]*h)
                            if (pts.length === 2) { ctx.arc(ox+pts[0]*w, oy+pts[1]*h, ctx.lineWidth/2, 0, 2*Math.PI); ctx.fill() }
                            else ctx.stroke()
                        }
                    }
                }
            }
            Flickable {
                Layout.minimumWidth: 272; Layout.preferredWidth: 272; Layout.maximumWidth: 272
                Layout.fillHeight: true; clip: true
                contentWidth: width; contentHeight: controls.implicitHeight
                boundsBehavior: Flickable.StopAtBounds; ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: controls; width: parent.width - 12; spacing: 10; enabled: !SelectMask.busy
                    ComboField { objectName: "selectMaskView"; Layout.fillWidth: true; caption: qsTr("View")
                        tooltip: qsTr("Check the selection against light and dark backgrounds or inspect the mask itself.")
                        model: [qsTr("Transparency"), qsTr("On black"), qsTr("On white"), qsTr("Red overlay"), qsTr("Mask")]
                        currentIndex: dlg.viewMode; onActivated: (v) => dlg.viewMode = v }
                    SliderField { objectName: "selectMaskOverlayOpacity"; Layout.fillWidth: true; visible: dlg.viewMode === 3
                        label: qsTr("Overlay"); from: 0; to: 100; decimals: 0; suffix: "%"; value: dlg.overlayOpacity*100
                        tooltip: qsTr("Change how clearly the red overlay appears without changing the mask.")
                        onEdited: (v) => dlg.overlayOpacity = v/100 }
                    ComboField { objectName: "selectMaskBrushMode"; Layout.fillWidth: true; caption: qsTr("Brush")
                        tooltip: qsTr("Mark areas to keep or remove. Brush Refine edge over uncertain boundaries such as hair.")
                        model: [qsTr("Keep"), qsTr("Remove"), qsTr("Refine edge")]
                        currentIndex: dlg.brushMode; onActivated: (v) => dlg.brushMode = v }
                    SliderField { objectName: "selectMaskBrushSize"; Layout.fillWidth: true
                        label: qsTr("Size"); from: 1; to: 500; decimals: 0; suffix: "px"; value: dlg.brushSize
                        tooltip: qsTr("Set the correction brush diameter in image pixels.")
                        onEdited: (v) => dlg.brushSize = v }
                    Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                        text: qsTr("Paint over uncertain edges to refine them, or mark areas to Keep and Remove. Alt temporarily removes.") }
                    RowLayout {
                        DlgButton { objectName: "selectMaskUndoBrush"; label: qsTr("Undo brush"); tooltip: qsTr("Undo the last brush change inside this preview."); onClicked: SelectMask.undoBrush() }
                        DlgButton { objectName: "selectMaskResetBrush"; label: qsTr("Reset brushes"); tooltip: qsTr("Remove all brush marks. Undo brush restores them."); onClicked: SelectMask.resetBrushes() }
                    }
                    Text { text: qsTr("Edge refinement"); color: Theme.textPrimary; font.pixelSize: Theme.fsLabel; font.bold: true }
                    SliderField { objectName: "selectMaskRadius"; Layout.fillWidth: true; label: qsTr("Radius")
                        tooltip: qsTr("Search this far either side of the edge. Start small to protect detail.")
                        from: 0; to: 100; decimals: 0; suffix: "px"; value: dlg.edgeRadius; onEdited: (v) => dlg.edgeRadius = Math.round(v) }
                    SliderField { objectName: "selectMaskSmooth"; Layout.fillWidth: true; label: qsTr("Smooth")
                        from: 0; to: 100; decimals: 0; suffix: "px"; value: dlg.smoothRadius; onEdited: (v) => dlg.smoothRadius = Math.round(v) }
                    SliderField { objectName: "refineShift"; Layout.fillWidth: true; label: qsTr("Shift edge")
                        from: -100; to: 100; decimals: 0; suffix: "px"; value: dlg.shift; onEdited: (v) => dlg.shift = Math.round(v) }
                    SliderField { id: featherField; objectName: "refineFeather"; Layout.fillWidth: true; label: qsTr("Feather")
                        from: 0; to: 100; decimals: 1; suffix: "px"; value: dlg.feather; onEdited: (v) => dlg.feather = v }
                    SliderField { objectName: "refineContrast"; Layout.fillWidth: true; label: qsTr("Contrast")
                        tooltip: qsTr("Narrow the soft transition at the selection edge.")
                        from: 0; to: 100; decimals: 0; suffix: "%"; value: dlg.contrast; onEdited: (v) => dlg.contrast = v }
                    Text { text: qsTr("Edge colour cleanup"); color: Theme.textPrimary; font.pixelSize: Theme.fsLabel; font.bold: true }
                    SliderField { objectName: "selectMaskCleanup"; Layout.fillWidth: true; label: qsTr("Amount")
                        tooltip: qsTr("Blend edge colours towards nearby foreground colours. This requires a new layer with a mask.")
                        from: 0; to: 100; decimals: 0; suffix: "%"; value: dlg.cleanup; onEdited: (v) => dlg.cleanup = v }
                    SliderField { objectName: "selectMaskColorRadius"; Layout.fillWidth: true; label: qsTr("Distance"); enabled: dlg.cleanup > 0
                        tooltip: qsTr("How far to look for foreground colour during edge cleanup.")
                        from: 1; to: 100; decimals: 0; suffix: "px"; value: dlg.colorRadius; onEdited: (v) => dlg.colorRadius = Math.round(v) }
                }
            }
        }
        Text { Layout.fillWidth: true; visible: dlg.error.length > 0; text: dlg.error
            color: Theme.textPrimary; wrapMode: Text.WordWrap; font.pixelSize: Theme.fsLabel }
        RowLayout {
            Layout.fillWidth: true; spacing: 12
            ComboField { id: output; objectName: "refineOutput"; Layout.preferredWidth: 245; caption: qsTr("Output")
                tooltip: qsTr("Keep a selection, add a layer mask or create a new masked copy while hiding the original.")
                enabled: !SelectMask.busy && dlg.cleanup === 0
                model: [qsTr("Selection"), qsTr("Mask on current layer"), qsTr("New layer with mask")] }
            Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                text: output.currentIndex === 2 ? qsTr("Creates a raster copy and hides the original beneath it.") : qsTr("Apply keeps your changes. Cancel leaves the document untouched.") }
            DlgButton { objectName: "refineCancel"; label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "refineApply"; label: qsTr("Apply"); tooltip: qsTr("Apply the chosen output in one undo step."); primary: true; enabled: SelectMask.canApply; onClicked: dlg.ok() }
        }
    }
}
