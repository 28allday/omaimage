import QtQuick
import "ui"

Item {
    id: group
    required property var manager
    required property int groupIndex
    property alias header: header
    property alias content: content.contentItem
    readonly property var panelIds: manager.arrangement.groups[groupIndex]
    DockHeader {
        id: header
        objectName: ["colourPanelHeader", "propertiesPanelHeader", "layersPanelHeader", "navigatorPanelHeader"][group.groupIndex]
        anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
        tabs: group.panelIds.map(id => group.manager.titleFor(id))
        panelIds: group.panelIds
        panelManager: group.manager
        currentIndex: group.panelIds.indexOf(group.manager.arrangement.active[group.groupIndex])
        onActivated: index => group.manager.activate(group.panelIds[index])

    }
    DockViewport { id: content; anchors.top: header.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom }
    Text {
        anchors.centerIn: content
        visible: group.panelIds.length === 0
        text: qsTr("Drop a panel here")
        color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
    }
    DropArea {
        id: drop
        objectName: "panelDropGroup-" + group.groupIndex
        anchors.fill: parent
        keys: ["application/x-omaimage-panel"]
        onEntered: drag => { drag.accepted = group.manager.acceptsDrag(drag) }
        onDropped: event => {
            const id=event.getDataAsString("application/x-omaimage-panel")
            if (!group.manager.acceptsDrag(event)) return
            const index=event.y <= header.height ? header.insertionIndex(event.x) : group.panelIds.length
            event.accept(Qt.MoveAction)
            Qt.callLater(() => group.manager.movePanel(id,group.groupIndex,index))
        }
        Rectangle {
            visible: drop.containsDrag && drop.drag.y <= header.height
            x: header.insertionPosition(header.insertionIndex(drop.drag.x))
            width: 3; height: header.height; color: Theme.accent
        }
        Rectangle { anchors.fill: parent; color: "transparent"; border.width: 2; border.color: Theme.accent; visible: drop.containsDrag }
    }
}
