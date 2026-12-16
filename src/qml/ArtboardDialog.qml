import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "artboardDialog"
    modal: true; dim: false; focus: true
    closePolicy: Popup.NoAutoClose
    padding: 18; width: 420
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property int editDocument: -1
    property string error: ""
    readonly property bool sameDocument: Engine.hasImage && Editing.selection.document===editDocument
    readonly property bool ready: sameDocument && !Engine.busy && !Engine.filterActive && !Engine.styleActive && !Engine.textEditing && !Documents.active
    readonly property bool custom: backgroundInput.currentIndex===3
    readonly property bool valid: nameInput.text.trim().length>0 && xInput.acceptableInput && yInput.acceptableInput
        && widthInput.acceptableInput && heightInput.acceptableInput && Number(widthInput.text)*Number(heightInput.text)<=268435456
        && (!custom || (redInput.acceptableInput && greenInput.acceptableInput && blueInput.acceptableInput))

    component Caption: Text { color:Theme.textSecondary; font.pixelSize:Theme.fsLabel }
    component NumberInput: EntryField {
        id: input
        property real minimum: 0
        property real maximum: 32768
        property int decimals: 0
        Layout.fillWidth: true; selectByMouse: true; color:Theme.textPrimary
        validator: DoubleValidator { bottom:input.minimum; top:input.maximum; decimals:input.decimals; notation:DoubleValidator.StandardNotation; locale:"C" }
        background: Rectangle { color:Theme.controlBg; radius:Theme.rControl; border.color:input.activeFocus ? Theme.accent : Theme.border }
    }
    function show() {
        if (!Engine.hasImage || Engine.busy || Engine.filterActive || Engine.styleActive || Engine.textEditing || Documents.active) return
        const s=Editing.selection
        editDocument=s.document;error="";nameInput.text=qsTr("Artboard")
        xInput.text=String(s.artboard ? s.x+s.width+32 : 0);yInput.text=String(s.artboard ? s.y : 0)
        widthInput.text=String(s.artboard ? s.width : Engine.docWidth);heightInput.text=String(s.artboard ? s.height : Engine.docHeight)
        backgroundInput.currentIndex=0;redInput.text="255";greenInput.text="255";blueInput.text="255"
        open();nameInput.forceActiveFocus();nameInput.selectAll()
    }
    function create() {
        if (!sameDocument) {error=qsTr("The document changed. Open New Artboard again for the current document.");return}
        if (!ready || !valid) return
        const settings={name:nameInput.text.trim(),x:Number(xInput.text),y:Number(yInput.text),
            width:Number(widthInput.text),height:Number(heightInput.text),artboardBackground:backgroundInput.currentIndex+1,
            artboardRed:custom ? Number(redInput.text) : 255,
            artboardGreen:custom ? Number(greenInput.text) : 255,
            artboardBlue:custom ? Number(blueInput.text) : 255}
        if (!Editing.createArtboard(editDocument,settings)) {error=Editing.error;return}
        close()
    }
    background: Rectangle { color:Theme.panelBg; radius:Theme.rPanel; border.color:Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 10
        Keys.onEscapePressed: dlg.close()
        Keys.onReturnPressed: dlg.create()
        Keys.onEnterPressed: dlg.create()
        Text { text:qsTr("New Artboard"); color:Theme.textPrimary; font.pixelSize:Theme.fsHeading; font.bold:true }
        GridLayout {
            Layout.fillWidth:true; columns:2; columnSpacing:10; rowSpacing:8
            Caption { text:qsTr("Name") }
            EntryField {
                id:nameInput; objectName:"artboardName"; Layout.fillWidth:true; maximumLength:255
                selectByMouse:true; color:Theme.textPrimary; Accessible.name:qsTr("Artboard name")
                background:Rectangle { color:Theme.controlBg; radius:Theme.rControl; border.color:nameInput.activeFocus ? Theme.accent : Theme.border }
            }
            Caption { text:qsTr("X position") }
            NumberInput { id:xInput; objectName:"artboardX"; minimum:-100000; maximum:100000; Accessible.name:qsTr("Artboard X position in pixels") }
            Caption { text:qsTr("Y position") }
            NumberInput { id:yInput; objectName:"artboardY"; minimum:-100000; maximum:100000; Accessible.name:qsTr("Artboard Y position in pixels") }
            Caption { text:qsTr("Width") }
            NumberInput { id:widthInput; objectName:"artboardWidth"; minimum:1; Accessible.name:qsTr("Artboard width in pixels") }
            Caption { text:qsTr("Height") }
            NumberInput { id:heightInput; objectName:"artboardHeight"; minimum:1; Accessible.name:qsTr("Artboard height in pixels") }
            Caption { text:qsTr("Background") }
            DarkCombo {
                id:backgroundInput; objectName:"artboardBackground"; Layout.fillWidth:true
                Accessible.name:qsTr("Artboard background")
                model:[qsTr("White"),qsTr("Black"),qsTr("Transparent"),qsTr("Custom")]
            }
        }
        Caption { text:qsTr("Positions and dimensions are in pixels.") }
        ColumnLayout {
            Layout.fillWidth:true; visible:dlg.custom
            Caption { text:qsTr("Document RGB (0–255)") }
            GridLayout {
                Layout.fillWidth:true; columns:2; columnSpacing:10; rowSpacing:8
                Caption { text:qsTr("Red") }
                NumberInput { id:redInput; objectName:"artboardRed"; maximum:255; decimals:3; Accessible.name:qsTr("Artboard red in document RGB") }
                Caption { text:qsTr("Green") }
                NumberInput { id:greenInput; objectName:"artboardGreen"; maximum:255; decimals:3; Accessible.name:qsTr("Artboard green in document RGB") }
                Caption { text:qsTr("Blue") }
                NumberInput { id:blueInput; objectName:"artboardBlue"; maximum:255; decimals:3; Accessible.name:qsTr("Artboard blue in document RGB") }
            }
        }
        Caption {
            visible:dlg.custom; Layout.fillWidth:true; wrapMode:Text.WordWrap
            text:qsTr("Colour profile: %1").arg(Colour.documentProfile())
        }
        Text {
            Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.danger; font.pixelSize:Theme.fsLabel
            text:!dlg.sameDocument ? qsTr("The document changed. Open New Artboard again for the current document.") : dlg.error
            visible:text.length>0
        }
        RowLayout {
            Layout.fillWidth:true; spacing:8
            Item { Layout.fillWidth:true }
            DlgButton { objectName:"artboardCancel"; label:qsTr("Cancel"); onClicked:dlg.close() }
            DlgButton { objectName:"artboardCreate"; label:qsTr("Create"); primary:true; enabled:dlg.ready && dlg.valid; onClicked:dlg.create() }
        }
    }
}
