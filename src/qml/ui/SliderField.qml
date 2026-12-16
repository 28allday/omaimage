import QtQuick
import QtQuick.Controls as C
import QtQuick.Layouts

// Label + track + numeric readout, as used for Opacity and the grading
// controls. The readout is a real ValueField, so a value can always be typed
// exactly rather than hunted for with the handle.
Item {
    id: root

    property string label: ""
    property real value: 0
    property real from: 0
    property real to: 100
    property real stepSize: 0
    property int decimals: 1
    property string suffix: ""
    property int labelWidth: 84
    property int readoutWidth: 68
    // Also group a drag on the numeric readout into one expensive edit.
    property bool deferReadoutCommit: false
    readonly property alias pressed: slider.pressed
    // Where the fill starts. Bipolar controls (a −1..1 colour trim) fill out
    // from the centre instead of from the left.
    property real origin: from

    signal edited(real value)
    // Emitted once at the end of a drag, for callers that must not commit an
    // undo step per pixel.
    signal editingFinished(real value)

    implicitHeight: Theme.hControl
    implicitWidth: labelWidth + 160 + Theme.s2 * 2
    // Leave room for the thumb to move even when the field has a long
    // caption and a numeric suffix in a dense options bar.
    Layout.minimumWidth: (label && labelWidth > 0 ? labelWidth + Theme.s2 : 0)
                         + readoutWidth + Theme.s2 + 44
    opacity: enabled ? 1.0 : Theme.disabledOpacity

    Text {
        id: caption
        text: root.label
        visible: root.label !== "" && root.labelWidth > 0
        width: root.labelWidth
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsLabel
        color: Theme.textSecondary
        elide: Text.ElideRight
    }

    C.Slider {
        id: slider
        objectName: "slider"
        anchors.left: caption.visible ? caption.right : parent.left
        anchors.leftMargin: caption.visible ? Theme.s2 : 0
        anchors.right: readout.left
        anchors.rightMargin: Theme.s2
        anchors.verticalCenter: parent.verticalCenter
        height: parent.height
        horizontalPadding: 0

        from: root.from
        to: root.to
        value: root.value
        stepSize: root.stepSize

        onMoved: root.edited(value)
        onPressedChanged: if (!pressed) root.editingFinished(value)

        Accessible.role: Accessible.Slider
        Accessible.name: root.label

        background: Rectangle {
            x: slider.leftPadding
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: slider.availableWidth
            height: 3
            radius: 1
            color: Theme.controlBg

            // Fill runs from `origin` to the handle, so a bipolar control
            // reads its direction from the centre outwards.
            Rectangle {
                readonly property real originPos:
                    (root.origin - slider.from) / (slider.to - slider.from)
                x: Math.min(originPos, slider.visualPosition) * parent.width
                width: Math.abs(slider.visualPosition - originPos) * parent.width
                height: parent.height
                radius: parent.radius
                color: Theme.accent
            }
        }

        handle: Rectangle {
            x: slider.leftPadding + slider.visualPosition
               * (slider.availableWidth - width)
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: 10
            height: 10
            radius: 5
            color: slider.pressed ? Theme.accentPressed : Theme.textPrimary
            border.width: slider.visualFocus ? Theme.focusRing : 0
            border.color: Theme.accent

            Behavior on color {
                ColorAnimation { duration: Theme.dFast; easing.type: Theme.easing }
            }
        }
    }

    ValueField {
        id: readout
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        width: root.readoutWidth
        label: root.label
        // the number explains itself as the slider does, not only by label
        tooltip: root.tooltip
        tooltipShortcut: root.tooltipShortcut
        value: root.value
        from: root.from
        to: root.to
        decimals: root.decimals
        suffix: root.suffix
        step: root.stepSize > 0 ? root.stepSize : (root.to - root.from) / 200
        onEdited: function (v) {
            root.edited(v)
            if (!root.deferReadoutCommit) root.editingFinished(v)
        }
        onEditingFinished: if (root.deferReadoutCommit) root.editingFinished(root.value)
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel(root.label)
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && root.tooltipText !== ""
        text: root.tooltipText
        shortcut: root.tooltipShortcut
    }
}
