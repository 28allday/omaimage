import QtQuick
import "ui"
import QtQuick.Controls.Basic

// Thin 2px-groove slider with a small handle — chrome-density control.
Slider {
    id: s
    implicitHeight: 16
    background: Rectangle {
        x: s.leftPadding
        y: s.topPadding + s.availableHeight / 2 - height / 2
        width: s.availableWidth; height: 2; radius: 1
        color: Theme.border
        Rectangle {
            width: s.visualPosition * parent.width
            height: parent.height; radius: 1
            color: Theme.textMuted
        }
    }
    handle: Rectangle {
        x: s.leftPadding + s.visualPosition * (s.availableWidth - width)
        y: s.topPadding + s.availableHeight / 2 - height / 2
        width: 10; height: 10; radius: 5
        color: s.pressed ? Theme.textPrimary : Theme.textSecondary
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel("")
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && s.tooltipText !== ""
        text: s.tooltipText
        shortcut: s.tooltipShortcut
    }
}
