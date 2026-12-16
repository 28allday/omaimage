import QtQuick
import QtQuick.Layouts

// Four independently draggable ends. The upper handles start each transition;
// the lower handles end it, so coincident split handles remain reachable.
ColumnLayout {
    id: root
    property string label: ""
    property var values: [0, 0, 255, 255]
    property color highlight: "white"
    signal edited(int endpoint, int value)
    spacing: 4
    readonly property var captions: [qsTr("Black start"), qsTr("Black end"), qsTr("White start"), qsTr("White end")]
    function change(endpoint, value) {
        const low = endpoint > 0 ? values[endpoint - 1] : 0
        const high = endpoint < 3 ? values[endpoint + 1] : 255
        edited(endpoint, Math.max(low, Math.min(high, Math.round(value))))
    }
    Text {
        text: root.label; color: Theme.textSecondary
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
    }
    Item {
        id: track
        Layout.fillWidth: true; implicitHeight: 46
        Rectangle {
            id: ramp
            x: 8; y: 18; width: parent.width - 16; height: 10
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "black" }
                GradientStop { position: 1; color: root.highlight }
            }
            border.color: Theme.borderStrong
        }
        Repeater {
            model: 4
            delegate: Rectangle {
                id: handle
                required property int index
                objectName: "blendHandle" + index
                x: ramp.x + root.values[index] / 255 * ramp.width - width / 2
                y: index % 2 ? 29 : 1
                width: 14; height: 16; radius: 2
                color: activeFocus ? Theme.accent : Theme.controlBg
                border.color: activeFocus ? Theme.accentText : Theme.borderStrong
                activeFocusOnTab: true
                Accessible.role: Accessible.Slider
                Accessible.name: root.label + " " + root.captions[index]
                Accessible.description: String(root.values[index])
                Text {
                    anchors.centerIn: parent; text: handle.index % 2 ? "↑" : "↓"
                    color: handle.activeFocus ? Theme.accentText : Theme.textPrimary
                    font.pixelSize: 11
                }
                Keys.onLeftPressed: root.change(index, root.values[index] - 1)
                Keys.onRightPressed: root.change(index, root.values[index] + 1)
                MouseArea {
                    anchors.fill: parent; cursorShape: Qt.SizeHorCursor
                    property real startX
                    property int startValue
                    onPressed: mouse => {
                        handle.forceActiveFocus()
                        startX = mapToItem(track, mouse.x, mouse.y).x
                        startValue = root.values[handle.index]
                    }
                    onPositionChanged: mouse => {
                        if (pressed) root.change(handle.index, startValue +
                            (mapToItem(track, mouse.x, mouse.y).x - startX) * 255 / ramp.width)
                    }
                }
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true; spacing: 6
        Repeater {
            model: 4
            delegate: ColumnLayout {
                required property int index
                Layout.fillWidth: true; spacing: 3
                Text {
                    text: root.captions[parent.index]; color: Theme.textMuted
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                }
                ValueField {
                    objectName: "blendValue" + parent.index
                    Layout.fillWidth: true; implicitWidth: 70
                    label: root.label + " " + root.captions[parent.index]
                    value: root.values[parent.index]; from: 0; to: 255; decimals: 0
                    onEdited: v => root.change(parent.index, v)
                }
            }
        }
    }
}
