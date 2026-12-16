import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

C.Popup {
    id: dlg
    objectName: "photoWarpDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: C.Popup.CloseOnEscape
    padding: 16
    width: Math.min(940, parent ? parent.width - 40 : 940)
    height: Math.min(720, parent ? parent.height - 40 : 720)
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property int mode: 1
    property int document: -1
    property int layer: -1
    property int originalWidth: 0
    property int originalHeight: 0
    property var pins: []
    property bool twoPlanes: false
    property bool changed: false
    property bool comparing: false
    property string originalUrl: ""
    property string previewUrl: ""
    property string problem: ""
    readonly property bool sameLayer: Engine.hasImage && Editing.selection.document===document
        && Editing.selection.id===layer && Editing.selection.count===1
    readonly property bool previewReady: photo.status===Image.Ready && photo.paintedWidth>0 && photo.paintedHeight>0
    readonly property bool canApply: changed && sameLayer && previewReady && !Engine.busy && problem==="" && !updateTimer.running
    readonly property string operation: mode===1?qsTr("Puppet Warp"):mode===2?qsTr("Perspective Warp"):qsTr("Content-Aware Scale")
    function request(action, applying) {
        return Editing.deformPhoto({document:document, layer:layer, mode:action, pins:pins,
            width:Number(wide.text), height:Number(high.text), apply:applying})
    }
    function show(kind) {
        if (Engine.busy || Engine.filterActive || Engine.styleActive || Engine.textEditing || Documents.active) return
        mode=kind
        const s=Editing.selection
        document=s.document
        layer=s.id
        pins=[]
        twoPlanes=false
        problem=""
        const result=request(0,false)
        if (!result.ok) {
            problem=result.error
            originalUrl=""
            originalWidth=originalHeight=0
        } else {
            originalUrl=result.url
            originalWidth=result.width
            originalHeight=result.height
        }
        reset()
        open()
    }
    function reset() {
        updateTimer.stop()
        comparing=false
        changed=false
        if (originalUrl!=="") problem=""
        wide.text=String(originalWidth)
        high.text=String(originalHeight)
        pins=mode!==2 ? [] : twoPlanes ?
             [[0,0,0,0],[.5,0,.5,0],[1,0,1,0],[0,1,0,1],[.5,1,.5,1],[1,1,1,1]] :
             [[0,0,0,0],[1,0,1,0],[0,1,0,1],[1,1,1,1]]
        previewUrl=originalUrl
    }
    function refresh() {
        updateTimer.stop()
        if (!sameLayer || !originalUrl) return
        if (mode===3 && (!wide.acceptableInput || !high.acceptableInput)) {
            problem=qsTr("Each dimension can range from 50% to 150% of its original size.")
            return
        }
        changed=mode===3 ? Number(wide.text)!==originalWidth || Number(high.text)!==originalHeight :
                pins.some(p=>p[0]!==p[2] || p[1]!==p[3])
        if (!changed) {previewUrl=originalUrl;problem="";return}
        const result=request(mode,false)
        if (!result.ok) {problem=result.error;return}
        problem=""
        previewUrl=result.url
    }
    function apply() {
        if (!canApply) return
        const result=request(mode,true)
        if (!result.ok) {problem=result.error;return}
        close()
    }
    onClosed: {updateTimer.stop();previewUrl="";originalUrl="";pins=[]}
    Timer { id: updateTimer; interval: 150; onTriggered: dlg.refresh() }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    component Caption: Text { color:Theme.textSecondary; font.pixelSize:Theme.fsLabel }
    component Dimension: EntryField {
        id: input
        property int original: 0
        Layout.preferredWidth: 95
        selectByMouse:true
        color:Theme.textPrimary
        validator: IntValidator { bottom:Math.ceil(input.original/2); top:Math.min(30000,Math.floor(input.original*1.5)); locale:"C" }
        onTextEdited: updateTimer.restart()
        background: Rectangle { color:Theme.controlBg; radius:Theme.rControl; border.color:input.activeFocus ? Theme.accent : Theme.border }
    }
    contentItem: ColumnLayout {
        spacing: 10
        Keys.onReturnPressed: dlg.apply()
        Keys.onEnterPressed: dlg.apply()
        RowLayout {
            Layout.fillWidth: true
            Text { text:dlg.operation; color:Theme.textPrimary; font.pixelSize:Theme.fsHeading; font.bold:true }
            Item { Layout.fillWidth:true }
            ToolButton {
                text:qsTr("Original")
                checkable:true
                checked:dlg.comparing
                onClicked:dlg.comparing=!dlg.comparing
            }
            DlgButton { objectName:"warpPhotoReset"; label:qsTr("Reset"); onClicked:dlg.reset() }
        }
        Caption {
            Layout.fillWidth:true; wrapMode:Text.WordWrap
            text:dlg.mode===1 ? qsTr("Click to place pins. Leave some in place as anchors, then drag another pin. Right-click a pin to remove it.") :
                dlg.mode===2 ? qsTr("Drag the corners to reshape a plane. Two planes share a movable edge.") :
                qsTr("Change the width or height in pixels. The tool inserts or removes seams through areas with less detail.")
        }
        Rectangle {
            id: viewport
            Layout.fillWidth:true
            Layout.fillHeight:true
            color: Theme.controlBg
            clip:true
            Image {
                id: photo
                objectName:"warpPhotoPreview"
                anchors.fill:parent
                anchors.margins:14
                fillMode:Image.PreserveAspectFit
                source:dlg.comparing?dlg.originalUrl:dlg.previewUrl
                cache:false
                smooth:true
                Item {
                    id: overlay
                    anchors.centerIn:parent
                    width:photo.paintedWidth
                    height:photo.paintedHeight
                    visible:dlg.mode!==3 && !dlg.comparing && !!dlg.originalUrl
                    Canvas {
                        id: guides
                        anchors.fill:parent
                        visible:dlg.mode===2
                        onWidthChanged:requestPaint()
                        onHeightChanged:requestPaint()
                        Connections {target:dlg;function onPinsChanged(){guides.requestPaint()}}
                        onPaint: {
                            const g=getContext("2d")
                            g.clearRect(0,0,width,height)
                            const p=dlg.pins
                            const n=p.length/2
                            if (dlg.mode!==2 || n<2) return
                            g.strokeStyle=Theme.accent
                            g.lineWidth=1.5
                            g.beginPath()
                            function line(i,j) {
                                g.moveTo(p[i][2]*width,p[i][3]*height)
                                g.lineTo(p[j][2]*width,p[j][3]*height)
                            }
                            for(let i=0;i<n;i++) {
                                line(i,i+n)
                                if(i+1<n) {line(i,i+1);line(i+n,i+n+1)}
                            }
                            g.stroke()
                        }
                    }
                    Repeater {
                        model:dlg.pins
                        delegate: Rectangle {
                            required property var modelData
                            width:13; height:13; radius:7
                            color: Theme.accent; border.width:2; border.color:"white"
                            x:modelData[2]*overlay.width-width/2
                            y:modelData[3]*overlay.height-height/2
                        }
                    }
                    MouseArea {
                        id: drag
                        objectName:"warpPhotoPins"
                        anchors.fill:parent
                        anchors.margins:-12
                        acceptedButtons:Qt.LeftButton | Qt.RightButton
                        cursorShape:dragging>=0 ? Qt.ClosedHandCursor : Qt.CrossCursor
                        property int dragging:-1
                        function unit(x,scale){return Math.min(1,Math.max(0,(x-12)/scale))}
                        onPressed:mouse=>{
                            const x=unit(mouse.x,overlay.width), y=unit(mouse.y,overlay.height)
                            let distance=15
                            let index=-1
                            for(let i=0;i<dlg.pins.length;++i) {
                                const p=dlg.pins[i]
                                const d=Math.hypot((x-p[2])*overlay.width,(y-p[3])*overlay.height)
                                if(d<distance) {index=i;distance=d}
                            }
                            if(mouse.button===Qt.RightButton) {
                                if(dlg.mode===1 && index>=0) {dlg.pins=dlg.pins.filter((p,i)=>i!==index);dlg.refresh()}
                                return
                            }
                            if(index<0 && dlg.mode===1 && dlg.pins.length<32) {
                                index=dlg.pins.length
                                dlg.pins=dlg.pins.concat([[x,y,x,y]])
                            }
                            dragging=index
                        }
                        onPositionChanged:mouse=>{
                            if(dragging<0 || dragging>=dlg.pins.length) return
                            const next=dlg.pins.slice(),p=next[dragging]
                            next[dragging]=[p[0],p[1],unit(mouse.x,overlay.width),unit(mouse.y,overlay.height)]
                            dlg.pins=next
                            updateTimer.restart()
                        }
                        onReleased:{dragging=-1;dlg.refresh()}
                        onCanceled:dragging=-1
                    }
                }
            }
        }
        RowLayout {
            visible:dlg.mode===3
            Caption { text:qsTr("Width") }
            Dimension { id:wide; original:dlg.originalWidth; objectName:"warpPhotoWidth"; Accessible.name:qsTr("Output width") }
            Caption { text:qsTr("Height") }
            Dimension { id:high; original:dlg.originalHeight; objectName:"warpPhotoHeight"; Accessible.name:qsTr("Output height") }
            Caption { text:qsTr("Original %1 × %2 px").arg(dlg.originalWidth).arg(dlg.originalHeight) }
        }
        RowLayout {
            visible:dlg.mode===2
            DlgButton {
                objectName:"warpPhotoPlanes"
                label:dlg.twoPlanes?qsTr("Use one plane"):qsTr("Use two planes")
                onClicked:{dlg.twoPlanes=!dlg.twoPlanes;dlg.reset()}
            }
        }
        RowLayout {
            Layout.fillWidth:true
            Caption {
                Layout.fillWidth:true; wrapMode:Text.WordWrap
                text:!dlg.sameLayer ? qsTr("The selected layer changed. Reopen this tool.") :
                    dlg.problem!==""?dlg.problem:qsTr("Apply creates a new pixel layer and hides the original.")
            }
            DlgButton { objectName:"warpPhotoCancel";label:qsTr("Cancel");onClicked:dlg.close() }
            DlgButton { objectName:"warpPhotoApply";label:qsTr("Apply");primary:true;enabled:dlg.canApply;onClicked:dlg.apply() }
        }
    }
}
