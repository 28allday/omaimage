pragma ComponentBehavior: Bound
import QtQuick

StyledMenu {
    id: presetMenu
    required property var shell
    property bool showBuiltins: true
    readonly property var choices: showBuiltins ? shell.workspaces.entries : shell.workspaces.custom
    title: qsTr("Workspace")
    height: Math.min(implicitHeight, 520)
    // Menu content is reparented into its list. Insert dynamic entries at
    // their actual index, even when the first layout is saved after startup.
    Instantiator {
        model: presetMenu.choices
        delegate: SMenuItem {
            required property var modelData
            objectName: "workspaceChoice-" + modelData.id
            text: modelData.name
            checkable: true
            checked: presetMenu.shell.workspaces.activeId === modelData.id
            onTriggered: presetMenu.shell.workspaces.select(modelData.id)
        }
        onObjectAdded: (index, item) => presetMenu.insertItem(index, item)
        onObjectRemoved: (index, item) => presetMenu.removeItem(item)
    }
    MenuSep { visible: presetMenu.choices.length > 0; height: presetMenu.choices.length ? implicitHeight : 0 }
    SMenuItem {
        objectName: "workspaceReset"
        text: qsTr("Reset %1").arg(presetMenu.shell.workspaces.activeName)
        enabled: presetMenu.shell.workspaces.activeId !== ""
        onTriggered: presetMenu.shell.workspaces.resetCurrent()
    }
    SMenuItem {
        objectName: "workspaceSave"
        text: qsTr("Save Current Layout…")
        onTriggered: presetMenu.shell.workspaceDialog.showSave()
    }
    SMenuItem {
        objectName: "workspaceManage"
        text: qsTr("Manage Saved Workspaces…")
        enabled: presetMenu.shell.workspaces.custom.length > 0
        onTriggered: presetMenu.shell.workspaceDialog.showManage()
    }
}
