import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

Item {
    id: title
    required property C.Popup popup
    required property string text
    required property point initialPosition
    implicitHeight: Math.max(Theme.hControl, caption.implicitHeight)

    // Keep the last drop point while a taller page or smaller window
    // temporarily leaves less room for the popup.
    property point preferredPosition: initialPosition
    readonly property point position: bounded(preferredPosition)
    function bounded(p) {
        const host = popup.parent
        if (!host) return Qt.point(0, 0)
        return Qt.point(Math.max(0, Math.min(Math.round(p.x), host.width - popup.width)),
                        Math.max(0, Math.min(Math.round(p.y), host.height - popup.height)))
    }

    RowLayout {
        anchors.fill: parent
        spacing: Theme.s1
        Icon {
            name: "grip-vertical"
            size: 16
            color: drag.containsMouse || drag.pressed ? Theme.accent : Theme.textSecondary
        }
        Text {
            id: caption
            Layout.fillWidth: true
            text: title.text
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsBase
            font.bold: true
            elide: Text.ElideRight
        }
    }
    MouseArea {
        id: drag
        // Popup content clips input outside its padding. Start at the
        // background's top edge, stopping before any header controls.
        parent: title.popup.background
        width: title.popup.leftPadding + title.width
        height: title.popup.topPadding + title.height + Theme.s1
        acceptedButtons: Qt.LeftButton
        hoverEnabled: true
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        property point grabOffset
        onPressed: mouse => {
            const p = mapToItem(title.popup.parent, mouse.x, mouse.y)
            grabOffset = Qt.point(p.x - title.popup.x, p.y - title.popup.y)
        }
        onPositionChanged: mouse => {
            if (!pressed) return
            const p = mapToItem(title.popup.parent, mouse.x, mouse.y)
            title.preferredPosition = title.bounded(Qt.point(p.x - grabOffset.x, p.y - grabOffset.y))
        }
        Tooltip {
            visible: drag.containsMouse && !drag.pressed
            text: qsTr("Drag to move this dialog")
        }
    }
}
