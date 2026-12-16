import QtQuick
import QtQuick.Layouts
import "ui"

// The Histogram panel: the document's own histogram, any time, on the
// selected layer or the whole image and on any channel, with statistics.
// Recomputed a moment after the picture or the layer stack changes, and
// only while the panel is showing: a 24 MP walk is not free.
Item {
    id: panel
    property int source: 0      // 0 the selected layer, 1 the image
    property int channel: 0     // the engine's channels: value, red, green, blue, alpha, luminance
    property var bins: []
    property var stats: ({})
    function refresh() {
        if (!visible || !Engine.hasImage) { bins = []; stats = {}; view.requestPaint(); return }
        bins = Engine.docHistogram(source, channel)
        stats = Engine.docHistogramStats(source, channel)
        view.requestPaint()
    }
    Timer { id: debounce; interval: 300; repeat: false; onTriggered: panel.refresh() }
    function schedule() { debounce.restart() }
    onVisibleChanged: schedule()
    onSourceChanged: schedule()
    onChannelChanged: schedule()
    Connections {
        target: Engine
        function onImageChanged() { panel.schedule() }
        function onDocsChanged() { panel.schedule() }
        function onFilterChanged() { panel.schedule() }
    }
    Connections {
        target: Layers
        function onLayersChanged() { panel.schedule() }
    }
    Component.onCompleted: schedule()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s2
        spacing: Theme.s1
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            ComboField {
                objectName: "histogramSource"
                Layout.fillWidth: true
                Layout.preferredWidth: 112
                tooltip: qsTr("Whether the graph reads the selected layer alone or the whole picture.")
                model: [qsTr("Layer"), qsTr("Image")]
                currentIndex: panel.source
                onActivated: (i) => panel.source = i
            }
            ComboField {
                objectName: "histogramChannel"
                Layout.fillWidth: true
                tooltip: qsTr("Which channel the graph plots: overall value, one colour, transparency or perceived brightness.")
                model: [qsTr("Value"), qsTr("Red"), qsTr("Green"), qsTr("Blue"), qsTr("Alpha"), qsTr("Luminance")]
                currentIndex: panel.channel
                onActivated: (i) => panel.channel = i
            }
        }
        Canvas {
            id: view
            objectName: "histogramPanelView"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 48
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            onPaint: {
                const c = getContext("2d")
                c.clearRect(0, 0, width, height)
                c.fillStyle = Theme.pasteboard
                c.fillRect(0, 0, width, height)
                const b = panel.bins
                if (b.length > 1) {
                    c.fillStyle = Theme.channelFill(panel.channel, Theme.controlBg)
                    c.beginPath(); c.moveTo(0, height)
                    for (let i = 0; i < b.length; i++)
                        c.lineTo(i * width / (b.length - 1), height - b[i] * (height - 2))
                    c.lineTo(width, height); c.closePath(); c.fill()
                }
                c.strokeStyle = Theme.border; c.lineWidth = 1
                c.strokeRect(0.5, 0.5, width - 1, height - 1)
            }
        }
        GridLayout {
            Layout.fillWidth: true
            columns: 4
            columnSpacing: Theme.s2
            rowSpacing: 0
            visible: panel.stats.pixels !== undefined
            Text { text: qsTr("Mean"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.stats.mean !== undefined ? (panel.stats.mean * 255).toFixed(1) : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("Std dev"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.stats.stdDev !== undefined ? (panel.stats.stdDev * 255).toFixed(1) : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("Median"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.stats.median !== undefined ? Math.round(panel.stats.median * 255) : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Text { text: qsTr("Pixels"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text { text: panel.stats.pixels !== undefined ? Math.round(panel.stats.pixels) : ""; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
        }
        EmptyState {
            visible: !Engine.hasImage
            Layout.alignment: Qt.AlignHCenter
            iconName: "chart-column"
            description: qsTr("Open a document to see its histogram")
        }
    }
}
