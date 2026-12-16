import QtQuick
import QtQuick.Controls as C

// Compact panel tab with a neutral active fill and underline. Keyboard focus
// uses the desktop accent; panel headings may opt out of uppercase labels.
C.AbstractButton {
    id: root

    property bool uppercase: true
    property int fontSize: Theme.fsControl
    // Optional trailing count, as on the bin rows and smart collections.
    property string badge: ""
    // The dock can show only part of a tab. Elide inside that slice so
    // neither edge of the scrolling strip cuts through a letter.
    property real clippedLeft: 0
    property real clippedRight: 0
    leftPadding: Theme.s2 + clippedLeft
    rightPadding: Theme.s2 + clippedRight

    implicitWidth: label.implicitWidth + Theme.s2 * 2
                   + (badge ? count.implicitWidth + Theme.s2 : 0)
    implicitHeight: Theme.hTab
    hoverEnabled: true
    // Tab reaches it; a click never takes focus — the keyboard belongs to the
    // editing shortcuts (Space, JKL) and must survive a toolbar click.
    focusPolicy: Qt.TabFocus
    checkable: true
    opacity: enabled ? 1.0 : Theme.disabledOpacity

    Accessible.role: Accessible.PageTab
    Accessible.name: text

    background: Rectangle {
        color: root.checked ? Theme.panelBg : root.hovered ? Theme.hovered(Theme.controlBg) : Theme.controlBg

        // The active marker. Sits flush to the bottom edge of the strip so a
        // row of tabs reads as one ruled line with one lit segment.
        Rectangle {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: Theme.activeUnderline
            color: Theme.borderStrong
            visible: root.checked
        }

        Rectangle {
            anchors.fill: parent
            color: "transparent"
            border.width: root.visualFocus ? Theme.focusRing : 0
            border.color: Theme.accent
        }
    }

    contentItem: Row {
        spacing: Theme.s2

        Text {
            id: label
            text: root.uppercase ? root.text.toUpperCase() : root.text
            textFormat: Text.PlainText
            width: Math.min(implicitWidth, Math.max(0, root.availableWidth - (count.visible ? count.width + Theme.s2 : 0)))
            elide: root.clippedLeft > 0 ? Text.ElideLeft : Text.ElideRight
            font.family: Theme.fontFamily
            font.pixelSize: root.fontSize
            font.weight: root.checked ? Theme.wHeading : Theme.wNormal
            font.letterSpacing: root.uppercase ? 0.4 : 0
            color: root.checked ? Theme.textPrimary
                 : root.hovered ? Theme.textPrimary : Theme.textSecondary
            anchors.verticalCenter: parent.verticalCenter

            Behavior on color {
                ColorAnimation { duration: Theme.dFast; easing.type: Theme.easing }
            }
        }

        Text {
            id: count
            text: root.badge
            textFormat: Text.PlainText
            width: Math.min(implicitWidth, root.availableWidth)
            elide: Text.ElideRight
            visible: root.badge !== ""
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsLabel
            color: Theme.textMuted
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    Tooltip { visible: root.hovered && label.truncated; text: root.text }
}
