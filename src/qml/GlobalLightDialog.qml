import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Layer ▸ Layer Style ▸ Global Light… : the reference editor’s document-wide light.
// One angle (and altitude, for Bevel & Emboss) applied to every Drop
// Shadow, Inner Shadow and Bevel in the image; a shadow keeps its
// distance and turns. ONE undo step on OK, nothing on Cancel.
Popup {
    id: dlg
    objectName: "globalLightDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 360
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    property real angle: 120
    property real altitude: 30

    function show() {
        angle = Engine.styleGlobalLightAngle()
        altitude = Engine.styleGlobalLightAltitude()
        open()
        body.forceActiveFocus()
    }
    function ok() {
        Engine.styleGlobalLight(angle, altitude)
        close()
    }
    function cancel() { close() }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        id: body
        spacing: 8
        focus: true
        Keys.onReturnPressed: dlg.ok()
        Keys.onEnterPressed: dlg.ok()
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("Global Light")
            color: Theme.textPrimary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        SliderField {
            objectName: "globalAngle"
            Layout.fillWidth: true; labelWidth: 80
            label: qsTr("Angle"); from: -180; to: 180; decimals: 0; suffix: "°"
            value: dlg.angle
            onEdited: (v) => dlg.angle = v
        }
        SliderField {
            objectName: "globalAltitude"
            Layout.fillWidth: true; labelWidth: 80
            label: qsTr("Altitude"); from: 0; to: 90; decimals: 0; suffix: "°"
            value: dlg.altitude
            onEdited: (v) => dlg.altitude = v
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: qsTr("Turns every Drop Shadow, Inner Shadow and Bevel & Emboss in the image to this light.")
            color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "globalCancel"; label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "globalOk"; label: qsTr("OK"); primary: true; onClicked: dlg.ok() }
        }
    }
}
