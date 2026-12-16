pragma ComponentBehavior: Bound
import QtQuick

// Dropdown. Styled rather than themed, because the Material combo brings its
// own ripple, elevation and radius that all fight the brief.
ComboBase {
    id: root

    // Optional leading caption rendered inside the control, for the dense
    // Render Settings rows where a separate label column would waste width.
    property string caption: ""
    // A click never takes the keyboard from the editing shortcuts; Tab still reaches it.
    focusPolicy: Qt.TabFocus

    implicitWidth: 140
    implicitHeight: Theme.hControl
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsControl
    opacity: enabled ? 1.0 : Theme.disabledOpacity

    Accessible.role: Accessible.ComboBox
    Accessible.name: caption

    background: Rectangle {
        color: root.pressed ? Theme.pressedOn(Theme.controlBg)
             : root.hovered ? Theme.hovered(Theme.controlBg) : Theme.controlBg
        radius: Theme.rControl
        border.width: root.visualFocus ? Theme.focusRing : Theme.hairline
        border.color: root.visualFocus ? Theme.accent : Theme.border

        Behavior on color {
            ColorAnimation { duration: Theme.dFast; easing.type: Theme.easing }
        }
    }

    leftPadding: Theme.s2
    rightPadding: indicator.width + Theme.s2 * 2
    contentItem: Item {
        Text {
            id: prefix
            text: root.caption
            textFormat: Text.PlainText
            visible: root.caption !== ""
            width: Math.min(implicitWidth, Math.max(0, parent.width - Theme.s2 - 32))
            elide: Text.ElideRight
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsLabel
            color: Theme.textMuted
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            id: selection
            x: prefix.visible ? prefix.width + Theme.s2 : 0
            width: Math.max(0, parent.width - x)
            text: root.displayText
            textFormat: Text.PlainText
            font: root.font
            color: Theme.textPrimary
            elide: Text.ElideRight
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    indicator: Icon {
        name: "chevron-down"
        size: Theme.szIcon
        color: Theme.textMuted
        x: root.width - width - Theme.s2
        y: root.topPadding + (root.availableHeight - height) / 2
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel(root.caption)
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && text !== "" && !root.popup.visible
        text: selection.truncated || prefix.truncated ? [root.caption, root.displayText, root.tooltipText].filter(Boolean).join("\n") : root.tooltipText
        shortcut: root.tooltipShortcut
    }
}
