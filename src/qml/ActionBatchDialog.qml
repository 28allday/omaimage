import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs as D
import "ui"

C.Popup {
    id: dlg
    objectName: "actionBatchDialog"
    parent: C.Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(560,parent.width-24)
    height: Math.min(520,parent.height-24)
    modal: true
    padding: 18
    closePolicy: ActionBatch.running ? C.Popup.NoAutoClose : C.Popup.CloseOnEscape
    background: Rectangle {color: Theme.panelBg; radius: 5; border.color: Theme.border}
    property url inputFolder
    property url outputFolder
    property int actionIndex: -1
    function show(index) {
        if (!ActionBatch.running) actionIndex=index
        open()
    }
    D.FolderDialog {id: source; title: qsTr("Choose input images"); onAccepted: dlg.inputFolder=selectedFolder}
    D.FolderDialog {id: destination; title: qsTr("Save copies in"); onAccepted: dlg.outputFolder=selectedFolder}
    component Info: Text {
        id: info
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: Theme.textSecondary
        font.pixelSize: Theme.fsLabel
        elide: Text.ElideMiddle
        HoverHandler { id: infoHover }
        Tip { visible: infoHover.hovered && info.truncated; text: info.text }
    }
    contentItem: ColumnLayout {
        spacing: 10
        Info {text: qsTr("Batch · %1").arg(Actions.presets[dlg.actionIndex]?.name ?? "");font.pixelSize: Theme.fsHeading;color: Theme.textPrimary}
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            enabled: !ActionBatch.running
            DlgButton {label: qsTr("Input folder…");onClicked: source.open()}
            Info {text: dlg.inputFolder.toString() || qsTr("Choose a folder of images")}
            DlgButton {label: qsTr("Save copies in…");onClicked: destination.open()}
            Info {text: dlg.outputFolder.toString() || qsTr("Choose a different folder")}
        }
        RowLayout {
            enabled: !ActionBatch.running
            SearchField {id: prefix; Layout.fillWidth: true; implicitWidth: 120; placeholder: qsTr("Prefix")}
            Info {Layout.fillWidth: false;text: qsTr("original name")}
            SearchField {id: suffix; Layout.fillWidth: true; implicitWidth: 120; placeholder: qsTr("Suffix");text: "-edited"}
            ComboField {id: format; Layout.preferredWidth: 86; model: ["PNG","JPG","TIF","WEBP","PSD","PSB","EXR"]}
        }
        Info {
            wrapMode: Text.Wrap
            text: qsTr("Example  %1photo%2.%3\nExisting files are skipped. Processes images in this folder only. RAW files and links are excluded.")
                  .arg(prefix.text).arg(suffix.text).arg(format.currentText.toLowerCase())
        }
        C.ProgressBar {Layout.fillWidth: true; from: 0; to: Math.max(1,ActionBatch.total); value: ActionBatch.done}
        Info {text: ActionBatch.status; color: Theme.textPrimary}
        ListView {
            Layout.fillWidth: true;Layout.fillHeight: true;clip: true
            model: ActionBatch.errors
            delegate: Info {required property string modelData; width: ListView.view.width-12;text: modelData;wrapMode: Text.Wrap}
            C.ScrollBar.vertical: ScrollBar {}
        }
        RowLayout {
            Item {Layout.fillWidth: true}
            DlgButton {label: ActionBatch.running ? qsTr("Cancel batch") : qsTr("Close")
                onClicked: ActionBatch.running ? ActionBatch.cancel() : dlg.close()}
            DlgButton {
                objectName: "actionBatchStart"
                label: qsTr("Run batch");primary: true
                enabled: !ActionBatch.running && !!dlg.inputFolder.toString() && !!dlg.outputFolder.toString()
                onClicked: ActionBatch.start(dlg.actionIndex,dlg.inputFolder,dlg.outputFolder,prefix.text,suffix.text,format.currentText.toLowerCase())
            }
        }
    }
}
