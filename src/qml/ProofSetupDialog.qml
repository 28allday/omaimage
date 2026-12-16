import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import "ui"

// Soft proofing simulates an output device on the display, after the view
// transform. Settings apply immediately so the canvas shows the proof while
// it is being set up; there is nothing to cancel.
Popup {
    id: dlg
    objectName: "proofSetupDialog"
    modal: true
    dim: false
    closePolicy: Popup.CloseOnEscape
    padding: 16
    width: 560
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    function show() { open(); body.forceActiveFocus() }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    FileDialog {
        id: profilePicker
        objectName: "proofProfilePicker"
        title: qsTr("Choose Proof Profile")
        nameFilters: [qsTr("ICC profile (*.icc *.icm)"), qsTr("All files (*)")]
        onAccepted: Colour.setProofProfile(decodeURIComponent(selectedFile.toString().replace(/^file:\/\//, "")))
    }
    contentItem: ColumnLayout {
        id: body
        spacing: 12
        focus: true
        Keys.onEscapePressed: dlg.close()
        Text { text: qsTr("Proof Setup"); color: Theme.textPrimary; font.pixelSize: Theme.fsBase; font.bold: true }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Simulate an output device on screen. The document is not changed; only the preview is.")
            color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
        }
        Text { text: qsTr("Device to simulate"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
        RowLayout {
            Layout.fillWidth: true
            Text {
                objectName: "proofProfileName"
                Layout.fillWidth: true; elide: Text.ElideMiddle
                text: Colour.proofProfileName.length ? Colour.proofProfileName : qsTr("No profile chosen")
                color: Colour.proofProfileName.length ? Theme.textPrimary : Theme.textMuted
                font.pixelSize: Theme.fsLabel
            }
            DlgButton { objectName: "proofChoose"; label: qsTr("Choose…"); onClicked: profilePicker.open() }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Intent"); Layout.preferredWidth: 90; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "proofIntent"
                Layout.fillWidth: true
                model: Colour.proofIntentNames()
                currentIndex: Colour.proofIntent
                onActivated: i => Colour.setProofIntent(i)
            }
        }
        CheckBox {
            objectName: "proofBlackPoint"
            text: qsTr("Black point compensation")
            checked: Colour.proofBlackPoint
            onToggled: Colour.setProofBlackPoint(checked)
            contentItem: Text {
                text: parent.text; color: Theme.textPrimary; font.pixelSize: Theme.fsLabel
                leftPadding: parent.indicator.width + 6; verticalAlignment: Text.AlignVCenter
            }
        }
        CheckBox {
            objectName: "proofEnabled"
            text: qsTr("Proof Colours")
            checked: Colour.proofEnabled
            onToggled: Colour.setProofEnabled(checked)
            contentItem: Text {
                text: parent.text; color: Theme.textPrimary; font.pixelSize: Theme.fsLabel
                leftPadding: parent.indicator.width + 6; verticalAlignment: Text.AlignVCenter
            }
        }
        CheckBox {
            objectName: "proofGamutWarning"
            text: qsTr("Gamut Warning")
            checked: Colour.gamutWarning
            onToggled: Colour.setGamutWarning(checked)
            contentItem: Text {
                text: parent.text; color: Theme.textPrimary; font.pixelSize: Theme.fsLabel
                leftPadding: parent.indicator.width + 6; verticalAlignment: Text.AlignVCenter
            }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Gamut Warning paints colours the device cannot reproduce in neutral grey. It needs Proof Colours and a profile.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        Text {
            objectName: "proofError"
            visible: text.length > 0
            text: Colour.proofError
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            color: Theme.danger; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "proofClose"; label: qsTr("Done"); primary: true; onClicked: dlg.close() }
        }
    }
}
