import QtQuick
import "ui"

// Layer ▸ Align: every selected layer to the selection's bounds, or to the
// selected layers' own bounding box. Edge codes are the engine's.
StyledMenu {
    id: alignMenu
    title: qsTr("Align")
    readonly property bool can: Layers.selectedCount >= 1 && !Layers.filterRowSelected && !Engine.filterActive && !Engine.styleActive
    SMenuItem { text: qsTr("Left Edges"); enabled: alignMenu.can; onTriggered: Layers.alignSelected(0) }
    SMenuItem { text: qsTr("Horizontal Centers"); enabled: alignMenu.can; onTriggered: Layers.alignSelected(1) }
    SMenuItem { text: qsTr("Right Edges"); enabled: alignMenu.can; onTriggered: Layers.alignSelected(2) }
    MenuSep {}
    SMenuItem { text: qsTr("Top Edges"); enabled: alignMenu.can; onTriggered: Layers.alignSelected(3) }
    SMenuItem { text: qsTr("Vertical Centers"); enabled: alignMenu.can; onTriggered: Layers.alignSelected(4) }
    SMenuItem { text: qsTr("Bottom Edges"); enabled: alignMenu.can; onTriggered: Layers.alignSelected(5) }
}
