import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "bitmapBrushDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: Theme.s4
    width: 680
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    readonly property var draft: BrushLib.bitmapBrushDraft
    property bool constrain: true
    function recoveryState() { return Object.assign(DraftState.capture(dlg, brushName), {constrain: constrain}) }
    function validRecoveryState(state) { return DraftState.valid(state) && typeof state.constrain === "boolean" }
    function restoreRecoveryState(state) { brushName.text = state.name; constrain = state.constrain }
    function edit(key,value) {
        const d=Object.assign({},draft);d[key]=value
        if(key.indexOf("crop") === 0) {
            d.cropWidth=Math.min(d.cropWidth,d.baseWidth-d.cropX)
            d.cropHeight=Math.min(d.cropHeight,d.baseHeight-d.cropY)
            d.width=d.turns%2 ? d.cropHeight : d.cropWidth
            d.height=d.turns%2 ? d.cropWidth : d.cropHeight
        }
        const ratio=d.turns%2 ? d.cropHeight/d.cropWidth : d.cropWidth/d.cropHeight
        if(key === "width" && constrain)d.height=Math.max(1,Math.round(d.width/ratio))
        if(key === "height" && constrain)d.width=Math.max(1,Math.round(d.height*ratio))
        if(key === "turns" && d.turns%2 !== draft.turns%2) { const w=d.width;d.width=d.height;d.height=w }
        BrushLib.transformBitmapBrush(d.width,d.height,d.turns,d.flipX,d.flipY,d.cropX,d.cropY,d.cropWidth,d.cropHeight,d.smooth)
    }
    function save() {
        // Moving focus commits a pending spacing entry before saving.
        DraftState.finishInput(dlg.contentItem); dlg.forceActiveFocus()
        const frame=dlg.draft.pipeFrame
        if (BrushLib.saveBitmapBrush(brushName.text)) {
            if(!frame)Engine.notify(0, qsTr("Brush saved: %1"), BrushLib.currentName)
            close()
        }
    }
    onClosed: BrushLib.cancelBitmapBrush()
    Connections {
        target: BrushLib
        function onBitmapBrushEditorOpened(name) {
            brushName.text=name
            dlg.constrain=true
            dlg.open()
            if(dlg.draft.pipeFrame)dlg.forceActiveFocus()
            else {brushName.forceActiveFocus();brushName.selectAll()}
        }
    }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: Theme.s3
        Keys.onEscapePressed: dlg.close()
        Text {
            text: dlg.draft.pipeFrame ? (dlg.draft.editing ? qsTr("Edit Brush Frame") : qsTr("Frame from Image")) : dlg.draft.editing ? qsTr("Edit Bitmap Brush") : qsTr("Brush from Image")
            color: Theme.textPrimary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: dlg.draft.pipeFrame ? qsTr("Apply keeps this frame in the multi-tip draft. Save the multi-tip brush to update your library.") : dlg.draft.editing ? (BrushLib.draftUpdatesCurrent ? qsTr("Save updates this brush in your library.") : qsTr("Save adds a new copy to your library.")) : qsTr("Turn your artwork into a reusable tip that paints in the foreground colour.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !dlg.draft.pipeFrame
            Text { text: qsTr("Name"); Layout.preferredWidth: 76; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            EntryField {
                id: brushName
                objectName: "bitmapBrushName"
                Layout.fillWidth: true; Layout.preferredHeight: Theme.hControl+4
                color: Theme.textPrimary; selectByMouse: true
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                Accessible.name: qsTr("Brush name")
                background: Rectangle { color: Theme.controlBg; radius: Theme.rControl; border.color: brushName.activeFocus ? Theme.accent : Theme.border }
                Keys.onReturnPressed: dlg.save()
                Keys.onEnterPressed: dlg.save()
                Keys.onEscapePressed: dlg.close()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !dlg.draft.editing
            Text { text: qsTr("Source"); Layout.preferredWidth: 76; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "bitmapBrushSource"
                Layout.preferredWidth: 180
                model: [qsTr("Visible image"),qsTr("Selection")]
                currentIndex: dlg.draft.selection ? 1 : 0
                onActivated: i => {
                    BrushLib.captureBitmapBrush(i === 1)
                    currentIndex=Qt.binding(() => dlg.draft.selection ? 1 : 0)
                }
            }
            Item { Layout.fillWidth: true }
            Text {
                text: dlg.draft.width + " × " + dlg.draft.height + " px"
                color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !dlg.draft.editing
            Text { text: qsTr("Tip from"); Layout.preferredWidth: 76; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "bitmapBrushMode"
                Layout.preferredWidth: 180
                model: [qsTr("Darkness"),qsTr("Transparency")]
                currentIndex: dlg.draft.mode
                onActivated: i => BrushLib.setBitmapBrushDraft(i,dlg.draft.spacing)
            }
            Item { Layout.fillWidth: true }
        }
        RowLayout {
            visible: dlg.draft.editing;Layout.fillWidth: true
            Text { text: qsTr("Crop");Layout.preferredWidth: 44;color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
            Repeater {
                model: [{key:"cropX",label:qsTr("X")},{key:"cropY",label:qsTr("Y")},{key:"cropWidth",label:qsTr("Width")},{key:"cropHeight",label:qsTr("Height")}]
                RowLayout {
                    required property var modelData
                    Text { text: modelData.label;color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
                    ValueField {
                        objectName: "bitmapBrush"+modelData.key
                        Layout.preferredWidth: 82;value: dlg.draft[modelData.key] || 0;decimals: 0;label: qsTr("Crop ")+modelData.label
                        from: modelData.key === "cropX" || modelData.key === "cropY" ? 0 : 1
                        to: modelData.key === "cropX" ? dlg.draft.baseWidth-1 : modelData.key === "cropY" ? dlg.draft.baseHeight-1 : modelData.key === "cropWidth" ? dlg.draft.baseWidth-dlg.draft.cropX : dlg.draft.baseHeight-dlg.draft.cropY
                        onEdited: v => dlg.edit(modelData.key,Math.round(v))
                    }
                }
            }
            Item { Layout.fillWidth: true }
        }
        RowLayout {
            visible: dlg.draft.editing;Layout.fillWidth: true;spacing: 8
            Text { text: qsTr("Width");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
            ValueField { objectName: "bitmapBrushWidth";Layout.preferredWidth: 84;value: dlg.draft.width;from: 1;to: 4096;decimals: 0;suffix: "px";label: qsTr("Brush width");onEdited: v => dlg.edit("width",Math.round(v)) }
            Text { text: qsTr("Height");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
            ValueField { objectName: "bitmapBrushHeight";Layout.preferredWidth: 84;value: dlg.draft.height;from: 1;to: 4096;decimals: 0;suffix: "px";label: qsTr("Brush height");onEdited: v => dlg.edit("height",Math.round(v)) }
            Toggle { objectName: "bitmapBrushConstrain";label: qsTr("Keep ratio");checked: dlg.constrain;onToggled: dlg.constrain=checked }
            Item { Layout.fillWidth: true }
            DarkCombo {
                objectName: "bitmapBrushSampling";Layout.preferredWidth: 120
                model: [qsTr("Bilinear"),qsTr("Nearest")];currentIndex: dlg.draft.smooth ? 0 : 1
                onActivated: i => { dlg.edit("smooth",i === 0);currentIndex=Qt.binding(() => dlg.draft.smooth ? 0 : 1) }
            }
        }
        RowLayout {
            visible: dlg.draft.editing;Layout.fillWidth: true;spacing: 12
            Text { text: qsTr("Rotate");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "bitmapBrushRotation";Layout.preferredWidth: 130
                model: [qsTr("0°"),qsTr("90° clockwise"),qsTr("180°"),qsTr("90° anticlockwise")];currentIndex: dlg.draft.turns
                onActivated: i => { dlg.edit("turns",i);currentIndex=Qt.binding(() => dlg.draft.turns) }
            }
            Toggle { objectName: "bitmapBrushFlipX";label: qsTr("Flip horizontal");checked: dlg.draft.flipX;onToggled: {dlg.edit("flipX",checked);checked=Qt.binding(() => dlg.draft.flipX)} }
            Toggle { objectName: "bitmapBrushFlipY";label: qsTr("Flip vertical");checked: dlg.draft.flipY;onToggled: {dlg.edit("flipY",checked);checked=Qt.binding(() => dlg.draft.flipY)} }
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "bitmapBrushReset";label: qsTr("Reset");onClicked: BrushLib.resetBitmapBrush() }
        }
        Rectangle {
            Layout.fillWidth: true; Layout.preferredHeight: dlg.draft.editing ? 190 : 260
            color: "#E6E9EF"; radius: Theme.rControl; clip: true
            Image {
                objectName: "bitmapBrushPreview"
                anchors.centerIn: parent
                width: Math.min(sourceSize.width,parent.width-8); height: Math.min(sourceSize.height,parent.height-8)
                fillMode: Image.PreserveAspectFit
                cache: false; smooth: true
                source: dlg.visible ? "image://reslib/bitmap-brush-editor?" + BrushLib.draftRevision : ""
            }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: dlg.draft.editing && !dlg.draft.hasInk ? qsTr("This crop contains no marks. Adjust the crop or use Reset.")
                : dlg.draft.editing ? (dlg.draft.color ? qsTr("Colour tip · ") : qsTr("Foreground colour tip · ")) + dlg.draft.width + " × " + dlg.draft.height + qsTr(" px. Crop uses original tip coordinates. Reset restores the original tip and spacing.")
                : !dlg.draft.hasInk ? qsTr("This tip is empty. Try Transparency or capture visible marks.")
                : dlg.draft.mode === 0 ? qsTr("Dark areas paint; white and transparent areas leave no mark. Large tips scale to fit this preview.")
                : qsTr("Opaque areas paint; transparent areas leave no mark. Image colours are ignored. Large tips scale to fit this preview.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        SliderField {
            objectName: "bitmapBrushSpacing"
            visible: !dlg.draft.pipeFrame
            Layout.fillWidth: true; labelWidth: 76
            label: qsTr("Spacing"); from: 1; to: 500; stepSize: 1; decimals: 0; suffix: "%"
            value: dlg.draft.spacing
            onEdited: v => BrushLib.setBitmapBrushDraft(dlg.draft.mode,Math.round(v))
        }
        Text {
            objectName: "bitmapBrushError"
            visible: BrushLib.draftError.length>0
            text: BrushLib.draftError
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            color: Theme.danger; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "bitmapBrushCancel"; label: qsTr("Cancel"); onClicked: dlg.close() }
            DlgButton { objectName: "bitmapBrushSave"; label: dlg.draft.pipeFrame ? qsTr("Apply Frame") : BrushLib.draftUpdatesCurrent ? qsTr("Save Changes") : dlg.draft.editing ? qsTr("Save Copy") : qsTr("Save Brush"); primary: true; enabled: dlg.draft.hasInk; onClicked: dlg.save() }
        }
    }
}
