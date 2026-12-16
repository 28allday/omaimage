import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: root
    objectName: "rawToneCurve"
    property var points: [0, .25, .5, .75, 1]
    property int selected: 2
    signal edited(int index, real value)
    spacing: 8
    onPointsChanged: plot.requestPaint()
    onSelectedChanged: plot.requestPaint()
    function change(value) { edited(selected, Math.max(0, Math.min(1, value))) }
    Canvas {
        id: plot
        objectName: "rawCurvePlot"
        Layout.fillWidth: true
        Layout.preferredHeight: width
        activeFocusOnTab: true
        Accessible.role: Accessible.Slider
        Accessible.name: qsTr("Tone curve output at %1 percent input").arg(root.selected * 25)
        Accessible.description: qsTr("Left and right select a point. Up and down adjust its output.")
        onActiveFocusChanged: requestPaint()
        Keys.onLeftPressed: root.selected = Math.max(0, root.selected - 1)
        Keys.onRightPressed: root.selected = Math.min(4, root.selected + 1)
        Keys.onUpPressed: event => root.change(root.points[root.selected] + (event.modifiers & Qt.ShiftModifier ? .01 : .001))
        Keys.onDownPressed: event => root.change(root.points[root.selected] - (event.modifiers & Qt.ShiftModifier ? .01 : .001))
        onPaint: {
            const c = getContext("2d"), w = width - 16, h = height - 16
            c.clearRect(0, 0, width, height)
            c.fillStyle = Theme.controlBg; c.fillRect(0, 0, width, height)
            c.strokeStyle = activeFocus ? Theme.accent : Theme.border
            c.strokeRect(8, 8, w, h)
            c.strokeStyle = Theme.border
            for (let i = 1; i < 4; i++) {
                c.beginPath(); c.moveTo(8 + w * i / 4, 8); c.lineTo(8 + w * i / 4, 8 + h); c.stroke()
                c.beginPath(); c.moveTo(8, 8 + h * i / 4); c.lineTo(8 + w, 8 + h * i / 4); c.stroke()
            }
            c.strokeStyle = Theme.textMuted
            c.beginPath(); c.moveTo(8, 8 + h); c.lineTo(8 + w, 8); c.stroke()
            c.strokeStyle = Theme.textPrimary; c.lineWidth = 2
            c.beginPath()
            for (let p = 0; p < 5; p++) {
                const x = 8 + w * p / 4, y = 8 + h * (1 - root.points[p])
                if (p === 0) c.moveTo(x, y); else c.lineTo(x, y)
            }
            c.stroke(); c.lineWidth = 1
            for (let p = 0; p < 5; p++) {
                c.beginPath(); c.arc(8 + w * p / 4, 8 + h * (1 - root.points[p]), 5, 0, Math.PI * 2)
                c.fillStyle = p === root.selected ? Theme.accent : Theme.textPrimary; c.fill()
            }
        }
        MouseArea {
            anchors.fill: parent
            function adjust(mouse) { root.change(1 - (mouse.y - 8) / (height - 16)) }
            onPressed: mouse => {
                plot.forceActiveFocus()
                root.selected = Math.max(0, Math.min(4, Math.round((mouse.x - 8) / (width - 16) * 4)))
                adjust(mouse)
            }
            onPositionChanged: mouse => { if (pressed) adjust(mouse) }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Text {text: qsTr("Input %1%").arg(root.selected * 25); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; Layout.fillWidth: true}
        ValueField {
            objectName: "rawCurveOutput"
            label: qsTr("Curve output"); suffix: "%"; from: 0; to: 100; decimals: 1; step: .1
            value: root.points[root.selected] * 100
            onEdited: value => root.change(value / 100)
        }
    }
}
