import QtQuick
import "ui"

// One- or two-column tool grid. The active tool sits in a filled grey cell; a
// cell that cannot be picked draws disabled and its tooltip says why.
// A small corner tick marks a cell that fronts a tool group.
Grid {
    id: grid
    columns: 1
    property var entries: Tools.list
    property bool showHints: true
    spacing: 0
    signal toolPicked(int tool, Item cell)
    signal groupRequested(var tools, var cell)

    Repeater {
        model: grid.entries
        delegate: Item {
            id: cell
            required property var modelData
            objectName: "toolCell-" + modelData.tool
            readonly property string why: Tools.blocked(modelData, Engine.toolStack)
            readonly property bool current: Engine.tool === modelData.tool
                  || (modelData.group !== undefined && modelData.group.indexOf(Engine.tool) >= 0)
            width: Theme.szToolCell; height: Theme.szToolCell
            opacity: why === "" ? 1 : Theme.disabledOpacity

            Accessible.role: Accessible.Button
            Accessible.name: current ? Tools.name(Engine.tool) : modelData.name
            Accessible.description: why || (modelData.group ? qsTr("Press Down for more tools") : modelData.hint)
            Accessible.onPressAction: choose()
            activeFocusOnTab: why === ""
            Keys.onReturnPressed: choose()
            Keys.onEnterPressed: choose()
            Keys.onSpacePressed: choose()
            Keys.onDownPressed: showTools()
            Keys.onMenuPressed: showTools()
            function choose() {
                if (why === "") grid.toolPicked(current ? Engine.tool : modelData.tool, cell)
            }
            function showTools() {
                if (modelData.group) grid.groupRequested([modelData.tool].concat(modelData.group), cell)
            }

            Rectangle {
                anchors.fill: parent
                anchors.margins: 3
                radius: Theme.rControl
                color: cell.current ? Theme.controlBg
                     : hover.hovered && cell.why === "" ? Theme.hovered(Theme.panelRaised)
                     : "transparent"
                border.width: cell.activeFocus ? Theme.focusRing : 0
                border.color: Theme.accent
                Behavior on color { ColorAnimation { duration: Theme.dFast; easing.type: Theme.easing } }
            }
            Icon {
                anchors.centerIn: parent
                name: cell.current ? Tools.icon(Engine.tool) : cell.modelData.icon
                size: 18
                color: cell.current ? Theme.textPrimary : Theme.textSecondary
            }
            Rectangle { // group tick
                visible: cell.modelData.group !== undefined
                anchors.right: parent.right; anchors.bottom: parent.bottom
                anchors.margins: 5
                width: 4; height: 4; radius: 1
                color: cell.current ? Theme.textPrimary : Theme.textMuted
            }
            HoverHandler { id: hover }
            TapHandler {
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                onTapped: (eventPoint, button) => {
                    if (button === Qt.RightButton && cell.modelData.group !== undefined) grid.groupRequested([cell.modelData.tool].concat(cell.modelData.group), cell)
                    else cell.choose()
                }
                onLongPressed: if (cell.modelData.group !== undefined) grid.groupRequested([cell.modelData.tool].concat(cell.modelData.group), cell)
            }
            Tip {
                visible: grid.showHints && hover.hovered
                text: cell.why !== "" ? cell.modelData.name + " — " + cell.why
                    : cell.modelData.hint !== undefined
                      ? cell.modelData.name + " — " + cell.modelData.hint
                      : cell.modelData.name
                shortcut: cell.why === "" && cell.modelData.key !== undefined ? cell.modelData.key : ""
            }
        }
    }
}
