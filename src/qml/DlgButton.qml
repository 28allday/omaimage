import QtQuick
import "ui"

// Dialog button (OK / Cancel / Reset). Primary fills cyan.
Rectangle {
    id: b
    property string label
    property bool primary: false
    signal clicked()
    activeFocusOnTab: enabled
    Accessible.role: Accessible.Button
    Accessible.name: label
    Accessible.description: tooltipText
    Accessible.focusable: enabled
    Accessible.onPressAction: activate(Qt.OtherFocusReason)
    function activate(reason) {
        if (!enabled || !visible) return
        // Commit the focused field before the button action reads it.
        if (!activeFocus) forceActiveFocus(reason)
        if (enabled && visible) clicked()
    }
    Keys.onPressed: event => {
        if (event.key!==Qt.Key_Space && event.key!==Qt.Key_Return && event.key!==Qt.Key_Enter) return
        event.accepted=true
        if (!event.isAutoRepeat) activate(Qt.TabFocusReason)
    }
    implicitWidth: Math.max(74, t.implicitWidth + Theme.s3 * 2)
    implicitHeight: Theme.hControl
    radius: Theme.rControl
    color: primary ? (tap.pressed ? Theme.accentPressed : Theme.accent)
         : tap.pressed ? Theme.pressedOn(Theme.controlBg)
         : hover.hovered ? Theme.hovered(Theme.controlBg) : Theme.controlBg
    border.width: activeFocus ? Theme.focusRing : primary ? 0 : Theme.hairline
    border.color: activeFocus ? Theme.textPrimary : Theme.border
    opacity: enabled ? 1 : Theme.disabledOpacity
    Text {
        id: t
        Accessible.ignored: true
        anchors.centerIn: parent
        width: Math.max(0, parent.width - 2 * Theme.s1)
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        textFormat: Text.PlainText
        text: b.label
        color: b.primary ? Theme.accentText : Theme.textPrimary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        font.weight: b.primary ? Theme.wHeading : Theme.wNormal
    }
    HoverHandler { id: hover }
    TapHandler {
        id: tap
        enabled: b.enabled
        onTapped: b.activate(Qt.MouseFocusReason)
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel(b.label)
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && text !== ""
        text: t.truncated ? [b.label, b.tooltipText].filter(Boolean).join("\n") : b.tooltipText
        shortcut: b.tooltipShortcut
    }
}
