import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs
import "ui"

C.Popup {
    id: dlg
    objectName: "studioDialog"
    modal: true; dim: false; focus: true
    closePolicy: C.Popup.CloseOnEscape
    padding: 18
    width: Math.min(900, parent.width-48); height: Math.min(640, parent.height-48)
    x: (parent.width-width)/2; y: (parent.height-height)/2
    property int page: 0
    property int frame: -1
    property bool playing: false
    function showPage(index) {
        Automation.cancel()
        playing=false
        page=index
        if (page===2) selectFrame(Math.max(0,frame))
        open()
    }
    function selectFrame(index) {
        frame=Math.min(index,Timeline.frames.length-1)
        if (frame < 0) { playing=false; picture.source=""; return }
        duration.text=String(Timeline.frames[frame].ms)
        picture.source=Timeline.preview(frame)
        if (!picture.source.toString()) playing=false
        if (playing) tick.restart()
    }
    function edit(op,value,next) {
        playing=false
        if (Timeline.edit(frame,op,value)) selectFrame(next)
    }
    onClosed: { playing=false; Automation.cancel(); token.clear() }
    Timer {
        id: tick
        interval: dlg.frame>=0 && dlg.frame<Timeline.frames.length ? Timeline.frames[dlg.frame].ms : 100
        onTriggered: if (dlg.playing && Timeline.frames.length) dlg.selectFrame((dlg.frame+1)%Timeline.frames.length)
    }
    component Caption: Text {
        color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    component Field: EntryField {
        id: field
        color: Theme.textPrimary; font.pixelSize: Theme.fsControl; selectByMouse: true
        placeholderTextColor: Theme.textMuted
        background: Rectangle { color:Theme.controlBg; radius:Theme.rControl; border.color: field.activeFocus ? Theme.accent : Theme.border }
    }
    background: Rectangle { color:Theme.panelBg; radius:Theme.rPanel; border.color:Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            Repeater {
                model: [qsTr("Scripts and Plug-ins"), qsTr("Cloud Actions"), qsTr("Frame Timeline")]
                DlgButton {
                    required property int index
                    required property string modelData
                    label: modelData; primary: dlg.page===index
                    enabled: !Automation.busy
                    onClicked: dlg.showPage(index)
                }
            }
            Item { Layout.fillWidth: true }
            DlgButton { label:qsTr("Close"); onClicked: dlg.close() }
        }
        Rectangle { Layout.fillWidth:true; implicitHeight:1; color:Theme.border }
        ColumnLayout {
            visible: dlg.page===0; Layout.fillWidth:true; spacing: 8
            RowLayout {
                Caption { text:qsTr("Installed plug-ins") }
                ComboField {
                    id: plugins
                    Layout.fillWidth:true; Accessible.name:qsTr("Installed plug-ins")
                    model: Automation.plugins.map(row => row.name)
                    onActivated: i => { source.text=Automation.plugins[i].code; Automation.cancel() }
                }
                DlgButton { label:qsTr("Load"); enabled:plugins.currentIndex>=0 && !Automation.busy
                    onClicked: { source.text=Automation.plugins[plugins.currentIndex].code; Automation.cancel() } }
                DlgButton { label:qsTr("Remove"); enabled:plugins.currentIndex>=0 && !Automation.busy
                    onClicked:Automation.remove(plugins.currentIndex) }
                DlgButton { label:qsTr("Open Script…"); enabled:!Automation.busy; onClicked:openScript.open() }
            }
            Caption { Layout.fillWidth:true; text: qsTr("Return a JavaScript array of action commands. You can read document.width, height, layers and layerName.") }
            C.ScrollView {
                Layout.fillWidth:true; Layout.preferredHeight:150; clip:true
                C.TextArea {
                    id: source
                    objectName:"scriptSource"; Accessible.name: qsTr("JavaScript source")
                    font.family:"monospace"; font.pixelSize: Theme.fsControl
                    color:Theme.textPrimary; selectByMouse:true; readOnly:Automation.busy
                    text:"return [{op: 'duplicate'},\n        {op: 'property', key: 'name', value: document.layerName + ' copy'}]"
                    onTextChanged: if (dlg.visible && !Automation.busy) Automation.cancel()
                    background:Rectangle { color:Theme.controlBg; radius:Theme.rControl }
                }
            }
            RowLayout {
                Field { id: pluginName; placeholderText:qsTr("New plug-in name"); Accessible.name:placeholderText; Layout.fillWidth:true; maximumLength:64 }
                DlgButton { label:qsTr("Save Plug-in"); enabled:pluginName.text.trim().length>0 && !Automation.busy
                    onClicked:if(Automation.install(pluginName.text,source.text))plugins.currentIndex=Automation.plugins.length-1 }
                DlgButton { objectName:"previewScript"; label:qsTr("Preview Commands"); primary:true
                    enabled: !Automation.busy && !!source.text && Engine.hasImage; onClicked:Automation.preview(source.text) }
            }
        }
        ColumnLayout {
            visible:dlg.page===1; Layout.fillWidth:true; spacing:10
            Caption { text:qsTr("Share a saved action using a WebDAV file. Upload creates a new file. Download opens commands for review.") }
            Field { id:endpoint; Layout.fillWidth:true; placeholderText:qsTr("HTTPS WebDAV file URL"); Accessible.name:placeholderText
                enabled:!Automation.busy; onTextEdited: Automation.cancel() }
            Field { id:token; Layout.fillWidth:true; placeholderText:qsTr("Optional bearer token, cleared on close")
                Accessible.name:placeholderText; echoMode:TextInput.Password; enabled:!Automation.busy }
            RowLayout {
                ComboField { id: action; Layout.fillWidth:true; model: Actions.presets.map(row => row.name); Accessible.name:qsTr("Saved action") }
                DlgButton { label:qsTr("Upload Action"); enabled: !Automation.busy && action.currentIndex>=0 && !!endpoint.text
                    onClicked: Automation.share(endpoint.text,token.text,action.currentIndex) }
                DlgButton { label:qsTr("Download for Review"); enabled: !Automation.busy && !!endpoint.text && Engine.hasImage
                    onClicked: Automation.share(endpoint.text,token.text,-1) }
            }
        }
        C.ScrollView {
            visible:dlg.page!==2; Layout.fillHeight:true; Layout.fillWidth:true; clip:true
            C.TextArea {
                readOnly:true; selectByMouse:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                textFormat:TextEdit.PlainText; Accessible.name:qsTr("Commands for review")
                text: Automation.commands.map((s,i) => (i+1) + ". " + s).join("\n")
                background:Rectangle { color:Theme.controlBg; radius:Theme.rControl }
            }
        }
        RowLayout {
            visible:dlg.page!==2
            Caption { Layout.fillWidth:true; wrapMode:Text.WordWrap; text: Automation.message }
            DlgButton { label:qsTr("Cancel"); visible: Automation.busy || Automation.commands.length>0; onClicked:Automation.cancel() }
            DlgButton { objectName:"applyScript"; label:qsTr("Apply"); primary:true; enabled:!Automation.busy && Automation.commands.length>0
                onClicked:Automation.apply() }
        }
        ColumnLayout {
            visible:dlg.page===2; Layout.fillHeight:true; Layout.fillWidth:true; spacing:10
            RowLayout {
                DlgButton { objectName:"framesFromLayers"; label:qsTr("From Layers"); onClicked:{ dlg.playing=false; if(Timeline.build(false))dlg.selectFrame(0) } }
                DlgButton { label:qsTr("From Layer Comps"); onClicked:{ dlg.playing=false; if(Timeline.build(true))dlg.selectFrame(0) } }
                Item { Layout.fillWidth:true }
                DlgButton { label:qsTr("Undo"); enabled:Timeline.canUndo; onClicked:{dlg.playing=false;Timeline.undo(false);dlg.selectFrame(Math.max(0,dlg.frame))} }
                DlgButton { label:qsTr("Redo"); enabled:Timeline.canRedo; onClicked:{dlg.playing=false;Timeline.undo(true);dlg.selectFrame(Math.max(0,dlg.frame))} }
                DlgButton { label:qsTr("Open…"); onClicked:{dlg.playing=false;openFrames.open()} }
                DlgButton { label:qsTr("Save…"); enabled:!!Timeline.frames.length; onClicked:{dlg.playing=false;saveFrames.open()} }
            }
            RowLayout {
                Layout.fillHeight:true; Layout.fillWidth:true
                ListView {
                    id: frames
                    Layout.preferredWidth:236; Layout.fillHeight:true; clip:true
                    model:Timeline.frames; currentIndex:dlg.frame
                    delegate: C.ItemDelegate {
                        required property int index
                        required property var modelData
                        width:frames.width; height:34
                        text:(index+1)+". "+modelData.name+"   "+modelData.ms+" ms"
                        contentItem:Caption { text:parent.text; color:Theme.textPrimary }
                        background:Rectangle { color:parent.index===dlg.frame ? Theme.controlBg : "transparent"; radius:Theme.rControl }
                        onClicked:{dlg.playing=false;dlg.selectFrame(index)}
                    }
                }
                Rectangle {
                    Layout.fillHeight:true; Layout.fillWidth:true; radius:Theme.rControl; color:Theme.controlBg
                    Image { id:picture; objectName:"framePreview"; anchors.fill:parent; anchors.margins:4; fillMode:Image.PreserveAspectFit; cache:false }
                    Caption { anchors.centerIn:parent; visible:Timeline.frames.length===0; text:qsTr("Build frames from layers or layer comps.") }
                }
            }
            RowLayout {
                enabled:dlg.frame>=0 && dlg.frame<Timeline.frames.length
                DlgButton { objectName:"playTimeline"; label:dlg.playing ? qsTr("Pause") : qsTr("Play")
                    onClicked:{ dlg.playing=!dlg.playing; if(dlg.playing)tick.restart(); else tick.stop() } }
                DlgButton { label:qsTr("Earlier"); enabled:dlg.frame>0; onClicked:dlg.edit("move",dlg.frame-1,dlg.frame-1) }
                DlgButton { label:qsTr("Later"); enabled:dlg.frame+1<Timeline.frames.length; onClicked:dlg.edit("move",dlg.frame+1,dlg.frame+1) }
                DlgButton { label:qsTr("Duplicate"); onClicked:dlg.edit("duplicate",0,dlg.frame+1) }
                DlgButton { label:qsTr("Remove"); onClicked:dlg.edit("remove",0,dlg.frame) }
                Item { Layout.fillWidth:true }
                Caption { text:qsTr("Duration (ms)") }
                Field { id:duration; Layout.preferredWidth:74; Accessible.name:qsTr("Frame duration in milliseconds")
                    validator:IntValidator{bottom:10;top:60000}
                    enabled:!dlg.playing
                    onEditingFinished: if (acceptableInput && activeFocus) dlg.edit("duration",Number(text),dlg.frame) }
                DlgButton { label:qsTr("Set"); enabled:duration.acceptableInput; onClicked:dlg.edit("duration",Number(duration.text),dlg.frame) }
            }
            RowLayout {
                Caption { Layout.fillWidth:true; wrapMode:Text.WordWrap; text:Timeline.message || qsTr("Save an .omaframes file beside your document before switching documents.") }
                DlgButton { primary:true; label:qsTr("Export WebP…"); enabled:!!Timeline.frames.length; onClicked:{dlg.playing=false;saveWebp.open()} }
            }
        }
    }
    FileDialog { id:openScript; nameFilters:["OmaImage JavaScript (*.omajs *.js)"]
        onAccepted:{const code=Automation.readScript(selectedFile);if(code)source.text=code} }
    FileDialog { id:openFrames; nameFilters:["OmaImage timeline (*.omaframes)"]; onAccepted:if (Timeline.load(selectedFile)) dlg.selectFrame(0) }
    FileDialog { id:saveFrames; fileMode:FileDialog.SaveFile; defaultSuffix:"omaframes"; nameFilters:["OmaImage timeline (*.omaframes)"]
        onAccepted:Timeline.save(selectedFile) }
    FileDialog { id:saveWebp; fileMode:FileDialog.SaveFile; defaultSuffix:"webp"; nameFilters:["WebP (*.webp)"]; onAccepted:Timeline.exportWebp(selectedFile) }
}
