import QtQuick
import "ui"

// Input histogram silhouette for Levels / Curves: 256 bins from
// Engine.filterHistogram() on the config's current channel, refreshed
// when the session or its channel changes.
Canvas {
    id: hv
    objectName: "histogramView"
    property var bins: []
    property color fill: Theme.controlBg
    width: 256; height: 64
    property int shownChannel: -1
    function refresh() { bins = Engine.filterHistogram(-1); shownChannel = Engine.filterChannel; requestPaint() }
    Component.onCompleted: refresh()
    Connections {
        target: Engine
        function onFilterChanged() { hv.refresh() }
        // curveChanged fires on every value set; the input histogram only
        // changes with the channel, and reading it is a pass over the layer
        function onCurveChanged() { if (Engine.filterChannel !== hv.shownChannel) hv.refresh() }
    }
    onPaint: {
        const c = getContext("2d")
        c.clearRect(0, 0, width, height)
        c.fillStyle = Theme.pasteboard
        c.fillRect(0, 0, width, height)
        if (bins.length > 0) {
            c.fillStyle = Theme.channelFill(Engine.filterChannel, fill)
            c.beginPath(); c.moveTo(0, height)
            for (let i = 0; i < bins.length; i++)
                c.lineTo(i * width / (bins.length - 1), height - bins[i] * (height - 2))
            c.lineTo(width, height); c.closePath(); c.fill()
        }
        c.strokeStyle = Theme.border; c.lineWidth = 1
        c.strokeRect(0.5, 0.5, width - 1, height - 1)
    }
}
