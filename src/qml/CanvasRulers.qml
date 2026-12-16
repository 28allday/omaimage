import QtQuick
import "ui"

// Horizontal or vertical ruler in image pixels, driven by the canvas's
// pan and zoom. Tick spacing snaps to a 1-2-5 series so labels never
// collide; the pointer position is echoed as a hairline.
Canvas {
    id: ruler
    property Item canvas: null
    property bool vertical: false
    property real pointer: -1     // view px along the ruler, -1 = none
    property int unit: 0          // 0 pixels, 1 inches, 2 centimetres, 3 millimetres
    property real resolution: 72  // the document's pixels per inch
    renderStrategy: Canvas.Immediate
    onPointerChanged: requestPaint()
    onUnitChanged: requestPaint()
    onResolutionChanged: requestPaint()

    // image pixels per ruler unit
    function unitPx() {
        const r = resolution > 0 ? resolution : 72
        return unit === 1 ? r : unit === 2 ? r / 2.54 : unit === 3 ? r / 25.4 : 1
    }
    Connections {
        target: ruler.canvas
        function onViewChanged() { ruler.requestPaint() }
        function onZoomChanged() { ruler.requestPaint() }
        function onImageChanged() { ruler.requestPaint() }
    }
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    function step(zoom) {
        // aim for a labelled tick every ~80 view px
        const raw = 80 / zoom
        const p = Math.pow(10, Math.floor(Math.log10(raw)))
        for (const m of [1, 2, 5, 10]) if (m * p >= raw) return m * p
        return 10 * p
    }

    onPaint: {
        const c = getContext("2d")
        c.reset()
        c.fillStyle = Theme.rulerBg
        c.fillRect(0, 0, width, height)
        const len = vertical ? height : width
        const thick = vertical ? width : height
        c.strokeStyle = Theme.border; c.lineWidth = 1
        c.beginPath()
        if (vertical) { c.moveTo(thick - 0.5, 0); c.lineTo(thick - 0.5, len) }
        else { c.moveTo(0, thick - 0.5); c.lineTo(len, thick - 0.5) }
        c.stroke()
        if (!canvas || !canvas.hasImage) return
        const z = canvas.zoom * unitPx()   // view px per ruler unit
        const pan = vertical ? canvas.panY : canvas.panX
        const major = step(z), minor = major / 5
        const first = Math.floor(-pan / z / minor) * minor
        const last = (len - pan) / z
        c.strokeStyle = Theme.rulerTick
        c.fillStyle = Theme.rulerText
        c.font = Theme.fsRuler + "px " + Theme.fontFamily
        c.textBaseline = "top"
        c.beginPath()
        for (let v = first; v <= last; v += minor) {
            const p = Math.round(pan + v * z) + 0.5
            const isMajor = Math.abs(v / major - Math.round(v / major)) < 1e-6
            const tl = isMajor ? thick * 0.55 : thick * 0.25
            if (vertical) { c.moveTo(thick, p); c.lineTo(thick - tl, p) }
            else { c.moveTo(p, thick); c.lineTo(p, thick - tl) }
            if (isMajor) {
                const label = major >= 1 ? String(Math.round(v)) : v.toFixed(major >= 0.1 ? 1 : 2)
                if (vertical) {
                    c.save(); c.translate(2, p + 2); c.rotate(-Math.PI / 2)
                    c.textAlign = "right"; c.fillText(label, 0, 0); c.restore()
                } else {
                    c.textAlign = "left"; c.fillText(label, p + 3, 2)
                }
            }
        }
        c.stroke()
        if (pointer >= 0) {
            c.strokeStyle = Theme.accent
            c.beginPath()
            const p = Math.round(pointer) + 0.5
            if (vertical) { c.moveTo(0, p); c.lineTo(thick, p) }
            else { c.moveTo(p, 0); c.lineTo(p, thick) }
            c.stroke()
        }
    }
}
