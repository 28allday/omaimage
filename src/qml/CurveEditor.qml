import QtQuick
import QtQuick.Controls as C
import "ui"

// PSD-style curves grid for the gimp:curves session: click adds a
// point on the curve, drag moves it (x kept between its neighbours),
// right-click or dragging it off the grid deletes it, Delete removes the
// selected point. Input/Output
// read in 0..255 like PSD. All state lives in the engine's curve;
// this only draws it and forwards edits.
Item {
    id: ed
    objectName: "curveEditor"
    implicitWidth: 256; implicitHeight: 256 + 18 + 24 + (pointModel ? 30 : 0)
    readonly property bool pointModel: Engine.curvePointModel
    property int selected: -1
    property var points: []
    readonly property int grid: 256
    property real hoverIn: -1
    property real hoverOut: -1
    property bool freeMode: false   // pencil: drag draws samples, no points
    property point lastDraw: Qt.point(-1, -1)

    // canned point sets (own values, standard); applied to the
    // current channel's curve. Index 0 is the "nothing chosen" label a
    // hand edit falls back to.
    readonly property var presets: [
        { name: qsTr("Custom"),            pts: [] },
        { name: qsTr("Linear"),            pts: [Qt.point(0, 0), Qt.point(1, 1)] },
        { name: qsTr("Lighter"),           pts: [Qt.point(0, 0), Qt.point(0.5, 0.62), Qt.point(1, 1)] },
        { name: qsTr("Darker"),            pts: [Qt.point(0, 0), Qt.point(0.5, 0.38), Qt.point(1, 1)] },
        { name: qsTr("Increase Contrast"), pts: [Qt.point(0, 0), Qt.point(0.28, 0.22), Qt.point(0.72, 0.78), Qt.point(1, 1)] },
        { name: qsTr("Strong Contrast"),   pts: [Qt.point(0, 0), Qt.point(0.3, 0.19), Qt.point(0.7, 0.81), Qt.point(1, 1)] },
        { name: qsTr("Negative"),          pts: [Qt.point(0, 1), Qt.point(1, 0)] }
    ]

    // Integer presets are explicit user edits on the point-model route.
    readonly property var codePresets: [
        [], [Qt.point(0, 0), Qt.point(255, 255)],
        [Qt.point(0, 0), Qt.point(128, 158), Qt.point(255, 255)],
        [Qt.point(0, 0), Qt.point(128, 97), Qt.point(255, 255)],
        [Qt.point(0, 0), Qt.point(71, 56), Qt.point(184, 199), Qt.point(255, 255)],
        [Qt.point(0, 0), Qt.point(77, 48), Qt.point(179, 207), Qt.point(255, 255)],
        [Qt.point(0, 255), Qt.point(255, 0)]
    ]
    readonly property bool hasSelectedPoint: selected >= 0 && selected < points.length && !freeMode
    function canDeleteSelected() {
        return hasSelectedPoint && (pointModel ? points.length > 2 : selected > 0 && selected < points.length - 1)
    }
    function deleteSelected() {
        if (!canDeleteSelected()) return
        Engine.curveDelete(selected); selected = -1; presetCombo.currentIndex = 0
    }
    function inputCodeMin() { return selected > 0 ? Math.round(points[selected - 1].x * 255) + 1 : 0 }
    function inputCodeMax() { return selected >= 0 && selected < points.length - 1 ? Math.round(points[selected + 1].x * 255) - 1 : 255 }

    property var bins: []
    // The histogram is the input picture, so a drag does not change it.
    function refresh() { points = Engine.curvePoints(); if (!area.dragging) bins = Engine.filterHistogram(-1); freeMode = Engine.curveType() === 1; canvas.requestPaint() }
    Component.onCompleted: refresh()
    Connections {
        target: Engine
        function onCurveChanged() { ed.refresh() }
        function onFilterChanged() { ed.selected = -1; ed.refresh() }
        function onCurvePointPicked(i) { ed.selected = i; ed.refresh(); presetCombo.currentIndex = 0 }
    }

    // A drag keeps only the newest pointer position and sends it once a
    // frame. The preview is drawn before the next one, so the point stays
    // under the pointer on a large picture.
    property var pendingMove: null
    function queueMove(p) { pendingMove = p; if (!moveTimer.running) moveTimer.start() }
    function applyMove() {
        moveTimer.stop()
        const p = pendingMove
        pendingMove = null
        if (!p || selected < 0 || selected >= points.length) return
        if (pointModel) {
            const input = Math.max(inputCodeMin(), Math.min(inputCodeMax(), Math.round(p.x * 255)))
            Engine.curveSetCode(selected, input, p.y * 255)
            return
        }
        // keep x strictly between the neighbours so points never cross
        let lo = 0, hi = 1
        const eps = 1 / grid
        if (selected > 0) lo = points[selected - 1].x + eps
        if (selected < points.length - 1) hi = points[selected + 1].x - eps
        // end points stay on their edge
        const x = (selected === 0) ? 0 : (selected === points.length - 1) ? 1
                : Math.max(lo, Math.min(hi, p.x))
        Engine.curveSet(selected, x, p.y)
    }
    Timer { id: moveTimer; interval: 16; onTriggered: ed.applyMove() }

    // grid ↔ curve space (y up)
    function toCurve(px, py) { return Qt.point(Math.max(0, Math.min(1, px / grid)), Math.max(0, Math.min(1, 1 - py / grid))) }
    function toGrid(x, y) { return Qt.point(x * grid, (1 - y) * grid) }

    Canvas {
        id: canvas
        width: ed.grid; height: ed.grid
        onPaint: {
            const c = getContext("2d")
            c.clearRect(0, 0, width, height)
            c.fillStyle = Theme.pasteboard
            c.fillRect(0, 0, width, height)
            if (ed.bins.length > 0) {   // input histogram behind the grid
                c.fillStyle = Theme.channelFill(Engine.filterChannel, Theme.controlBg)
                c.beginPath(); c.moveTo(0, height)
                for (let i = 0; i < ed.bins.length; i++)
                    c.lineTo(i * width / (ed.bins.length - 1), height - ed.bins[i] * (height - 2))
                c.lineTo(width, height); c.closePath(); c.fill()
            }
            c.strokeStyle = Theme.border; c.lineWidth = 1
            for (let i = 1; i < 4; i++) {
                const q = Math.round(i * width / 4) + 0.5
                c.beginPath(); c.moveTo(q, 0); c.lineTo(q, height); c.stroke()
                c.beginPath(); c.moveTo(0, q); c.lineTo(width, q); c.stroke()
            }
            c.strokeStyle = Theme.textMuted; c.setLineDash([3, 3])
            c.beginPath(); c.moveTo(0, height); c.lineTo(width, 0); c.stroke()
            c.setLineDash([])
            // the curve itself draws in the channel's colour
            c.strokeStyle = Theme.channelColor(Engine.filterChannel, Theme.textPrimary)
            c.lineWidth = 1.5
            c.beginPath()
            for (let px = 0; px <= width; px += 2) {
                const y = Engine.curveMap(px / width)
                const gy = (1 - y) * height
                if (px === 0) c.moveTo(px, gy); else c.lineTo(px, gy)
            }
            c.stroke()
            for (let i = 0; !ed.freeMode && i < ed.points.length; i++) {
                const g = ed.toGrid(ed.points[i].x, ed.points[i].y)
                c.beginPath(); c.arc(g.x, g.y, i === ed.selected ? 5 : 4, 0, Math.PI * 2)
                c.fillStyle = i === ed.selected ? Theme.accent : Theme.pasteboard
                c.strokeStyle = i === ed.selected ? Theme.accent : Theme.textPrimary
                c.fill(); c.stroke()
            }
            c.strokeStyle = Theme.border; c.lineWidth = 1
            c.strokeRect(0.5, 0.5, width - 1, height - 1)
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            // The settings list scrolls. Keep the drag here so the list cannot
            // take it and leave the point following the pointer.
            preventStealing: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: dragging ? Qt.ClosedHandCursor : Qt.CrossCursor
            property bool dragging: false
            onCanceled: { ed.applyMove(); dragging = false }
            onPressed: (m) => {
                // Finish a pending numeric edit while its original point is selected.
                if (ed.pointModel) ed.forceActiveFocus()
                presetCombo.currentIndex = 0   // a hand edit is Custom again
                const p = ed.toCurve(m.x, m.y)
                if (m.button === Qt.RightButton) {   // remove the point under the pointer
                    const target = ed.freeMode ? -1 : Engine.curveClosest(p.x, p.y, 10 / ed.grid)
                    if (target >= 0) { ed.selected = target; ed.deleteSelected() }
                    ed.forceActiveFocus(); canvas.requestPaint()
                    return
                }
                if (ed.freeMode) {   // pencil: paint the sample under the press
                    Engine.curveDraw(p.x, p.y, p.x, p.y)
                    ed.lastDraw = p
                    dragging = true
                    ed.forceActiveFocus()
                    return
                }
                const hit = Engine.curveClosest(p.x, p.y, 10 / ed.grid)
                if (hit >= 0) ed.selected = hit
                else {   // a new point starts on the curve, so the picture does not jump
                    const on = Engine.curveMap(p.x)
                    ed.selected = ed.pointModel ? Engine.curveAddCode(p.x * 255, on * 255) : Engine.curveAdd(p.x, on)
                }
                dragging = ed.selected >= 0
                ed.forceActiveFocus()
                canvas.requestPaint()
            }
            onPositionChanged: (m) => {
                ed.hoverIn = Math.max(0, Math.min(1, m.x / ed.grid))
                ed.hoverOut = Engine.curveMap(ed.hoverIn)
                if (dragging && !pressed) dragging = false
                if (!dragging) return
                if (ed.freeMode) {   // interpolated segment from the last event
                    const q = ed.toCurve(m.x, m.y)
                    Engine.curveDraw(ed.lastDraw.x, ed.lastDraw.y, q.x, q.y)
                    ed.lastDraw = q
                    return
                }
                if (ed.selected >= 0) ed.queueMove(ed.toCurve(m.x, m.y))
            }
            onReleased: (m) => {
                ed.applyMove()
                if (dragging && ed.canDeleteSelected() &&
                    (m.x < -20 || m.x > width + 20 || m.y < -20 || m.y > height + 20)) {
                    ed.deleteSelected()   // dragged off the grid
                }
                dragging = false
            }
            onExited: { ed.hoverIn = -1; ed.hoverOut = -1 }
        }
    }
    Keys.onDeletePressed: ed.deleteSelected()
    Keys.onPressed: (e) => { if (e.key === Qt.Key_Backspace) { ed.deleteSelected(); e.accepted = true } }

    Rectangle {   // freehand (pencil) toggle: drag on the grid draws the curve
        id: pencil
        objectName: "curvePencil"
        opacity: ed.pointModel ? 0.4 : 1
        anchors.top: canvas.bottom; anchors.topMargin: 2
        anchors.right: dropper.left; anchors.rightMargin: 4
        width: 26; height: 16; radius: 3
        color: ed.freeMode ? Theme.accent : Theme.controlBg
        border.color: ed.freeMode ? Theme.accent : Theme.border
        Text {
            anchors.centerIn: parent
            text: "✏"; color: ed.freeMode ? "white" : Theme.textSecondary; font.pixelSize: 10
        }
        TapHandler {
            enabled: !ed.pointModel
            onTapped: {
                Engine.filterPickMode = 0   // the dropper is a point tool
                Engine.curveSetType(ed.freeMode ? 0 : 1)
            }
        }
        HoverHandler { id: pencilHover }
        Tip { visible: pencilHover.hovered; text: ed.pointModel ? qsTr("Freehand curves are not available for this adjustment") : qsTr("Freehand: drag on the grid to draw the curve") }
    }
    Rectangle {   // on-image eyedropper: click the picture to add a point at that tone
        id: dropper
        objectName: "curveDropper"
        visible: !ed.freeMode
        readonly property bool armed: Engine.filterPickMode === 1
        anchors.top: canvas.bottom; anchors.topMargin: 2
        anchors.right: canvas.right
        width: 26; height: 16; radius: 3
        color: armed ? Theme.accent : Theme.controlBg
        border.color: armed ? Theme.accent : Theme.border
        Text {
            anchors.centerIn: parent
            text: "✎"; color: dropper.armed ? "white" : Theme.textSecondary; font.pixelSize: 10
        }
        TapHandler { onTapped: Engine.filterPickMode = dropper.armed ? 0 : 1 }
        HoverHandler { id: dropperHover }
        Tip { visible: dropperHover.hovered; text: qsTr("Click the image to add a point at that tone") }
    }
    Row {
        anchors.top: canvas.bottom; anchors.topMargin: 22
        anchors.left: parent.left
        spacing: 6
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Preset:")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        DarkCombo {
            id: presetCombo
            objectName: "curvePresets"
            width: 140
            model: ed.presets.map(p => p.name)
            onActivated: (i) => { if (i > 0) { if (ed.pointModel) { Engine.curveSetCodePoints(ed.codePresets[i]); ed.selected = -1 } else Engine.curveSetPoints(ed.presets[i].pts) } }
        }
        DlgButton {
            anchors.verticalCenter: parent.verticalCenter
            label: qsTr("Auto")
            onClicked: { Engine.curveAuto(); presetCombo.currentIndex = 0 }
        }
    }
    Text {
        anchors.top: canvas.bottom; anchors.topMargin: 4
        anchors.left: parent.left
        color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        text: {
            let x = ed.hoverIn, y = ed.hoverOut
            if (ed.selected >= 0 && ed.selected < ed.points.length && !(area.containsMouse && !area.dragging)) {
                x = ed.points[ed.selected].x; y = ed.points[ed.selected].y
            }
            if (x < 0) return qsTr("Input:") + " —   " + qsTr("Output:") + " —"
            return qsTr("Input:") + " " + Math.round(x * 255) + "   " + qsTr("Output:") + " " + Math.round(y * 255)
        }
    }

    Row {
        visible: ed.pointModel
        anchors.top: canvas.bottom; anchors.topMargin: 48
        anchors.left: parent.left
        spacing: 6
        Repeater {
            model: [qsTr("Input:"), qsTr("Output:")]
            Row {
                required property int index
                required property string modelData
                spacing: 4
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: parent.modelData; color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                }
                EntryField {
                    id: pointCode
                    objectName: index === 0 ? "curveInputCode" : "curveOutputCode"
                    width: 64; height: 24
                    enabled: ed.hasSelectedPoint
                    property bool userEdited: false
                    readonly property int minimum: index === 0 && enabled ? ed.inputCodeMin() : 0
                    readonly property int maximum: index === 0 && enabled ? ed.inputCodeMax() : 255
                    readonly property int valueCode: enabled ? Math.round((index === 0 ? ed.points[ed.selected].x : ed.points[ed.selected].y) * 255) : 0
                    text: enabled ? String(valueCode) : ""
                    color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
                    horizontalAlignment: Text.AlignRight; selectByMouse: true
                    validator: IntValidator { bottom: pointCode.minimum; top: pointCode.maximum }
                    background: Rectangle {
                        color: Theme.controlBg; radius: Theme.rControl
                        border.color: pointCode.activeFocus ? Theme.accent : Theme.border
                    }
                    function refreshText() { text = Qt.binding(() => enabled ? String(valueCode) : "") }
                    function applyCode(code) {
                        if (!enabled) return
                        const value = Math.max(minimum, Math.min(maximum, code))
                        const point = ed.points[ed.selected]
                        Engine.curveSetCode(ed.selected, index === 0 ? value : point.x * 255,
                                            index === 1 ? value : point.y * 255)
                        presetCombo.currentIndex = 0
                    }
                    function commitText() {
                        if (userEdited && acceptableInput) applyCode(Number(text))
                        userEdited = false; refreshText()
                    }
                    onTextEdited: userEdited = true
                    onEditingFinished: commitText()
                    // IntValidator suppresses editingFinished for intermediate text.
                    onActiveFocusChanged: { if (!activeFocus) commitText() }
                    Keys.onReturnPressed: (event) => { commitText(); event.accepted = true }
                    Keys.onEnterPressed: (event) => { commitText(); event.accepted = true }
                    Keys.onEscapePressed: (event) => { userEdited = false; refreshText(); ed.forceActiveFocus(); event.accepted = true }
                    Keys.onUpPressed: (event) => { applyCode(valueCode + 1); userEdited = false; refreshText(); event.accepted = true }
                    Keys.onDownPressed: (event) => { applyCode(valueCode - 1); userEdited = false; refreshText(); event.accepted = true }
                    Connections {
                        target: Engine
                        function onFilterChanged() { pointCode.userEdited = false; pointCode.refreshText() }
                        // An external edit/channel/pick may already have changed the model.
                        // Drop that stale draft instead of applying it to the new selection.
                        function onCurveChanged() { pointCode.userEdited = false; pointCode.refreshText() }
                        function onCurvePointPicked(i) { pointCode.userEdited = false; pointCode.refreshText() }
                    }
                }
            }
        }
    }
}
