import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

Item {
    id: panel
    objectName: "layerCompsPanel"
    required property var engine
    required property var layers
    property var compState: ({comps:[], lastApplied:-1, hasLastState:false, documentId:-1})
    property real selectedCompId: 0
    property string error: ""
    readonly property var entries: compState.comps || []
    readonly property var selectedComp: entries.find(c => c.id === selectedCompId) || null
    readonly property bool canEdit: engine.hasImage && !engine.busy && !engine.filterActive

    function refresh() {
        if (!visible) return
        const next=layers.layerComps()
        if (next.documentId !== compState.documentId) {
            selectedCompId=0
            error=""
            editor.close()
        }
        compState=next
        if (!entries.some(c => c.id === selectedCompId))
            selectedCompId=entries.some(c => c.id === compState.lastApplied) ? compState.lastApplied : entries.length ? entries[0].id : 0
        if (compState.error && engine.hasImage) error=compState.error
    }
    function applySelected() {
        if (!canEdit || !selectedComp) return false
        const message=layers.applyLayerComp(selectedCompId)
        error=message
        refresh()
        return message === ""
    }
    function restoreLastState() {
        if (!canEdit || !compState.hasLastState) return false
        const message=layers.restoreLayerCompState()
        error=message
        refresh()
        return message === ""
    }
    function selectStep(delta) {
        if (!entries.length) return
        const index=Math.max(0,Math.min(entries.length-1,entries.findIndex(c=>c.id===selectedCompId)+delta))
        selectedCompId=entries[index].id
        list.positionViewAtIndex(index,ListView.Contain)
    }
    function editComp(id,name,comment) {
        if (!canEdit || !entries.some(c => c.id === id)) return false
        error=layers.editLayerComp(id,name,comment)
        refresh()
        return error === ""
    }
    function removeSelected() {
        if (!canEdit || !selectedComp) return false
        error=layers.removeLayerComp(selectedCompId)
        refresh()
        return error === ""
    }
    function editSelected() {
        if (!canEdit || !selectedComp) return
        editor.creating=false
        editor.compId=selectedCompId
        nameField.text=selectedComp.name
        commentField.text=selectedComp.comment
        editor.error=""
        editor.open()
        nameField.forceActiveFocus()
        nameField.selectAll()
    }
    function createComp(name,comment,captured) {
        if (!canEdit) return false
        const result=layers.createLayerComp(name,comment,captured)
        error=result.error
        if (!error) selectedCompId=result.id
        refresh()
        return error === ""
    }
    function newComp() {
        if (!canEdit) return
        editor.creating=true
        nameField.text=qsTr("Layer Comp %1").arg(entries.length+1)
        commentField.text=""
        captureVisibility.checked=true;capturePosition.checked=true;captureAppearance.checked=true
        editor.error=""
        editor.open();nameField.forceActiveFocus();nameField.selectAll()
    }
    function updateSelected() {
        if (!canEdit || !selectedComp) return false
        error=layers.updateLayerComp(selectedCompId)
        refresh()
        return error === ""
    }
    function capturedLabel(comp) {
        if (!comp) return ""
        const names=[]
        if (comp.captured & 1) names.push(qsTr("Visibility"))
        if (comp.captured & 2) names.push(qsTr("Position"))
        if (comp.captured & 4) names.push(qsTr("Appearance"))
        return names.join(" · ")
    }
    Component.onCompleted: refresh()
    onVisibleChanged: if (visible) { error="";refresh() }
    Connections {
        target: panel.engine
        function onDocsChanged() { panel.refresh() }
        function onImageChanged() { panel.refresh() }
    }
    Connections { target:panel.layers;function onLayersChanged() { panel.refresh() } }

    implicitHeight: layout.implicitHeight + 2 * Theme.s2
    ColumnLayout {
        id: layout
        anchors.fill: parent
        anchors.margins: Theme.s2
        spacing: Theme.s2
        ListView {
            id: list
            objectName: "layerCompList"
            Layout.preferredHeight: Theme.hRow * 2 + Theme.s2
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: panel.entries
            boundsBehavior: Flickable.StopAtBounds
            currentIndex: panel.entries.findIndex(c => c.id === panel.selectedCompId)
            C.ScrollBar.vertical: ScrollBar {}
            Keys.onReturnPressed: panel.applySelected()
            Keys.onEnterPressed: panel.applySelected()
            Keys.onUpPressed: panel.selectStep(-1)
            Keys.onDownPressed: panel.selectStep(1)
            delegate: C.ItemDelegate {
                id: row
                objectName: "layerCompRow"
                required property int index
                required property var modelData
                width: list.width
                height: Math.max(Theme.hRow + Theme.fsLabel + Theme.s2,
                                 implicitContentHeight + topPadding + bottomPadding)
                highlighted: modelData.id === panel.selectedCompId
                text: modelData.name
                Accessible.name: modelData.name
                Accessible.description: panel.capturedLabel(modelData)
                onClicked: { panel.selectedCompId=modelData.id;list.forceActiveFocus() }
                onDoubleClicked: panel.applySelected()
                Keys.onReturnPressed: { panel.selectedCompId=modelData.id;panel.applySelected() }
                Keys.onEnterPressed: { panel.selectedCompId=modelData.id;panel.applySelected() }
                background: Rectangle {
                    color: row.highlighted ? Theme.controlBg : row.hovered ? Theme.hovered(Theme.panelBg) : "transparent"
                    radius: Theme.rControl
                    border.width: row.highlighted ? Theme.hairline : 0
                    border.color: Theme.accent
                }
                contentItem: Column {
                    spacing: 2
                    Text {
                        width: parent.width
                        text: row.modelData.name
                        textFormat: Text.PlainText
                        color: Theme.textPrimary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsControl
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: row.modelData.id === panel.compState.lastApplied ? qsTr("Last applied") : panel.capturedLabel(row.modelData)
                        color: row.modelData.id === panel.compState.lastApplied ? Theme.accent : Theme.textMuted
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsLabel
                        elide: Text.ElideRight
                    }
                }
            }
            EmptyState {
                anchors.centerIn: parent
                visible: !panel.entries.length
                description: panel.engine.hasImage ? qsTr("Create a comp to save this layer arrangement") : qsTr("Open a document to use layer comps")
            }
        }
        Text {
            Layout.fillWidth: true
            visible: text !== ""
            text: panel.selectedComp ? panel.selectedComp.comment : ""
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            maximumLineCount: 3
            elide: Text.ElideRight
            color: Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsLabel
        }
        Flow {
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            spacing: Theme.s1
            ToolButton { objectName:"layerCompNew";text:qsTr("New…");enabled:panel.canEdit;onClicked:panel.newComp() }
            ToolButton { objectName:"layerCompUpdate";text:qsTr("Update");enabled:panel.canEdit && panel.selectedComp !== null;onClicked:panel.updateSelected() }
            ToolButton { objectName:"layerCompApply";text:qsTr("Apply");enabled:panel.canEdit && panel.selectedComp !== null;onClicked:panel.applySelected() }
            ToolButton { objectName:"layerCompRestoreLast";text:qsTr("Last Document State");enabled:panel.canEdit && !!panel.compState.hasLastState;onClicked:panel.restoreLastState() }
            ToolButton { objectName:"layerCompEdit";text:qsTr("Edit…");enabled:panel.canEdit && panel.selectedComp !== null;onClicked:panel.editSelected() }
            ToolButton { objectName:"layerCompDelete";text:qsTr("Delete");enabled:panel.canEdit && panel.selectedComp !== null;onClicked:panel.removeSelected() }
        }
        Text {
            Layout.fillWidth: true
            visible: text !== ""
            text: panel.error
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            color: Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsLabel
        }
    }
    C.Popup {
        id: editor
        objectName: "layerCompEditor"
        property real compId: 0
        property bool creating: false
        property string error: ""
        readonly property int captured: (captureVisibility.checked ? 1:0) | (capturePosition.checked ? 2:0) | (captureAppearance.checked ? 4:0)
        parent: C.Overlay.overlay
        modal: true;dim: false;focus: true
        closePolicy: C.Popup.CloseOnEscape
        width: Math.min(420,parent ? parent.width-24 : 420)
        padding: Theme.s3
        x: parent ? Math.round((parent.width-width)/2) : 0
        y: parent ? Math.round((parent.height-height)/3) : 0
        background: Rectangle { color:Theme.panelBg;border.color:Theme.borderStrong;radius:Theme.rControl }
        function save() {
            if (!nameField.text.trim().length || (creating && !captured)) return
            const saved=creating ? panel.createComp(nameField.text,commentField.text,captured) : panel.editComp(compId,nameField.text,commentField.text)
            if (saved) close()
            else error=panel.error
        }
        contentItem: ColumnLayout {
            spacing: Theme.s2
            Text { text:editor.creating ? qsTr("New Layer Comp") : qsTr("Edit Layer Comp");color:Theme.textPrimary;font.family:Theme.fontFamily;font.pixelSize:Theme.fsHeading }
            Text { text:qsTr("Name");color:Theme.textSecondary;font.family:Theme.fontFamily;font.pixelSize:Theme.fsLabel }
            EntryField {
                id: nameField
                objectName: "layerCompName"
                Layout.fillWidth:true
                selectByMouse:true;maximumLength:16384
                Accessible.name:qsTr("Comp name")
                color:Theme.textPrimary;selectionColor:Theme.accent;selectedTextColor:Theme.accentText
                font.family:Theme.fontFamily;font.pixelSize:Theme.fsControl
                background:Rectangle { color:Theme.controlBg;border.color:nameField.activeFocus ? Theme.accent:Theme.border;radius:Theme.rControl }
                onAccepted:editor.save()
            }
            Text { text:qsTr("Comment");color:Theme.textSecondary;font.family:Theme.fontFamily;font.pixelSize:Theme.fsLabel }
            C.ScrollView {
                Layout.fillWidth:true
                Layout.preferredHeight:100
                clip:true
                C.TextArea {
                    id:commentField
                    objectName:"layerCompComment"
                    selectByMouse:true;wrapMode:TextEdit.Wrap
                    textFormat:TextEdit.PlainText
                    Accessible.name:qsTr("Comp comment")
                    color:Theme.textPrimary;selectionColor:Theme.accent;selectedTextColor:Theme.accentText
                    font.family:Theme.fontFamily;font.pixelSize:Theme.fsControl
                    background:Rectangle { color:Theme.controlBg;border.color:commentField.activeFocus ? Theme.accent:Theme.border;radius:Theme.rControl }
                }
            }
            ColumnLayout {
                visible:editor.creating
                C.CheckBox { id:captureVisibility;objectName:"layerCompCaptureVisibility";text:qsTr("Visibility");checked:true;palette.windowText:Theme.textPrimary }
                C.CheckBox { id:capturePosition;objectName:"layerCompCapturePosition";text:qsTr("Position");checked:true;palette.windowText:Theme.textPrimary }
                C.CheckBox { id:captureAppearance;objectName:"layerCompCaptureAppearance";text:qsTr("Appearance");checked:true;palette.windowText:Theme.textPrimary }
            }
            Text {
                Layout.fillWidth:true;visible:text!=="";text:editor.error;textFormat:Text.PlainText;wrapMode:Text.WordWrap
                color:Theme.danger;font.family:Theme.fontFamily;font.pixelSize:Theme.fsLabel
            }
            RowLayout {
                Item { Layout.fillWidth:true }
                ToolButton { text:qsTr("Cancel");onClicked:editor.close() }
                ToolButton { objectName:"layerCompEditSave";text:editor.creating ? qsTr("Create") : qsTr("Save");enabled:panel.canEdit && nameField.text.trim().length>0 && (!editor.creating || editor.captured!==0);onClicked:editor.save() }
            }
        }
    }
}
