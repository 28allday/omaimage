import QtQuick
import "ui"

// Layer ▸ Distribute: three or more selected layers, the chosen edges
// spaced evenly between the outermost two.
StyledMenu {
    id: distributeMenu
    title: qsTr("Distribute")
    readonly property bool can: Layers.selectedCount >= 3 && !Layers.filterRowSelected && !Engine.filterActive && !Engine.styleActive
    SMenuItem { text: qsTr("Left Edges"); enabled: distributeMenu.can; onTriggered: Layers.distributeSelected(0) }
    SMenuItem { text: qsTr("Horizontal Centers"); enabled: distributeMenu.can; onTriggered: Layers.distributeSelected(1) }
    SMenuItem { text: qsTr("Right Edges"); enabled: distributeMenu.can; onTriggered: Layers.distributeSelected(2) }
    MenuSep {}
    SMenuItem { text: qsTr("Top Edges"); enabled: distributeMenu.can; onTriggered: Layers.distributeSelected(3) }
    SMenuItem { text: qsTr("Vertical Centers"); enabled: distributeMenu.can; onTriggered: Layers.distributeSelected(4) }
    SMenuItem { text: qsTr("Bottom Edges"); enabled: distributeMenu.can; onTriggered: Layers.distributeSelected(5) }
}
