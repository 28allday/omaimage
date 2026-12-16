import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "removeProgressDialog"
    modal:true;dim:false;closePolicy:Popup.NoAutoClose
    width:420;padding:16
    x:parent ? Math.round((parent.width-width)/2) : 0
    y:parent ? Math.round((parent.height-height)/2) : 0
    function show() {open();cancelButton.forceActiveFocus()}
    function cancel() {Fill.cancel();close()}
    onClosed: if(Fill.active)Fill.cancel()
    Connections {target:Fill;function onChanged() {if(!Fill.active && dlg.visible)dlg.close()}}
    background:Rectangle {color:Theme.panelBg;radius:4;border.color:Theme.border}
    contentItem:ColumnLayout {
        spacing:12
        Keys.onEscapePressed:dlg.cancel()
        Text {text:Fill.busy ? qsTr("Removing…") : qsTr("Removal stopped");color:Theme.textPrimary;font.pixelSize:Theme.fsHeading;font.bold:true}
        Text {Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel
            text:Fill.error.length>0 ? Fill.error
                : Fill.ai ? qsTr("AI Fill is rebuilding the background with LaMa on this computer.")
                : qsTr("Finding matching image patches. Cancel keeps your artwork unchanged.")}
        RowLayout {Layout.fillWidth:true;Item {Layout.fillWidth:true}
            DlgButton {id:cancelButton;objectName:"removeCancel";label:Fill.busy ? qsTr("Cancel") : qsTr("Close");onClicked:dlg.cancel()}}
    }
}
