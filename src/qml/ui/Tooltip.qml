import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts

// Keep help, file names and shortcuts inside the containing window.
C.ToolTip {
    id: root
    property string shortcut: ""
    readonly property real limit: parent && parent.Window.window
                                  ? Math.max(80, Math.min(480, parent.Window.window.width - 2 * Theme.s2))
                                  : 480
    delay: Theme.tooltipDelay
    padding: Theme.s1
    horizontalPadding: Theme.s2
    implicitWidth: Math.min(limit, implicitContentWidth + leftPadding + rightPadding)

    contentItem: RowLayout {
        spacing: Theme.s2
        Text {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            text: root.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            elide: Text.ElideRight
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsLabel
            color: Theme.textPrimary
        }
        Text {
            visible: root.shortcut !== ""
            Layout.maximumWidth: root.limit * 0.45
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            text: root.shortcut
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            elide: Text.ElideRight
            font.family: Theme.monoFamily
            font.pixelSize: Theme.fsLabel
            color: Theme.textMuted
        }
    }

    background: Rectangle {
        color: Theme.panelRaised
        radius: Theme.rMenu
        border.width: Theme.hairline
        border.color: Theme.border
    }

    enter: Transition {
        NumberAnimation {
            property: "opacity"; from: 0; to: 1
            duration: Theme.dFast; easing.type: Theme.easing
        }
    }
    exit: Transition {
        NumberAnimation {
            property: "opacity"; from: 1; to: 0
            duration: Theme.dFast; easing.type: Theme.easing
        }
    }
}
