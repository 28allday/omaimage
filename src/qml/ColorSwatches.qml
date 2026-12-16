import QtQuick
import "ui"

// Foreground over background, swap and reset. X swaps, D resets.
Item {
    id: root
    signal fgClicked()
    signal bgClicked()
    property bool compact: false
    implicitWidth: compact ? 32 : 64; implicitHeight: 52

    Rectangle {
        id: bg
        x: compact ? 12 : 18; y: compact ? 28 : 18; width: compact ? 20 : 30; height: width
        radius: Theme.rControl
        color: { Colour.revision; return Colour.swatch(Engine.backgroundColor) }
        border.width: Theme.hairline; border.color: Theme.borderStrong
        MouseArea { anchors.fill: parent; onClicked: root.bgClicked() }
        HoverHandler { id: bgHover }
        Tip {
            visible: bgHover.hovered
            text: qsTr("The background colour. Click to change it; X swaps the two, D puts them back to black and white.")
        }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Background colour")
    }
    Rectangle {
        id: fg
        x: 2; y: compact ? 18 : 2; width: compact ? 20 : 30; height: width
        radius: Theme.rControl
        color: { Colour.revision; return Colour.swatch(Engine.brushColor) }
        border.width: Theme.hairline; border.color: Theme.textMuted
        opacity: Engine.tool === Tools.toolEraser || Engine.tool === Tools.toolSmudge
              || Engine.tool === Tools.toolClone || Engine.tool === Tools.toolHeal
              || Engine.tool === Tools.toolDodge || Engine.tool === Tools.toolConvolve ? 0.5 : 1
        MouseArea { anchors.fill: parent; onClicked: root.fgClicked() }
        HoverHandler { id: fgHover }
        Tip {
            visible: fgHover.hovered
            text: qsTr("The colour the paint tools use. Click to change it, or Alt-click the canvas to pick one from the picture.")
        }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Foreground colour")
    }
    IconButton {
        x: compact ? 16 : 38; y: 0
        iconName: "arrow-left-right"; text: qsTr("Swap colours"); shortcut: "X"
        implicitWidth: compact ? 16 : 20; implicitHeight: implicitWidth
        onClicked: Engine.swapColors()
    }
    IconButton {
        x: 0; y: compact ? 0 : 34
        iconName: "rotate-ccw"; text: qsTr("Default colours"); shortcut: "D"
        implicitWidth: compact ? 16 : 18; implicitHeight: implicitWidth
        onClicked: Engine.defaultColors()
    }
}
