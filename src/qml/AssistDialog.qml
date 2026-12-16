import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs
import "ui"

C.Popup {
    id: dlg
    objectName: "assistDialog"
    modal: true
    focus: true
    dim: false
    padding: compact ? 12 : 18
    closePolicy: C.Popup.CloseOnEscape
    width: Math.min(792, parent ? parent.width - 24 : 792)
    height: Math.min(712, parent ? parent.height - 24 : 712)
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0

    property string action: ""
    property alias path: location.text
    property alias prompt: instruction.text
    property string recipe: ""
    property string original: ""
    property int leftPx: 0
    property int rightPx: 0
    property int topPx: 0
    property int bottomPx: 0
    property bool installing: false
    readonly property bool compact: height < 620
    readonly property bool editing: action === "edit"
    readonly property bool extending: action === "extend"
    readonly property bool generating: action === "generate"
    readonly property bool available: Engine.hasImage && canGenerate
    readonly property bool canGenerate: !Engine.busy && !Engine.quickMask && !Engine.filterActive &&
                                       !Engine.styleActive && !Engine.textEditing && !Documents.active
    readonly property int outWidth: Engine.docWidth + leftPx + rightPx
    readonly property int outHeight: Engine.docHeight + topPx + bottomPx
    readonly property bool validMargins: outWidth > 0 && outHeight > 0 && outWidth <= 32768 && outHeight <= 32768 &&
        outWidth * outHeight <= 32000000 && leftPx + rightPx + topPx + bottomPx > 0
    readonly property var choices: {
        const rows = []
        for (const item of Assist.models) {
            if (!generating && !item.edit) continue
            rows.push({ id:item.id, label:item.name + (item.installed ? "" : item.pending ? qsTr(" · Installing") : qsTr(" · Download")),
                        vulkan:item.vulkan, installed:item.installed, gib:item.gib, pending:item.pending,
                        failed:item.failed, percent:item.percent })
        }
        if (extending) rows.push({id:"lama", label:qsTr("AI Fill · LaMa"), installed:true})
        if (!rows.length) rows.push({id:"", label:Assist.searching ? qsTr("Looking for models…") : qsTr("No compatible model"), installed:false})
        if (!extending && Engine.hasImage) rows.push({id:"custom", label:qsTr("Custom program…"), installed:true})
        return rows
    }
    readonly property int selectedIndex: Math.max(0, choices.findIndex(row => row.id === recipe))
    readonly property var current: choices[selectedIndex]
    readonly property bool custom: current.id === "custom"
    readonly property bool lama: current.id === "lama"
    readonly property bool needsInstall: current.id !== "" && !current.installed
    Timer {
        running: dlg.visible && !!dlg.current.pending && !Assist.running
        interval: 4000
        repeat: true
        onTriggered: {
            if (!Assist.searching) {
                dlg.recipe = dlg.current.id
                Assist.discover()
            }
        }
    }
    readonly property var sizes: {
        const rows = [
            {label:qsTr("New image · Square  1024 × 1024"), w:1024, h:1024},
            {label:qsTr("New image · Landscape  1216 × 832"), w:1216, h:832},
            {label:qsTr("New image · Portrait  832 × 1216"), w:832, h:1216},
            {label:qsTr("New image · Wide  1344 × 768"), w:1344, h:768},
            {label:qsTr("New image · Tall  768 × 1344"), w:768, h:1344}
        ]
        if (Engine.hasImage) rows.unshift({label:qsTr("New layer · Current canvas  %1 × %2").arg(Engine.docWidth).arg(Engine.docHeight), w:0, h:0})
        return rows
    }
    readonly property var target: sizes[Math.max(0, output.currentIndex)] || sizes[0]
    readonly property bool newImage: generating && !custom && target.w > 0
    function invalidate() {
        if (!Assist.running && (Assist.ready || Assist.error)) Assist.cancel()
    }
    function setMargins(l, r, t, b) {
        invalidate()
        leftPx = l
        rightPx = r
        topPx = t
        bottomPx = b
    }
    function changeMargin(side, px) {
        const n = Math.min(32768, Math.max(0, Math.round(px)))
        if (side === 0) leftPx = n
        else if (side === 1) rightPx = n
        else if (side === 2) topPx = n
        else bottomPx = n
        invalidate()
    }
    function grow(horizontal) {
        const side = horizontal ? Engine.docWidth : Engine.docHeight
        const other = horizontal ? Engine.docHeight : Engine.docWidth
        const room = Math.min(32768, Math.floor(32000000 / Math.max(1, other))) - side
        const n = Math.min(Math.max(2, Math.round(side * 0.4)), Math.max(0,room))
        const a = Math.floor(n/2), b = n-a
        if (horizontal) setMargins(a,b,0,0)
        else setMargins(0,0,a,b)
    }
    function growAll() {
        const w = Engine.docWidth, h = Engine.docHeight
        const scale = Math.min(1.2, Math.sqrt(32000000 / (w*h)), 32768/w, 32768/h)
        const x = Math.max(0, Math.floor(scale*w)-w)
        const y = Math.max(0, Math.floor(scale*h)-h)
        setMargins(Math.floor(x/2),Math.ceil(x/2),Math.floor(y/2),Math.ceil(y/2))
    }
    function ratio(ratio) {
        const w = Math.max(0,Math.round(Engine.docHeight * ratio) - Engine.docWidth)
        const h = Math.max(0,Math.round(Engine.docWidth / ratio) - Engine.docHeight)
        if (!w && !h) growAll()
        else setMargins(Math.floor(w/2),Math.ceil(w/2),Math.floor(h/2),Math.ceil(h/2))
    }
    function show(operation, newImageOnly = false) {
        if ((!available && !(operation === "generate" && canGenerate)) || visible) return
        Assist.cancel()
        action = operation
        recipe = ""
        location.text = Assist.provider
        instruction.text = ""
        output.currentIndex = newImageOnly && Engine.hasImage ? 1 : 0
        original = generating ? "" : Assist.thumbnail()
        if (extending) grow(true)
        installing = false
        Assist.discover()
        open()
        if (!extending) instruction.forceActiveFocus()
    }
    function run() {
        if (custom) {
            Assist.start(action, path, prompt)
            return
        }
        Assist.startLocal(action, current.id, prompt, {newDocument:newImage, width:target.w, height:target.h,
                         left:leftPx, right:rightPx, top:topPx, bottom:bottomPx})
    }
    Connections {
        target: Assist
        function onChanged() {
            if (!dlg.visible) return
            if (Assist.error) status.Accessible.announce(Assist.error)
            else if (Assist.ready) status.Accessible.announce(qsTr("Preview ready. %1").arg(status.text))
        }
        function onCatalogChanged() {
            if (!Assist.searching) dlg.installing = false
        }
    }
    onClosed: {
        Assist.cancel()
        original = ""
        instruction.text = ""
    }
    component Caption: Text {
        Layout.fillWidth: true
        font.pixelSize: Theme.fsLabel
        color: Theme.textSecondary
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }
    component Entry: EntryField {
        id: entry
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        enabled: !Assist.running
        font.pixelSize: Theme.fsControl
        color: Theme.textPrimary
        selectByMouse: true
        placeholderTextColor: Theme.textMuted
        background: Rectangle {
            color: Theme.controlBg
            radius: Theme.rControl
            border.color: entry.activeFocus ? Theme.accent : Theme.border
        }
        onTextEdited: dlg.invalidate()
    }
    FileDialog {
        id: chooser
        title: qsTr("Choose a Trusted Program")
        nameFilters: [qsTr("All files (*)")]
        onAccepted: {
            dlg.invalidate()
            location.text = decodeURIComponent(selectedFile.toString().replace(/^file:\/\//,""))
        }
    }
    background: Rectangle { radius: Theme.rPanel; color: Theme.panelBg; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        Component.onCompleted: parent.Accessible.name = Qt.binding(() => heading.text)
        spacing: dlg.compact ? 6 : 10
        RowLayout {
            Layout.fillWidth: true
            Caption {
                id: heading
                font.pixelSize: Theme.fsTitle
                color: Theme.textPrimary
                font.bold: true
                text: dlg.extending ? qsTr("AI Extend") : dlg.editing ? qsTr("Edit with Prompt") : qsTr("Generate Image")
            }
            Text {
                visible: !dlg.custom
                font.pixelSize: Theme.fsLabel
                color: Theme.textSecondary
                text: dlg.lama ? qsTr("Built in · Offline") : !dlg.current.installed ? qsTr("Local AI")
                    : qsTr("Local AI · GPU")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ComboField {
                id: picker
                objectName: "assistModel"
                tooltip: dlg.extending ? qsTr("Choose bundled LaMa for offline extension or a compatible local image model for prompt control.")
                          : qsTr("Choose an installed model or select a download. Custom program requires a local provider.")
                Layout.fillWidth: true
                Layout.minimumWidth: 80
                enabled: !Assist.running && !dlg.installing
                caption: qsTr("Model")
                model: dlg.choices
                textRole: "label"
                currentIndex: dlg.selectedIndex
                onActivated: index => {
                    dlg.invalidate()
                    dlg.recipe = dlg.choices[index].id
                }
            }
            DlgButton {
                objectName: "assistRefresh"
                tooltip: qsTr("Check local model availability again after installing or changing models.")
                label: qsTr("Refresh")
                enabled: !Assist.running && !Assist.searching
                onClicked: { dlg.invalidate(); Assist.discover() }
            }
            DlgButton {
                objectName: "assistInstall"
                tooltip: dlg.current.pending ? qsTr("Installation is in progress. Refresh to check availability.")
                          : qsTr("Request this model from the model manager. Check the download size and available space first.")
                visible: dlg.needsInstall
                label: dlg.current.pending ? (dlg.current.percent === undefined ? qsTr("Installing…")
                        : qsTr("Installing · %1%").arg(dlg.current.percent))
                    : dlg.current.failed ? qsTr("Retry")
                    : dlg.current.gib ? qsTr("Install %1 GiB").arg(dlg.current.gib) : qsTr("Install Model")
                enabled: !Assist.running && !Assist.searching && !dlg.current.pending
                onClicked: {
                    dlg.installing = true
                    dlg.recipe = dlg.current.id
                    Assist.discover(dlg.recipe)
                }
            }
        }
        Caption {
            visible: !dlg.custom && text.length > 0
            text: dlg.installing ? qsTr("Starting setup in the model manager…")
                : dlg.current.pending ? qsTr("The model is being installed. You can keep editing while it downloads.")
                : Assist.searching ? qsTr("Looking for compatible local models…")
                : Assist.catalogMessage ? Assist.catalogMessage
                : dlg.current.failed ? qsTr("Installation failed. Check disk space and the model manager, then retry.")
                : dlg.needsInstall ? qsTr("This model and its runtime download once. Your photos stay on this computer.")
                : ""
        }
        Caption {
            visible: dlg.custom
            text: dlg.editing ? qsTr("The program receives your prompt, the full visible image and an editing mask. It may send them online. Use a provider you trust.")
                  : qsTr("The program receives your prompt and canvas dimensions. It may send them online. Use a provider you trust.")
        }
        RowLayout {
            visible: dlg.custom
            Layout.fillWidth: true
            Entry {
                id: location
                placeholderText: qsTr("Local provider program")
                Accessible.name: placeholderText
            }
            DlgButton {
                label: qsTr("Browse…")
                tooltip: qsTr("Choose the executable for a trusted local image provider.")
                enabled: !Assist.running
                onClicked: chooser.open()
            }
        }
        ComboField {
            id: output
            objectName: "assistOutput"
            tooltip: qsTr("Choose a new picture size or a layer at the current canvas size when a document is open.")
            visible: dlg.generating && !dlg.custom
            enabled: !Assist.running
            Layout.fillWidth: true
            caption: qsTr("Output")
            model: dlg.sizes
            textRole: "label"
            onActivated: dlg.invalidate()
        }
        RowLayout {
            Layout.fillWidth: true
            visible: dlg.extending
            enabled: !Assist.running
            spacing: 6
            DlgButton { label:qsTr("Wider"); tooltip:qsTr("Add space on the left and right. This resets the top and bottom margins."); onClicked:dlg.grow(true) }
            DlgButton { label:qsTr("Taller"); tooltip:qsTr("Add space above and below. This resets the left and right margins."); onClicked:dlg.grow(false) }
            DlgButton { objectName:"assistAllSides"; label:qsTr("All sides"); tooltip:qsTr("Add space on all four sides."); onClicked:dlg.growAll() }
            DlgButton { objectName:"assistSquare"; label:qsTr("Square"); tooltip:qsTr("Extend the shorter dimension to make a square."); onClicked:dlg.ratio(1) }
            DlgButton { label:"16:9"; tooltip:qsTr("Expand the canvas to a 16:9 ratio. If it already fits, extend all sides."); onClicked:dlg.ratio(16/9) }
            DlgButton { label:"9:16"; tooltip:qsTr("Expand the canvas to a 9:16 ratio. If it already fits, extend all sides."); onClicked:dlg.ratio(9/16) }
            Item { Layout.fillWidth:true }
            DlgButton { objectName:"assistReset"; label:qsTr("Reset"); tooltip:qsTr("Set all four extension margins to zero."); onClicked:dlg.setMargins(0,0,0,0) }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: dlg.extending
            enabled: !Assist.running
            spacing: 12
            Repeater {
                model: [qsTr("Left"), qsTr("Right"), qsTr("Top"), qsTr("Bottom")]
                delegate: RowLayout {
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true
                    spacing: 6
                    Text {
                        text: modelData
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fsLabel
                    }
                    ValueField {
                        objectName: "assistMargin" + index
                        tooltip: qsTr("Set the number of new pixels on this side of the picture.")
                        Layout.fillWidth: true
                        Layout.minimumWidth: 70
                        label: modelData
                        decimals: 0
                        from: 0
                        to: 32768
                        suffix: "px"
                        value: [dlg.leftPx,dlg.rightPx,dlg.topPx,dlg.bottomPx][index]
                        onEdited: v => dlg.changeMargin(index,v)
                    }
                }
            }
        }
        C.ScrollView {
            id: promptBox
            visible: !dlg.lama
            Layout.fillWidth: true
            Layout.preferredHeight: Math.ceil(Theme.hControl * (dlg.compact ? 1.8 : 2.45))
            clip: true
            C.ScrollBar.horizontal.policy: C.ScrollBar.AlwaysOff
            C.TextArea {
                id: instruction
                objectName: "assistPrompt"
                placeholderText: dlg.extending ? qsTr("Optional · Describe what to add beyond the edges")
                               : dlg.editing ? qsTr("Describe the change") : qsTr("Describe the new image")
                Accessible.name: placeholderText
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsControl
                textFormat: TextEdit.PlainText
                color: Theme.textPrimary
                placeholderTextColor: Theme.textMuted
                padding: Theme.s2
                rightPadding: Theme.s3
                readOnly: Assist.running
                wrapMode: TextEdit.Wrap
                selectByMouse: true
                KeyNavigation.tab: runButton
                onTextChanged: if (dlg.visible) dlg.invalidate()
                Keys.onPressed: ev => {
                    if ((ev.key === Qt.Key_Enter || ev.key === Qt.Key_Return) && (ev.modifiers & Qt.ControlModifier)) {
                        ev.accepted = true
                        if (runButton.enabled) dlg.run()
                    }
                }
                background: Rectangle {
                    color: Theme.controlBg
                    radius: Theme.rControl
                    border.color: instruction.activeFocus ? Theme.accent : Theme.border
                }
            }
        }
        Rectangle {
            id: viewport
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 54
            color: Theme.controlBg
            radius: Theme.rControl
            clip: true
            Item {
                id: frame
                objectName: "assistFrame"
                visible: !Assist.ready && !Assist.running && !dlg.generating
                anchors.centerIn: parent
                readonly property real factor: Math.max(0.0001, Math.min((viewport.width-36) / Math.max(1, fullW),
                                                                         (viewport.height-36) / Math.max(1, fullH)))
                readonly property int fullW: dlg.extending ? dlg.outWidth : Engine.docWidth
                readonly property int fullH: dlg.extending ? dlg.outHeight : Engine.docHeight
                width: fullW * factor
                height: fullH * factor
                Image {
                    anchors.fill: parent
                    visible: dlg.extending
                    source: "ui/checkerboard.svg"
                    fillMode: Image.Tile
                    opacity: 0.4
                }
                Image {
                    source: dlg.original
                    x: dlg.extending ? dlg.leftPx * frame.factor : 0
                    y: dlg.extending ? dlg.topPx * frame.factor : 0
                    width: Engine.docWidth * frame.factor
                    height: Engine.docHeight * frame.factor
                    cache: false
                }
                Rectangle {
                    visible: dlg.extending
                    anchors.fill: parent
                    border.color: Theme.accent
                    color: "transparent"
                }
                Repeater {
                    model: dlg.extending ? 4 : 0
                    delegate: Rectangle {
                        id: grip
                        required property int index
                        objectName: "assistGrip" + index
                        readonly property bool horizontal: index < 2
                        width: horizontal ? 7 : 28
                        height: horizontal ? 28 : 7
                        radius: 3
                        color: dragger.containsMouse || dragger.pressed ? Theme.textPrimary : Theme.accent
                        x: (index === 0 ? 0 : index === 1 ? frame.width : frame.width/2) - width/2
                        y: (index === 2 ? 0 : index === 3 ? frame.height : frame.height/2) - height/2
                        MouseArea {
                            id: dragger
                            anchors.fill: parent
                            anchors.margins: -6
                            hoverEnabled: true
                            cursorShape: grip.horizontal ? Qt.SizeHorCursor : Qt.SizeVerCursor
                            property point start
                            property real scaleAtPress
                            property int initial
                            onPressed: ev => {
                                start = mapToItem(viewport,ev.x,ev.y)
                                scaleAtPress = frame.factor
                                initial = [dlg.leftPx,dlg.rightPx,dlg.topPx,dlg.bottomPx][grip.index]
                            }
                            onPositionChanged: ev => {
                                if (!pressed) return
                                const now = mapToItem(viewport,ev.x,ev.y)
                                const offset = grip.horizontal ? now.x-start.x : now.y-start.y
                                dlg.changeMargin(grip.index, initial + (grip.index % 2 ? 1 : -1) * offset / scaleAtPress)
                            }
                        }
                    }
                }
            }
            Image {
                objectName: "assistPreviewImage"
                anchors.fill: parent
                anchors.margins: 6
                source: Assist.preview
                cache: false
                fillMode: Image.PreserveAspectFit
                Accessible.role: Accessible.Graphic
                Accessible.name: dlg.extending ? qsTr("Extended image preview") : qsTr("Generated image preview")
            }
            Caption {
                anchors.centerIn: parent
                width: parent.width - 40
                horizontalAlignment: Text.AlignHCenter
                visible: !Assist.ready && (Assist.running || dlg.generating)
                text: Assist.running ? Assist.progress || qsTr("Preparing preview…")
                    : qsTr("Enter a prompt and choose Preview.")
            }
        }
        Caption {
            id: status
            Accessible.role: Accessible.StaticText
            readonly property bool longPrompt: !dlg.lama && instruction.length > 4096
            color: Assist.error || longPrompt || (dlg.extending && !dlg.validMargins) ? Theme.danger : Theme.textSecondary
            text: longPrompt ? qsTr("Shorten the prompt to 4,096 characters or fewer.") : Assist.error || (dlg.extending ?
                  (!dlg.validMargins ? qsTr("Grow at least one edge. The result can be up to 32 megapixels and 32,768 pixels per side.")
                   : qsTr("%1 × %2 px · %3").arg(dlg.outWidth).arg(dlg.outHeight).arg(Assist.ready ?
                     qsTr("Apply adds the new edges on a separate layer.") : qsTr("Drag an edge or enter the margins in pixels.")))
                : dlg.newImage ? qsTr("Apply opens a new, unsaved document.")
                : dlg.editing && Engine.selectionPresent ? qsTr("Apply adds a new layer limited to the current selection.")
                : qsTr("Apply adds a new layer over the canvas."))
        }
        RowLayout {
            Layout.fillWidth: true
            DlgButton {
                id: runButton
                objectName: "assistRun"
                tooltip: !dlg.current.id ? qsTr("Check Help → Local AI Setup for compatible models, then refresh the list.")
                          : dlg.needsInstall ? qsTr("Install the selected model and refresh the list to enable preview.")
                          : dlg.custom && !location.text.trim() ? qsTr("Choose a local provider program first.")
                          : dlg.extending && !dlg.validMargins ? qsTr("Add space on at least one side and check the result size.")
                          : !dlg.extending && !instruction.text.trim() ? qsTr("Enter a prompt to enable preview.")
                          : qsTr("Make a preview without changing the picture. Apply keeps the result.")
                label: Assist.ready && !dlg.lama ? qsTr("Try Again") : qsTr("Preview")
                enabled: dlg.canGenerate && !Assist.running && !status.longPrompt && (dlg.custom ?
                         location.text.trim().length > 0 : !Assist.searching && dlg.current.installed) &&
                         (dlg.extending ? dlg.validMargins : instruction.text.trim().length > 0)
                onClicked: dlg.run()
            }
            Caption {
                visible: Assist.ready && Assist.progress.length > 0
                text: Assist.progress
            }
            Item { Layout.fillWidth: true }
            DlgButton {
                objectName: "assistCancel"
                tooltip: Assist.running ? qsTr("Stop processing this preview.")
                          : qsTr("Discard the preview and return to the editor.")
                label: Assist.running ? qsTr("Stop") : qsTr("Cancel")
                onClicked: { if (Assist.running) Assist.cancel(); else dlg.close() }
            }
            DlgButton {
                objectName: "assistApply"
                tooltip: !Assist.ready ? qsTr("Create a preview before applying.")
                          : dlg.newImage ? qsTr("Open the result as a new document.")
                          : dlg.extending ? qsTr("Enlarge the canvas and put the new background on a separate layer.")
                          : qsTr("Add the result as a new layer. Ctrl+Z reverses the change.")
                label: qsTr("Apply")
                primary: true
                enabled: dlg.canGenerate && Assist.ready
                onClicked: if (Assist.apply()) dlg.close()
            }
        }
    }
}
