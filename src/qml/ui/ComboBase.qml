pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

// Both field styles use the same list. Measure on opening so even a large
// font catalogue costs nothing while the user is working on the canvas.
C.ComboBox {
    id: control
    property int optionHeight: Theme.hRow + Theme.s1 * 2
    property int listLimit: 320

    delegate: C.ItemDelegate {
        id: option
        required property int index
        required property var modelData
        objectName: control.objectName ? control.objectName + "-option-" + index : ""
        text: control.textRole ? control.textAt(index) : modelData
        width: control.popup.availableWidth
        height: control.optionHeight
        padding: 0
        leftPadding: Theme.s2
        rightPadding: Theme.s2 + Theme.s1
        highlighted: control.highlightedIndex === index
        contentItem: Text {
            id: label
            text: option.text
            textFormat: Text.PlainText
            font: control.font
            color: option.highlighted ? Theme.textPrimary : Theme.textSecondary
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle { color: option.highlighted ? Theme.controlBg : "transparent" }
        Tooltip { visible: option.hovered && label.truncated; text: option.text }
    }

    popup: C.Popup {
        id: list
        // Keep keyboard navigation and selection with the ComboBox.
        focus: false
        y: control.height
        padding: Theme.s1
        margins: Theme.s1
        property int choicesWidth: 0
        readonly property var host: control.Window.window
        property Item previousFocus
        width: Math.min(Math.max(control.width, choicesWidth), host ? host.width - 2 * margins : Infinity)
        implicitHeight: {
            const room = host ? host.height - 2 * (margins + padding) : control.listLimit
            const rows = Math.max(1, Math.floor(Math.min(room, control.listLimit) / control.optionHeight))
            return Math.min(control.count, rows) * control.optionHeight + 2 * padding
        }
        FontMetrics { id: metrics; font: control.font }
        onAboutToShow: {
            // Tab-only fields also need arrow keys after a mouse click.
            if (!control.activeFocus && host) {
                previousFocus = host.activeFocusItem
                control.forceActiveFocus(Qt.PopupFocusReason)
            }
            const limit = 480
            const insets = 2 * padding + 2 * Theme.s2 + Theme.s1
            let widest = 0
            for (let i = 0; i < control.count && widest + insets < limit; ++i)
                widest = Math.max(widest, metrics.advanceWidth(control.textAt(i)))
            choicesWidth = Math.min(limit, Math.ceil(widest) + insets)
        }
        onClosed: {
            if (control.activeFocus && previousFocus && previousFocus.visible && previousFocus.enabled)
                previousFocus.forceActiveFocus(Qt.PopupFocusReason)
            previousFocus = null
        }
        contentItem: ListView {
            clip: true
            model: list.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
            C.ScrollIndicator.vertical: C.ScrollIndicator {}
        }
        background: Rectangle {
            color: Theme.panelRaised
            radius: Theme.rMenu
            border.width: Theme.hairline
            border.color: Theme.border
        }
        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.dFast; easing.type: Theme.easing }
        }
        exit: Transition {
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.dFast; easing.type: Theme.easing }
        }
    }
}
