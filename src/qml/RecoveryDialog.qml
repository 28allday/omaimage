import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "recoveryDialog"
    modal: true
    focus: true
    dim: false
    padding: 16
    width: 600
    height: Math.min(parent ? parent.height - 48 : 580,
                     (Recovery.sessions.length ? 300 + (Math.min(3, Recovery.sessions.length) - 1) * 115 : 250)
                     + Math.max(0, status.implicitHeight - Theme.fsLabel * 2))
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/3) : 0
    closePolicy: Popup.CloseOnEscape
    property string discardId: ""
    property string restoreId: ""
    property bool checkedAtStartup: false
    function show() { Recovery.rescan();open() }
    // Updating the model can destroy a delegate while its click is running.
    // Finish the operation in the popup's surviving context.
    function deleteSession(id) { discardId="";Recovery.discard(id) }
    function restoreSession(id) { restoreId=id;close() }
    onClosed: {
        if(!restoreId)return
        const id=restoreId;restoreId=""
        // Finish closing this popup before resource editors restore focus.
        // Otherwise its close can commit a restored unfinished numeric field.
        if(!Recovery.restore(id))open()
    }
    Connections {
        target: Recovery
        function onSessionsChanged() {
            if(!dlg.checkedAtStartup) {
                dlg.checkedAtStartup=true
                if(Recovery.sessions.length>0)dlg.open()
            }
        }
    }
    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 12
        Text {
            text: qsTr("Session Recovery")
            color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
        }
        Text {
            text: Recovery.sessions.length ? qsTr("An earlier session did not finish closing. Restore its documents and editor drafts, or keep the copies for later.") : qsTr("No interrupted sessions to restore. Recovery copies documents, resource drafts, shapes and pressure curves while editing is idle.")
            color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
            Layout.fillWidth: true; wrapMode: Text.WordWrap
        }
        ListView {
            id: list
            objectName: "recoverySessions"
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; spacing: 8
            model: Recovery.sessions
            ScrollBar.vertical: ScrollBar {}
            delegate: Rectangle {
                required property var modelData
                width: list.width; height: 107
                color: Theme.controlBg; radius: 3
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 10; spacing: 6
                    Text {
                        id: sessionNames
                        text: modelData.names.join(", ")
                        textFormat: Text.PlainText
                        Layout.fillWidth: true; elide: Text.ElideRight
                        color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
                        HoverHandler { id: sessionHover }
                        Tip { visible: sessionHover.hovered && sessionNames.truncated; text: sessionNames.text }
                    }
                    Text {
                        text: dlg.discardId===modelData.id ? qsTr("Permanently delete these recovery copies?") : new Date(modelData.updated).toLocaleString(Qt.locale(), Locale.ShortFormat)
                        color: dlg.discardId===modelData.id ? Theme.accent : Theme.textMuted
                        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { visible: modelData.restored; text: qsTr("Restored; earlier copies retained"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                        Item { Layout.fillWidth: true }
                        DlgButton {
                            objectName: "recoveryDelete_"+modelData.id
                            label: dlg.discardId===modelData.id ? qsTr("Delete Copies") : qsTr("Delete…")
                            enabled: !Recovery.busy
                            onClicked: {
                                if(dlg.discardId===modelData.id)dlg.deleteSession(modelData.id)
                                else dlg.discardId=modelData.id
                            }
                        }
                        DlgButton {
                            objectName: "recoveryRestore_"+modelData.id
                            label: dlg.discardId===modelData.id ? qsTr("Cancel") : qsTr("Restore")
                            primary: dlg.discardId!==modelData.id
                            enabled: !Recovery.busy && (!modelData.restored || dlg.discardId===modelData.id)
                            onClicked: {
                                if(dlg.discardId===modelData.id)dlg.discardId=""
                                else dlg.restoreSession(modelData.id)
                            }
                        }
                    }
                }
            }
        }
        CheckBox {
            id: automaticCheck
            Layout.fillWidth: true
            implicitHeight: Theme.hControl
            padding: 0
            text: qsTr("Keep automatic recovery copies")
            checked: Recovery.automatic
            onToggled: Recovery.automatic=checked
            indicator: Rectangle {
                x: 0; y: (automaticCheck.height-height)/2; width: 16; height: 16; radius: 2
                color: automaticCheck.checked ? Theme.accent : Theme.controlBg
                border.color: automaticCheck.checked ? Theme.accent : Theme.border
                Text { anchors.centerIn: parent; text: automaticCheck.checked ? "✓" : ""; color: Theme.windowBg; font.pixelSize: 12 }
            }
            contentItem: Text {
                leftPadding: 24; text: automaticCheck.text; verticalAlignment: Text.AlignVCenter
                color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
            }
        }
        Text {
            id: status
            text: Recovery.error || Recovery.status || qsTr("Recovery does not replace Save. Finish pending canvas edits so they can be included.")
            textFormat: Text.PlainText
            color: Recovery.error ? Theme.accent : Theme.textMuted
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            Layout.fillWidth: true; wrapMode: Text.Wrap
            maximumLineCount: 3; elide: Text.ElideRight
            HoverHandler { id: statusHover }
            Tip { visible: statusHover.hovered && status.truncated; text: status.text }
        }
        RowLayout {
            Layout.fillWidth: true
            DlgButton { label: qsTr("Save Recovery Copy"); enabled: Recovery.hasWork && !Recovery.busy; onClicked: Recovery.checkpointNow() }
            Item { Layout.fillWidth: true }
            DlgButton { label: qsTr("Close"); onClicked: dlg.close() }
        }
    }
}
