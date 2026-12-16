import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "pipeBrushDialog"
    modal: true;dim: false;focus: true;closePolicy: Popup.NoAutoClose
    padding: 16;width: 820
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    readonly property var draft: BrushLib.pipeDraft
    readonly property var frames: draft.frames || []
    readonly property bool oneAxis: (draft.layout || []).length===1
    readonly property var modes: [qsTr("Constant"),qsTr("In order"),qsTr("Direction"),qsTr("Speed"),qsTr("Random"),qsTr("Pressure"),qsTr("X tilt"),qsTr("Y tilt")]
    property int page: 0
    property int selectedFrame: 0
    property int previewFrame: 0
    property bool playing: false
    property var layoutDraft: []
    property bool layoutDirty: false
    property var sources: []
    property var inputs: [0.5,0,0.5,0,0]
    function recoveryState() {
        return Object.assign(DraftState.capture(dlg, brushName),
            {page: page, selected: selectedFrame, preview: playing ? selectedFrame : previewFrame,
             layout: layoutDraft.map(d => ({rank: d.rank, mode: d.mode})), dirty: layoutDirty,
             inputs: inputs.slice(), source: source.currentText})
    }
    function validRecoveryState(state) {
        return DraftState.valid(state) && DraftState.integer(state.page, 0, 1)
            && DraftState.integer(state.selected, 0, Math.max(0, frames.length - 1))
            && DraftState.integer(state.preview, -1, Math.max(0, frames.length - 1))
            && typeof state.dirty === "boolean" && typeof state.source === "string" && state.source.length <= 16384
            && Array.isArray(state.layout) && state.layout.length >= 1 && state.layout.length <= 4
            && state.layout.every(d => d && DraftState.integer(d.rank, 1, 256) && DraftState.integer(d.mode, 0, 7))
            && Array.isArray(state.inputs) && state.inputs.length === 5
            && state.inputs.every(v => typeof v === "number" && Number.isFinite(v) && v >= -1 && v <= 1)
    }
    function restoreRecoveryState(state) {
        brushName.text = state.name; page = state.page; selectedFrame = state.selected; previewFrame = state.preview
        layoutDraft = state.layout.map(d => ({rank: d.rank, mode: d.mode})); layoutDirty = state.dirty
        inputs = state.inputs.slice(); playing = false
        const selected = sources.findIndex(s => s.name === state.source)
        if (selected >= 0) source.currentIndex = selected
    }
    function syncLayout() {layoutDraft=(draft.layout || []).map(d => ({rank:d.rank,mode:d.mode}));layoutDirty=false}
    function editAxis(index,key,value) {const a=layoutDraft.map(d => ({rank:d.rank,mode:d.mode}));a[index][key]=value;layoutDraft=a;layoutDirty=true;playing=false}
    function dimensions(n) {
        const a=layoutDraft.slice(0,n)
        while(a.length<n)a.push({rank:1,mode:1})
        if(n===1)a[0].rank=frames.length
        layoutDraft=a;layoutDirty=true;playing=false
    }
    function applyLayout() {
        DraftState.finishInput(dlg.contentItem)
        dlg.forceActiveFocus()
        if(!layoutDirty)return true
        if(!BrushLib.setPipeLayout(layoutDraft))return false
        syncLayout();step(true);return true
    }
    function step(reset=false) {previewFrame=BrushLib.previewPipeFrame(inputs[0],inputs[1],inputs[2],inputs[3],inputs[4],reset)}
    function save() {dlg.forceActiveFocus();if(applyLayout() && BrushLib.savePipeBrush(brushName.text))close()}
    function editFrame() {playing=false;if(applyLayout())BrushLib.editPipeFrame(selectedFrame)}
    function reset() {playing=false;layoutDirty=false;BrushLib.resetPipeBrush();syncLayout();selectedFrame=0;step(true)}
    function uses(mode) {return (draft.layout || []).some(d => d.mode===mode)}
    onClosed: {playing=false;BrushLib.cancelPipeBrush()}
    Connections {
        target: BrushLib
        function onPipeBrushEditorOpened(name) {
            brushName.text=name;dlg.page=0;dlg.selectedFrame=0;dlg.playing=false;dlg.inputs=[.5,0,.5,0,0]
            dlg.sources=BrushLib.pipeSources();dlg.syncLayout();dlg.open();dlg.step(true);brushName.forceActiveFocus();brushName.selectAll()
        }
        function onDraftChanged() {
            if(!dlg.layoutDirty)dlg.syncLayout()
            dlg.selectedFrame=Math.max(0,Math.min(dlg.selectedFrame,dlg.frames.length-1))
            if(dlg.draft.frameEditing)dlg.playing=false
        }
    }
    Timer {interval: 250;repeat: true;running: dlg.visible && dlg.playing && !dlg.draft.frameEditing;onTriggered: dlg.step()}
    background: Rectangle {color: Theme.panelBg;radius: Theme.rPanel;border.color: Theme.borderStrong}
    contentItem: ColumnLayout {
        spacing: 10
        Keys.onEscapePressed: dlg.close()
        Text {text: qsTr("Multi-tip Brush");color: Theme.textPrimary;font.pixelSize: Theme.fsBase;font.bold: true}
        Text {Layout.fillWidth: true;wrapMode: Text.WordWrap;text: dlg.draft.updates ? qsTr("Save updates this GIH brush. Frame edits and cycling changes stay in the draft until then.") : qsTr("Save adds a GIH brush to your library. Build its frames, then choose how painting selects them.");color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
        RowLayout {
            Text {text: qsTr("Name");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
            EntryField {
                id: brushName;objectName: "pipeBrushName";Layout.fillWidth: true;color: Theme.textPrimary;selectByMouse: true
                background: Rectangle {color: Theme.controlBg;radius: Theme.rControl;border.color: brushName.activeFocus ? Theme.accent : Theme.border}
            }
            Text {text: qsTr("%1 frames").arg(dlg.frames.length);color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
        }
        RowLayout {
            DlgButton {objectName: "pipeFramesTab";label: qsTr("Frames");primary: dlg.page===0;onClicked: {dlg.page=0;dlg.playing=false}}
            DlgButton {objectName: "pipeCyclingTab";label: qsTr("Cycling & Preview");primary: dlg.page===1;onClicked: {dlg.page=1;dlg.step(true)}}
            Item {Layout.fillWidth: true}
            DlgButton {objectName: "pipeBrushReset";label: qsTr("Reset All");onClicked: dlg.reset()}
        }
        Item {
            Layout.fillWidth: true;Layout.preferredHeight: 354
            ColumnLayout {
                anchors.fill: parent;visible: dlg.page===0
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true;Layout.fillHeight: true;spacing: 12
                    Rectangle {
                        Layout.preferredWidth: 340;Layout.fillHeight: true;color: Theme.controlBg;border.color: Theme.border
                        GridView {
                            id: grid;objectName: "pipeFrameGrid";anchors.fill: parent;anchors.margins: 4;clip: true
                            model: dlg.frames;cellWidth: 82;cellHeight: 88;ScrollBar.vertical: ScrollBar {}
                            delegate: Rectangle {
                                required property var modelData
                                width: 78;height: 84;color: modelData.index===dlg.selectedFrame ? Theme.selectionFill : "#dfe4eb"
                                border.color: modelData.index===dlg.selectedFrame ? Theme.accent : Theme.border;border.width: 2
                                Image {anchors.top: parent.top;anchors.horizontalCenter: parent.horizontalCenter;anchors.topMargin: 5;width: 66;height: 57;fillMode: Image.PreserveAspectFit;source: "image://reslib/pipe-frame/"+modelData.index+"?"+BrushLib.draftRevision;cache: false}
                                Text {anchors.bottom: parent.bottom;anchors.bottomMargin: 5;anchors.horizontalCenter: parent.horizontalCenter;text: modelData.index+1;color: modelData.index===dlg.selectedFrame ? Theme.textPrimary : "#263140";font.pixelSize: Theme.fsLabel}
                                MouseArea {anchors.fill: parent;onClicked: dlg.selectedFrame=modelData.index;onDoubleClicked: {dlg.selectedFrame=modelData.index;dlg.editFrame()}}
                            }
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true;Layout.fillHeight: true;color: "#e6e9ef";clip: true
                        Image {anchors.fill: parent;anchors.margins: 24;fillMode: Image.PreserveAspectFit;source: dlg.visible ? "image://reslib/pipe-frame/"+dlg.selectedFrame+"?"+BrushLib.draftRevision : "";cache: false;smooth: false}
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    DlgButton {objectName: "pipeFrameEdit";label: qsTr("Edit Frame…");onClicked: dlg.editFrame()}
                    DlgButton {objectName: "pipeFrameDuplicate";label: qsTr("Duplicate");enabled: dlg.oneAxis && dlg.frames.length<256;onClicked: {if(dlg.applyLayout() && BrushLib.duplicatePipeFrame(dlg.selectedFrame))dlg.selectedFrame=dlg.frames.length-1}}
                    DlgButton {objectName: "pipeFrameRemove";label: qsTr("Remove");enabled: dlg.oneAxis && dlg.frames.length>1;onClicked: {if(dlg.applyLayout())BrushLib.removePipeFrame(dlg.selectedFrame)}}
                    Item {Layout.fillWidth: true}
                    DlgButton {objectName: "pipeFrameEarlier";label: qsTr("Earlier");enabled: dlg.selectedFrame>0;onClicked: {if(BrushLib.movePipeFrame(dlg.selectedFrame,dlg.selectedFrame-1))dlg.selectedFrame--}}
                    DlgButton {objectName: "pipeFrameLater";label: qsTr("Later");enabled: dlg.selectedFrame<dlg.frames.length-1;onClicked: {const next=dlg.selectedFrame+1;if(BrushLib.movePipeFrame(dlg.selectedFrame,next))dlg.selectedFrame=next}}
                }
                RowLayout {
                    Layout.fillWidth: true
                    DarkCombo {id: source;objectName: "pipeFrameSource";Layout.fillWidth: true;model: dlg.sources.map(s => s.name)}
                    DlgButton {objectName: "pipeFrameAdd";label: qsTr("Add Tip");enabled: dlg.oneAxis && dlg.frames.length<256 && source.currentIndex>=0;onClicked: {if(dlg.applyLayout() && BrushLib.addPipeFrame(dlg.sources[source.currentIndex].index))dlg.selectedFrame=dlg.frames.length-1}}
                    DlgButton {objectName: "pipeFrameCapture";label: qsTr("From Image…");enabled: dlg.oneAxis && dlg.frames.length<256 && Engine.hasImage && !Engine.quickMask;onClicked: {dlg.playing=false;if(dlg.applyLayout())BrushLib.capturePipeFrame(Engine.hasSelection())}}
                }
            }
            RowLayout {
                anchors.fill: parent;visible: dlg.page===1
                spacing: 16
                ColumnLayout {
                    Layout.preferredWidth: 355;Layout.fillHeight: true;spacing: 8
                    RowLayout {
                        Text {text: qsTr("Axes");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
                        DarkCombo {objectName: "pipeDimensions";Layout.preferredWidth: 130;model: [qsTr("1 axis"),qsTr("2 axes"),qsTr("3 axes"),qsTr("4 axes")];currentIndex: dlg.layoutDraft.length-1;onActivated: i => {dlg.dimensions(i+1);currentIndex=Qt.binding(() => dlg.layoutDraft.length-1)}}
                        Item {Layout.fillWidth: true}
                        DlgButton {objectName: "pipeOneSequence";label: qsTr("One sequence");onClicked: {dlg.dimensions(1);dlg.applyLayout()}}
                    }
                    Repeater {
                        // Keep delegates alive while focus commits edits. Replacing
                        // a JS array must not delete an active field or layout item.
                        model: 4
                        RowLayout {
                            required property int index
                            readonly property var axis: dlg.layoutDraft[index] || ({rank:1,mode:1})
                            visible: index<dlg.layoutDraft.length
                            Text {text: qsTr("Axis %1").arg(index+1);color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
                            ValueField {objectName: "pipeRank"+index;Layout.preferredWidth: 78;label: qsTr("Axis slots");value: axis.rank;from: 1;to: 256;decimals: 0;onEdited: v => dlg.editAxis(index,"rank",Math.round(v))}
                            DarkCombo {objectName: "pipeMode"+index;Layout.fillWidth: true;model: dlg.modes;currentIndex: axis.mode;onActivated: i => {dlg.editAxis(index,"mode",i);currentIndex=Qt.binding(() => axis.mode)}}
                        }
                    }
                    Text {Layout.fillWidth: true;wrapMode: Text.WordWrap;text: qsTr("Slots multiply across axes; the last axis changes fastest. Extra slots use the final frame. Choose One sequence to add or remove frames.");color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
                    DlgButton {objectName: "pipeLayoutApply";label: qsTr("Apply Cycling");enabled: dlg.layoutDirty;onClicked: dlg.applyLayout()}
                    Item {Layout.fillHeight: true}
                    Text {Layout.fillWidth: true;wrapMode: Text.WordWrap;text: qsTr("This preview uses the native frame selector. Pressure, direction, speed and tilt inputs simulate a stroke; spacing controls the distance between painted dabs.");color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
                }
                ColumnLayout {
                    Layout.fillWidth: true;Layout.fillHeight: true;spacing: 5
                    Rectangle {
                        Layout.fillWidth: true;Layout.fillHeight: true;Layout.minimumHeight: 100;color: "#e6e9ef"
                        Image {objectName: "pipeCyclePreview";anchors.fill: parent;anchors.margins: 12;fillMode: Image.PreserveAspectFit;source: dlg.visible ? "image://reslib/pipe-frame/"+dlg.previewFrame+"?"+BrushLib.draftRevision : "";cache: false;smooth: false}
                    }
                    RowLayout {
                        DlgButton {objectName: "pipePreviewPlay";label: dlg.playing ? qsTr("Pause") : qsTr("Play");enabled: !dlg.layoutDirty;onClicked: dlg.playing=!dlg.playing}
                        DlgButton {objectName: "pipePreviewStep";label: qsTr("Next Dab");enabled: !dlg.layoutDirty;onClicked: {dlg.playing=false;dlg.step()}}
                        DlgButton {objectName: "pipePreviewReset";label: qsTr("Restart");enabled: !dlg.layoutDirty;onClicked: {dlg.playing=false;dlg.step(true)}}
                        Item {Layout.fillWidth: true}
                        Text {text: qsTr("Frame %1").arg(dlg.previewFrame+1);color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
                    }
                    Repeater {
                        model: [{label:qsTr("Pressure"),mode:5,scale:100,min:0,suffix:"%"},{label:qsTr("Direction"),mode:2,scale:360,min:0,suffix:"°"},{label:qsTr("Speed"),mode:3,scale:100,min:0,suffix:"%"},{label:qsTr("X tilt"),mode:6,scale:100,min:-100,suffix:"%"},{label:qsTr("Y tilt"),mode:7,scale:100,min:-100,suffix:"%"}]
                        SliderField {
                            required property int index
                            required property var modelData
                            objectName: "pipePreviewInput"+index;visible: dlg.uses(modelData.mode);Layout.fillWidth: true;labelWidth: 64
                            label: modelData.label;from: modelData.min;to: modelData.scale;decimals: 0;suffix: modelData.suffix;value: dlg.inputs[index]*modelData.scale
                            onEdited: v => {const a=dlg.inputs.slice();a[index]=v/modelData.scale;dlg.inputs=a;dlg.step()}
                        }
                    }
                }
            }
        }
        Text {Layout.fillWidth: true;visible: dlg.page===0 && !dlg.oneAxis;text: qsTr("This brush uses multiple selection axes. Frame edits and reordering preserve them; use Cycling → One sequence before adding or removing frames.");wrapMode: Text.WordWrap;color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
        SliderField {objectName: "pipeBrushSpacing";Layout.fillWidth: true;labelWidth: 76;label: qsTr("Spacing");from: 1;to: 500;decimals: 0;suffix: "%";value: dlg.draft.spacing;onEdited: v => BrushLib.setPipeSpacing(Math.round(v))}
        Text {objectName: "pipeBrushError";Layout.fillWidth: true;visible: BrushLib.draftError.length>0;text: BrushLib.draftError;wrapMode: Text.WordWrap;color: Theme.danger;font.pixelSize: Theme.fsLabel}
        RowLayout {
            Layout.fillWidth: true;Item {Layout.fillWidth: true}
            DlgButton {objectName: "pipeBrushCancel";label: qsTr("Cancel");onClicked: dlg.close()}
            DlgButton {objectName: "pipeBrushSave";label: dlg.draft.updates ? qsTr("Save Changes") : qsTr("Save Brush");primary: true;enabled: dlg.draft.hasInk;onClicked: dlg.save()}
        }
    }
}
