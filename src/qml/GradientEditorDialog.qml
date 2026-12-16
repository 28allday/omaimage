pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "gradientEditorDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: Theme.s4
    width: 660
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    property int selectedStop: 0
    property int editSide: 0
    readonly property var stops: GradientLib.gradientStops
    readonly property var stop: stops[selectedStop] || ({position: 0, color: "black", leftColor: "black", opacity: 100, leftOpacity: 100, blend: 0, coloring: 0, midpoint: 50, source: 0, leftSource: 0})
    readonly property bool interior: selectedStop > 0 && selectedStop < stops.length - 1
    readonly property color stopColor: editSide === 1 ? stop.leftColor : stop.color
    readonly property real stopOpacity: editSide === 1 ? stop.leftOpacity : stop.opacity
    onSelectedStopChanged: editSide = 0

    function recoveryState() {
        const c = colorPicker.selectedColor
        return Object.assign(DraftState.capture(dlg, gradientName),
            {stop: selectedStop, side: editSide, picker: colorPicker.visible,
             color: [c.r, c.g, c.b, c.a]})
    }
    function validRecoveryState(state) {
        return DraftState.valid(state) && DraftState.integer(state.stop, 0, stops.length - 1)
            && DraftState.integer(state.side, 0, 2) && typeof state.picker === "boolean"
            && Array.isArray(state.color) && state.color.length === 4
            && state.color.every(c => typeof c === "number" && Number.isFinite(c) && c >= 0 && c <= 1)
    }
    function restoreRecoveryState(state) {
        gradientName.text = state.name; selectedStop = state.stop; editSide = state.side
        colorPicker.selectedColor = Qt.rgba(state.color[0], state.color[1], state.color[2], state.color[3])
    }
    function restoreRecoveryPicker(state) { if (state.picker) colorPicker.open() }
    function closeRecovery() { colorPicker.close(); close() }

    function save() {
        DraftState.finishInput(dlg.contentItem)
        dlg.forceActiveFocus()
        if (GradientLib.saveGradient(gradientName.text)) {
            Engine.notify(0, qsTr("Gradient saved: %1"), GradientLib.currentName)
            close()
        }
    }
    function addAt(position) {
        const i = GradientLib.addGradientStop(position)
        if (i >= 0) selectedStop = i
    }
    function addStop() {
        const i = Math.min(selectedStop, stops.length - 2)
        if (i >= 0) addAt((stops[i].position + stops[i + 1].position) / 2)
    }
    function removeStop() {
        const i = selectedStop
        if (GradientLib.removeGradientStop(i)) selectedStop = Math.max(0, i - 1)
    }
    onClosed: GradientLib.cancelGradient()
    Connections {
        target: GradientLib
        function onGradientEditorOpened(name) {
            dlg.selectedStop = 0
            dlg.editSide = 0
            gradientName.text = name
            dlg.open()
            gradientName.forceActiveFocus()
            gradientName.selectAll()
        }
    }
    component EditorButton: DlgButton {
        activeFocusOnTab: true
        border.width: activeFocus ? Theme.focusRing : (primary ? 0 : Theme.hairline)
        border.color: activeFocus ? Theme.textPrimary : Theme.border
        Keys.onSpacePressed: clicked()
        Keys.onReturnPressed: clicked()
        Keys.onEnterPressed: clicked()
    }
    ColorDialog {
        id: colorPicker
        objectName: "gradientEditorColorPicker"
        title: qsTr("Stop Colour")
        onAccepted: GradientLib.colorGradientStop(dlg.selectedStop, selectedColor, dlg.editSide)
    }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: Theme.s3
        Keys.onEscapePressed: dlg.close()
        Text {
            text: GradientLib.draftUpdatesCurrent ? qsTr("Edit Gradient") : qsTr("New Gradient")
            color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
        }
        Text {
            Layout.fillWidth: true
            text: GradientLib.draftUpdatesCurrent ? qsTr("Save updates this custom gradient in your library.")
                                                 : qsTr("Save adds a custom gradient to your library.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Name"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            EntryField {
                id: gradientName
                objectName: "gradientEditorName"
                Layout.fillWidth: true; Layout.preferredHeight: Theme.hControl + 4
                selectByMouse: true; color: Theme.textPrimary
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                Accessible.name: qsTr("Gradient name")
                background: Rectangle { color: Theme.controlBg; radius: Theme.rControl; border.color: gradientName.activeFocus ? Theme.accent : Theme.border }
                Keys.onReturnPressed: dlg.save()
                Keys.onEnterPressed: dlg.save()
            }
        }
        Item {
            id: ramp
            objectName: "gradientEditorRamp"
            Layout.fillWidth: true; Layout.preferredHeight: 98
            // Leave half a handle's width at each end so endpoint stops are
            // fully visible and have the same hit area as interior stops.
            Item {
                id: strip
                anchors.left: parent.left; anchors.right: parent.right
                anchors.leftMargin: 10; anchors.rightMargin: 10
                height: 64
                Canvas {
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        for (let y = 0; y < height; y += 8)
                            for (let x = 0; x < width; x += 8) {
                                ctx.fillStyle = (x / 8 + y / 8) % 2 ? "#AEB4BE" : "#E6E9EF"
                                ctx.fillRect(x, y, 8, 8)
                            }
                    }
                }
                Image {
                    objectName: "gradientEditorPreview"
                    anchors.fill: parent; cache: false
                    source: dlg.visible ? "image://reslib/gradient-editor?"  + GradientLib.draftRevision + "-" + Colour.revision : ""
                }
                Rectangle { anchors.fill: parent; color: "transparent"; border.color: Theme.borderStrong }
                MouseArea {
                    anchors.fill: parent
                    onDoubleClicked: mouse => dlg.addAt(mouse.x / width * 100)
                }
                Repeater {
                    model: dlg.stops.length
                    delegate: Rectangle {
                        id: handle
                        required property int index
                        readonly property var stopData: dlg.stops[index] || ({position: 0, color: "black"})
                        objectName: "gradientStop" + index
                        x: stopData.position / 100 * strip.width - width / 2
                        y: strip.height + 4
                        width: 18; height: 22; radius: 3
                        color: { Colour.revision; return Colour.swatch(stopData.color) }
                        border.width: dlg.selectedStop === index ? 3 : 1
                        border.color: dlg.selectedStop === index ? Theme.accent : Theme.textMuted
                        z: dlg.selectedStop === index ? 2 : 1
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Slider
                        Accessible.name: qsTr("Stop %1 at %2 percent").arg(index + 1).arg(stopData.position.toFixed(1))
                        Keys.onLeftPressed: GradientLib.moveGradientStop(index, stopData.position - 1)
                        Keys.onRightPressed: GradientLib.moveGradientStop(index, stopData.position + 1)
                        Keys.onDeletePressed: dlg.removeStop()
                        onActiveFocusChanged: if (activeFocus) dlg.selectedStop = index
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: index > 0 && index < dlg.stops.length - 1 ? Qt.SizeHorCursor : Qt.PointingHandCursor
                            onPressed: { handle.forceActiveFocus(); dlg.selectedStop = index }
                            onPositionChanged: mouse => {
                                if (pressed) {
                                    const point = mapToItem(strip, mouse.x, mouse.y)
                                    GradientLib.moveGradientStop(index, point.x / strip.width * 100)
                                }
                            }
                        }
                    }
                }
            }
        }
        Text {
            text: qsTr("Drag a stop to move it. Double-click the preview to add a stop.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Stop"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "gradientEditorStop"
                Layout.fillWidth: true; implicitHeight: Theme.hControl
                model: dlg.stops.map((s, i) => qsTr("%1  ·  %2%").arg(i + 1).arg(s.position.toFixed(1)))
                currentIndex: dlg.selectedStop
                onActivated: dlg.selectedStop = currentIndex
            }
            EditorButton { objectName: "gradientEditorAdd"; label: qsTr("Add Stop"); enabled: dlg.stops.length < 513; onClicked: dlg.addStop() }
            EditorButton { objectName: "gradientEditorRemove"; label: qsTr("Remove"); enabled: dlg.interior; onClicked: dlg.removeStop() }
        }
        SliderField {
            objectName: "gradientEditorPosition"
            Layout.fillWidth: true; labelWidth: 80
            label: qsTr("Position"); from: 0; to: 100; decimals: 2; suffix: "%"; readoutWidth: 90
            value: dlg.stop.position; enabled: dlg.interior
            onEdited: v => GradientLib.moveGradientStop(dlg.selectedStop, v)
        }
        RowLayout {
            Layout.fillWidth: true
            Text { Layout.preferredWidth: 80; text: qsTr("Colour"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            Rectangle {
                objectName: "gradientEditorColor"
                Layout.preferredWidth: 54; Layout.preferredHeight: Theme.hControl
                activeFocusOnTab: true
                function openPicker() { colorPicker.selectedColor = dlg.stopColor; colorPicker.open() }
                Keys.onSpacePressed: openPicker()
                Keys.onReturnPressed: openPicker()
                Keys.onEnterPressed: openPicker()
                color: { Colour.revision; return Colour.swatch(dlg.stopColor) }
                radius: Theme.rControl; border.color: activeFocus ? Theme.accent : Theme.borderStrong
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { parent.forceActiveFocus(); parent.openPicker() } }
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Stop colour")
            }
            Text { text: dlg.stopColor.toString().toUpperCase(); color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel }
            Item { Layout.fillWidth: true }
            DarkCombo {
                objectName: "gradientEditorSide"
                visible: dlg.interior
                Layout.preferredWidth: 140; implicitHeight: Theme.hControl
                model: [qsTr("Both sides"), qsTr("Left side"), qsTr("Right side")]
                currentIndex: dlg.editSide
                onActivated: dlg.editSide = currentIndex
            }
        }
        SliderField {
            objectName: "gradientEditorOpacity"
            Layout.fillWidth: true; labelWidth: 80
            label: qsTr("Opacity"); from: 0; to: 100; decimals: 1; suffix: "%"; readoutWidth: 90
            value: dlg.stopOpacity
            onEdited: v => GradientLib.opacityGradientStop(dlg.selectedStop, v, dlg.editSide)
        }
        Text {
            Layout.fillWidth: true
            visible: dlg.stop.source !== 0 || dlg.stop.leftSource !== 0
            text: qsTr("This stop follows the foreground or background colour. Editing its colour or opacity makes it fixed.")
            wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            enabled: dlg.selectedStop < dlg.stops.length - 1
            Text { Layout.preferredWidth: 80; text: qsTr("Transition →"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "gradientEditorBlend"
                Layout.fillWidth: true; implicitHeight: Theme.hControl
                model: [qsTr("Linear"), qsTr("Curved"), qsTr("Sine"), qsTr("Sphere increasing"), qsTr("Sphere decreasing"), qsTr("Step")]
                currentIndex: dlg.stop.blend
                onActivated: GradientLib.setGradientTransition(dlg.selectedStop, currentIndex, dlg.stop.coloring, dlg.stop.midpoint)
            }
            DarkCombo {
                objectName: "gradientEditorColoring"
                Layout.preferredWidth: 160; implicitHeight: Theme.hControl
                model: [qsTr("RGB"), qsTr("HSV anticlockwise"), qsTr("HSV clockwise")]
                currentIndex: dlg.stop.coloring
                onActivated: GradientLib.setGradientTransition(dlg.selectedStop, dlg.stop.blend, currentIndex, dlg.stop.midpoint)
            }
        }
        SliderField {
            objectName: "gradientEditorMidpoint"
            Layout.fillWidth: true; labelWidth: 80
            label: qsTr("Midpoint →"); from: 0; to: 100; decimals: 1; suffix: "%"; readoutWidth: 90
            enabled: dlg.selectedStop < dlg.stops.length - 1
            value: dlg.stop.midpoint
            onEdited: v => GradientLib.setGradientTransition(dlg.selectedStop, dlg.stop.blend, dlg.stop.coloring, v)
        }
        Text {
            Layout.fillWidth: true
            visible: GradientLib.draftError !== ""
            text: GradientLib.draftError; textFormat: Text.PlainText
            wrapMode: Text.WordWrap; color: Theme.textPrimary; font.pixelSize: Theme.fsLabel
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            EditorButton { objectName: "gradientEditorCancel"; label: qsTr("Cancel"); onClicked: dlg.close() }
            EditorButton {
                objectName: "gradientEditorSave"
                label: qsTr("Save Gradient"); primary: true
                enabled: gradientName.text.trim().length > 0
                onClicked: dlg.save()
            }
        }
    }
}
