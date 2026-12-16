import QtQuick
import QtQuick.Layouts
import "ui"

// The Information panel: the pointer and the colour under it, the
// document's facts, the selection's bounds, and up to four colour sample
// points placed with Shift-click on the Color Picker. Nothing is guessed:
// a fact the engine cannot give is left out.
Item {
    id: panel
    property Item canvas: null
    property var info: ({})
    property var samples: []
    function refresh() {
        if (!visible) return
        info = Engine.hasImage ? Engine.docInfo() : {}
        const out = []
        const points = Engine.samplePoints
        for (let i = 0; i < points.length; i++) {
            const c = Engine.colourAt(points[i].x, points[i].y)
            out.push({ x: points[i].x, y: points[i].y, hex: c.hex !== undefined ? c.hex : "", r: c.r, g: c.g, b: c.b })
        }
        samples = out
    }
    Timer { id: debounce; interval: 150; repeat: false; onTriggered: panel.refresh() }
    function schedule() { debounce.restart() }
    onVisibleChanged: schedule()
    Connections {
        target: Engine
        function onImageChanged() { panel.schedule() }
        function onDocsChanged() { panel.schedule() }
        function onSamplePointsChanged() { panel.schedule() }
    }
    Connections {
        target: panel.canvas
        function onContentChanged() { panel.schedule() }
    }
    Component.onCompleted: schedule()
    // not while a button is down: the readout would flush the projection on every drag event
    readonly property var under: panel.canvas && panel.canvas.pointerInside && !panel.canvas.pointerDown && Engine.hasImage
        ? Engine.colourAt(Math.floor(panel.canvas.pointerX), Math.floor(panel.canvas.pointerY)) : ({})
    function byte(v) { return v === undefined ? "" : Math.round(Math.max(0, Math.min(1, v)) * 255) }
    function bytes(n) { return n === undefined ? "" : n > 1048576 ? (n / 1048576).toFixed(1) + " MB" : n > 1024 ? (n / 1024).toFixed(0) + " kB" : n + " B" }

    implicitHeight: layout.implicitHeight + 2 * Theme.s2
    ColumnLayout {
        id: layout
        anchors.fill: parent
        anchors.margins: Theme.s2
        spacing: Theme.s1
        GridLayout {
            Layout.fillWidth: true
            columns: 4; columnSpacing: Theme.s2; rowSpacing: 0
            Text { text: qsTr("X"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { objectName: "infoPointerX"; text: panel.canvas && panel.canvas.pointerInside ? Math.floor(panel.canvas.pointerX) : "—"; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("Y"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.canvas && panel.canvas.pointerInside ? Math.floor(panel.canvas.pointerY) : "—"; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("RGB"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.under.hex !== undefined ? panel.byte(panel.under.r) + " " + panel.byte(panel.under.g) + " " + panel.byte(panel.under.b) : "—"; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; Layout.columnSpan: 2 }
            Rectangle { width: 14; height: 14; radius: 2; border.color: Theme.border; color: panel.under.hex !== undefined ? panel.under.hex : "transparent" }
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }
        GridLayout {
            Layout.fillWidth: true
            columns: 2; columnSpacing: Theme.s2; rowSpacing: 0
            visible: Engine.hasImage
            Text { text: qsTr("Document"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.info.width !== undefined ? panel.info.width + " × " + panel.info.height + (panel.info.resolution > 0 ? "  " + Math.round(panel.info.resolution) + " ppi" : "") : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; elide: Text.ElideRight; Layout.fillWidth: true }
            Text { text: qsTr("Precision"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.info.precision !== undefined ? panel.info.precision : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; elide: Text.ElideRight; Layout.fillWidth: true }
            Text { text: qsTr("Profile"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.info.profile !== undefined ? panel.info.profile : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; elide: Text.ElideRight; Layout.fillWidth: true }
            Text { text: qsTr("Layers"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.info.layers !== undefined ? panel.info.layers : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("Memory"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { objectName: "infoMemory"; text: panel.bytes(panel.info.memory); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("Selection"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.info.selection ? panel.info.selX + ", " + panel.info.selY + "  " + panel.info.selW + " × " + panel.info.selH : qsTr("none"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; Layout.fillWidth: true; wrapMode: Text.Wrap }
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border; visible: panel.samples.length > 0 }
        Repeater {
            model: panel.samples
            RowLayout {
                required property int index
                required property var modelData
                Layout.fillWidth: true
                spacing: Theme.s2
                Text { text: "#" + (index + 1); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                Text { text: modelData.x + ", " + modelData.y; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
                Rectangle { width: 12; height: 12; radius: 2; border.color: Theme.border; color: modelData.hex !== "" ? modelData.hex : "transparent" }
                Text { text: modelData.hex !== "" ? panel.byte(modelData.r) + " " + panel.byte(modelData.g) + " " + panel.byte(modelData.b) : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; Layout.fillWidth: true }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Shift-click with the Color Picker to add a sample point"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel; wrapMode: Text.WordWrap; Layout.fillWidth: true; visible: panel.samples.length === 0 && Engine.hasImage }
            DlgButton { visible: panel.samples.length > 0; label: qsTr("Clear samples"); onClicked: Engine.clearSamplePoints() }
        }
        Item { Layout.fillHeight: true }
        EmptyState {
            visible: !Engine.hasImage
            Layout.alignment: Qt.AlignHCenter
            iconName: "info"
            description: qsTr("Open a document to see its facts")
        }
    }
}
