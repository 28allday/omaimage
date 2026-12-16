import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

C.Popup {
    id: dialog
    objectName: "workspaceDialog"
    required property var workspaces
    property bool managing: false
    property string selectedId: ""
    property bool confirmingDelete: false
    readonly property var existing: workspaces.named(nameField.text)
    readonly property bool replacing: !managing && existing !== null && workspaces.isCustom(existing.id)
    readonly property string problem: workspaces.nameError(nameField.text,
        managing ? selectedId : replacing ? existing.id : "")
    modal: true; dim: false; focus: true
    closePolicy: C.Popup.CloseOnEscape
    width: 420
    padding: Theme.s3
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0
    background: Rectangle { color: Theme.panelBg; border.color: Theme.borderStrong; radius: Theme.rControl }

    function showSave() {
        managing = false; confirmingDelete = false; workspaces.error = ""
        nameField.text = workspaces.isCustom(workspaces.activeId) ? workspaces.activeName : ""
        open(); nameField.forceActiveFocus(); nameField.selectAll()
    }
    function showManage() {
        if (!workspaces.custom.length) return
        managing = true; confirmingDelete = false; workspaces.error = ""
        selectedId = workspaces.isCustom(workspaces.activeId) ? workspaces.activeId : workspaces.custom[0].id
        nameField.text = workspaces.entry(selectedId).name
        open(); nameField.forceActiveFocus(); nameField.selectAll()
    }
    function ok() {
        if (confirmingDelete) { if (workspaces.remove(selectedId)) close(); return }
        if (problem) return
        const saved = managing ? workspaces.rename(selectedId, nameField.text) : workspaces.save(nameField.text, replacing)
        if (saved) close()
    }
    function cancel() { if (confirmingDelete) confirmingDelete = false; else close() }
    component ActionButton: DlgButton {
        activeFocusOnTab: true
        border.color: activeFocus ? Theme.accent : Theme.border
        Accessible.role: Accessible.Button
        Accessible.name: label
        Keys.onReturnPressed: clicked()
        Keys.onEnterPressed: clicked()
        Keys.onSpacePressed: clicked()
    }
    contentItem: ColumnLayout {
        spacing: Theme.s2
        Text {
            text: dialog.managing ? qsTr("Manage Workspaces") : qsTr("Save Workspace")
            color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsHeading; font.bold: true
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("Save panel tabs, sizes, visibility and toolbar layout for reuse.")
            wrapMode: Text.WordWrap
            color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        }
        ComboField {
            id: picker
            objectName: "workspaceSavedList"
            Layout.fillWidth: true
            visible: dialog.managing
            enabled: !dialog.confirmingDelete
            Accessible.name: qsTr("Saved workspace")
            model: dialog.workspaces.custom.map(row => row.name)
            currentIndex: dialog.workspaces.custom.findIndex(row => row.id === dialog.selectedId)
            onActivated: (i) => {
                const row = dialog.workspaces.custom[i]
                if (!row) return
                dialog.selectedId = row.id; nameField.text = row.name
                dialog.workspaces.error = ""
                currentIndex = Qt.binding(() => dialog.workspaces.custom.findIndex(row => row.id === dialog.selectedId))
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Name"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
            EntryField {
                id: nameField
                objectName: "workspaceName"
                Layout.fillWidth: true
                implicitHeight: Theme.hControl
                enabled: !dialog.confirmingDelete
                maximumLength: 48; selectByMouse: true
                Accessible.name: qsTr("Workspace name")
                color: Theme.textPrimary; selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                background: Rectangle { color: Theme.controlBg; border.color: nameField.activeFocus ? Theme.accent : Theme.border; radius: Theme.rControl }
                onTextEdited: dialog.workspaces.error = ""
                Keys.onReturnPressed: dialog.ok()
                Keys.onEnterPressed: dialog.ok()
                Keys.onEscapePressed: dialog.cancel()
            }
        }
        Text {
            Layout.fillWidth: true
            text: dialog.confirmingDelete ? qsTr("Delete the saved workspace “%1”?").arg(dialog.workspaces.entry(dialog.selectedId) ? dialog.workspaces.entry(dialog.selectedId).name : "")
                : dialog.workspaces.error || (nameField.text.length > 0 ? dialog.problem : "")
                  || (dialog.replacing ? qsTr("Replace the saved layout for “%1”.").arg(dialog.existing.name) : "")
            textFormat: Text.PlainText
            visible: text !== ""
            wrapMode: Text.WordWrap
            color: dialog.problem || dialog.workspaces.error ? Theme.danger : Theme.textSecondary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            ActionButton {
                objectName: "workspaceDelete"
                label: qsTr("Delete…")
                visible: dialog.managing && !dialog.confirmingDelete
                onClicked: dialog.confirmingDelete = true
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                objectName: "workspaceCancel"
                label: dialog.confirmingDelete ? qsTr("Keep") : dialog.managing ? qsTr("Close") : qsTr("Cancel")
                onClicked: dialog.cancel()
            }
            ActionButton {
                objectName: "workspaceConfirm"
                label: dialog.confirmingDelete ? qsTr("Delete") : dialog.managing ? qsTr("Rename") : dialog.replacing ? qsTr("Replace") : qsTr("Save")
                enabled: dialog.confirmingDelete || dialog.problem === ""
                primary: true
                onClicked: dialog.ok()
            }
        }
    }
}
