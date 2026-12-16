import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtCore
import "ui"

Popup {
    id: dlg
    objectName: "newImageDialog"
    modal: true; dim: false; focus: true
    closePolicy: Popup.NoAutoClose
    padding: 18; width: 460
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property string error: ""
    readonly property int imageWidth: Number(widthInput.text)
    readonly property int imageHeight: Number(heightInput.text)
    readonly property real resolution: Number(resolutionInput.text)
    readonly property bool valid: widthInput.acceptableInput && heightInput.acceptableInput
        && resolutionInput.acceptableInput && imageWidth*imageHeight <= 268435456
    readonly property var presets: [
        {name:qsTr("Custom")},
        {name:"1920 × 1080 — Full HD",w:1920,h:1080,ppi:72},
        {name:"3840 × 2160 — 4K UHD",w:3840,h:2160,ppi:72},
        {name:"1080 × 1080 — "+qsTr("Square"),w:1080,h:1080,ppi:72},
        {name:"A4 — 300 ppi",w:2480,h:3508,ppi:300},
        {name:"US Letter — 300 ppi",w:2550,h:3300,ppi:300},
        {name:"4 × 6 in — 300 ppi",w:1200,h:1800,ppi:300}
    ]
    Settings {
        id: settings
        category: "new-image"
    }
    function show() {
        if (Documents.active) return
        widthInput.text = String(settings.value("width", 1920))
        heightInput.text = String(settings.value("height", 1080))
        resolutionInput.text = String(settings.value("resolution", 72))
        background.currentIndex = settings.value("background", 0)
        preset.currentIndex=0;error="";open();widthInput.forceActiveFocus();widthInput.selectAll()
    }
    function applyPreset(index) {
        const p=presets[index]
        if (!p || !p.w) return
        widthInput.text=String(p.w);heightInput.text=String(p.h);resolutionInput.text=String(p.ppi)
        preset.currentIndex=index;error=""
    }
    function announce(message) {
        // Qt 6.7 exposes the updated summary but has no live announcement API.
        if (typeof summary.Accessible.announce === "function")
            summary.Accessible.announce(message)
    }
    function create() {
        if (!valid) {
            dlg.announce(summary.text)
            return
        }
        if (Engine.busy || Documents.active) return
        if (!Documents.newImage(imageWidth,imageHeight,resolution,background.currentIndex)) {
            error=Documents.error
            dlg.announce(error)
            return
        }
        settings.setValue("width", imageWidth)
        settings.setValue("height", imageHeight)
        settings.setValue("resolution", resolution)
        settings.setValue("background", background.currentIndex)
        close()
    }
    background: Rectangle {color:Theme.panelBg;radius:Theme.rPanel;border.color:Theme.borderStrong}
    contentItem: ColumnLayout {
        Component.onCompleted: parent.Accessible.name = qsTr("New Image")
        spacing: 12
        Keys.onEscapePressed: dlg.close()
        Keys.onReturnPressed: dlg.create()
        Keys.onEnterPressed: dlg.create()
        Text {text:qsTr("New Image");color:Theme.textPrimary;font.pixelSize:Theme.fsBase;font.bold:true}
        GridLayout {
            columns: 3;columnSpacing:10;rowSpacing:10;Layout.fillWidth:true
            Text {text:qsTr("Preset");color:Theme.textMuted}
            DarkCombo {
                id:preset; objectName:"newImagePreset"
                Accessible.name:qsTr("Preset")
                Accessible.description:displayText
                Layout.columnSpan:2; Layout.fillWidth:true
                model:dlg.presets.map(p=>p.name)
                onActivated:i=>dlg.applyPreset(i)
            }
            Text {text:qsTr("Width");color:Theme.textMuted}
            EntryField {
                id:widthInput;objectName:"newImageWidth";Layout.fillWidth:true;selectByMouse:true;color:Theme.textPrimary
                validator:IntValidator {bottom:1;top:100000;locale:"C"}
                Accessible.name:qsTr("Image width in pixels")
                onTextEdited: {preset.currentIndex=0;dlg.error=""}
                background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:widthInput.activeFocus ? Theme.accent : Theme.border}
            }
            Text {text:qsTr("pixels");color:Theme.textMuted}
            Text {text:qsTr("Height");color:Theme.textMuted}
            EntryField {
                id:heightInput;objectName:"newImageHeight";Layout.fillWidth:true;selectByMouse:true;color:Theme.textPrimary
                validator:IntValidator {bottom:1;top:100000;locale:"C"}
                Accessible.name:qsTr("Image height in pixels")
                onTextEdited: {preset.currentIndex=0;dlg.error=""}
                background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:heightInput.activeFocus ? Theme.accent : Theme.border}
            }
            DlgButton {
                objectName:"newImageSwap"; label:qsTr("Swap")
                onClicked: {
                    const w=widthInput.text
                    widthInput.text=heightInput.text
                    heightInput.text=w
                    preset.currentIndex=0
                    dlg.error = ""
                    dlg.announce(dlg.valid
                        ? qsTr("Width %1 pixels, height %2 pixels").arg(dlg.imageWidth).arg(dlg.imageHeight)
                        : summary.text)
                }
            }
            Text {text:qsTr("Resolution");color:Theme.textMuted}
            EntryField {
                id:resolutionInput;objectName:"newImageResolution";Layout.fillWidth:true;selectByMouse:true;color:Theme.textPrimary
                validator:DoubleValidator {bottom:1;top:9600;decimals:2;notation:DoubleValidator.StandardNotation;locale:"C"}
                Accessible.name:qsTr("Resolution in pixels per inch")
                onTextEdited: {preset.currentIndex=0;dlg.error=""}
                background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:resolutionInput.activeFocus ? Theme.accent : Theme.border}
            }
            Text {text:"ppi";color:Theme.textMuted}
            Text {text:qsTr("Background");color:Theme.textMuted}
            DarkCombo {
                id:background; objectName:"newImageBackground"
                Accessible.name:qsTr("Background")
                Accessible.description:displayText
                Layout.columnSpan:2; Layout.fillWidth:true
                model:[qsTr("Transparent"),qsTr("White"),qsTr("Foreground colour"),qsTr("Background colour")]
            }
        }
        Text {
            id:summary
            Accessible.role:Accessible.StaticText
            Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel
            text:dlg.valid ? qsTr("%1 × %2 cm at %3 ppi · %4 MiB for one layer")
                .arg((dlg.imageWidth/dlg.resolution*2.54).toFixed(1)).arg((dlg.imageHeight/dlg.resolution*2.54).toFixed(1))
                .arg(dlg.resolution).arg((dlg.imageWidth*dlg.imageHeight*16/1048576).toFixed(1))
                : qsTr("Enter valid dimensions and resolution. Maximum area: 268,435,456 pixels.")
        }
        Text {Layout.fillWidth:true;visible:dlg.error.length>0;text:dlg.error;wrapMode:Text.WordWrap;color:Theme.textPrimary}
        RowLayout {
            Layout.alignment:Qt.AlignRight;spacing:8
            DlgButton {objectName:"newImageCancel";label:qsTr("Cancel");onClicked:dlg.close()}
            DlgButton {objectName:"newImageCreate";label:qsTr("Create");primary:true;enabled:dlg.valid && !Engine.busy && !Documents.active;onClicked:dlg.create()}
        }
    }
}
