import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import "ui"

Popup {
    id:dlg;objectName:"exportOptionsDialog"
    modal:true;focus:true;dim:false;closePolicy:Popup.NoAutoClose
    width:880;padding:18
    x:parent ? Math.round((parent.width-width)/2) : 0
    y:parent ? Math.round((parent.height-height)/2) : 0
    property int documentId:-1
    property int imageWidth:0
    property int imageHeight:0
    property int psdDepth:0
    readonly property string depthNote: layered && psdDepth > 0 && options.bits !== psdDepth
        ? qsTr("Changing precision can alter blending and adjustments. Keep %1-bit for the closest match.").arg(psdDepth) : ""
    property url suggested
    property var boards: []
    property var comps: []
    property int boardIndex: 0
    property int compIndex: 0
    readonly property bool allBoards: boards.length>0 && boardIndex===boards.length+1
    readonly property bool allComps: comps.length>0 && compIndex===comps.length+1
    readonly property var board: allBoards ? boards[0] : boardIndex>0 ? boards[boardIndex-1] : null
    readonly property var comp: allComps ? comps[0] : compIndex>0 ? comps[compIndex-1] : null
    readonly property int fileCount: (allBoards ? boards.length : 1)*(allComps ? comps.length : 1)
    readonly property bool sequence: allBoards || allComps
    property string openedRevision: ""
    property bool writing: false
    property bool stopRequested: false
    property int written: 0
    property int processed: 0
    property string firstProblem: ""
    property url folder
    property string report: ""
    function writeFolder(url) {
        if(writing || !sequence || !valid || Documents.active)return
        folder=url
        stopRequested=false
        processed=0
        written=0
        firstProblem=""
        report=""
        error=""
        writing=true
        nextFile.start()
    }
    function advance() {
        if(!writing)return
        if(!stopRequested && processed<fileCount) {
            const cols=allComps ? comps.length : 1
            const b=allBoards ? boards[Math.floor(processed/cols)] : board
            const c=allComps ? comps[processed%cols] : comp
            const request=Object.assign({},options,{
                boardId:b ? b.id : 0, compId:c ? c.id : 0,
                sequenceNumber:processed+1, sequenceRevision:openedRevision
            })
            if(Documents.exportImage(documentId,folder,request)) written++
            else if(!firstProblem.length) firstProblem=Documents.error
            processed++
            nextFile.start()
            return
        }
        writing=false
        report=(stopRequested ? qsTr("Stopped. Saved %1 of %2 files.") : qsTr("Saved %1 of %2 files.")).arg(written).arg(fileCount)
        error=firstProblem
    }
    Timer {id:nextFile;interval:16;onTriggered:dlg.advance()}
    FolderDialog {
        id:folderPicker;objectName:"designExportFolder"
        title:qsTr("Choose an export folder")
        onAccepted:dlg.writeFolder(selectedFolder)
    }
    readonly property var outputOptions: Object.assign({}, options, {
        boardId: board ? board.id : 0, compId: comp ? comp.id : 0
    })
    function chooseDesign(index, isBoard) {
        report=""
        if (isBoard) boardIndex = index
        else compIndex = index
        if (layered && (board || comp)) selectFormat("png")
        preview = ({})
        error = ""
    }
    property string format:"png"
    property var options:({})
    property var preview:({})
    property string error:""
    readonly property var formats:["png","jpg","webp","tif","exr","psd"]
    readonly property bool layered:format==="psd"
    readonly property bool lossy:format==="jpg" || (format==="webp" && !options.lossless)
    readonly property string optionError:Colour.exportOptionsError("image."+format,outputOptions)
    readonly property string viewKey:JSON.stringify([Colour.configId,Colour.display,Colour.view,Colour.exposure])
    readonly property bool valid:(!lossy || quality.acceptableInput) && (format!=="png" || pngCompression.acceptableInput) && optionError.length===0
    Settings {
        id: settings
        category: "export"
    }
    function savedOptions() {
        try {
            const options = JSON.parse(settings.value("options", "{}"))
            if (options && typeof options === "object" && !Array.isArray(options)) return options
        } catch (error) {}
        return {}
    }
    function change(key,value) {
        report=""
        const copy=Object.assign({},options);copy[key]=value;options=copy;preview=({});error=""
    }
    function selectFormat(value) {
        report=""
        format=value
        const saved = savedOptions()[value] || {}
        const defaults=Colour.exportDefaults(value)
        // A previous export may have converted a different document. Keep
        // its metadata choice, but start each layered copy in its own format.
        const source = value === "psd" && psdDepth
        const encoding = source ? {bits:psdDepth, outputSpace:"Source profile"}
                                : value === "psd" && Colour.layeredDuotone()
                                  ? {bits:defaults.bits, outputSpace:defaults.outputSpace} : {}
        options=Object.assign({},defaults,saved,encoding)
        quality.text=String(options.quality);pngCompression.text=String(options.compression)
        preview=({});error=""
    }
    function show() {
        if(!Engine.hasImage || Documents.active)return
        const info=Documents.exportInfo();documentId=info.id;imageWidth=info.width;imageHeight=info.height;suggested=info.suggested
        psdDepth=[8,16,32].includes(info.psdDepth) ? info.psdDepth : 0
        report="";openedRevision=info.revision
        boardIndex=0;compIndex=0;boards=info.boards;comps=info.comps
        const lastFormat = settings.value("format", "png")
        selectFormat(formats.indexOf(lastFormat)>=0 ? lastFormat : "png");open()
    }
    function makePreview() {
        if(Documents.active || !valid)return
        preview=Object.assign({},Documents.previewExport(documentId,format,outputOptions),{viewKey:viewKey});error=Documents.error
    }
    function chooseDestination() {
        if(Documents.active || !valid)return
        if(sequence){folderPicker.open();return}
        destination.defaultSuffix=format
        destination.nameFilters=[format.toUpperCase()+" (*."+format+")"]
        const names=[board,comp].filter(item=>item).map(item=>item.name.replace(/[^\p{L}\p{N}._ -]/gu,"_").slice(0,48))
        const suffix=names.map(name=>" - "+encodeURIComponent(name)).join("")
        destination.selectedFile=String(suggested).replace(/\.png$/i,suffix+"."+format)
        destination.open()
    }
    function write(url) {
        if(Documents.exportImage(documentId,url,outputOptions)) {
            const saved = savedOptions()
            if (!layered || !Colour.layeredDuotone()) saved[format] = options
            settings.setValue("format", format)
            settings.setValue("options", JSON.stringify(saved))
            close()
        } else error=Documents.error
    }
    FileDialog {
        id:destination;objectName:"exportDestinationDialog";title:qsTr("Export a copy")
        fileMode:FileDialog.SaveFile
        onAccepted:dlg.write(selectedFile)
    }
    Connections {
        target:Colour
        function onChanged() {if(dlg.preview.image && dlg.preview.viewKey!==dlg.viewKey)dlg.preview=({})}
    }
    Connections {
        target:Engine
        function onImageChanged() {
            if(!dlg.preview.image || Documents.exporting)return
            const info=Documents.exportInfo()
            if(info.id!==dlg.preview.id || info.revision!==dlg.preview.revision)dlg.preview=({})
        }
    }
    background:Rectangle {color:Theme.panelBg;radius:Theme.rPanel;border.color:Theme.borderStrong}
    contentItem:ColumnLayout {
        spacing:12
        Keys.onEscapePressed:{if(dlg.writing)dlg.stopRequested=true;else if(!Documents.active)dlg.close()}
        Text {text:qsTr("Export Image");color:Theme.textPrimary;font.pixelSize:Theme.fsBase;font.bold:true}
        Text {text:dlg.sequence ? qsTr("%1 files · Preview shows the first file. Existing files are skipped.").arg(dlg.fileCount) : (dlg.board ? dlg.board.width : dlg.imageWidth)+" × "+(dlg.board ? dlg.board.height : dlg.imageHeight)+(dlg.layered ? qsTr(" pixels • layered copy") : qsTr(" pixels • flattened copy"));color:Theme.textMuted;font.pixelSize:Theme.fsLabel}
        RowLayout {
            spacing:18;Layout.fillWidth:true;enabled:!dlg.writing
            GridLayout {
                columns:2;rowSpacing:14;columnSpacing:12;Layout.preferredWidth:360;Layout.alignment:Qt.AlignTop
                Text {text:qsTr("Area");color:Theme.textMuted;visible:dlg.boards.length>0}
                DarkCombo {
                    objectName:"exportArtboard"
                    Layout.fillWidth:true;visible:dlg.boards.length>0
                    Accessible.name:qsTr("Export area")
                    tooltip:qsTr("Export a single artboard at its own size. Its children, masks and background are included, even outside the canvas.")
                    model:[qsTr("Whole canvas")].concat(dlg.boards.map(b=>b.name+" · "+b.width+" × "+b.height)).concat(dlg.boards.length>1 ? [qsTr("All artboards")] : [])
                    currentIndex:dlg.boardIndex
                    onActivated:i=>dlg.chooseDesign(i,true)
                }
                Text {text:qsTr("Layer comp");color:Theme.textMuted;visible:dlg.comps.length>0}
                DarkCombo {
                    objectName:"exportLayerComp"
                    Layout.fillWidth:true;visible:dlg.comps.length>0
                    Accessible.name:qsTr("Export layer comp")
                    tooltip:qsTr("Render a saved arrangement without applying it to your open document.")
                    model:[qsTr("Current arrangement")].concat(dlg.comps.map(c=>c.name)).concat(dlg.comps.length>1 ? [qsTr("All layer comps")] : [])
                    currentIndex:dlg.compIndex
                    onActivated:i=>dlg.chooseDesign(i,false)
                }
                Text {text:qsTr("Format");color:Theme.textMuted}
                DarkCombo {tooltip:qsTr("PNG keeps transparency, JPEG is small and lossy, TIFF and OpenEXR keep high precision, PSD keeps the layers.");objectName:"exportFormat";Layout.fillWidth:true;model:dlg.board || dlg.comp ? ["PNG","JPEG","WebP","TIFF","OpenEXR"] : ["PNG","JPEG","WebP","TIFF","OpenEXR","PSD"];currentIndex:dlg.formats.indexOf(dlg.format);onActivated:i=>dlg.selectFormat(dlg.formats[i])}
                Text {text:qsTr("Output colour");color:Theme.textMuted}
                DarkCombo {
                    objectName:"exportOutputSpace";Layout.fillWidth:true
                    tooltip:qsTr("The colour space the file is written in. Its profile is attached, so other programs read it correctly. PSD uses a linear profile with the selected RGB primaries when needed to preserve linear-light layer blending.")
                    model:["Source profile"].concat(Colour.fileSpaces.filter(s=>dlg.format==="exr" || s.indexOf("Oma / ")===0))
                    currentIndex:model.indexOf(dlg.options.outputSpace);onActivated:i=>dlg.change("outputSpace",model[i])
                }
                Text {text:qsTr("Precision");color:Theme.textMuted;visible:dlg.format==="png" || dlg.format==="tif" || dlg.format==="exr" || dlg.layered}
                DarkCombo {
                    objectName:"exportBits";Layout.fillWidth:true
                    tooltip:qsTr("How many bits each channel gets. More bits survive further editing; 8 is right for the web.");visible:dlg.format==="png" || dlg.format==="tif" || dlg.format==="exr" || dlg.layered
                    property var bits:dlg.format==="png" ? [8,16] : dlg.format==="tif" || dlg.layered ? [8,16,32] : [32]
                    model:bits.map(b=>b===32 ? qsTr("32-bit float") : qsTr("%1-bit integer").arg(b))
                    currentIndex:bits.indexOf(dlg.options.bits);onActivated:i=>dlg.change("bits",bits[i])
                }
                Text {text:qsTr("Encoding");color:Theme.textMuted;visible:dlg.format==="webp"}
                DarkCombo {Layout.fillWidth:true;visible:dlg.format==="webp";model:[qsTr("Lossy"),qsTr("Lossless")];currentIndex:dlg.options.lossless ? 1 : 0;onActivated:i=>dlg.change("lossless",i===1)}
                Text {text:qsTr("Quality");color:Theme.textMuted;visible:dlg.lossy}
                EntryField {
                    id:quality;objectName:"exportQuality";Layout.fillWidth:true;visible:dlg.lossy;color:Theme.textPrimary;selectByMouse:true
                    validator:IntValidator {bottom:0;top:100;locale:"C"}
                    Accessible.name:qsTr("Export quality, 0 to 100")
                    onTextEdited: {dlg.preview=({});if(acceptableInput)dlg.change("quality",Number(text))}
                    background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:quality.activeFocus ? Theme.accent : Theme.border}
                    HoverHandler {id:qualityHover}
                    Tip {visible:qualityHover.hovered;text:qsTr("Lower numbers make a smaller file and a rougher picture. Around 80 is a fair trade.")}
                }
                Text {text:qsTr("Progressive");color:Theme.textMuted;visible:dlg.format==="jpg"}
                DarkCombo {Layout.fillWidth:true;visible:dlg.format==="jpg";model:[qsTr("No"),qsTr("Yes")];currentIndex:dlg.options.progressive ? 1 : 0;onActivated:i=>dlg.change("progressive",i===1)}
                Text {text:qsTr("Compression");color:Theme.textMuted;visible:dlg.format==="png"}
                EntryField {
                    id:pngCompression;objectName:"exportPngCompression";Layout.fillWidth:true;visible:dlg.format==="png";color:Theme.textPrimary;selectByMouse:true
                    validator:IntValidator {bottom:0;top:9;locale:"C"}
                    Accessible.name:qsTr("PNG compression, 0 to 9")
                    onTextEdited: {dlg.preview=({});if(acceptableInput)dlg.change("compression",Number(text))}
                    background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:pngCompression.activeFocus ? Theme.accent : Theme.border}
                    HoverHandler {id:pngHover}
                    Tip {visible:pngHover.hovered;text:qsTr("How hard to work at making the file small. It never changes the picture, only the time taken.")}
                }
                Text {text:qsTr("Compression");color:Theme.textMuted;visible:dlg.format==="tif" || dlg.format==="exr"}
                DarkCombo {Layout.fillWidth:true;visible:dlg.format==="tif" || dlg.format==="exr";model:dlg.format==="tif" ? [qsTr("None"),"LZW","Deflate"] : [qsTr("None"),"ZIP","PIZ"];currentIndex:dlg.options.compression || 0;onActivated:i=>dlg.change("compression",i)}
                Text {text:qsTr("Transparency");color:Theme.textMuted;visible:!dlg.layered}
                DarkCombo {
                    objectName:"exportBackground";Layout.fillWidth:true;visible:!dlg.layered
                    tooltip:qsTr("What to do with transparency in a format that cannot keep it.")
                    model:dlg.format==="jpg" ? [qsTr("White background"),qsTr("Black background")] : [qsTr("Keep transparency"),qsTr("White background"),qsTr("Black background")]
                    currentIndex:dlg.format==="jpg" ? Math.max(0,dlg.options.background-1) : dlg.options.background || 0
                    onActivated:i=>dlg.change("background",dlg.format==="jpg" ? i+1 : i)
                }
                Text {text:qsTr("Metadata");color:Theme.textMuted}
                DarkCombo {tooltip:dlg.layered ? qsTr("Choose which File Information fields to include. Embedded documents retain their own metadata.") : qsTr("Choose no metadata, description fields, or all supported metadata including camera data.");objectName:"exportMetadata";Layout.fillWidth:true;model:[qsTr("None"),qsTr("Description fields"),qsTr("All metadata")];currentIndex:dlg.options.metadata || 0;onActivated:i=>dlg.change("metadata",i)}
                Text {
                    Layout.columnSpan:2;Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel
                    text:dlg.layered ? qsTr("Layers and masks stay editable where supported. Some effects render as pixels. Metadata applies to File Information. Embedded documents can still contain private data.")
                                     : qsTr("Colour profiles and image properties are retained. Description includes title, authors, description, keywords and copyright.")
                }
            }
            ColumnLayout {
                Layout.fillWidth:true;spacing:8
                Rectangle {
                    Layout.fillWidth:true;Layout.preferredHeight:350;color:Theme.controlBg;border.color:Theme.border
                    Image {anchors.fill:parent;anchors.margins:1;source:dlg.preview.image || "";fillMode:Image.PreserveAspectFit;cache:false}
                    Text {
                        anchors.centerIn:parent;width:parent.width-40;horizontalAlignment:Text.AlignHCenter;wrapMode:Text.WordWrap
                        color:Theme.textMuted;visible:!dlg.preview.image;text:Documents.exporting ? qsTr("Preparing the full image…") : qsTr("Preview encodes the full image, then displays the decoded file. Large images can take a moment.")
                    }
                }
                Text {
                    Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.textSecondary;font.pixelSize:Theme.fsLabel
                    text:dlg.preview.bytes ? qsTr("Encoded file: %1 KiB (%2 bytes)").arg((dlg.preview.bytes/1024).toFixed(1)).arg(dlg.preview.bytes) : qsTr("Generate a preview to measure the file size.")
                }
                Text {Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel;text:qsTr("Preview uses the current display view. Export applies only the selected output colour space.")}
            }
        }
        Text {
            Layout.fillWidth:true;visible:text.length>0;color:Theme.textSecondary
            text:dlg.writing ? qsTr("Exporting %1 of %2…").arg(Math.min(dlg.processed+1,dlg.fileCount)).arg(dlg.fileCount) : dlg.report
        }
        Text {Layout.fillWidth:true;visible:text.length>0;text:dlg.error || dlg.optionError || dlg.depthNote;textFormat:Text.PlainText;wrapMode:Text.WordWrap;color:Theme.textPrimary}
        RowLayout {
            Layout.fillWidth:true;spacing:8
            DlgButton {tooltip:qsTr("Encodes the whole picture with these settings, then shows the decoded file and its size.");objectName:"exportPreview";label:qsTr("Generate Preview");enabled:dlg.valid && !dlg.writing && !Documents.active;onClicked:Qt.callLater(dlg.makePreview)}
            Item {Layout.fillWidth:true}
            DlgButton {objectName:"exportCancel";label:dlg.writing ? qsTr("Stop") : qsTr("Cancel");enabled:!Documents.active;onClicked:{if(dlg.writing)dlg.stopRequested=true;else dlg.close()}}
            DlgButton {objectName:"exportChooseDestination";label:dlg.sequence ? qsTr("Choose Folder…") : qsTr("Choose Destination…");primary:true;enabled:dlg.valid && !dlg.writing && !Documents.active;onClicked:dlg.chooseDestination()}
        }
    }
}
