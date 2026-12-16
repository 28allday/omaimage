import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import "ui"

Item {
    id: panel
    objectName: "workspaceColor"
    property bool editBackground: false
    onEditBackgroundChanged: sync()
    property real hue: 0.61
    property real saturation: 0
    property real brightness: 0
    function sync() {
        const c = editBackground ? Engine.backgroundColor : Engine.brushColor
        if (c.hsvHue >= 0) hue = c.hsvHue
        saturation = c.hsvSaturation
        brightness = c.hsvValue
    }
    function choose(h, s, v) {
        hue = Math.max(0, Math.min(0.999999, h))
        saturation = Math.max(0, Math.min(1, s))
        brightness = Math.max(0, Math.min(1, v))
        const chosen = Qt.hsva(hue, saturation, brightness, 1)
        if (editBackground) Engine.backgroundColor = chosen; else Engine.brushColor = chosen
    }
    Component.onCompleted: sync()
    Connections { target: Engine; function onBrushChanged() { panel.sync() } }
    RowLayout {
        anchors.fill: parent; anchors.margins: Theme.s2
        spacing: Theme.s2
        Item {
            Layout.preferredWidth: 30; Layout.fillHeight: true
            Rectangle {
                objectName: "workspaceBackgroundSwatch"
                x: 8; y: 12; width: 22; height: 22
                color: { Colour.revision; return Colour.swatch(Engine.backgroundColor) }
                border.width: panel.editBackground ? 2 : 1; border.color: Theme.textPrimary
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Edit background color")
                MouseArea { anchors.fill: parent; onClicked: panel.editBackground = true; onDoubleClicked: panel.Window.window.editPaintColour(true) }
            }
            Rectangle {
                objectName: "workspaceForegroundSwatch"
                x: 0; y: 2; width: 22; height: 22
                color: { Colour.revision; return Colour.swatch(Engine.brushColor) }
                border.width: panel.editBackground ? 1 : 2; border.color: Theme.textPrimary
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Edit foreground color")
                MouseArea { anchors.fill: parent; onClicked: panel.editBackground = false; onDoubleClicked: panel.Window.window.editPaintColour(false) }
            }
        }
        Rectangle {
            objectName: "colorSaturationValue"
            Layout.fillWidth: true; Layout.fillHeight: true
            color: Qt.hsva(panel.hue, 1, 1, 1)
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "white" }
                    GradientStop { position: 1; color: "transparent" }
                }
            }
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    GradientStop { position: 0; color: "transparent" }
                    GradientStop { position: 1; color: "black" }
                }
            }
            Rectangle {
                x: panel.saturation * (parent.width - 1) - width / 2
                y: (1 - panel.brightness) * (parent.height - 1) - height / 2
                width: 8; height: 8; radius: 4
                color: "transparent"; border.width: 1; border.color: "white"
                Rectangle { anchors.fill: parent; anchors.margins: -1; color: "transparent"; radius: 5; border.color: "black" }
            }
            MouseArea {
                anchors.fill: parent
                function pick(mouse) { panel.choose(panel.hue, mouse.x / width, 1 - mouse.y / height) }
                onPressed: mouse => pick(mouse)
                onPositionChanged: mouse => { if (pressed) pick(mouse) }
            }
            Accessible.role: Accessible.Slider
            Accessible.name: qsTr("Colour saturation and brightness")
            activeFocusOnTab: true
            Keys.onLeftPressed: panel.choose(panel.hue, panel.saturation - 0.01, panel.brightness)
            Keys.onRightPressed: panel.choose(panel.hue, panel.saturation + 0.01, panel.brightness)
            Keys.onUpPressed: panel.choose(panel.hue, panel.saturation, panel.brightness + 0.01)
            Keys.onDownPressed: panel.choose(panel.hue, panel.saturation, panel.brightness - 0.01)
        }
        Rectangle {
            objectName: "colorHue"
            Layout.preferredWidth: 18; Layout.fillHeight: true
            gradient: Gradient {
                GradientStop { position: 0; color: "#ff0000" }
                GradientStop { position: 0.1667; color: "#ffff00" }
                GradientStop { position: 0.3333; color: "#00ff00" }
                GradientStop { position: 0.5; color: "#00ffff" }
                GradientStop { position: 0.6667; color: "#0000ff" }
                GradientStop { position: 0.8333; color: "#ff00ff" }
                GradientStop { position: 1; color: "#ff0000" }
            }
            Rectangle { x: -2; y: panel.hue * (parent.height - 1) - 2; width: parent.width + 4; height: 4; color: "transparent"; border.color: "white" }
            MouseArea {
                anchors.fill: parent
                function pick(mouse) { panel.choose(mouse.y / height, panel.saturation, panel.brightness) }
                onPressed: mouse => pick(mouse)
                onPositionChanged: mouse => { if (pressed) pick(mouse) }
            }
            activeFocusOnTab: true
            Accessible.role: Accessible.Slider
            Accessible.name: qsTr("Colour hue")
            Keys.onUpPressed: panel.choose(panel.hue - 0.01, panel.saturation, panel.brightness)
            Keys.onDownPressed: panel.choose(panel.hue + 0.01, panel.saturation, panel.brightness)
        }
    }
}
