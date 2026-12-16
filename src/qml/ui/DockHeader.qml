import QtQuick
import QtQuick.Controls.Basic as C
import ".."

// Header strip of a dock group: a row of TabButtons and an optional
// trailing action slot (the ≡ menu). Exposes currentIndex.
Rectangle {
    id: root
    property var tabs: []
    property int currentIndex: 0
    property var panelManager: null
    property var panelIds: []
    function choose(index) {
        if (!panelManager) currentIndex = index
        activated(index)
    }
    function insertionIndex(x) {
        const local=x - tabStrip.x + tabStrip.contentX
        for (let i=0; i<tabRepeater.count; ++i) {
            const tab=tabRepeater.itemAt(i)
            if (local < tab.x + tab.width/2) return i
        }
        return tabs.length
    }
    property alias trailing: trailingSlot.data
    signal activated(int index)

    implicitHeight: Theme.hDockHeader
    color: Theme.controlBg
    clip: true
    readonly property bool overflowing: tabRow.width > width - Theme.s1 * 2 - trailingSlot.width
    function revealTab(index) {
        const tab = tabRepeater.itemAt(index)
        if (!tab) return
        const maxX = Math.max(0, tabStrip.contentWidth - tabStrip.width)
        if (tab.x < tabStrip.contentX) tabStrip.contentX = tab.x
        else if (tab.x + tab.width > tabStrip.contentX + tabStrip.width)
            tabStrip.contentX = Math.min(maxX, tab.x + tab.width - tabStrip.width)
        tabStrip.contentX = Math.max(0, Math.min(maxX, tabStrip.contentX))
    }
    function insertionPosition(index) {
        const tab=tabRepeater.itemAt(index)
        const x=tabStrip.x + (tab ? tab.x : tabRow.width) - tabStrip.contentX
        return Math.max(tabStrip.x,Math.min(tabStrip.x+tabStrip.width-2,x))
    }
    onCurrentIndexChanged: Qt.callLater(() => revealTab(currentIndex))

    Flickable {
        id: tabStrip
        anchors.left: parent.left
        anchors.leftMargin: Theme.s1
        anchors.right: overflowButton.visible ? overflowButton.left : trailingSlot.left
        anchors.bottom: parent.bottom
        height: parent.height
        contentWidth: tabRow.width
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.HorizontalFlick
        onWidthChanged: Qt.callLater(() => root.revealTab(root.currentIndex))
        Row {
            id: tabRow
            height: parent.height
            onWidthChanged: Qt.callLater(() => root.revealTab(root.currentIndex))
            Repeater {
                id: tabRepeater
                model: root.tabs
                TabButton {
                    required property int index
                    required property var modelData
                    objectName: root.objectName ? root.objectName + "-tab-" + index : ""
                    text: modelData
                    uppercase: false
                    height: root.height
                    clippedLeft: Math.min(width, Math.max(0, tabStrip.contentX - x))
                    clippedRight: Math.min(width, Math.max(0, x + width - tabStrip.contentX - tabStrip.width))
                    checked: root.currentIndex === index
                    onClicked: { root.choose(index) }
                    onActiveFocusChanged: if (activeFocus) root.revealTab(index)
                    Item {
                        id: dragProxy
                        Drag.active: panelDrag.active
                        Drag.dragType: Drag.Automatic
                        Drag.supportedActions: Qt.MoveAction
                        Drag.mimeData: root.panelManager ? {"application/x-omaimage-panel":root.panelIds[index],
                            "application/x-omaimage-panel-session":root.panelManager.dragToken} : ({})
                        Drag.onDragStarted: root.panelManager.dragging = true
                        Drag.onDragFinished: action => { root.panelManager.dragging = false }
                    }
                    DragHandler {
                        id: panelDrag
                        enabled: !!root.panelManager
                        target: dragProxy
                    }
                }
            }
        }
    }
    IconButton {
        id: overflowButton
        objectName: root.objectName ? root.objectName + "-overflow" : ""
        anchors.right: trailingSlot.left
        height: root.height; width: root.height
        visible: root.overflowing
        iconName: "chevron-down"; text: qsTr("More panels")
        onClicked: panelMenu.open()
    }
    C.Popup {
        id: panelMenu
        x: Math.max(0, root.width - width); y: root.height
        width: 180
        padding: Theme.s1
        margins: Theme.s1
        focus: true
        closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutside
        background: Rectangle { color: Theme.panelRaised; border.color: Theme.border; radius: Theme.rMenu }
        contentItem: ListView {
            id: panelList
            implicitHeight: {
                const win = root.Window.window
                const room = win ? win.height - 2 * (panelMenu.margins + panelMenu.padding) : count * Theme.hTab
                return Math.min(count, Math.max(1, Math.floor(room / Theme.hTab))) * Theme.hTab
            }
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: root.tabs
            currentIndex: root.currentIndex
            C.ScrollBar.vertical: ScrollBar {}
            delegate: TabButton {
                required property int index
                required property var modelData
                objectName: root.objectName ? root.objectName + "-panel-" + index : ""
                width: panelList.width
                text: modelData; uppercase: false
                checked: root.currentIndex === index
                onActiveFocusChanged: if (activeFocus) panelList.positionViewAtIndex(index, ListView.Contain)
                onClicked: { root.choose(index); panelMenu.close() }
            }
        }
    }
    StyledMenu {
        id: actions
        objectName: root.objectName + "-actionMenu"
        x: Math.max(0,root.width-width); y: root.height
        readonly property string panel: root.panelIds[root.currentIndex] || ""
        SMenuItem {
            objectName: root.objectName + "-float"
            text: root.panelManager && root.panelManager.isFloating(actions.panel) ? qsTr("Float separately") : qsTr("Float panel")
            enabled: !!root.panelManager && actions.panel !== "" && (!root.panelManager.isFloating(actions.panel)
                     || (root.panelManager.windowFor(actions.panel) && root.panelManager.windowFor(actions.panel).members.length > 1))
            onTriggered: { const id=actions.panel; Qt.callLater(() => root.panelManager.floatPanel(id)) }
        }
        SMenuItem {
            objectName: root.objectName + "-dock"
            text: qsTr("Dock panel")
            enabled: !!root.panelManager && actions.panel !== "" && root.panelManager.isFloating(actions.panel)
            onTriggered: { const id=actions.panel; Qt.callLater(() => root.panelManager.dockPanel(id)) }
        }
        MenuSep { }
        Repeater {
            model: root.panelManager ? root.panelManager.arrangement.floating.filter(row => !row.stack) : []
            SMenuItem {
                required property var modelData
                text: qsTr("Tab with %1").arg(root.panelManager.titleFor(modelData.id))
                enabled: actions.panel !== "" && actions.panel !== modelData.id
                onTriggered: {
                    const id=actions.panel, owner=modelData.id
                    Qt.callLater(() => root.panelManager.addFloatingTab(id,owner,0))
                }
            }
        }
        Repeater {
            model: root.panelManager ? root.panelManager.arrangement.floating.filter(row => !row.stack) : []
            SMenuItem {
                required property var modelData
                text: qsTr("Split below %1").arg(root.panelManager.titleFor(modelData.id))
                enabled: actions.panel !== "" && actions.panel !== modelData.id
                onTriggered: {
                    const id=actions.panel, owner=modelData.id
                    Qt.callLater(() => root.panelManager.addFloatingTab(id,owner,1))
                }
            }
        }
        Repeater {
            model: [qsTr("Move to top group"), qsTr("Move to middle group"), qsTr("Move to bottom group"), qsTr("Move to auxiliary group")]
            SMenuItem {
                required property int index
                required property string modelData
                text: modelData; enabled: actions.panel !== ""
                onTriggered: { const id=actions.panel, group=index; Qt.callLater(() => root.panelManager.movePanel(id,group,99)) }
            }
        }
        MenuSep { }
        SMenuItem {
            text: qsTr("Move tab left")
            enabled: root.currentIndex > 0 && root.panelIds.length > 1
            onTriggered: root.panelManager.reorderPanel(actions.panel,-1)
        }
        SMenuItem {
            text: qsTr("Move tab right")
            enabled: root.currentIndex >= 0 && root.currentIndex < root.panelIds.length-1
            onTriggered: root.panelManager.reorderPanel(actions.panel,1)
        }
    }
    Item {
        id: trailingSlot
        anchors.right: parent.right
        anchors.rightMargin: Theme.s1
        anchors.verticalCenter: parent.verticalCenter
        width: root.panelManager ? root.height : childrenRect.width; height: parent.height
        IconButton {
            objectName: root.objectName + "-actions"
            visible: !!root.panelManager
            width: root.height; height: root.height
            iconName: "ellipsis"; text: qsTr("Panel actions")
            onClicked: actions.open()
        }
    }
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width; height: Theme.hairline
        color: Theme.border
    }
}
