import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Layer ▸ Layer Style ▸ Save Style Preset… : name the current layer's
// styles and store them for reuse in the Preset menu.
Popup {
    id: dlg
    objectName: "savePresetDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 320
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    function show() {
        input.text = ""
        open()
        input.forceActiveFocus()
    }
    function ok() {
        const n = input.text.trim()
        if (n.length > 0) Engine.styleSaveUserPreset(n)
        close()
    }
    function cancel() { close() }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        spacing: 8

        Text {
            text: qsTr("Save Style Preset")
            color: Theme.textPrimary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Text { text: qsTr("Name:"); color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: Theme.hControl
                color: Theme.controlBg
                radius: Theme.rControl
                border.width: Theme.hairline
                border.color: input.activeFocus ? Theme.accent : Theme.border
                EntryField {
                    id: input
                    objectName: "presetName"
                    anchors.fill: parent
                    verticalAlignment: TextInput.AlignVCenter
                    color: Theme.textPrimary
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                    background: null
                    selectByMouse: true
                    Keys.onReturnPressed: dlg.ok()
                    Keys.onEnterPressed: dlg.ok()
                    Keys.onEscapePressed: dlg.cancel()
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            DlgButton { label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "presetSaveOk"; label: qsTr("Save"); primary: true; onClicked: dlg.ok() }
        }
    }
}
