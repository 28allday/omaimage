import QtQuick
import QtQuick.Controls.Basic as C
import "ui"

// Named undo states, oldest first. The current state is marked; states
// after it are undone (greyed) and click-able to redo. Clicking any row
// walks the real undo/redo stack, so it can never disagree with Ctrl+Z.
Item {
    id: panel
    objectName: "historyPanel"
    property var entries: []
    property int current: 0
    function refresh() {
        entries = Engine.historyEntries()
        current = Engine.historyCurrent()
        list.positionViewAtIndex(current, ListView.Contain)
    }
    Component.onCompleted: refresh()
    Connections {
        target: Engine
        function onDocsChanged() { panel.refresh() }
        function onImageChanged() { panel.refresh() }
    }
    Connections {
        target: Layers
        function onLayersChanged() { panel.refresh() }
    }

    ListView {
        id: list
        objectName: "historyList"
        anchors.fill: parent
        anchors.topMargin: Theme.s1
        clip: true
        model: panel.entries
        boundsBehavior: Flickable.StopAtBounds
        C.ScrollBar.vertical: ScrollBar {}
        delegate: Item {
            id: row
            objectName: "historyRow"
            required property int index
            required property var modelData
            readonly property bool isCurrent: index === panel.current
            width: list.width; height: Theme.hRow + Theme.s1
            Rectangle {
                anchors.fill: parent; anchors.margins: 2
                radius: Theme.rControl
                color: row.isCurrent ? Theme.controlBg
                     : hover.hovered ? Theme.hovered(Theme.panelBg) : "transparent"
                border.width: row.isCurrent ? Theme.hairline : 0
                border.color: Theme.accent
            }
            Rectangle {
                visible: row.isCurrent
                anchors.left: parent.left; anchors.leftMargin: 2
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.selectionRing; height: parent.height - 10
                color: Theme.accent
            }
            Icon {
                anchors.left: parent.left; anchors.leftMargin: Theme.s3
                anchors.verticalCenter: parent.verticalCenter
                name: row.index === 0 ? "image" : row.modelData.undone ? "redo-2" : "check"
                size: 14
                color: row.modelData.undone ? Theme.textMuted : row.isCurrent ? Theme.accent : Theme.textSecondary
            }
            Text {
                anchors.left: parent.left; anchors.leftMargin: Theme.s3 + 14 + Theme.s2
                anchors.right: parent.right; anchors.rightMargin: Theme.s3
                anchors.verticalCenter: parent.verticalCenter
                text: row.modelData.name
                textFormat: Text.PlainText
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                font.weight: row.isCurrent ? Theme.wHeading : Theme.wNormal
                color: row.modelData.undone ? Theme.textMuted
                     : row.isCurrent ? Theme.textPrimary : Theme.textSecondary
                elide: Text.ElideRight
            }
            HoverHandler { id: hover }
            TapHandler { onTapped: Engine.historyJump(row.index) }
        }
    }
    EmptyState {
        visible: !Engine.hasImage
        anchors.centerIn: parent
        iconName: "rotate-ccw"
        description: qsTr("No document")
    }
}
