import QtQuick
import QtQuick.Layouts
import "ui"

ColumnLayout {
    id: editor
    objectName: "blendIfEditor"
    property int revision: 0
    property int contextRevision: 0
    property int channel: 0
    property string error: ""
    spacing: 12
    readonly property color highlight: ["white", "#ff0000", "#00ff00", "#0000ff"][channel]
    function ranges(underlying) {
        revision; contextRevision
        const result = Engine.blendIfGet(channel, underlying)
        return result.length === 4 ? result : [0, 0, 255, 255]
    }
    function setRange(underlying, endpoint, value) {
        const next = ranges(underlying).slice()
        next[endpoint] = value
        error = Engine.blendIfSet(channel, underlying, next) ? "" : qsTr("These blending ranges cannot be changed on this layer.")
        revision++
    }
    function reset() {
        error = Engine.blendIfReset() ? "" : qsTr("These blending ranges cannot be changed on this layer.")
        revision++
    }
    RowLayout {
        Text {
            text: qsTr("Channel"); color: Theme.textSecondary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
        }
        DarkCombo {
            objectName: "blendIfChannel"
            Layout.preferredWidth: 130
            model: [qsTr("Gray"), qsTr("Red"), qsTr("Green"), qsTr("Blue")]
            currentIndex: editor.channel
            onActivated: i => editor.channel = i
        }
        Item { Layout.fillWidth: true }
    }
    BlendIfRange {
        objectName: "blendIfSource"; Layout.fillWidth: true
        label: qsTr("This Layer"); highlight: editor.highlight
        values: editor.ranges(false)
        onEdited: (endpoint, value) => editor.setRange(false, endpoint, value)
    }
    BlendIfRange {
        objectName: "blendIfUnderlying"; Layout.fillWidth: true
        label: qsTr("Underlying Layer"); highlight: editor.highlight
        values: editor.ranges(true)
        onEdited: (endpoint, value) => editor.setRange(true, endpoint, value)
    }
    Text {
        Layout.fillWidth: true; wrapMode: Text.WordWrap
        text: qsTr("Move the split handles apart to soften each transition. Gray and colour channel ranges combine.")
        color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
    }
    Text {
        Layout.fillWidth: true; wrapMode: Text.WordWrap; visible: text.length > 0
        text: editor.error; color: Theme.textPrimary
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
    }
}
