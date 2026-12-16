import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic as C
import "ui"

C.ApplicationWindow {
    id: floating
    required property var manager
    required property string panelId
    objectName: "floatingPanel-" + panelId
    transientParent: manager.shell
    flags: Qt.Tool | Qt.FramelessWindowHint
    title: manager.titleFor(panelId) + " — " + Theme.appName
    width: 340; height: 460
    minimumWidth: 240; minimumHeight: 180
    color: Theme.panelBg
    property bool ready: false
    visible: ready && manager.visible && manager.shell.visible && manager.shell.visibility !== Window.Minimized
    property bool placing: false
    property alias panelHost: host.contentItem
    readonly property var members: manager.arrangement.floating.filter(row => (row.stack || row.id) === panelId)
    readonly property var upper: members.filter(row => !row.pane)
    readonly property var lower: members.filter(row => row.pane === 1)
    readonly property bool divided: lower.length > 0
    readonly property real split: divider.value / 100
    function chosen(rows) { return rows.findIndex(row => row.chosen) < 0 ? 0 : rows.findIndex(row => row.chosen) }
    function hostFor(id) { return lower.some(row => row.id === id) ? lowerHost.contentItem : host.contentItem }
    function selected(id) {
        const rows=hostFor(id) === host.contentItem ? upper : lower
        return rows.length > 0 && rows[chosen(rows)].id === id
    }
    // Existing controls use their containing window for shell actions.
    function showPanel(id) { manager.shell.showPanel(id) }
    function showTypography(paragraph) { manager.shell.showTypography(paragraph) }
    function openHelp(tool) { manager.shell.openHelp(tool) }
    function editPaintColour(background) { manager.shell.editPaintColour(background) }
    function geometryState() { return {x:x, y:y, width:width, height:height, screen:screen ? screen.name : "", split:split} }
    function place(state) {
        placing=true
        divider.value = (state.split || .5) * 100
        Engine.placePanelWindow(floating,state)
        placing=false; ready=true
    }
    onActiveChanged: if (active) Qt.callLater(manager.restorePendingInput)
    onXChanged: if (!placing) manager.scheduleSave()
    onYChanged: if (!placing) manager.scheduleSave()
    onWidthChanged: if (!placing) manager.scheduleSave()
    onHeightChanged: if (!placing) manager.scheduleSave()
    Component.onCompleted: Engine.attachPanelWindow(floating,manager.shell)
    onClosing: event => { event.accepted=false; Qt.callLater(() => manager.dockWindow(panelId)) }
    Rectangle {
        id: titleBar
        anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
        height: 24; color: Theme.panelRaised
        Text { anchors.left:parent.left; anchors.leftMargin:Theme.s2; anchors.verticalCenter:parent.verticalCenter
            anchors.right:closeButton.left; anchors.rightMargin:Theme.s1; elide:Text.ElideRight; textFormat:Text.PlainText
            text:floating.title; color:Theme.textSecondary; font.family:Theme.fontFamily; font.pixelSize:Theme.fsLabel }
        MouseArea {
            objectName: "floatingMove-" + floating.panelId
            anchors.fill:parent; anchors.rightMargin:closeButton.width
            onPressed: floating.startSystemMove()
            onDoubleClicked: floating.manager.dockWindow(floating.panelId)
        }
        IconButton {
            id:closeButton; objectName:"floatingClose-"+floating.panelId
            anchors.right:parent.right; width:24; height:24
            iconName:"x"; text:qsTr("Dock group")
            onClicked:floating.manager.dockWindow(floating.panelId)
        }
    }
    DockHeader {
        id: header
        anchors.top: titleBar.bottom; anchors.left: parent.left; anchors.right: parent.right
        objectName: "floatingHeader-" + floating.panelId
        tabs: panelIds.map(id => floating.manager.titleFor(id))
        panelIds: floating.upper.map(row => row.id)
        currentIndex: floating.chosen(floating.upper)
        onActivated: index => floating.manager.activate(panelIds[index])
        panelManager: floating.manager
    }
    DockViewport { id: host; anchors.top: header.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: divider.top }
    C.Slider {
        id: divider
        objectName: "floatingSplit-" + floating.panelId
        visible: floating.divided
        width: parent.width; height: visible ? 6 : 0
        y: visible ? titleBar.height + Math.max(62, Math.min(parent.height-titleBar.height-68,
              Math.round((parent.height-titleBar.height)*floating.split))) : parent.height
        orientation: Qt.Vertical
        focusPolicy: Qt.TabFocus
        from: 10
        to: 90
        value: 50
        stepSize: 5
        handle: null
        padding: 0
        Accessible.name: qsTr("Upper panel height in percent")
        Accessible.description: qsTr("Use Up and Down to move the divider. Press Enter for equal heights.")
        background: Rectangle {
            color: divider.visualFocus || splitter.containsMouse || splitter.pressed ? Theme.accent : Theme.border
        }
        onValueChanged: if (floating.ready && !floating.placing) floating.manager.scheduleSave()
        Keys.onUpPressed: decrease()
        Keys.onDownPressed: increase()
        Keys.onReturnPressed: value = 50
        Keys.onEnterPressed: value = 50
        MouseArea {
            id: splitter
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.SplitVCursor
            onPositionChanged: mouse => {
                if (!pressed) return
                const pos=mapToItem(floating.contentItem,mouse.x,mouse.y)
                divider.value = 100 * (pos.y-titleBar.height) / (floating.height-titleBar.height)
            }
            onDoubleClicked: divider.value = 50
        }
    }
    DockHeader {
        id: lowerHeader
        visible: floating.divided
        anchors.top: divider.bottom; anchors.left: parent.left; anchors.right: parent.right
        objectName: "floatingLowerHeader-" + floating.panelId
        tabs: panelIds.map(id => floating.manager.titleFor(id))
        panelIds: floating.lower.map(row => row.id)
        currentIndex: floating.chosen(floating.lower)
        onActivated: index => floating.manager.activate(panelIds[index])
        panelManager: floating.manager
    }
    DockViewport { id: lowerHost; visible: floating.divided; anchors.top: lowerHeader.bottom
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom }
    DropArea {
        id: drop
        objectName: "floatingDrop-" + floating.panelId
        anchors.fill: parent
        keys: ["application/x-omaimage-panel"]
        function paneAt(y) { return y >= (floating.divided ? divider.y : height*.72) ? 1 : 0 }
        onEntered: drag => { drag.accepted = floating.manager.acceptsDrag(drag) }
        onDropped: event => {
            if (!floating.manager.acceptsDrag(event)) return
            const id=event.getDataAsString("application/x-omaimage-panel"), pane=paneAt(event.y)
            const manager=floating.manager, owner=floating.panelId
            event.accept(Qt.MoveAction)
            Qt.callLater(() => manager.addFloatingTab(id,owner,pane))
        }
        Rectangle {
            visible: drop.containsDrag
            readonly property bool lowerPane: drop.paneAt(drop.drag.y) === 1
            readonly property real boundary: floating.divided ? divider.y : parent.height*.5
            y: lowerPane ? boundary : 0; height: lowerPane ? parent.height-boundary : floating.divided ? boundary : parent.height
            width: parent.width; color: "transparent"; border.width: 2; border.color: Theme.accent
            Rectangle {
                anchors.centerIn: parent; width: label.width + 24; height: label.height + 12
                radius: Theme.rControl; color: Theme.panelRaised
                Text { id: label; anchors.centerIn: parent; color: Theme.textPrimary
                    text: parent.parent.lowerPane && !floating.divided ? qsTr("Split below") : qsTr("Add tab") }
            }
        }
    }
    Repeater {
        model: [Qt.LeftEdge,Qt.RightEdge,Qt.TopEdge,Qt.BottomEdge,
            Qt.LeftEdge|Qt.TopEdge,Qt.RightEdge|Qt.TopEdge,Qt.LeftEdge|Qt.BottomEdge,Qt.RightEdge|Qt.BottomEdge]
        MouseArea {
            required property int modelData
            readonly property bool edgeLeft: (modelData & Qt.LeftEdge) !== 0
            readonly property bool edgeRight: (modelData & Qt.RightEdge) !== 0
            readonly property bool edgeTop: (modelData & Qt.TopEdge) !== 0
            readonly property bool edgeBottom: (modelData & Qt.BottomEdge) !== 0
            width: edgeLeft || edgeRight ? 4 : floating.width-8
            height: edgeTop || edgeBottom ? 4 : floating.height-8
            x: edgeRight ? floating.width-width : edgeLeft ? 0 : 4
            y: edgeBottom ? floating.height-height : edgeTop ? 0 : 4
            cursorShape: (edgeLeft || edgeRight) && (edgeTop || edgeBottom) ? (edgeLeft===edgeTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
                : edgeLeft || edgeRight ? Qt.SizeHorCursor : Qt.SizeVerCursor
            onPressed: floating.startSystemResize(modelData)
        }
    }

}
