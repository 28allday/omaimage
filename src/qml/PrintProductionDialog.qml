import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs
import "ui"

C.Popup {
    id: dlg
    objectName: "printProductionDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: C.Popup.CloseOnEscape
    padding: 18
    width: Math.min(610,parent ? parent.width-28 : 610)
    height: Math.min(content.implicitHeight+36,parent ? parent.height-36 : 740)
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property int document: -1
    property int layer: -1
    property int newMode: 4
    property int newDepth: 16
    property string profilePath: ""
    property int plateIndex: 0
    property real plateAmount: 0
    property int inkId: -1
    property string inkName: ""
    property string inkColour: "#bd276b"
    property int solidity: 100
    property var details: ({})
    property bool separate: false
    property string problem: ""
    property string notice: ""
    readonly property bool current: Editing.selection.document===document
    readonly property bool ready: current && !Engine.busy && !Engine.styleActive && !Engine.filterActive && !Engine.textEditing
    readonly property bool lab: details.mode===9
    readonly property bool nativeMode: details.mode===4 || lab
    readonly property bool chroma: lab && plateIndex>0
    readonly property var inks: details.inks || []

    component Caption: Text { color: Theme.textSecondary; font.pixelSize: Theme.fsLabel; textFormat: Text.PlainText }
    component Hint: Caption { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.textMuted }
    component Heading: Caption { font.bold:true; color: Theme.textPrimary; Layout.topMargin:4 }
    component Rule: Rectangle { Layout.fillWidth:true; implicitHeight:1; color:Theme.border }
    component Field: EntryField {
        id: field
        selectByMouse:true
        font.pixelSize:Theme.fsControl
        color:Theme.textPrimary
        placeholderTextColor:Theme.textMuted
        background: Rectangle { color:Theme.controlBg; radius:Theme.rControl; border.color:field.activeFocus ? Theme.accent : Theme.border }
    }
    function selectInk(index) {
        const ink=inks[index-1]
        inkId=ink ? ink.id : -1
        inkName=ink ? ink.name : ""
        inkColour=ink ? ink.colour : "#bd276b"
        solidity=ink ? ink.solidity : 100
        useSelection.checked=false
    }
    function read() {
        const s=Editing.selection
        document=s.document
        layer=s.id
        const info=Editing.printJob({command:"info",document:document})
        if (!info.ok) {problem=info.error;return}
        details=info
        if (plateIndex>2 && lab) plateIndex=0
    }
    function show() {
        if (!Engine.hasImage || Engine.busy || Engine.filterActive || Engine.styleActive || Engine.textEditing || Documents.active) return
        profilePath=""
        problem=""
        notice=""
        plateIndex=0
        plateAmount=0
        read()
        newMode=lab?9:4
        newDepth=details.depth===8?8:16
        selectInk(0)
        open()
    }
    function run(settings,message) {
        if (!ready) return
        problem=""
        notice=""
        settings.document=document
        settings.layer=layer
        const result=Editing.printJob(settings)
        if (!result.ok) {problem=result.error;return}
        read()
        if (settings.command==="copy") {selectInk(0);plateIndex=0;plateAmount=0}
        if (settings.command==="spot") selectInk(inks.findIndex(i=>i.name===inkName.trim())+1)
        notice=message
    }
    function writePdf(plates) {
        separate=plates
        destination.title=plates?qsTr("Save Separate Plates"):qsTr("Save Print PDF")
        destination.open()
    }
    FileDialog {
        id: destination
        fileMode:FileDialog.SaveFile
        nameFilters:[qsTr("PDF document (*.pdf)")]
        defaultSuffix:"pdf"
        onAccepted:dlg.run({command:dlg.separate?"separate":"pdf",url:selectedFile,profile:dlg.profilePath},
                           qsTr("Saved %1").arg(decodeURIComponent(selectedFile.toString().replace(/^file:\/\//,""))))
    }
    FileDialog {
        id: chooseProfile
        title:qsTr("Output CMYK Profile")
        nameFilters:[qsTr("ICC profiles (*.icc *.icm *.ICC *.ICM)")]
        onAccepted:dlg.profilePath=decodeURIComponent(selectedFile.toString().replace(/^file:\/\//,""))
    }
    background: Rectangle { color:Theme.panelBg; radius:Theme.rPanel; border.color:Theme.borderStrong }
    contentItem: Flickable {
        contentWidth:width
        contentHeight:content.implicitHeight
        boundsBehavior:Flickable.StopAtBounds
        clip:true
        C.ScrollBar.vertical:ScrollBar {}
        ColumnLayout {
            id:content
            width:parent.width-8
            spacing:9
            RowLayout {
                Layout.fillWidth:true
                Text { text:qsTr("Print Production"); color:Theme.textPrimary; font.pixelSize:Theme.fsHeading; font.bold:true }
                Item { Layout.fillWidth:true }
                Caption { text:dlg.nativeMode?(dlg.lab?"Lab":"CMYK")+" · "+dlg.details.depth+qsTr(" bit"):qsTr("Source document") }
            }
            Heading { text:qsTr("CMYK output profile") }
            RowLayout {
                Field {
                    objectName:"printProfile"
                    Layout.fillWidth:true
                    text:dlg.profilePath
                    placeholderText:dlg.details.profile?qsTr("Use document profile"):qsTr("No profile chosen")
                    Accessible.name:qsTr("CMYK output profile")
                    onTextEdited:dlg.profilePath=text
                }
                DlgButton { label:qsTr("Browse…");onClicked:chooseProfile.open() }
            }
            Hint {
                visible:!dlg.details.profile && !dlg.profilePath.trim()
                text:qsTr("Unprofiled CMYK uses a simple black separation. Choose the printer’s ICC profile for colour-managed output.")
            }
            Rule {}
            Heading { text:qsTr("Create an editable print copy") }
            Hint { text:qsTr("The copy combines the visible image on white paper. Saved channels and the selection carry over. The original stays open.") }
            RowLayout {
                Layout.fillWidth:true
                ComboField { Layout.fillWidth:true;caption:qsTr("Mode");model:["CMYK","Lab"];currentIndex:dlg.newMode===9?1:0;onActivated:i=>dlg.newMode=i===1?9:4 }
                ComboField { Layout.fillWidth:true;caption:qsTr("Depth");model:[qsTr("8 bit"),qsTr("16 bit")];currentIndex:dlg.newDepth===8?0:1;onActivated:i=>dlg.newDepth=i===0?8:16 }
                DlgButton { objectName:"printCreateCopy";label:qsTr("Create Copy");enabled:dlg.ready;onClicked:dlg.run({command:"copy",mode:dlg.newMode,depth:dlg.newDepth,profile:dlg.profilePath},qsTr("The print copy is active. Save it as a working PSD.")) }
            }
            Rule { visible:dlg.nativeMode }
            Heading { visible:dlg.nativeMode; text:qsTr("Edit a native plate") }
            RowLayout {
                visible:dlg.nativeMode
                Layout.fillWidth:true
                ComboField {
                    Layout.fillWidth:true
                    caption:qsTr("Plate")
                    model:dlg.lab?["L*","a*","b*"]:[qsTr("Cyan"),qsTr("Magenta"),qsTr("Yellow"),qsTr("Black")]
                    currentIndex:dlg.plateIndex
                    onActivated:i=>{dlg.plateIndex=i;dlg.plateAmount=0}
                }
                Field {
                    id:plate
                    Accessible.name:qsTr("New plate value")
                    Layout.preferredWidth:86
                    text:String(dlg.plateAmount)
                    validator:DoubleValidator { bottom:dlg.chroma?-128:0;top:dlg.chroma?127:100;decimals:2;notation:DoubleValidator.StandardNotation;locale:"C" }
                    onEditingFinished:if(acceptableInput)dlg.plateAmount=Number(text)
                }
                Caption { text:dlg.chroma?"−128…127":dlg.lab?"0…100":"%" }
                DlgButton {
                    objectName:"printSetPlate";label:dlg.details.selection?qsTr("Fill Selection"):qsTr("Fill Plate")
                    enabled:dlg.ready && plate.acceptableInput
                    onClicked:dlg.run({command:"paint",plate:dlg.plateIndex,value:Number(plate.text)},qsTr("Plate updated."))
                }
            }
            Rule {}
            Heading { text:qsTr("Spot inks") }
            RowLayout {
                ComboField {
                    Layout.fillWidth:true
                    caption:qsTr("Ink")
                    model:[qsTr("New spot ink")].concat(dlg.inks.map(i=>i.name))
                    currentIndex:dlg.inks.findIndex(i=>i.id===dlg.inkId)+1
                    onActivated:i=>dlg.selectInk(i)
                }
                Field {
                    Layout.fillWidth:true
                    Accessible.name:qsTr("Ink name")
                    text:dlg.inkName;placeholderText:qsTr("Ink name");maximumLength:60
                    onTextEdited:dlg.inkName=text
                }
            }
            RowLayout {
                Rectangle { implicitWidth:22;implicitHeight:22;radius:3; color:/^#[a-fA-F0-9]{6}$/.test(inkColourField.text)?inkColourField.text:"transparent";border.color:Theme.border }
                Field { id:inkColourField; Layout.preferredWidth:105;text:dlg.inkColour;Accessible.name:qsTr("Ink preview colour");onTextEdited:dlg.inkColour=text }
                Caption { text:qsTr("Solidity") }
                Field {
                    id:solidityField
                    Layout.preferredWidth:56
                    Accessible.name:qsTr("Preview solidity in percent")
                    text:String(dlg.solidity)
                    validator:IntValidator { bottom:0;top:100;locale:"C" }
                    onEditingFinished:if(acceptableInput)dlg.solidity=Number(text)
                }
                Caption { text:"%" }
                Item { Layout.fillWidth:true }
                DlgButton {
                    objectName:"printSaveInk"
                    label:dlg.inkId<0?qsTr("Create Ink"):qsTr("Update Ink")
                    enabled:dlg.ready && !!dlg.inkName.trim() && solidityField.acceptableInput && (dlg.inkId>=0 || !!dlg.details.selection)
                    onClicked:dlg.run({command:"spot",id:dlg.inkId,name:dlg.inkName,colour:dlg.inkColour,solidity:Number(solidityField.text),replace:useSelection.checked},qsTr("Spot ink saved in Channels."))
                }
            }
            C.CheckBox {
                id:useSelection
                visible:dlg.inkId>=0 && !!dlg.details.selection
                text:qsTr("Replace coverage from selection")
            }
            Hint { text:qsTr("New ink covers the selection. Solidity changes the preview only. All spot plates print, including hidden plates.") }
            Rule {}
            Heading { text:qsTr("Print at document size") }
            Hint { text:qsTr("The print PDF uses CMYK and named spot inks. Separate Plates creates one grayscale page per ink.") }
            Caption {
                Layout.fillWidth:true
                visible:!!text
                wrapMode:Text.WrapAnywhere
                text:!dlg.current?qsTr("The active document changed. Reopen Print Production."):dlg.problem || dlg.notice
                color:Theme.textPrimary
            }
            RowLayout {
                Layout.fillWidth:true
                DlgButton { objectName:"printClose";label:qsTr("Close");onClicked:dlg.close() }
                Item { Layout.fillWidth:true }
                DlgButton { label:qsTr("Separate Plates…");enabled:dlg.ready;onClicked:dlg.writePdf(true) }
                DlgButton { label:qsTr("Print PDF…");enabled:dlg.ready;primary:true;onClicked:dlg.writePdf(false) }
            }
        }
    }
}
