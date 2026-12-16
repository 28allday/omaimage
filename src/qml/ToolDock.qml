import QtQuick
import QtQuick.Controls.Basic as C
import "ui"

Rectangle {
    id: dock
    color: Theme.panelBg
    property Item canvas: null
    property bool twoColumns: false
    property bool optionsOpen: false
    readonly property bool showHints: !optionsOpen && !flyout.visible
    signal columnsToggled()
    signal screenModeRequested()
    signal toolPicked(int tool, Item cell)
    signal groupOpening()
    readonly property real scrollOffset: strip.contentY
    signal fgClicked()
    signal bgClicked()
    signal quickMaskOptions()
    readonly property var primaryTools: [
        [8], [7,9,47,48], [10,37], [33,34,35,26], [11], [2,25],
        [22,36,38,39,40,46], [0,3,4,27,41], [6,29,42], [1,44,45], [17,16], [24,5],
        [23,43], [20], [18], [19], [31,21], [32]
    ]
    function entry(ids) {
        const source = Tools.list.concat(Tools.extra).find(t => t.tool === ids[0])
        return Object.assign({}, source, ids.length > 1 ? {group: ids.slice(1)} : {})
    }
    function openTools(ids, cell) {
        groupOpening()
        flyout.origin = cell
        flyout.toolIds = ids
        const at = cell.mapToItem(dock, cell.width, 0)
        flyout.x = dock.width
        flyout.y = Math.min(at.y, Math.max(0, dock.height - ids.length * (Theme.hRow + Theme.s1) - Theme.s2))
        flyout.open()
    }
    IconButton {
        id: columnToggle
        objectName: "toolbarColumns"
        anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter
        implicitWidth: parent.width; implicitHeight: 16
        iconName: dock.twoColumns ? "chevron-left" : "chevron-right"
        text: dock.twoColumns ? qsTr("Use one tool column") : qsTr("Use two tool columns")
        onClicked: dock.columnsToggled()
    }
    Flickable {
        id: strip
        anchors.top: columnToggle.bottom; anchors.bottom: parent.bottom
        anchors.left: parent.left; anchors.right: parent.right
        contentHeight: tools.implicitHeight + Theme.s1
        clip: true; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: tools
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 0
            ToolGrid {
                anchors.horizontalCenter: parent.horizontalCenter
                showHints: dock.showHints
                columns: dock.twoColumns ? 2 : 1
                entries: dock.primaryTools.map(ids => dock.entry(ids))
                onToolPicked: (tool, cell) => dock.toolPicked(tool, cell)
                onGroupRequested: (ids, cell) => dock.openTools(ids, cell)
            }
            IconButton {
                id: extra
                objectName: "extraTools"
                hoverEnabled: dock.showHints
                anchors.horizontalCenter: parent.horizontalCenter
                implicitWidth: Theme.szToolCell; implicitHeight: Theme.szToolCell
                iconName: "ellipsis"; text: qsTr("More tools")
                onClicked: dock.openTools([12,13,14,15,28,30,29,26,4,27,25,21,5], extra)
            }
            ColorSwatches {
                compact: !dock.twoColumns
                anchors.horizontalCenter: parent.horizontalCenter
                onFgClicked: dock.fgClicked()
                onBgClicked: dock.bgClicked()
            }
            IconButton {
                objectName: "quickMaskToggle"
                anchors.horizontalCenter: parent.horizontalCenter
                implicitWidth: Theme.szToolCell; implicitHeight: Theme.szToolCell
                iconName: "circle-dashed"; text: qsTr("Quick Mask"); shortcut: "Q"
                checkable: true; checked: Engine.quickMask; enabled: Engine.hasImage
                onClicked: Engine.toggleQuickMask()
                TapHandler { acceptedButtons: Qt.RightButton; onTapped: dock.quickMaskOptions() }
                TapHandler { onDoubleTapped: dock.quickMaskOptions(); gesturePolicy: TapHandler.ReleaseWithinBounds }
            }
            IconButton {
                objectName: "toolbarScreenMode"
                anchors.horizontalCenter: parent.horizontalCenter
                implicitWidth: Theme.szToolCell; implicitHeight: Theme.szToolCell
                iconName: "panels-top-left"; text: qsTr("Change screen mode"); shortcut: "F"
                onClicked: dock.screenModeRequested()
            }
        }
    }
    C.Popup {
        id: flyout
        objectName: "toolFlyout"
        focus: true
        onOpened: {
            for (let i=0; i<options.count; ++i) {
                const button=options.itemAt(i)
                if (button && button.enabled) { button.forceActiveFocus(Qt.TabFocusReason); break }
            }
        }
        property var toolIds: []
        property Item origin
        width: 230; padding: Theme.s1
        closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutside
        background: Rectangle { color: Theme.panelBg; border.color: Theme.borderStrong; radius: Theme.rMenu }
        contentItem: Column {
            Repeater {
                id: options
                model: flyout.toolIds
                C.ItemDelegate {
                    id: option
                    required property int modelData
                    required property int index
                    Accessible.name: Tools.name(modelData)
                    Accessible.description: toolInfo ? toolInfo.hint : ""
                    Keys.onDownPressed: focusNext(1)
                    Keys.onUpPressed: focusNext(-1)
                    Keys.onReturnPressed: click()
                    Keys.onEnterPressed: click()
                    function focusNext(delta) {
                        for (let n=1; n<=options.count; ++n) {
                            const next=options.itemAt((index + delta*n + options.count) % options.count)
                            if (next && next.enabled) { next.forceActiveFocus(Qt.TabFocusReason); return }
                        }
                    }
                    readonly property var toolInfo: Tools.list.concat(Tools.extra).find(t => t.tool === modelData)
                    objectName: "flyoutTool-" + modelData
                    width: flyout.availableWidth; height: Theme.hRow + Theme.s1
                    enabled: toolInfo !== undefined && Tools.blocked(toolInfo, Engine.toolStack) === ""
                    contentItem: Row {
                        spacing: Theme.s2
                        Icon { name: Tools.icon(option.modelData); anchors.verticalCenter: parent.verticalCenter; color: Theme.textSecondary }
                        Text { text: Tools.name(option.modelData); color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl; anchors.verticalCenter: parent.verticalCenter }
                    }
                    background: Rectangle { color: option.hovered || Engine.tool === option.modelData ? Theme.controlBg : "transparent"
                        border.width: option.visualFocus ? Theme.focusRing : 0; border.color: Theme.accent }
                    onClicked: { flyout.close(); dock.toolPicked(modelData, flyout.origin) }
                }
            }
        }
    }
    Rectangle { anchors.right: parent.right; width: Theme.hairline; height: parent.height; color: Theme.border }
}
