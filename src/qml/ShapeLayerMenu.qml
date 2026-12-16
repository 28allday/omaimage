import QtQuick
import "ui"

// Layer ▸ Shape Layer, shared by the title-bar menu and the panel's ⋮ menu.
// Acts on the selected shape (vector) layer; the fuller editor with the
// width slider is the "Shape layer" block in Tool Options.
StyledMenu {
    id: shapeMenu
    title: qsTr("Shape Layer")
    readonly property bool can: Layers.selectedIsVector && !Engine.filterActive
    SMenuItem { text: qsTr("New from Selected Path"); enabled: Engine.hasImage && Engine.selectedPathId >= 0 && !Engine.filterActive; onTriggered: Engine.vectorLayerFromPath(Engine.selectedPath()) }
    SMenuItem { text: qsTr("New from Selection"); enabled: Engine.hasImage && !Engine.filterActive; onTriggered: Engine.shapeFromSelection() }
    MenuSep {}
    SMenuItem { text: qsTr("Fill"); checkable: true; checked: Layers.selectedIsVector && Layers.vectorFill(); enabled: shapeMenu.can; onTriggered: Layers.setVectorFill(!Layers.vectorFill()) }
    SMenuItem { text: qsTr("Stroke"); checkable: true; checked: Layers.selectedIsVector && Layers.vectorStroke(); enabled: shapeMenu.can; onTriggered: Layers.setVectorStroke(!Layers.vectorStroke()) }
    SMenuItem { text: qsTr("Fill with Foreground Colour"); enabled: shapeMenu.can; onTriggered: Layers.setVectorColor(0, Engine.brushColor) }
    SMenuItem { text: qsTr("Stroke with Foreground Colour"); enabled: shapeMenu.can; onTriggered: Layers.setVectorColor(1, Engine.brushColor) }
    MenuSep {}
    SMenuItem { text: qsTr("Rasterize Shape Layer"); enabled: shapeMenu.can; onTriggered: Layers.rasterizeSelected() }
}
