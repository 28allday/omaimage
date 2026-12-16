import QtQuick
import "ui"

// Compact dark ComboBox for panel rows.
ComboBase {
    id: cb
    implicitHeight: Theme.hControl
    optionHeight: Theme.hRow + Theme.s1
    listLimit: 460
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsLabel
    leftPadding: Theme.s2
    rightPadding: indicator.width + 2 * Theme.s2
    background: Rectangle {
        color: Theme.controlBg; radius: 2
        border.color: cb.pressed ? Theme.accent : Theme.border
    }
    contentItem: Text {
        id: selection
        text: cb.currentIndex < 0 ? "—" : cb.displayText
        textFormat: Text.PlainText
        color: cb.enabled ? Theme.textSecondary : Theme.textMuted
        font: cb.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    indicator: Text {
        x: cb.width - width - Theme.s2
        anchors.verticalCenter: parent.verticalCenter
        text: "▾"; color: Theme.textMuted; font.pixelSize: 9
    }
    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel("")
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && text !== "" && !cb.popup.visible
        text: selection.truncated ? [cb.displayText, cb.tooltipText].filter(Boolean).join("\n") : cb.tooltipText
        shortcut: cb.tooltipShortcut
    }
}
