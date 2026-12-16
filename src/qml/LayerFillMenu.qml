import QtQuick
import "ui"

// Layer ▸ New Fill Layer: an opaque layer carrying the matching overlay
// style, editable afterwards from its effect row.
StyledMenu {
    id: fillMenu
    title: qsTr("New Fill Layer")
    readonly property bool can: Engine.hasImage && !Engine.filterActive && !Engine.styleActive
    SMenuItem { text: qsTr("Solid Color"); enabled: fillMenu.can; onTriggered: Layers.newFillLayer(0) }
    SMenuItem { text: qsTr("Gradient"); enabled: fillMenu.can; onTriggered: Layers.newFillLayer(1) }
    SMenuItem { text: qsTr("Pattern"); enabled: fillMenu.can; onTriggered: Layers.newFillLayer(2) }
}
