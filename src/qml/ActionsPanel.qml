import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"
Flickable {
    id:panel
    objectName:"workspaceActions"
    property bool showDraft:false
    readonly property bool canPlay: preset.currentIndex >= 0 && Engine.hasImage && !Actions.recording &&
                                    !Actions.running && !Engine.filterActive && !Engine.styleActive &&
                                    !Engine.textEditing && !Engine.busy && !Engine.progressActive
    ActionBatchDialog {id: batch}
    function saveDraft(replace) {
        if(Actions.save(name.text,replace)) {
            preset.currentIndex=Actions.presets.findIndex(p=>p.name.toLowerCase()===name.text.trim().toLowerCase())
            showDraft=false
        }
    }
    Connections { target:Actions;function onChanged(){if(Actions.recording)panel.showDraft=true} }
    contentHeight:body.implicitHeight+Theme.s2
    clip:true;boundsBehavior:Flickable.StopAtBounds
    C.ScrollBar.vertical:ScrollBar {}
    ColumnLayout { id:body;width:panel.width
    spacing:Theme.s2
    Text { Layout.fillWidth:true;Layout.margins:Theme.s2;text:Actions.recording?qsTr("Recording supported edits…"):qsTr("Record Properties, text formatting, image size, rotation, flips and supported effects. Other edits and selection changes stop recording.");wrapMode:Text.WordWrap;color:Actions.recording?Theme.accent:Theme.textMuted;font.pixelSize:Theme.fsLabel }
    RowLayout {
        Layout.margins:Theme.s2
        ToolButton { objectName:"actionRecord";text:qsTr("Record new");enabled:!Actions.recording && !Actions.running && Engine.hasImage;onClicked:Actions.start() }
        ToolButton { objectName:"actionStop";text:qsTr("Stop");enabled:Actions.recording;onClicked:Actions.stop() }
    }
    SearchField { id:name;objectName:"actionName";Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2;placeholder:qsTr("Action name") }
    RowLayout {
        Layout.margins:Theme.s2
        ToolButton { objectName:"actionSave";text:qsTr("Save");enabled:!Actions.recording && Actions.steps.length>0;onClicked:panel.saveDraft(false) }
        ToolButton { text:qsTr("Replace");enabled:!Actions.recording && Actions.steps.length>0;onClicked:panel.saveDraft(true) }
    }
    ToolButton { Layout.margins:Theme.s2;text:qsTr("Duplicate layer");enabled:Engine.hasImage && !Engine.busy && !Engine.filterActive;onClicked:Editing.perform("duplicate") }
    ComboField { id:preset;Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2;model:Actions.presets.map(p=>p.name);onActivated:panel.showDraft=false }
    RowLayout {
        Layout.margins:Theme.s2
        ToolButton { objectName:"actionPlay";text:qsTr("Play");enabled:panel.canPlay;onClicked:Actions.play(preset.currentIndex) }
        ToolButton { objectName:"actionPlayAll";text:qsTr("All open images");enabled:panel.canPlay;onClicked:Actions.play(preset.currentIndex,true) }
        IconButton { iconName:"trash-2";text:qsTr("Delete selected action");enabled:preset.currentIndex>=0 && !Actions.recording && !Actions.running;onClicked:Actions.remove(preset.currentIndex) }
    }
    ToolButton {objectName:"actionBatch";Layout.leftMargin:Theme.s2;text:qsTr("Process folder…");enabled:preset.currentIndex>=0 && !Actions.recording && !Actions.running;onClicked:batch.show(preset.currentIndex)}
    Text { Layout.margins:Theme.s2;text:panel.showDraft?qsTr("Recorded steps"):qsTr("Saved steps");color:Theme.textSecondary;font.pixelSize:Theme.fsLabel }
    ToolButton { Layout.margins:Theme.s2;visible:Actions.steps.length>0 && !Actions.recording;text:panel.showDraft?qsTr("Show saved steps"):qsTr("Show recording");onClicked:panel.showDraft=!panel.showDraft }
    ListView {
        Layout.fillWidth:true;Layout.preferredHeight:160;clip:true
        model:panel.showDraft?Actions.steps:(preset.currentIndex>=0 && Actions.presets[preset.currentIndex]?Actions.presets[preset.currentIndex].steps:[])
        C.ScrollBar.vertical:ScrollBar {}
        delegate:RowLayout {
            required property var modelData;required property int index;width:ListView.view.width
            Text { Layout.fillWidth:true;Layout.margins:Theme.s2;text:(index+1)+". "+Actions.describe(modelData);wrapMode:Text.WordWrap;color:Theme.textPrimary;font.pixelSize:Theme.fsLabel }
            IconButton { visible:panel.showDraft && Actions.steps.length>0;enabled:!Actions.recording;iconName:"x";text:qsTr("Remove step");onClicked:Actions.removeStep(index) }
        }
    }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s2;visible:Actions.error!=="";text:Actions.error;wrapMode:Text.WordWrap;color:Theme.textSecondary;font.pixelSize:Theme.fsLabel }
}
}
