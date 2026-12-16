import QtQuick
import QtQuick.Controls.Basic
import "ui"

// Menu entry: label left, shortcut right in muted tabular type, a check
// glyph for checkable entries, a chevron for submenu titles.
MenuItem {
    id: mi
    property string shortcut: ""
    property string tooltip: ""
    // Menu shares the widest check gutter across all of its items.
    implicitTextPadding: checkable ? Theme.szIcon : 0
    implicitWidth: Math.ceil(Theme.s3 + textPadding + label.implicitWidth + Theme.s3
                             + hint.implicitWidth + (subMenu ? Theme.s2 + Theme.szIcon : Theme.s3))
    implicitHeight: Theme.hRow + Theme.s1
    padding: 0
    contentItem: Item {
        Text {
            id: label
            anchors.left: parent.left
            anchors.leftMargin: Theme.s3 + mi.textPadding
            anchors.right: hint.left
            anchors.rightMargin: Theme.s3
            anchors.verticalCenter: parent.verticalCenter
            text: mi.text
            textFormat: Text.PlainText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsControl
            color: !mi.enabled ? Theme.textMuted
                 : mi.highlighted ? Theme.textPrimary : Theme.textSecondary
            elide: Text.ElideRight
        }
        Text {
            id: hint
            anchors.right: parent.right
            anchors.rightMargin: mi.subMenu ? Theme.s2 + Theme.szIcon : Theme.s3
            anchors.verticalCenter: parent.verticalCenter
            text: mi.shortcut
            textFormat: Text.PlainText
            width: Math.min(implicitWidth, parent.width * 0.55)
            elide: Text.ElideRight
            font.family: Theme.monoFamily
            font.pixelSize: Theme.fsLabel
            color: Theme.textMuted
        }
        Icon {
            visible: mi.checkable && mi.checked
            anchors.left: parent.left
            anchors.leftMargin: Theme.s2
            anchors.verticalCenter: parent.verticalCenter
            name: "check"; color: Theme.accent
        }
        Icon {
            visible: mi.subMenu !== null
            anchors.right: parent.right
            anchors.rightMargin: Theme.s1
            anchors.verticalCenter: parent.verticalCenter
            name: "chevron-right"; color: Theme.textMuted
        }
    }
    indicator: null
    arrow: null
    Tooltip {
        visible: mi.hovered && (mi.tooltip !== "" || label.truncated || hint.truncated)
        text: mi.tooltip || mi.text
        shortcut: mi.shortcut
    }
    background: Rectangle {
        anchors.fill: parent
        anchors.leftMargin: Theme.s1; anchors.rightMargin: Theme.s1
        radius: Theme.rControl
        color: mi.highlighted ? Theme.controlBg : "transparent"
    }
}
