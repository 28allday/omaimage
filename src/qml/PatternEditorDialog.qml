import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "patternEditorDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: 16
    width: 680
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    readonly property var draft: PatternLib.patternDraft
    property bool constrain: true
    function recoveryState() { return Object.assign(DraftState.capture(dlg, patternName), {constrain: constrain}) }
    function validRecoveryState(state) { return DraftState.valid(state) && typeof state.constrain === "boolean" }
    function restoreRecoveryState(state) { patternName.text = state.name; constrain = state.constrain }
    function cancel() { close() }
    function save() { DraftState.finishInput(dlg.contentItem); dlg.forceActiveFocus(); if (PatternLib.savePattern(patternName.text)) close() }
    onClosed: PatternLib.cancelPattern()
    function edit(key, value) {
        const d=Object.assign({},draft)
        d[key]=value
        const ratio=d.turns%2 ? d.baseHeight/Math.max(1,d.baseWidth) : d.baseWidth/Math.max(1,d.baseHeight)
        if (key === "width" && constrain) d.height=Math.max(1,Math.round(d.width/ratio))
        if (key === "height" && constrain) d.width=Math.max(1,Math.round(d.height*ratio))
        if (key === "turns" && (d.turns%2 !== draft.turns%2)) { const w=d.width;d.width=d.height;d.height=w }
        PatternLib.transformPattern(d.width,d.height,d.turns,d.flipX,d.flipY,d.offsetX,d.offsetY,d.smooth)
    }
    Connections {
        target: PatternLib
        function onPatternEditorOpened(name) {
            if (!dlg.opened) { patternName.text = name; dlg.constrain=true }
            dlg.open()
            patternName.forceActiveFocus()
            patternName.selectAll()
        }
    }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()
        Text { text: PatternLib.draftUpdatesCurrent ? qsTr("Edit Pattern") : qsTr("New Pattern"); color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: PatternLib.draftUpdatesCurrent ? qsTr("Save updates this custom pattern in your library.")
                : dlg.draft.editing ? qsTr("Save adds a copy to your library. The original pattern stays intact.")
                : qsTr("Save the visible image or selection as a reusable pattern.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Name"); Layout.preferredWidth: 70; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            EntryField {
                id: patternName
                objectName: "patternEditorName"
                Layout.fillWidth: true; Layout.preferredHeight: Theme.hControl + 4
                color: Theme.textPrimary; selectByMouse: true
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                background: Rectangle { color: Theme.controlBg; radius: Theme.rControl; border.color: patternName.activeFocus ? Theme.accent : Theme.border }
                Keys.onReturnPressed: dlg.save()
                Keys.onEnterPressed: dlg.save()
                Keys.onEscapePressed: dlg.cancel()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !dlg.draft.editing
            Text { text: qsTr("Source"); Layout.preferredWidth: 70; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "patternEditorSource"
                Layout.preferredWidth: 190
                model: [qsTr("Visible image"), qsTr("Selection")]
                currentIndex: dlg.draft.selection ? 1 : 0
                onActivated: i => {
                    PatternLib.beginPattern(i === 1)
                    currentIndex = Qt.binding(() => dlg.draft.selection ? 1 : 0)
                }
            }
            Item { Layout.fillWidth: true }
            Text { text: dlg.draft.width + " × " + dlg.draft.height + " px"; color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            Text { text: qsTr("Width"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            ValueField {
                objectName: "patternEditorWidth"; Layout.preferredWidth: 84
                value: dlg.draft.width; from: 1; to: 10000; decimals: 0; suffix: "px"
                label: qsTr("Pattern width"); onEdited: v => dlg.edit("width",Math.round(v))
            }
            Text { text: qsTr("Height"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            ValueField {
                objectName: "patternEditorHeight"; Layout.preferredWidth: 84
                value: dlg.draft.height; from: 1; to: 10000; decimals: 0; suffix: "px"
                label: qsTr("Pattern height"); onEdited: v => dlg.edit("height",Math.round(v))
            }
            Toggle { objectName: "patternEditorConstrain"; label: qsTr("Keep ratio"); checked: dlg.constrain; onToggled: dlg.constrain=checked }
            Item { Layout.fillWidth: true }
            DarkCombo {
                objectName: "patternEditorSampling"; Layout.preferredWidth: 125
                model: [qsTr("Bilinear"),qsTr("Nearest")]; currentIndex: dlg.draft.smooth ? 0 : 1
                onActivated: i => { dlg.edit("smooth",i === 0); currentIndex=Qt.binding(() => dlg.draft.smooth ? 0 : 1) }
            }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 12
            Text { text: qsTr("Rotate"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "patternEditorRotation"; Layout.preferredWidth: 136
                model: [qsTr("0°"),qsTr("90° clockwise"),qsTr("180°"),qsTr("90° anticlockwise")]
                currentIndex: dlg.draft.turns
                onActivated: i => { dlg.edit("turns",i);currentIndex=Qt.binding(() => dlg.draft.turns) }
            }
            Toggle {
                objectName: "patternEditorFlipX"; label: qsTr("Flip horizontal"); checked: dlg.draft.flipX
                onToggled: { dlg.edit("flipX",checked);checked=Qt.binding(() => dlg.draft.flipX) }
            }
            Toggle {
                objectName: "patternEditorFlipY"; label: qsTr("Flip vertical"); checked: dlg.draft.flipY
                onToggled: { dlg.edit("flipY",checked);checked=Qt.binding(() => dlg.draft.flipY) }
            }
            Item { Layout.fillWidth: true }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            Text { text: qsTr("Offset X"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            ValueField {
                objectName: "patternEditorOffsetX"; Layout.preferredWidth: 84
                value: dlg.draft.offsetX; from: -10000; to: 10000; decimals: 0; suffix: "px"
                label: qsTr("Pattern horizontal offset");onEdited: v => dlg.edit("offsetX",Math.round(v))
            }
            Text { text: qsTr("Y"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            ValueField {
                objectName: "patternEditorOffsetY"; Layout.preferredWidth: 84
                value: dlg.draft.offsetY; from: -10000; to: 10000; decimals: 0; suffix: "px"
                label: qsTr("Pattern vertical offset");onEdited: v => dlg.edit("offsetY",Math.round(v))
            }
            DlgButton {
                objectName: "patternEditorHalfOffset";label: qsTr("Half Tile")
                onClicked: PatternLib.transformPattern(dlg.draft.width,dlg.draft.height,dlg.draft.turns,dlg.draft.flipX,dlg.draft.flipY,
                    Math.floor(dlg.draft.width/2),Math.floor(dlg.draft.height/2),dlg.draft.smooth)
            }
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "patternEditorReset";label: qsTr("Reset");onClicked: PatternLib.resetPattern() }
        }
        Rectangle {
            id: preview
            objectName: "patternEditorPreview"
            Layout.fillWidth: true; Layout.preferredHeight: 220
            clip: true; color: Theme.controlBg; border.color: Theme.border
            Repeater {
                model: 33 * 11
                Rectangle {
                    required property int index
                    x: (index % 33)*20; y: Math.floor(index/33)*20
                    width: 20; height: 20
                    color: ((index % 33 + Math.floor(index/33)) % 2) ? "#343840" : "#444952"
                }
            }
            Grid {
                anchors.centerIn: parent
                columns: 3; spacing: 0
                readonly property real tileWidth: Math.max(1,Math.min(150,70 * dlg.draft.width / Math.max(1,dlg.draft.height)))
                readonly property real tileHeight: Math.max(1,Math.min(70,150 * dlg.draft.height / Math.max(1,dlg.draft.width)))
                Repeater {
                    model: 9
                    Image {
                        width: parent.tileWidth; height: parent.tileHeight
                        fillMode: Image.Stretch; smooth: false; cache: false
                        source: dlg.visible ? "image://reslib/pattern-editor?" + PatternLib.draftRevision + "-" + Colour.revision : ""
                    }
                }
            }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Preview repeats the tile. Offsets wrap at its edges. Bilinear resizing blends in linear light; Nearest preserves hard pixels. Viewing exposure is never saved into the pattern.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        Text {
            objectName: "patternEditorError"
            visible: PatternLib.draftError.length > 0
            text: PatternLib.draftError
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            color: Theme.danger; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "patternEditorCancel"; label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "patternEditorSave"; label: qsTr("Save Pattern"); primary: true; onClicked: dlg.save() }
        }
    }
}
