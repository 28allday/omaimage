import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

// The proxy uses the same settings as the full develop. The detail inspector
// reads original pixels. Only Apply writes a Smart Object to the document.
Popup {
    id: dlg
    objectName: "rawDevelopDialog"
    modal: true; dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: 16
    width: Math.min(1180,parent ? parent.width-24 : 1180)
    height: Math.min(760,parent ? parent.height-24 : 760)
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property bool picking: false
    property int page: 0
    property int colourBand: 0
    property int maskIndex: 0
    property bool overlay: false
    property bool radial: true
    readonly property var mask: Raw.settings.masks[maskIndex]
    function chooseMask(i) {
        maskIndex=i
        if(mask)radial=mask.radial
        if(!mask)overlay=false
        Raw.showMask(overlay ? i : -1)
    }
    onPageChanged: {
        picking=false
        pickNote.visible=false
        settingsScroll.contentY=0
        if(page!==5) Raw.fitPreview()
        if(page===6) chooseMask(Math.min(maskIndex,Raw.settings.masks.length))
        else {overlay=false;Raw.showMask(-1)}
    }
    function show() {
        picking=false;page=0;maskIndex=0;overlay=false;radial=true
        lensQuery.text="";lensError.visible=false;open()
        contentItem.forceActiveFocus(Qt.PopupFocusReason)
    }
    function apply() { Raw.apply() }
    function cancel() { Raw.cancel() }
    onClosed: if(Raw.active)Raw.cancel()
    Connections {
        target: Raw
        function onRequested() { if(!dlg.opened)dlg.show() }
        function onChanged() { if(!Raw.active && dlg.opened)dlg.close() }
    }
    background: Rectangle {color:Theme.panelBg;radius:4;border.color:Theme.border}

    component Section: Text {
        Layout.fillWidth:true;Layout.topMargin:6
        color:Theme.textPrimary;font.pixelSize:Theme.fsLabel;font.bold:true
    }
    component Control: SliderField {
        property string key: ""
        Layout.fillWidth:true
        objectName: "raw_"+key
        enabled: Raw.ready
        from:-100;to:100;origin:0;decimals:0;labelWidth:92
        value: Raw.settings[key] === undefined ? 0 : Raw.settings[key]
        onEdited: (v) => Raw.set(key,v)
    }

    component Note: Text {
        Layout.fillWidth:true;wrapMode:Text.WordWrap
        color:Theme.textMuted;font.pixelSize:Theme.fsLabel
    }
    component MaskSlider: SliderField {
        property string key: ""
        objectName: "rawMask_"+key
        Layout.fillWidth:true
        from:-100;to:100;origin:0;decimals:0;labelWidth:92
        value: dlg.mask ? dlg.mask[key] : 0
        onEdited: v => Raw.setMask(dlg.maskIndex,key,v)
    }
    component MixerControl: SliderField {
        property string key: "hue"
        objectName: "rawMixer_" + key
        Layout.fillWidth: true; enabled: Raw.ready
        labelWidth: 92; from: key === "hue" ? -30 : -100; to: -from
        origin: 0; decimals: 0
        value: Raw.settings.mixer[dlg.colourBand][key]
        onEdited: value => Raw.setMixer(dlg.colourBand, key, value)
    }

    contentItem: ColumnLayout {
        spacing: 10
        Keys.onEscapePressed: dlg.cancel()
        Keys.onReturnPressed: event => { if(!event.isAutoRepeat && Raw.ready)dlg.apply() }
        Keys.onEnterPressed: event => { if(!event.isAutoRepeat && Raw.ready)dlg.apply() }
        RowLayout {
            Layout.fillWidth:true
            Text {text:qsTr("RAW");color:Theme.textPrimary;font.pixelSize:Theme.fsHeading;font.bold:true}
            Text {objectName:"rawFileName";text:Raw.fileName;color:Theme.textSecondary;font.pixelSize:Theme.fsLabel;elide:Text.ElideMiddle;Layout.fillWidth:true}
        }
        RowLayout {
            Layout.fillWidth:true;Layout.fillHeight:true;spacing:14
            Rectangle {
                Layout.fillWidth:true;Layout.fillHeight:true;Layout.minimumWidth:420
                color:Theme.controlBg;border.color:Theme.border
                Image {
                    id: preview
                    objectName: "rawPreview"
                    anchors.fill:parent;anchors.margins:8
                    fillMode:Raw.settings.inspecting ? Image.Pad : Image.PreserveAspectFit;smooth:!Raw.settings.inspecting;cache:false;asynchronous:false
                    source: Raw.ready ? "image://rawpreview/"+Raw.revision : ""
                }
                MouseArea {
                    id: gesture
                    objectName: "rawGesture"
                    anchors.centerIn: preview
                    width: preview.paintedWidth; height: preview.paintedHeight
                    enabled: Raw.ready && (dlg.picking || dlg.page >= 4)
                    cursorShape: Raw.settings.inspecting ? Qt.ArrowCursor : Qt.CrossCursor
                    clip: true
                    property real sx: 0
                    property real sy: 0
                    property real ex: 0
                    property real ey: 0
                    property real distance: Math.hypot(ex-sx,ey-sy)
                    onPressed: mouse => {
                        sx=ex=mouse.x; sy=ey=mouse.y
                        pickNote.visible=false
                    }
                    onPositionChanged: mouse => {
                        ex=Math.max(0,Math.min(width,mouse.x))
                        ey=Math.max(0,Math.min(height,mouse.y))
                    }
                    onReleased: mouse => {
                        ex=Math.max(0,Math.min(width,mouse.x))
                        ey=Math.max(0,Math.min(height,mouse.y))
                        const u=sx/width, v=sy/height
                        if(dlg.picking) {
                            pickNote.visible=!Raw.pickNeutral(u,v)
                            dlg.picking=false
                        } else if(dlg.page===4 && distance>3) {
                            Raw.crop(u,v,ex/width,ey/height)
                        } else if(dlg.page===5) {
                            if(Raw.settings.inspecting) Raw.fitPreview()
                            else Raw.inspectDetail(u,v)
                        } else if(dlg.page===6 && distance>3) {
                            const index=dlg.maskIndex
                            Raw.drawMask(index,dlg.radial,u,v,ex/width,ey/height)
                            if(index<Raw.settings.masks.length) dlg.chooseMask(index)
                        }
                    }
                    Rectangle {
                        visible: gesture.pressed && dlg.page===4
                        x: Math.min(gesture.sx,gesture.ex); y: Math.min(gesture.sy,gesture.ey)
                        width: Math.abs(gesture.sx-gesture.ex); height: Math.abs(gesture.sy-gesture.ey)
                        color: "#22777777"; border.color: "white"
                    }
                    Rectangle {
                        visible: gesture.pressed && dlg.page===6 && dlg.radial
                        x: gesture.sx-gesture.distance; y: gesture.sy-gesture.distance
                        width: gesture.distance*2; height: width; radius: width/2
                        color: "#33ff3030"; border.color: "white"
                    }
                    Rectangle {
                        visible: gesture.pressed && dlg.page===6
                        x: gesture.sx; y: gesture.sy
                        width: gesture.distance; height: 2; color: "white"
                        transformOrigin: Item.Left
                        rotation: Math.atan2(gesture.ey-gesture.sy,gesture.ex-gesture.sx)*180/Math.PI
                    }
                }
                Rectangle {
                    objectName: "rawLoading"
                    visible: Raw.busy
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 24, 320)
                    height: rawStatus.implicitHeight + 32
                    color: Theme.panelBg; border.color: Theme.borderStrong
                    ColumnLayout {
                        id: rawStatus
                        anchors.fill: parent; anchors.margins: 16
                        spacing: 10
                        Text {
                            Layout.fillWidth: true
                            text: Documents.loadingStage || qsTr("Reading camera RAW…")
                            elide: Text.ElideRight
                            color: Theme.textPrimary; font.pixelSize: Theme.fsHeading
                        }
                        ProgressBar {
                            Layout.fillWidth: true
                            indeterminate: visible
                            Accessible.name: qsTr("Opening %1").arg(Raw.fileName)
                        }
                    }
                }
                Text {
                    id: pickNote
                    anchors.bottom:parent.bottom;anchors.horizontalCenter:parent.horizontalCenter;anchors.bottomMargin:12
                    visible:false;color:Theme.textPrimary;font.pixelSize:Theme.fsLabel
                    text:qsTr("That spot is clipped or too dark to balance from. Pick a mid-tone that should be neutral.")
                }
            }
            ColumnLayout {
                Layout.preferredWidth:340;Layout.maximumWidth:340;Layout.fillHeight:true;spacing:6
                SegmentedControl {
                    objectName: "rawPages"
                    Layout.fillWidth: true
                    labels: [qsTr("Basic"), qsTr("Curve"), qsTr("Mixer")]
                    currentIndex: dlg.page<3 ? dlg.page : -1
                    onActivated: index => dlg.page = index
                }
                SegmentedControl {
                    objectName: "rawSpatialPages"
                    Layout.fillWidth: true
                    labels: [qsTr("Optics"),qsTr("Crop"),qsTr("Detail"),qsTr("Masks")]
                    currentIndex: dlg.page-3
                    onActivated: index => dlg.page = index+3
                }
                Flickable {
                    id: settingsScroll
                    objectName: "rawSettingsScroll"
                    Layout.fillWidth: true; Layout.fillHeight: true
                    clip: true; contentWidth: width; contentHeight: settingsColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    ColumnLayout {
                        id: settingsColumn
                        width: settingsScroll.width - 12
                        spacing: 8
                        ColumnLayout {
                            visible: dlg.page === 0
                            Layout.fillWidth: true
                            Section {text:qsTr("White balance")}
                            RowLayout {
                                Layout.fillWidth:true
                                SegmentedControl {
                                    objectName:"rawBalanceMode"
                                    enabled:Raw.ready
                                    labels:[qsTr("As shot"),qsTr("Custom")]
                                    currentIndex:Raw.settings.asShot ? 0 : 1
                                    onActivated:(i)=>Raw.setAsShot(i===0)
                                }
                                Item {Layout.fillWidth:true}
                                DlgButton {objectName:"rawPick";label:dlg.picking ? qsTr("Click a neutral…") : qsTr("Pick neutral");enabled:Raw.ready
                                    onClicked:{pickNote.visible=false;dlg.picking=!dlg.picking}}
                            }
                            Control {key:"temperature";label:qsTr("Temperature");tooltip:qsTr("White balance: lower values make the picture cooler (bluer), higher values warmer (yellower).");from:2000;to:25000;origin:from;suffix:"K"}
                            Control {key:"tint";label:qsTr("Tint");tooltip:qsTr("White balance: negative values add green, positive values add magenta.");from:-150;to:150}
                            Section {text:qsTr("Tone")}
                            Control {key:"exposure";label:qsTr("Exposure");tooltip:qsTr("Overall brightness, in stops: +1 doubles the light, -1 halves it.");from:-5;to:5;decimals:2}
                            Control {key:"contrast";label:qsTr("Contrast");tooltip:qsTr("Spreads the midtones apart or draws them together.")}
                            Control {key:"highlights";label:qsTr("Highlights");tooltip:qsTr("Darkens or brightens the bright areas; lower it to bring back detail in a sky.")}
                            Control {key:"shadows";label:qsTr("Shadows");tooltip:qsTr("Brightens or darkens the dark areas; raise it to open up detail in shade.")}
                            Control {key:"whites";label:qsTr("Whites");tooltip:qsTr("Sets where the brightest tones clip to white.")}
                            Control {key:"blacks";label:qsTr("Blacks");tooltip:qsTr("Sets where the darkest tones clip to black.")}
                            Section {text:qsTr("Colour")}
                            Control {key:"vibrance";label:qsTr("Vibrance");tooltip:qsTr("Raises the saturation of muted colours more than colours that are already strong, sparing skin tones.")}
                            Control {key:"saturation";label:qsTr("Saturation");tooltip:qsTr("Raises or lowers the intensity of every colour equally.")}
                        }
                        ColumnLayout {
                            visible: dlg.page === 1
                            Layout.fillWidth: true
                            Section {text: qsTr("Tone curve")}
                            RawToneCurve {
                                Layout.fillWidth: true
                                enabled: Raw.ready
                                points: Raw.settings.curve
                                onEdited: (index, value) => Raw.setCurvePoint(index, value)
                            }
                            Text {
                                Layout.fillWidth: true; wrapMode: Text.WordWrap
                                text: qsTr("Drag a point or type its output. Use the arrow keys for fine adjustments.")
                                color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                            }
                            DlgButton {objectName: "rawResetCurve"; label: qsTr("Reset curve"); enabled: Raw.ready; onClicked: Raw.resetCurve()}
                        }
                        ColumnLayout {
                            visible: dlg.page === 2
                            Layout.fillWidth: true
                            Section {text: qsTr("Colour mixer")}
                            DarkCombo {
                                objectName: "rawColourBand"
                                Layout.fillWidth: true
                                model: [qsTr("Reds"), qsTr("Oranges"), qsTr("Yellows"), qsTr("Greens"), qsTr("Aquas"), qsTr("Blues"), qsTr("Purples"), qsTr("Magentas")]
                                currentIndex: dlg.colourBand
                                onActivated: index => dlg.colourBand = index
                            }
                            MixerControl {key: "hue"; label: qsTr("Hue")}
                            MixerControl {key: "saturation"; label: qsTr("Saturation")}
                            MixerControl {key: "luminance"; label: qsTr("Luminance")}
                            DlgButton {objectName: "rawResetMixer"; label: qsTr("Reset mixer"); enabled: Raw.ready; onClicked: Raw.resetMixer()}
                        }
                        ColumnLayout {
                            visible: dlg.page===3
                            Layout.fillWidth: true
                            enabled: Raw.ready
                            Section {text: qsTr("Lens profile")}
                            SearchField {
                                id: lensQuery
                                objectName: "rawLensSearch"
                                Layout.fillWidth: true
                                placeholder: qsTr("Search lenses by model")
                            }
                            DarkCombo {
                                id: lenses
                                objectName: "rawLensProfiles"
                                Layout.fillWidth: true
                                model: Raw.ready && dlg.page===3 ? Raw.lensProfiles(lensQuery.text) : []
                                currentIndex: count ? 0 : -1
                            }
                            Note {
                                text: lensError.visible ? "" : Raw.settings.profile.length ?
                                    qsTr("Using %1").arg(Raw.settings.profile) : lenses.count ?
                                    qsTr("Apply the available distortion, vignetting and colour fringe corrections.") :
                                    qsTr("No matching profile. Search by lens model or adjust manually.")
                            }
                            Note {
                                id: lensError
                                visible: false
                                text: qsTr("This profile lacks calibration for the camera settings. Try a different lens or adjust manually.")
                            }
                            RowLayout {
                                DlgButton {
                                    label: qsTr("Apply profile"); enabled: lenses.currentIndex>=0
                                    onClicked: lensError.visible=!Raw.selectLens(lenses.currentText)
                                }
                                DlgButton {
                                    label: qsTr("Clear profile"); enabled: Raw.settings.profile.length>0
                                    onClicked: {Raw.selectLens("");lensError.visible=false}
                                }
                            }
                            Section {text: qsTr("Manual corrections")}
                            Control {key:"distortion";label:qsTr("Distortion")}
                            Control {key:"vignette";label:qsTr("Vignetting")}
                            Control {key:"redFringe";label:qsTr("Red fringe")}
                            Control {key:"blueFringe";label:qsTr("Blue fringe")}
                            DlgButton {label:qsTr("Reset optics");onClicked:{Raw.resetSpatial("optics");lensError.visible=false}}
                        }
                        ColumnLayout {
                            visible: dlg.page===4
                            Layout.fillWidth: true
                            enabled: Raw.ready
                            Section {text: qsTr("Rotate and straighten")}
                            RowLayout {
                                DlgButton {objectName:"rawRotateLeft";label:qsTr("90° left");onClicked:Raw.rotate(-1)}
                                DlgButton {objectName:"rawRotateRight";label:qsTr("90° right");onClicked:Raw.rotate(1)}
                            }
                            Control {key:"angle";label:qsTr("Angle");from:-45;to:45;decimals:2;suffix:"°"}
                            Section {text: qsTr("Crop")}
                            Note {text: qsTr("Drag a rectangle on the photo or trim each edge by a percentage. Straightening fills the frame.")}
                            Control {key:"left";label:qsTr("Left");from:0;to:99-Raw.settings.right;decimals:2;suffix:"%"}
                            Control {key:"right";label:qsTr("Right");from:0;to:99-Raw.settings.left;decimals:2;suffix:"%"}
                            Control {key:"top";label:qsTr("Top");from:0;to:99-Raw.settings.bottom;decimals:2;suffix:"%"}
                            Control {key:"bottom";label:qsTr("Bottom");from:0;to:99-Raw.settings.top;decimals:2;suffix:"%"}
                            Section {text: Raw.ready ? qsTr("%1 × %2 pixels").arg(Raw.settings.width).arg(Raw.settings.height) : ""}
                            DlgButton {label:qsTr("Reset crop and rotation");onClicked:Raw.resetSpatial("crop")}
                        }
                        ColumnLayout {
                            visible: dlg.page===5
                            Layout.fillWidth: true
                            enabled: Raw.ready
                            Section {text: qsTr("Sharpening")}
                            Note {text: Raw.settings.inspecting ? qsTr("Full resolution. Click to fit the photo again.") :
                                 qsTr("Click the photo to inspect detail at full resolution.")}
                            Control {key:"sharpen";label:qsTr("Amount");from:0;to:150}
                            Control {key:"radius";label:qsTr("Radius");from:0.5;to:3;origin:1;decimals:1;suffix:" px"}
                            Control {key:"masking";label:qsTr("Masking");from:0}
                            Section {text: qsTr("Noise reduction")}
                            Control {key:"lumaNoise";label:qsTr("Luminance");from:0}
                            Control {key:"colourNoise";label:qsTr("Colour");from:0}
                            DlgButton {label:qsTr("Reset detail");onClicked:Raw.resetSpatial("detail")}
                        }
                        ColumnLayout {
                            visible: dlg.page===6
                            Layout.fillWidth: true
                            enabled: Raw.ready
                            Section {text: qsTr("Local adjustments")}
                            DarkCombo {
                                id: masks
                                objectName: "rawMasks"
                                Layout.fillWidth: true
                                // Changing a slider refreshes Raw.settings. Preserve the
                                // selection while ComboBox installs a new list of labels.
                                readonly property string kinds: Raw.settings.masks.map(m=>m.radial ? "R" : "L").join("")
                                model: {
                                    const list=kinds.split("").map((kind,i)=>kind==="R" ? qsTr("Radial %1").arg(i+1) : qsTr("Linear %1").arg(i+1))
                                    if(list.length<16)list.push(qsTr("New mask"))
                                    return list
                                }
                                function syncIndex() { currentIndex=dlg.maskIndex }
                                onModelChanged: Qt.callLater(syncIndex)
                                Connections {target: dlg; function onMaskIndexChanged(){masks.syncIndex()} }
                                onActivated: i => dlg.chooseMask(i)
                            }
                            SegmentedControl {
                                labels: [qsTr("Radial"),qsTr("Linear")]
                                currentIndex: dlg.radial ? 0 : 1
                                onActivated: i => dlg.radial=i===0
                            }
                            Note {text: dlg.radial ? qsTr("Drag from the centre to the edge. Select New mask to add another adjustment.") :
                                                    qsTr("Drag from full effect to zero. Select New mask to add another adjustment.")}
                            ColumnLayout {
                                enabled: !!dlg.mask
                                Layout.fillWidth: true
                                RowLayout {
                                    DlgButton {label:dlg.overlay ? qsTr("Hide mask") : qsTr("Show mask")
                                        onClicked:{dlg.overlay=!dlg.overlay;Raw.showMask(dlg.overlay ? dlg.maskIndex : -1)}}
                                    DlgButton {label:dlg.mask && dlg.mask.invert ? qsTr("Uninvert") : qsTr("Invert")
                                        onClicked:Raw.setMask(dlg.maskIndex,"invert",dlg.mask.invert ? 0 : 1)}
                                    DlgButton {label:qsTr("Delete");onClicked:{
                                        Raw.removeMask(dlg.maskIndex)
                                        dlg.chooseMask(Math.max(0,Math.min(dlg.maskIndex,Raw.settings.masks.length-1)))
                                    }}
                                }
                                MaskSlider {key:"feather";label:qsTr("Feather");from:0}
                                MaskSlider {key:"exposure";label:qsTr("Exposure");from:-5;to:5;decimals:2}
                                MaskSlider {key:"contrast";label:qsTr("Contrast")}
                                MaskSlider {key:"saturation";label:qsTr("Saturation")}
                                MaskSlider {key:"warmth";label:qsTr("Warmth")}
                            }
                        }
                    }
                }
                Text {objectName:"rawCameraInfo";Layout.fillWidth:true;wrapMode:Text.WordWrap;text:Raw.cameraInfo;color:Theme.textMuted;font.pixelSize:Theme.fsLabel}
            }
        }
        Text {objectName:"rawError";Layout.fillWidth:true;visible:Raw.error.length>0;text:Raw.error;color:Theme.textPrimary;wrapMode:Text.WordWrap;font.pixelSize:Theme.fsLabel}
        RowLayout {
            Layout.fillWidth:true
            DlgButton {objectName:"rawReset";label:qsTr("Reset");enabled:Raw.ready;onClicked:{Raw.reset();dlg.chooseMask(0);lensError.visible=false}}
            Item {Layout.fillWidth:true}
            DlgButton {objectName:"rawCancel";label:qsTr("Cancel");onClicked:dlg.cancel()}
            DlgButton {objectName:"rawApply";primary:true;enabled:Raw.ready;onClicked:dlg.apply()
                label:Raw.editing ? qsTr("Update") : qsTr("Open")}
        }
    }
}
