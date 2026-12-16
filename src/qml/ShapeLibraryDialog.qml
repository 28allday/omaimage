import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "shapeLibraryDialog"
    modal: true;dim: false;focus: true;closePolicy: Popup.NoAutoClose
    padding: 16;width: 740
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property bool saving: false
    property bool pendingDelete: false
    property var sourceDrafts: []
    property var sourceErrors: []
    property bool recoveredCopy: false
    property var recoveredGeometry: ({})
    property var entryGeometry: ({})
    property int geometryRevision: 0
    property int draftEpoch: 0
    onSourceDraftsChanged: ++geometryRevision
    onEntryGeometryChanged: ++geometryRevision
    onRecoveredGeometryChanged: ++geometryRevision
    property string recoveredEntryId: ""
    property string restoredGroupFilter: ""
    readonly property string sourceError: saving && sourceErrors.length === 2 ? sourceErrors[source.currentIndex] : ""
    readonly property string selectedEntryId: recoveredCopy ? recoveredEntryId : ShapeLib.currentId
    onClosed: { clearRecovered(); entryGeometry = {}; sourceDrafts = []; sourceErrors = []; restoredGroupFilter = "" }
    readonly property bool hasDraft: {
        if (!visible) return false
        if (saving || recoveredCopy) return true
        const entry = ShapeLib.entries.find(e => e.id === ShapeLib.currentId)
        return entry !== undefined && (shapeName.text !== entry.name || shapeGroup.text !== (entry.group || ""))
    }
    readonly property var groups: [qsTr("All groups")].concat(Array.from(new Set(ShapeLib.entries.map(e => e.group).concat([restoredGroupFilter]).filter(g => g.length>0))).sort())
    readonly property var rows: ShapeLib.entries.filter(e => (groupFilter.currentIndex<=0 || e.group===groupFilter.currentText) && (e.name+" "+e.group).toLowerCase().indexOf(search.text.toLowerCase())>=0)
    function fields() {
        const e=ShapeLib.entries.find(e => e.id===ShapeLib.currentId)
        shapeName.text=e ? e.name : "";shapeGroup.text=e ? e.group : "";pendingDelete=false
        entryGeometry=ShapeLib.entryDraft(ShapeLib.currentId)
        ++draftEpoch
    }
    function clearRecovered() {recoveredCopy=false;recoveredGeometry={};recoveredEntryId=""}
    function show() {clearRecovered();saving=false;sourceDrafts=[];sourceErrors=[];restoredGroupFilter="";search.text="";groupFilter.currentIndex=0;fields();open()}
    function select(id) {ShapeLib.select(id);clearRecovered();saving=false;sourceDrafts=[];sourceErrors=[];fields()}
    function beginSave() {
        clearRecovered()
        const capture=ShapeLib.captureSources()
        sourceDrafts=capture.sources;sourceErrors=capture.errors
        saving=true;pendingDelete=false
        let name=qsTr("Custom Shape"),n=2
        while(ShapeLib.entries.some(e => e.name===name))name=qsTr("Custom Shape %1").arg(n++)
        shapeName.text=name;shapeGroup.text="";shapeName.forceActiveFocus();shapeName.selectAll()
        ++draftEpoch
    }
    function saved(ok) {if(ok) {clearRecovered();saving=false;sourceDrafts=[];sourceErrors=[];restoredGroupFilter="";search.text="";groupFilter.currentIndex=0;fields()}}
    function useShape() {if(!recoveredCopy && ShapeLib.currentId.length>0) {Engine.shapeKind=6;Engine.tool=Tools.toolShape;close()}}
    // The idle journal reads small controls each tick; geometry crosses the
    // QML/native boundary only when its revision changes.
    function recoveryControls() {
        return {version:1, capture:saving, name:shapeName.text, group:shapeGroup.text,
            source:source.currentIndex, errors:sourceErrors, selected:selectedEntryId,
            search:search.text, groupFilter:groupFilter.currentIndex>0 ? groupFilter.currentText : "",
            focused:activeFocus, input:DraftState.captureInput(contentItem)}
    }
    function recoveryGeometry() {
        return JSON.parse(JSON.stringify({version:1, sources:sourceDrafts,
            geometry:saving ? {} : recoveredCopy ? recoveredGeometry : entryGeometry}))
    }
    function recoveryState() { return Object.assign(recoveryControls(), recoveryGeometry()) }
    function validRecoveryControls(state) {
        if (!state || state.version !== 1 || typeof state.capture !== "boolean" || !DraftState.valid(state)
            || !DraftState.hasInput(contentItem,state.input) || !DraftState.integer(state.source,0,1)
            || !Array.isArray(state.errors) || state.errors.length !== (state.capture ? 2 : 0)) return false
        for (const error of state.errors) if (typeof error !== "string" || error.length > 2048) return false
        for (const key of ["group","search","groupFilter","selected"])
            if (typeof state[key] !== "string" || state[key].length > 16384) return false
        if (state.input !== null) {
            const text = {shapeLibraryName:state.name, shapeLibraryGroup:state.group, shapeLibrarySearch:state.search}
            if (!state.focused || state.input.text !== text[state.input.key]) return false
        }
        return true
    }
    function validRecoveryState(state) {
        if (!validRecoveryControls(state) || !Array.isArray(state.sources)) return false
        if (state.capture) {
            if (state.sources.length !== 2 || state.errors.length !== 2 || !state.geometry
                || typeof state.geometry !== "object" || Array.isArray(state.geometry) || Object.keys(state.geometry).length) return false
            for (let i=0;i<2;++i) {
                if (!state.sources[i] || typeof state.sources[i] !== "object" || Array.isArray(state.sources[i]) || typeof state.errors[i] !== "string"
                    || state.errors[i].length > 2048) return false
                if (Object.keys(state.sources[i]).length === 0) {if (!state.errors[i].length) return false}
                else if (state.errors[i].length || !ShapeLib.validDraft(state.sources[i])) return false
            }
        } else if (state.sources.length || state.errors.length || !ShapeLib.validDraft(state.geometry)) return false
        return true
    }
    function restoreRecoveryState(state) {
        try { state=JSON.parse(JSON.stringify(state)) } catch (error) { return false }
        if (visible || !validRecoveryState(state)) return false
        recoveredCopy=true;recoveredGeometry=state.geometry;recoveredEntryId=state.selected
        saving=state.capture;sourceDrafts=state.sources;sourceErrors=state.errors;source.currentIndex=state.source
        shapeName.text=state.name;shapeGroup.text=state.group;search.text=state.search
        restoredGroupFilter=state.groupFilter;groupFilter.currentIndex=state.groupFilter ? groups.indexOf(state.groupFilter) : 0
        pendingDelete=false;++draftEpoch;open()
        if (state.focused && state.input === null) {DraftState.finishInput(contentItem);forceActiveFocus()}
        return DraftState.restoreInput(contentItem,state.input)
    }
    background: Rectangle { color: Theme.panelBg;radius: Theme.rPanel;border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 10
        Keys.onEscapePressed: dlg.close()
        Text { text: qsTr("Shape Library");color: Theme.textPrimary;font.pixelSize: Theme.fsBase;font.bold: true }
        Text { Layout.fillWidth: true;text: qsTr("Save paths or editable shape layers for reuse. Choose a shape, then drag a box on the canvas to place it with the current fill and stroke.");wrapMode: Text.WordWrap;color: Theme.textMuted;font.pixelSize: Theme.fsLabel }
        RowLayout {
            EntryField {
                id: search;objectName: "shapeLibrarySearch";Layout.fillWidth: true;placeholderText: qsTr("Search names and groups…")
                color: Theme.textPrimary;placeholderTextColor: Theme.textMuted;selectByMouse: true
                background: Rectangle {color: Theme.controlBg;radius: Theme.rControl;border.color: Theme.border}
            }
            DarkCombo {id: groupFilter;objectName: "shapeLibraryGroupFilter";Layout.preferredWidth: 175;model: dlg.groups}
            DlgButton {objectName: "shapeLibraryNew";label: qsTr("Save from Document…");enabled: Engine.hasImage && !Engine.filterActive && !Engine.penActive;onClicked: dlg.beginSave()}
        }
        RowLayout {
            Layout.fillWidth: true;Layout.preferredHeight: 238;spacing: 12
            Rectangle {
                Layout.preferredWidth: 320;Layout.fillHeight: true;color: Theme.controlBg;border.color: Theme.border
                ListView {
                    id: list;objectName: "shapeLibraryList";anchors.fill: parent;anchors.margins: 4;clip: true
                    model: dlg.rows;spacing: 3;ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        required property var modelData
                        width: ListView.view.width;height: 58
                        color: modelData.id===dlg.selectedEntryId && !dlg.saving ? Theme.selectionFill : "transparent"
                        border.color: modelData.id===dlg.selectedEntryId && !dlg.saving ? Theme.accent : "transparent"
                        RowLayout {
                            anchors.fill: parent;anchors.margins: 5
                            Image {Layout.preferredWidth: 60;Layout.fillHeight: true;fillMode: Image.PreserveAspectFit;source: "image://shapes/"+modelData.id+"?"+ShapeLib.revision}
                            ColumnLayout {
                                Layout.fillWidth: true;spacing: 3
                                Text {Layout.fillWidth: true;text: modelData.name;elide: Text.ElideRight;color: Theme.textPrimary;font.pixelSize: Theme.fsControl}
                                Text {Layout.fillWidth: true;text: modelData.group || qsTr("Ungrouped");elide: Text.ElideRight;color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
                            }
                        }
                        MouseArea {anchors.fill: parent;onClicked: dlg.select(modelData.id);onDoubleClicked: {dlg.select(modelData.id);dlg.useShape()}}
                    }
                    Text {anchors.centerIn: parent;visible: list.count===0;text: ShapeLib.entries.length===0 ? qsTr("Your saved shapes will appear here.") : qsTr("No matching shapes.");color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
                }
            }
            Rectangle {
                Layout.fillWidth: true;Layout.fillHeight: true;color: Theme.controlBg;border.color: Theme.border
                Image {
                    anchors.fill: parent;anchors.margins: 22;fillMode: Image.PreserveAspectFit;visible: !dlg.saving && !dlg.recoveredCopy
                    source: ShapeLib.currentId.length>0 ? "image://shapes/"+ShapeLib.currentId+"?"+ShapeLib.revision : ""
                }
                Text {
                    anchors.centerIn: parent;width: parent.width-32;horizontalAlignment: Text.AlignHCenter;wrapMode: Text.WordWrap
                    visible: dlg.saving || dlg.recoveredCopy
                    text: dlg.recoveredCopy ? qsTr("Recovered shape draft. Save a copy to add it to your library.") : qsTr("Save the selected path or shape layer. Curves and separate contours remain editable.")
                    color: Theme.textMuted;font.pixelSize: Theme.fsLabel
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text {text: qsTr("Name");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
            EntryField {
                id: shapeName;objectName: "shapeLibraryName";Layout.fillWidth: true;color: Theme.textPrimary;selectByMouse: true
                background: Rectangle {color: Theme.controlBg;radius: Theme.rControl;border.color: shapeName.activeFocus ? Theme.accent : Theme.border}
            }
            Text {text: qsTr("Group");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
            EntryField {
                id: shapeGroup;objectName: "shapeLibraryGroup";Layout.preferredWidth: 180;color: Theme.textPrimary;selectByMouse: true;placeholderText: qsTr("Optional")
                background: Rectangle {color: Theme.controlBg;radius: Theme.rControl;border.color: shapeGroup.activeFocus ? Theme.accent : Theme.border}
            }
        }
        RowLayout {
            Layout.fillWidth: true;visible: dlg.saving
            Text {text: qsTr("Source");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel}
            DarkCombo {id: source;objectName: "shapeLibrarySource";Layout.preferredWidth: 210;model: [qsTr("Selected shape layer"),qsTr("Selected path")]}
            Item {Layout.fillWidth: true}
            DlgButton {label: qsTr("Back");onClicked: {dlg.clearRecovered();dlg.saving=false;dlg.sourceDrafts=[];dlg.sourceErrors=[];dlg.fields()}}
            DlgButton {
                objectName: "shapeLibrarySave";label: qsTr("Save Shape");primary: true
                enabled: dlg.sourceDrafts.length === 2 && dlg.sourceError.length === 0
                onClicked: dlg.saved(ShapeLib.saveDraft(dlg.sourceDrafts[source.currentIndex],shapeName.text,shapeGroup.text))
            }
        }
        RowLayout {
            Layout.fillWidth: true;visible: !dlg.saving
            DlgButton {
                objectName: "shapeLibraryRename";label: dlg.recoveredCopy ? qsTr("Save Copy") : qsTr("Save Name / Group")
                enabled: dlg.recoveredCopy || ShapeLib.currentId.length>0
                onClicked: dlg.saved(dlg.recoveredCopy ? ShapeLib.saveDraft(dlg.recoveredGeometry,shapeName.text,shapeGroup.text) : ShapeLib.rename(ShapeLib.currentId,shapeName.text,shapeGroup.text))
            }
            DlgButton {
                objectName: "shapeLibraryCopy";label: qsTr("Duplicate");enabled: !dlg.recoveredCopy && ShapeLib.currentId.length>0
                onClicked: {
                    let name=shapeName.text
                    if(ShapeLib.entries.some(e => e.name===name)) {const stem=name+qsTr(" copy");name=stem;let n=2;while(ShapeLib.entries.some(e => e.name===name))name=stem+" "+n++}
                    dlg.saved(ShapeLib.duplicate(ShapeLib.currentId,name,shapeGroup.text))
                }
            }
            Item {Layout.fillWidth: true}
            DlgButton {
                objectName: "shapeLibraryDelete";label: dlg.pendingDelete ? qsTr("Confirm Delete") : qsTr("Delete");enabled: !dlg.recoveredCopy && ShapeLib.currentId.length>0
                onClicked: {if(dlg.pendingDelete)dlg.saved(ShapeLib.remove(ShapeLib.currentId));else dlg.pendingDelete=true}
            }
        }
        Text {objectName: "shapeLibraryError";Layout.fillWidth: true;visible: text.length>0;text: dlg.sourceError || ShapeLib.error;wrapMode: Text.WordWrap;color: Theme.danger;font.pixelSize: Theme.fsLabel}
        RowLayout {
            Layout.fillWidth: true;Item {Layout.fillWidth: true}
            DlgButton {objectName: "shapeLibraryClose";label: qsTr("Close");onClicked: dlg.close()}
            DlgButton {objectName: "shapeLibraryUse";label: qsTr("Use Shape");primary: true;enabled: !dlg.saving && !dlg.recoveredCopy && ShapeLib.currentId.length>0;onClicked: dlg.useShape()}
        }
    }
}
