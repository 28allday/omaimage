import QtQuick
import QtQuick.Window
import "ui"

// Document tabs above the canvas. The active tab lights cyan with the
// brief's underline; a dirty document carries a dot after its name.
Rectangle {
    id: strip
    height: Theme.hDocTabs
    color: Theme.panelBg

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width; height: Theme.hairline
        color: Theme.border
    }

    StyledMenu {
        id: tabMenu
        objectName: "tabMenu"
        property int index: -1
        SMenuItem { text: qsTr("Close"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+W")); onTriggered: Documents.requestClose(tabMenu.index) }
        SMenuItem { text: qsTr("Close Others"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("close-others")); enabled: Engine.docCount > 1; onTriggered: Documents.requestCloseOthers(tabMenu.index) }
        SMenuItem { text: qsTr("Close to the Right"); enabled: tabMenu.index < Engine.docCount - 1; onTriggered: Documents.requestCloseRight(tabMenu.index) }
        SMenuItem { text: qsTr("Close All"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("close-all")); onTriggered: Documents.requestCloseAll() }
        MenuSep {}
        SMenuItem { text: qsTr("Move to Front"); enabled: tabMenu.index > 0; onTriggered: Engine.reorderDoc(tabMenu.index, 0) }
        SMenuItem { text: qsTr("Move to End"); enabled: tabMenu.index < Engine.docCount - 1; onTriggered: Engine.reorderDoc(tabMenu.index, Engine.docCount - 1) }
        MenuSep {}
        SMenuItem { text: qsTr("Open in Reference Window"); onTriggered: { Engine.selectDoc(tabMenu.index); strip.Window.window.openReferenceWindow() } }
    }

    Flickable {
        anchors.fill: parent
        contentWidth: row.implicitWidth
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        Row {
            id: row
            height: strip.height
            Repeater {
                model: Engine.docCount
                delegate: Item {
                    id: tab
                    required property int index
                    readonly property bool current: index === Engine.currentDoc
                    width: content.implicitWidth + Theme.s3 * 2 + Theme.szIcon
                    height: strip.height
                    Rectangle {
                        anchors.fill: parent
                        color: tab.current ? Theme.panelRaised : tabArea.containsMouse ? Theme.hovered(Theme.panelBg) : "transparent"
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width; height: Theme.activeUnderline
                        color: Theme.borderStrong
                        visible: tab.current
                    }
                    Rectangle { // right seam
                        anchors.right: parent.right
                        width: Theme.hairline; height: parent.height
                        color: Theme.border
                    }
                    MouseArea {
                        id: tabArea
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
                        onClicked: (m) => {
                            if (m.button === Qt.MiddleButton) Documents.requestClose(tab.index)
                            else if (m.button === Qt.RightButton) { tabMenu.index = tab.index; tabMenu.popup() }
                            else Engine.selectDoc(tab.index)
                        }
                    }
                    // drag along the strip to reorder; the tab rides the pointer
                    DragHandler {
                        id: tabDrag
                        target: null
                        xAxis.enabled: true; yAxis.enabled: false
                        onActiveChanged: {
                            if (active) { tab.z = 10; return }
                            tab.z = 0
                            const dropX = tab.x + tab.width / 2 + translation.x
                            let to = tab.index
                            for (let i = 0; i < row.children.length; ++i) {
                                const other = row.children[i]
                                if (other === tab || other.index === undefined) continue
                                if (dropX > other.x + other.width / 2 && other.index > to) to = other.index
                                if (dropX < other.x + other.width / 2 && other.index < to) to = Math.min(to, other.index)
                            }
                            if (to !== tab.index) Engine.reorderDoc(tab.index, to)
                        }
                    }
                    transform: Translate { x: tabDrag.active ? tabDrag.translation.x : 0 }
                    Text {
                        id: content
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.s3
                        anchors.verticalCenter: parent.verticalCenter
                        // the docCount read retriggers this binding on docsChanged
                        text: Engine.docCount > 0
                              ? Engine.docTitle(tab.index) + (Engine.docDirty(tab.index) ? " •" : "")
                              : ""
                        textFormat: Text.PlainText
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsControl
                        font.weight: tab.current ? Theme.wHeading : Theme.wNormal
                        color: tab.current ? Theme.textPrimary : Theme.textSecondary
                    }
                    IconButton {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.s1
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: Theme.szIcon + 2; implicitHeight: Theme.szIcon + 2
                        iconName: "x"; text: qsTr("Close")
                        opacity: tab.current || tabArea.containsMouse || hovered ? 1 : 0
                        onClicked: Documents.requestClose(tab.index)
                    }
                }
            }
        }
    }
}
