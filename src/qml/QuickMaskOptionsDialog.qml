import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

// Select ▸ Quick Mask Options… (or double-click the toggle): the overlay
// colour and opacity, and whether the colour marks the masked areas
// (default) or the selected ones. Applied on OK — live if the mask is on.
Popup {
    id: dlg
    objectName: "quickMaskOptionsDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 340
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    property color colour: "#ff0000"       // rgb only; alpha comes from opacity
    property alias maskOpacity: opacitySlider.value   // (Popup owns `opacity`)
    property alias indicates: indicatesCombo.currentIndex   // 0 masked, 1 selected

    function show() {
        const c = Engine.quickMaskColor
        colour = Qt.rgba(c.r, c.g, c.b, 1)
        opacitySlider.value = Math.round(c.a * 100)
        indicatesCombo.currentIndex = Engine.quickMaskInverted ? 1 : 0
        open()
    }
    function ok() {
        Engine.quickMaskColor = Qt.rgba(colour.r, colour.g, colour.b, opacitySlider.value / 100)
        Engine.quickMaskInverted = indicatesCombo.currentIndex === 1
        close()
    }
    function cancel() { close() }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    ColorDialog {
        id: pick
        selectedColor: dlg.colour
        onAccepted: dlg.colour = Qt.rgba(selectedColor.r, selectedColor.g, selectedColor.b, 1)
    }

    contentItem: ColumnLayout {
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("Quick Mask Options")
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        GridLayout {
            columns: 2
            columnSpacing: 8; rowSpacing: 6
            Text { text: qsTr("Colour indicates:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            ComboField {
                id: indicatesCombo
                Layout.preferredWidth: 160
                model: [qsTr("Masked areas"), qsTr("Selected areas")]
                currentIndex: 0
            }
            Text { text: qsTr("Colour:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Rectangle { // swatch: click to pick
                objectName: "quickMaskSwatch"
                Layout.preferredWidth: 40; Layout.preferredHeight: 22
                radius: Theme.rControl
                color: dlg.colour
                border.width: Theme.hairline; border.color: Theme.borderStrong
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: pick.open() }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Quick Mask colour")
            }
            Text { text: qsTr("Opacity:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            SliderField {
                id: opacitySlider
                Layout.preferredWidth: 200; labelWidth: 0
                from: 0; to: 100; decimals: 0; suffix: "%"
                value: 50
                // The slider reports a move; the value is this dialog's to keep.
                onEdited: (v) => value = v
            }
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("In Quick Mask, paint black to mask and white to select. Grey is a partial selection.")
            wrapMode: Text.WordWrap
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            DlgButton { label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { label: qsTr("OK"); primary: true; onClicked: dlg.ok() }
        }
    }
}
