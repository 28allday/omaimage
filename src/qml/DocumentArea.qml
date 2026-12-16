import QtQuick
import "ui"
import Omaimage

Rectangle {
    id: area
    color: Theme.pasteboard
    property alias canvas: canvas
    property alias textEditor: textOverlay
    property bool rulersVisible: true
    signal openRequested()

    readonly property bool canOpenMenu: canvas.hasImage && !canvas.pointerDown && !canvas.filterPick
                                        && !Engine.busy && !Engine.filterActive && !Engine.styleActive && !Documents.active
    function menuKey(e) {
        return canOpenMenu && (e.key === Qt.Key_Menu || (e.key === Qt.Key_F10 && e.modifiers === Qt.ShiftModifier))
    }
    function showMenu(p) {
        if (!canOpenMenu) return
        if (Engine.textEditing) {
            textMenu.popup(canvas, p.x, p.y)
        } else {
            canvas.forceActiveFocus(Qt.MouseFocusReason)
            toolPopup.showAt(p)
        }
    }

    readonly property bool toolbarOptionsOpen: toolPopup.visible && !!toolPopup.toolbar
    function showToolOptions(toolbar, cell) {
        if (cell && !Engine.busy && !Engine.filterActive && !Engine.styleActive && !Documents.active)
            toolPopup.showBeside(toolbar, cell)
    }
    CanvasToolPopup { id: toolPopup; canvas: area.canvas }
    StyledMenu {
        id: textMenu
        objectName: "canvasTextMenu"
        modal: true
        dim: false
        readonly property bool hasSelection: textOverlay.selectionStart !== textOverlay.selectionEnd
        SMenuItem { text: qsTr("Cut"); enabled: textMenu.hasSelection; onTriggered: textOverlay.cut() }
        SMenuItem { text: qsTr("Copy"); enabled: textMenu.hasSelection; onTriggered: textOverlay.copy() }
        SMenuItem { text: qsTr("Paste"); enabled: textOverlay.canPaste; onTriggered: textOverlay.paste() }
        SMenuItem { text: qsTr("Select All"); onTriggered: textOverlay.selectAll() }
        MenuSep {}
        SMenuItem { text: qsTr("Finish Editing"); onTriggered: textOverlay.commit() }
        SMenuItem { text: qsTr("Cancel Editing"); onTriggered: { Engine.textEditCancelled(); canvas.forceActiveFocus() } }
    }

    // Qt reports printable symbols for layout-specific shifted/AltGr keys.
    // Resolve the existing default action only; remapped keys stay remapped.
    function canvasSymbol(e, apply) {
        if (!Tools.isPaint(Engine.tool) || Engine.busy || Engine.textEditing || Engine.filterActive) return false
        let mods = e.modifiers & ~Qt.KeypadModifier
        if (mods & Qt.GroupSwitchModifier) mods &= ~(Qt.GroupSwitchModifier | Qt.ControlModifier | Qt.AltModifier)
        if (mods & ~(Qt.ShiftModifier)) return false
        const symbols = { "[": ["[", "["], "]": ["]", "]"], "{": ["Shift+[", "Shift+["], "}": ["Shift+]", "Shift+]"],
                          "<": ["first-brush", "Shift+,"], ">": ["last-brush", "Shift+."] }
        const action = symbols[e.text]
        if (!action || Engine.shortcutFor(action[0]) !== action[1]) return false
        if (Engine.shortcutOwner(e.text, action[0]).length > 0) return false
        if (!apply) return true
        if (e.text === "[") Engine.brushSize = Math.max(1, Engine.brushSize / 1.15 - 1)
        else if (e.text === "]") Engine.brushSize = Math.min(300, Engine.brushSize * 1.15 + 1)
        else if (e.text === "{") Engine.brushHardness = Math.max(0, Engine.brushHardness - 0.25)
        else if (e.text === "}") Engine.brushHardness = Math.min(1, Engine.brushHardness + 0.25)
        else BrushLib.selectStep(e.text === "<" ? -1 : 1, true)
        return true
    }

    // Drop an image file anywhere on the document area to open it.
    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: (drop) => {
            if (!drop.hasUrls) return
            for (const u of drop.urls) if (!Engine.openForUser(u)) break
            drop.accept(Qt.CopyAction)
        }
        Rectangle {
            anchors.fill: parent
            visible: parent.containsDrag
            color: Theme.selectionFill
            border.width: Theme.selectionRing
            border.color: Theme.dropValid
            z: 20
        }
    }

    Rectangle {
        visible: area.split
        x: area.splitX; width: 1
        anchors.top: tabStrip.bottom; anchors.bottom: parent.bottom
        color: Theme.border
        z: 5
    }
    CanvasView {
        id: referenceCanvas
        objectName: "referenceCanvas"
        Accessible.role: Accessible.Graphic
        Accessible.name: qsTr("Reference view")
        visible: area.split
        reference: true
        x: area.splitX + 1
        width: parent.width - x
        anchors.top: tabStrip.bottom; anchors.bottom: parent.bottom
        pasteboard: Theme.pasteboard
        pathColor: Theme.accent
        checkerSize: Engine.prefCheckerSize
        checkerTone: Engine.prefCheckerTone
        onVisibleChanged: visible ? reloadImage() : release()
        Connections {
            target: Engine
            enabled: referenceCanvas.visible
            function onImageChanged() { referenceCanvas.reloadImage() }
            function onImageResized() { referenceCanvas.reloadImage() }
            function onDirtyRegion(x, y, w, h) { referenceCanvas.updateRegion(x, y, w, h) }
        }
        Rectangle {
            anchors.left: parent.left; anchors.top: parent.top; anchors.margins: Theme.s2
            width: refLabel.implicitWidth + Theme.s3 * 2; height: Theme.hControl
            radius: Theme.rControl; color: Theme.panelBg; border.color: Theme.border
            Text {
                id: refLabel
                anchors.centerIn: parent
                text: qsTr("Reference · drag pans · wheel zooms")
                color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            }
        }
        IconButton {
            anchors.right: parent.right; anchors.top: parent.top; anchors.margins: Theme.s2
            iconName: "x"; text: qsTr("Close split view")
            onClicked: area.split = false
        }
    }

    DocTabs {
        id: tabStrip
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: visible ? Theme.hDocTabs : 0
        visible: Engine.docCount > 0
    }

    Rectangle { // file open/export progress underline
        anchors.top: tabStrip.bottom
        anchors.left: parent.left
        height: 3
        width: parent.width * Engine.progressValue
        color: Theme.accent
        visible: Engine.progressActive && !Documents.loadingStage
        z: 10
    }

    readonly property int rulerSize: rulersVisible && canvas.hasImage ? Theme.hRuler : 0

    Rectangle { // ruler corner
        anchors.top: tabStrip.bottom; anchors.left: parent.left
        width: area.rulerSize; height: area.rulerSize
        color: Theme.rulerBg
        visible: area.rulerSize > 0
    }
    CanvasRulers {
        id: hRuler
        objectName: "hRuler"
        unit: Engine.prefRulerUnit; resolution: Engine.docResolution
        anchors.top: tabStrip.bottom
        anchors.left: parent.left; anchors.leftMargin: area.rulerSize
        anchors.right: parent.right
        height: area.rulerSize
        visible: area.rulerSize > 0
        canvas: canvas
        pointer: pointerTrack.hovered ? pointerTrack.point.position.x : -1
        GuideDragArea { vertical: false }
    }
    CanvasRulers {
        id: vRuler
        objectName: "vRuler"
        unit: Engine.prefRulerUnit; resolution: Engine.docResolution
        anchors.top: tabStrip.bottom; anchors.topMargin: area.rulerSize
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        width: area.rulerSize
        visible: area.rulerSize > 0
        canvas: canvas
        vertical: true
        pointer: pointerTrack.hovered ? pointerTrack.point.position.y : -1
        GuideDragArea { vertical: true }
    }

    // Split view: a reference view of the same document takes the right part
    property bool split: false
    readonly property real splitX: split ? Math.round(width * 0.56) : width

    CanvasView {
        id: canvas
        objectName: "editingCanvas"
        Accessible.role: Accessible.Canvas
        Accessible.name: qsTr("Image")
        Accessible.focusable: true
        Accessible.description: Engine.hasImage
            ? qsTr("%1 by %2 pixels").arg(imageWidth).arg(imageHeight)
            : qsTr("No image open")
        springLoaded: Engine.prefSpringLoaded
        springDelay: Engine.prefSpringDelay
        samplePoints: Engine.samplePoints
        checkerSize: Engine.prefCheckerSize
        checkerTone: Engine.prefCheckerTone
        anchors.top: tabStrip.bottom; anchors.topMargin: area.rulerSize
        anchors.left: parent.left; anchors.leftMargin: area.rulerSize
        width: area.splitX - area.rulerSize
        anchors.bottom: parent.bottom
        focus: true
        cursorGlyph: Icons.shapes[filterPick ? "pipette" : Tools.cursorIcon(Engine.tool, !!(cursorModifiers & Qt.AltModifier))] || ""
        pasteboard: Theme.pasteboard
        pathColor: Theme.accent

        Keys.onPressed: (e) => {
            if (e.key === Qt.Key_Escape && toolPopup.visible) { toolPopup.close(); e.accepted = true }
            else if (area.menuKey(e)) { area.showMenu(Qt.point(width / 2, height / 2)); e.accepted = true }
            else if (Engine.textContextKey(e.key, e.modifiers)) { e.accepted = true }
            else if (Engine.canvasContextKey(e.key, e.modifiers)) { e.accepted = true }
            else if (area.canvasSymbol(e, true)) { e.accepted = true }
            else if (e.key === Qt.Key_Space && !e.isAutoRepeat) { canvas.panMode = true; e.accepted = true }
            else if (e.key >= Qt.Key_0 && e.key <= Qt.Key_9 &&
                     !(e.modifiers & ~(Qt.ShiftModifier | Qt.KeypadModifier))) {
                if (!e.isAutoRepeat) Engine.numericToolValue(e.key - Qt.Key_0, !!(e.modifiers & Qt.ShiftModifier))
                e.accepted = true
            }
        }
        Keys.onShortcutOverride: (e) => {
            // Qt suppresses window shortcuts while a popup is open. Let a
            // canvas key dismiss the toolbar flyout before shortcut dispatch.
            if (area.toolbarOptionsOpen && ![Qt.Key_Escape, Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_Meta, Qt.Key_AltGr].includes(e.key))
                toolPopup.close()
            if (area.menuKey(e) || Engine.textContextKey(e.key, e.modifiers, false) || Engine.canvasContextKey(e.key, e.modifiers, false) || area.canvasSymbol(e, false)) e.accepted = true
        }
        Keys.onReleased: (e) => {
            if (e.key === Qt.Key_Space && !e.isAutoRepeat) { canvas.panMode = false; e.accepted = true }
        }
        // pointer echo for the rulers only; never intercepts the press
        HoverHandler { id: pointerTrack; acceptedDevices: PointerDevice.Mouse | PointerDevice.Stylus }
        TapHandler {
            acceptedButtons: Qt.RightButton
            enabled: area.canOpenMenu
            onTapped: (point) => area.showMenu(point.position)
        }

        // On-canvas text: Qt supplies input, selection and plain-text glyphs.
        // Rich and clipped text keep their native composite; the Qt glyphs
        // are transparent. Both follow the layer's box and alignment under the
        // view transform. Ctrl+Enter commits, Escape cancels, and Enter breaks the
        // line; a click elsewhere commits too (Engine.textClickAt).
        TextEdit {
            id: textOverlay
            objectName: "textOverlay"
            // CanvasView's resident image and painted tool overlays use 1/2.
            z: 3
            property rect box: Qt.rect(0, 0, 0, 0)
            property point origin: Qt.point(0, 0)
            // a handle drag previews here; the engine gets one call on release
            property bool boxDragging: false
            property rect dragBox: Qt.rect(0, 0, 0, 0)
            readonly property rect liveBox: boxDragging ? dragBox : box
            function sync() {
                box = Engine.textLayerRect()
                origin = canvas.imageToViewPoint(box.x, box.y)
                applyLeading()
                Typography.repaint()
            }
            // leading: the engine adds line-spacing px between lines;
            // the same distance goes on every block of this document
            function applyLeading() { Engine.textOverlayLeading(textDocument, Engine.textLineSpacing) }
            function commit() { Engine.textEditFinished(); canvas.forceActiveFocus() }
            visible: Engine.textEditing && Engine.textLayerSelected && canvas.hasImage
            x: origin.x; y: origin.y
            transform: [
                Scale { xScale: (canvas.viewMirror ? -1 : 1) * canvas.zoom; yScale: canvas.zoom },
                Rotation { angle: canvas.viewRotation }
            ]
            font.family: Typography.base.family
            font.pixelSize: Math.max(1, Typography.base.size)
            font.letterSpacing: Typography.base.tracking
            // Clipped text stays in the native composite; this overlay supplies
            // editing, selection and caret without painting a second set of glyphs.
            color: { Colour.revision; return Engine.textUsesNative ? "transparent" : Colour.swatch(Engine.textColor) }
            horizontalAlignment: Engine.textJustify === 1 ? TextEdit.AlignRight
                               : Engine.textJustify === 2 ? TextEdit.AlignHCenter
                               : Engine.textJustify === 3 ? TextEdit.AlignJustify : TextEdit.AlignLeft
            textFormat: TextEdit.PlainText
            selectionColor: Engine.textUsesNative ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.3) : Theme.accent
            selectedTextColor: Engine.textUsesNative ? "transparent" : Theme.accentText
            cursorDelegate: Engine.textUsesNative ? clippedTextCaret : null
            Component {
                id: clippedTextCaret
                Rectangle {
                    id: nativeTextCaret
                    readonly property var position: { Typography.style; return Typography.caret() }
                    width: 1; height: position.height || textOverlay.cursorRectangle.height
                    color: Theme.textPrimary
                    // vertical and path type: the caret turns with the glyphs
                    transform: [
                        Rotation { angle: nativeTextCaret.position.angle || 0 },
                        Translate {
                            x: (nativeTextCaret.position.x || 0) - textOverlay.cursorRectangle.x
                            y: (nativeTextCaret.position.y || 0) - textOverlay.cursorRectangle.y
                        }
                    ]
                }
            }
            selectByMouse: true
            readOnly: Typography.error !== ""
            persistentSelection: true
            Component.onCompleted: Typography.attach(textDocument, textOverlay)
            onCursorPositionChanged: Typography.select(cursorPosition, selectionStart, selectionEnd)
            onSelectionStartChanged: Typography.select(cursorPosition, selectionStart, selectionEnd)
            onSelectionEndChanged: Typography.select(cursorPosition, selectionStart, selectionEnd)
            cursorVisible: activeFocus
            // paragraph text: the editor IS the box — lines wrap at its
            // width and its height clips, as the engine renders the layer
            width: Engine.textBoxFixed ? liveBox.width : implicitWidth
            height: Engine.textBoxFixed ? liveBox.height : implicitHeight
            wrapMode: Engine.textBoxFixed ? TextEdit.Wrap : TextEdit.NoWrap
            clip: Engine.textBoxFixed
            onLineCountChanged: applyLeading()
            onTextChanged: {
                applyLeading()
            }
            Keys.onPressed: (e) => {
                if (area.menuKey(e)) { area.showMenu(textOverlay.mapToItem(canvas, cursorRectangle.x, cursorRectangle.bottom)); e.accepted = true }
                else if (Engine.textContextKey(e.key, e.modifiers)) { e.accepted = true }
                else if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier)) { commit(); e.accepted = true }
                else if (e.key === Qt.Key_Escape) { Engine.textEditCancelled(); canvas.cancelCanvasTool(); e.accepted = true }
            }
            Keys.onShortcutOverride: (e) => {
                if (area.menuKey(e) || Engine.textContextKey(e.key, e.modifiers, false)) e.accepted = true
            }
            Connections {
                target: Engine
                function onTextChanged() { textOverlay.sync() }
                function onTextEditChanged() { textOverlay.sync() }
                function onTextEditStarted() {
                    // defer past the click delivery (focus set during it
                    // gets stomped by the delivery agent on Wayland)
                    const epoch = Engine.textEditEpoch
                    Qt.callLater(() => {
                        if (!Engine.textEditing || epoch !== Engine.textEditEpoch) return
                        textOverlay.sync(); textOverlay.forceActiveFocus(); textOverlay.selectAll()
                    })
                }
            }
            Connections {
                target: canvas
                function onViewChanged() { textOverlay.sync() }
                function onZoomChanged() { textOverlay.sync() }
            }
            Connections { target: Layers; function onLayersChanged() { Engine.textEditCheck() } }
        }

        // The paragraph box's outline and resize handles live BESIDE the
        // editor, not inside it: a TextEdit keeps the mouse grab for text
        // selection, so nothing inside it could ever drag.
        Item {
            id: boxFrame
            z: 3
            visible: textOverlay.visible && Engine.textBoxFixed
            x: textOverlay.x; y: textOverlay.y
            width: textOverlay.width; height: textOverlay.height
            transform: [
                Scale { xScale: (canvas.viewMirror ? -1 : 1) * canvas.zoom; yScale: canvas.zoom },
                Rotation { angle: canvas.viewRotation }
            ]
            // Drag the outline (between the handles) to MOVE the box; the
            // interior stays the editor's, for text selection. Sits under
            // the handles, which win where they overlap.
            MouseArea {
                id: boxMoveArea
                objectName: "boxMoveArea"
                readonly property real band: 6 / canvas.zoom
                anchors.fill: parent
                anchors.margins: -band
                hoverEnabled: true
                preventStealing: true
                property bool inBand: false
                property point pressImg: Qt.point(0, 0)
                property rect startBox: Qt.rect(0, 0, 0, 0)
                cursorShape: inBand ? Qt.SizeAllCursor : Qt.IBeamCursor
                function onEdge(mx, my) {
                    return !(mx > 2 * band && my > 2 * band && mx < width - 2 * band && my < height - 2 * band)
                }
                function imgAt(mx, my) {
                    const p = mapToItem(canvas, mx, my)
                    return canvas.viewToImagePoint(p.x, p.y)
                }
                onPressed: (m) => {
                    if (!onEdge(m.x, m.y)) { m.accepted = false; return }   // the editor's click
                    pressImg = imgAt(m.x, m.y)
                    startBox = textOverlay.box
                    textOverlay.dragBox = startBox
                    textOverlay.boxDragging = true
                }
                onPositionChanged: (m) => {
                    if (!textOverlay.boxDragging || !pressed) { inBand = onEdge(m.x, m.y); return }
                    const ip = imgAt(m.x, m.y)
                    const x = startBox.x + ip.x - pressImg.x, y = startBox.y + ip.y - pressImg.y
                    textOverlay.dragBox = Qt.rect(x, y, startBox.width, startBox.height)
                    textOverlay.origin = canvas.imageToViewPoint(x, y)
                }
                function finish() {
                    if (!textOverlay.boxDragging) return
                    textOverlay.boxDragging = false
                    const b = textOverlay.dragBox
                    Engine.textBoxRect(Math.round(b.x), Math.round(b.y), Math.round(b.width), Math.round(b.height))
                    textOverlay.sync()
                }
                onReleased: finish()
                onCanceled: finish()
                onExited: inBand = false
            }
            Rectangle { // the box outline while editing paragraph text
                id: boxOutline
                objectName: "boxOutline"
                anchors.fill: parent
                color: "transparent"
                border.color: Theme.accent
                border.width: Math.max(0.5, 1 / canvas.zoom)
                // handles in image px (this item sits under the view
                // transform), 7 screen px square; the south-east one turns
                // red when the text overflows the box (the reference editor’s marker)
                readonly property real hs: 7 / canvas.zoom
                readonly property bool overflow: textOverlay.contentHeight > textOverlay.height + 0.5
                Repeater {
                    model: 8   // 0 NW 1 N 2 NE 3 E 4 SE 5 S 6 SW 7 W
                    Rectangle {
                        id: handle
                        required property int index
                        readonly property int hx: [-1, 0, 1, 1, 1, 0, -1, -1][index]
                        readonly property int hy: [-1, -1, -1, 0, 1, 1, 1, 0][index]
                        objectName: "boxHandle" + index
                        width: boxOutline.hs; height: boxOutline.hs
                        x: (hx < 0 ? 0 : hx > 0 ? boxOutline.width : boxOutline.width / 2) - width / 2
                        y: (hy < 0 ? 0 : hy > 0 ? boxOutline.height : boxOutline.height / 2) - height / 2
                        color: index === 4 && boxOutline.overflow ? Theme.danger : Theme.accent
                        border.color: Theme.accentText
                        border.width: Math.max(0.5, 1 / canvas.zoom)
                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -boxOutline.hs / 2   // a fatter hit area than the square
                            cursorShape: (handle.hx === 0) ? Qt.SizeVerCursor
                                       : (handle.hy === 0) ? Qt.SizeHorCursor
                                       : (handle.hx === handle.hy) ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                            preventStealing: true
                            property point pressImg: Qt.point(0, 0)
                            property rect startBox: Qt.rect(0, 0, 0, 0)
                            // canvas coords → image px, so the view transform and
                            // the frame's own scale never enter the maths
                            function imgAt(mx, my) {
                                const p = mapToItem(canvas, mx, my)
                                return canvas.viewToImagePoint(p.x, p.y)
                            }
                            onPressed: (m) => {
                                pressImg = imgAt(m.x, m.y)
                                startBox = textOverlay.box
                                textOverlay.dragBox = startBox
                                textOverlay.boxDragging = true
                            }
                            onPositionChanged: (m) => {
                                if (!textOverlay.boxDragging) return
                                const ip = imgAt(m.x, m.y)
                                const dx = ip.x - pressImg.x, dy = ip.y - pressImg.y
                                let x = startBox.x, y = startBox.y, w = startBox.width, h = startBox.height
                                if (handle.hx < 0) { x += dx; w -= dx } else if (handle.hx > 0) w += dx
                                if (handle.hy < 0) { y += dy; h -= dy } else if (handle.hy > 0) h += dy
                                if (w < 8) { if (handle.hx < 0) x = startBox.x + startBox.width - 8; w = 8 }
                                if (h < 8) { if (handle.hy < 0) y = startBox.y + startBox.height - 8; h = 8 }
                                textOverlay.dragBox = Qt.rect(x, y, w, h)
                                textOverlay.origin = canvas.imageToViewPoint(x, y)
                            }
                            function finish() {
                                if (!textOverlay.boxDragging) return
                                textOverlay.boxDragging = false
                                const b = textOverlay.dragBox
                                Engine.textBoxRect(Math.round(b.x), Math.round(b.y), Math.round(b.width), Math.round(b.height))
                                textOverlay.sync()
                            }
                            onReleased: finish()
                            onCanceled: finish()
                        }
                    }
                }
            }
        }

        EmptyState {
            visible: !canvas.hasImage && !Documents.loadingStage
            anchors.centerIn: parent
            iconName: "image"
            title: qsTr("No document open")
            description: qsTr("Open an image to start, or drop one here. B, E and I pick tools; Space-drag pans; the wheel zooms.")
            actionText: qsTr("Open…")
            onActionTriggered: area.openRequested()
        }
    }

    // Dragging off a ruler pulls a new guide onto the canvas (the reference editor’s
    // gesture); the canvas draws the preview and lands it on release.
    component GuideDragArea: MouseArea {
        property bool vertical: false
        anchors.fill: parent
        cursorShape: vertical ? Qt.SplitHCursor : Qt.SplitVCursor
        acceptedButtons: Qt.LeftButton
        onPressed: (mouse) => { canvas.guideDragBegin(vertical); mouse.accepted = true }
        onPositionChanged: (mouse) => {
            const p = mapToItem(canvas, mouse.x, mouse.y)
            canvas.guideDragTo(p.x, p.y)
        }
        onReleased: canvas.guideDragEnd()
        onCanceled: canvas.guideDragEnd()
    }

    // Scrollbars: thin, overlaid, only when the image exceeds the view.
    Rectangle {
        id: hBar
        readonly property real iw: canvas.imageWidth * canvas.zoom
        visible: canvas.hasImage && iw > canvas.width
        anchors.bottom: parent.bottom; anchors.bottomMargin: 2
        x: canvas.x + Math.max(0, -canvas.panX) / iw * canvas.width
        width: Math.max(24, Math.min(1, canvas.width / iw) * canvas.width)
        height: 6; radius: 3
        color: hDrag.active ? Theme.textSecondary : Theme.borderStrong
        DragHandler {
            id: hDrag
            xAxis.enabled: true; yAxis.enabled: false
            target: null
            property real startPan: 0
            onActiveChanged: if (active) startPan = canvas.panX
            onTranslationChanged: canvas.setPan(startPan - translation.x * hBar.iw / canvas.width, canvas.panY)
        }
    }
    Rectangle {
        id: vBar
        readonly property real ih: canvas.imageHeight * canvas.zoom
        visible: canvas.hasImage && ih > canvas.height
        anchors.right: parent.right; anchors.rightMargin: 2
        y: canvas.y + Math.max(0, -canvas.panY) / ih * canvas.height
        height: Math.max(24, Math.min(1, canvas.height / ih) * canvas.height)
        width: 6; radius: 3
        color: vDrag.active ? Theme.textSecondary : Theme.borderStrong
        DragHandler {
            id: vDrag
            xAxis.enabled: false; yAxis.enabled: true
            target: null
            property real startPan: 0
            onActiveChanged: if (active) startPan = canvas.panY
            onTranslationChanged: canvas.setPan(canvas.panX, startPan - translation.y * vBar.ih / canvas.height)
        }
    }
}
