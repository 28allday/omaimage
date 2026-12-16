import QtQuick
import QtQuick.Controls.Basic as C
import "ui"

// An AI service action: violet, carries an explicit AI badge, and is
// disabled with a reason until a service is configured.
C.AbstractButton {
    id: b
    property string iconName: ""
    property string reason: qsTr("AI service integration is not available in this build")
    enabled: false
    hoverEnabled: true
    implicitHeight: Theme.hControl
    implicitWidth: row.implicitWidth + Theme.s3 * 2
    opacity: enabled ? 1 : 0.6
    Accessible.role: Accessible.Button
    Accessible.name: "AI " + text
    Accessible.description: enabled ? "" : reason
    background: Rectangle {
        radius: Theme.rControl
        color: b.down ? Theme.pressedOn(Theme.aiAccent)
             : b.hovered && b.enabled ? Theme.hovered(Theme.aiAccent)
             : Qt.rgba(0.545, 0.361, 0.965, 0.22)
        border.width: Theme.hairline
        border.color: Theme.aiAccent
    }
    contentItem: Row {
        id: row
        spacing: Theme.s2
        anchors.centerIn: parent
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 20; height: 14; radius: 2
            color: Theme.aiAccent
            Text {
                anchors.centerIn: parent
                text: "AI"
                font.family: Theme.fontFamily; font.pixelSize: 9; font.weight: Font.Bold
                color: Theme.aiAccentText
            }
        }
        Icon { name: b.iconName; color: Theme.aiAccentText; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: b.text
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
            color: Theme.aiAccentText
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    Tip { visible: b.hovered; text: b.enabled ? "AI " + b.text : b.reason }
}
