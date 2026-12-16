import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "documentCloseDialog"
    modal: true
    focus: true
    dim: false
    visible: Documents.confirming
    closePolicy: Popup.NoAutoClose
    padding: 16
    width: 500
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/3) : 0
    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 12
        Text {
            text: Documents.reverting ? qsTr("Save changes before reverting?") : Documents.closing ? (Documents.names.length>1 ? qsTr("Save changes to %1 documents before closing?").arg(Documents.names.length) : qsTr("Save changes before closing?")) : Documents.copying ? qsTr("Save a copy") : qsTr("Save document")
            color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
            Layout.fillWidth: true
        }
        Text {
            text: Documents.names.join("\n")
            textFormat: Text.PlainText
            color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
            Layout.fillWidth: true; wrapMode: Text.WrapAnywhere
            maximumLineCount: 8; elide: Text.ElideRight
        }
        Text {
            text: Documents.error || (Documents.reverting ? qsTr("Revert reloads the file from disk and clears this document’s undo history. Discard changes to return to the saved version, or save first.") : Documents.copying ? qsTr("Save Copy keeps this document’s name and unsaved changes.") : qsTr("Save keeps your layers, masks and editable effects."))
            textFormat: Text.PlainText
            color: Documents.error ? Theme.accent : Theme.textMuted
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            Layout.fillWidth: true; wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            DlgButton { objectName: "documentDiscard"; visible: Documents.closing || Documents.reverting; label: Documents.reverting ? qsTr("Discard and Revert") : Documents.names.length>1 ? qsTr("Discard All") : qsTr("Discard"); onClicked: Documents.discardChanges() }
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "documentCancel"; label: qsTr("Cancel"); onClicked: Documents.cancel() }
            DlgButton { objectName: "documentSaveAs"; visible: Documents.error!=="" && !Documents.retryPath; label: qsTr("Save As…"); onClicked: Documents.choosePath() }
            DlgButton { objectName: "documentSave"; label: Documents.retryPath ? qsTr("Choose Location…") : Documents.names.length>1 ? qsTr("Save All") : qsTr("Save"); primary: true; onClicked: Documents.saveChanges() }
        }
        Keys.onEscapePressed: Documents.cancel()
        focus: true
    }
}
