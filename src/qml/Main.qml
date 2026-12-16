import QtCore
import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic as C
import QtQuick.Dialogs
import "ui"
import "ui/DraftState.js" as DraftState
import "WorkspaceLayout.js" as WorkspaceLayout
import Omaimage

// The application shell: title/menu bar, context options bar, the three
// docks around the canvas, status bar. Layout state persists in Settings.
C.ApplicationWindow {
    id: win
    visible: true
    width: 1600; height: 960
    minimumWidth: 1280; minimumHeight: 720
    // Frameless: AppTitleBar carries the drag handle and window controls.
    flags: Qt.Window | Qt.FramelessWindowHint
    title: (Engine.imagePath ? Engine.imagePath.split("/").pop() + " — " : "") + Theme.appName
    color: Theme.windowBg
    property bool closeApproved: false
    onClosing: event => {
        if (closeApproved) {
            if (helpWindowInstance) helpWindowInstance.close()
            return
        }
        event.accepted=false
        if(pressureCurveDialog.visible || shapeLibraryDialog.hasDraft) {
            statusMessage=qsTr("Apply, save or cancel the open editor before quitting.")
            statusSeverity=1
            return
        }
        Documents.requestQuit()
    }
    Connections {
        target: Documents
        function onQuitApproved() { win.closeApproved=true; Qt.callLater(function() {win.close()}) }
        function onBlocked(reason) { win.statusMessage=reason;win.statusSeverity=1 }
        function onOpenCancelled(name) {
            win.statusMessage = qsTr("Cancelled opening %1").arg(name)
            win.statusSeverity = 0
        }
    }

    // Latest engine message, shown in the status bar.
    property string statusMessage: ""
    property int statusSeverity: 0

    // Layout state (the Window menu toggles these; Settings remembers them).
    property bool toolDockVisible: true
    property bool rightDockVisible: true
    property bool optionsBarVisible: true
    property bool rulersVisible: true
    property alias splitView: docArea.split          // View ▸ Split View
    property int referenceWindows: 0                 // open reference windows
    property var referenceWindowList: []
    function openReferenceWindow() {
        const w = referenceWindowComponent.createObject(win)
        if (!w) return
        referenceWindowList.push(w)
        referenceWindows = referenceWindowList.length
        w.closed.connect(function() {
            const i = referenceWindowList.indexOf(w)
            if (i >= 0) referenceWindowList.splice(i, 1)
            referenceWindows = referenceWindowList.length
            w.destroy()
        })
        w.show()
    }
    function closeReferenceWindows() { for (const w of referenceWindowList.slice()) w.close() }
    // The manual. One window, reused: asking again brings it forward at the
    // page you asked for rather than opening a second copy.
    property var helpWindowInstance: null
    function ensureHelpWindow() {
        if (!helpWindowInstance) {
            helpWindowInstance = helpWindowComponent.createObject(win)
            if (!helpWindowInstance) return
            helpWindowInstance.closed.connect(function() {
                const w = win.helpWindowInstance
                win.helpWindowInstance = null
                if (w) w.destroy()
            })
        }
        return helpWindowInstance
    }
    function openHelp(tool) {
        const manual = ensureHelpWindow()
        if (!manual) return
        if (tool !== undefined && tool >= 0) manual.showTool(tool)
        else manual.show()
    }
    function openHelpTopic(title) {
        const manual = ensureHelpWindow()
        if (manual) manual.showTitle(title)
    }
    function searchHelp() {
        const manual = ensureHelpWindow()
        if (manual) manual.searchHelp()
    }
    property bool showGuides: true
    property bool lockGuides: false
    property bool snapToGuides: true       // View ▸ Snap (the master switch)
    property bool snapGuides: true         // View ▸ Snap To ▸ …
    property bool snapGrid: true           // (only bites while the grid shows)
    property bool snapCanvas: true
    property bool snapLayers: true
    property bool snapPaths: false         // the selected paths (off by default: they pull hard)
    property bool showGrid: false          // View ▸ Show Grid
    property int  gridSubdivisions: 1      // Grid Settings…: minor lines per cell (a preference's)
    property bool canvasOnly: false        // Tab: docks and options bar away (not remembered)
    property bool panelsHidden: false      // Shift+Tab leaves the tools/options visible
    property int screenMode: 0             // standard, full screen with menu, full screen
    property int savedVisibility: Window.Windowed
    function cycleScreenMode(step) {
        const next = (screenMode + step + 3) % 3
        if (screenMode === 0) savedVisibility = visibility
        screenMode = next
        visibility = next === 0 ? savedVisibility : Window.FullScreen
        canvas.forceActiveFocus()
    }
    property int toolDockWidth: Theme.wToolDock
    property bool toolsTwoColumns: false
    property int rightDockWidth: Theme.wRightDock
    // The tool in hand when the app last closed; a first launch starts on Move.
    property int lastTool: Tools.toolMove
    function restoreTool() {
        const e = Tools.entry(lastTool)
        const usable = e.tool === lastTool && Tools.blocked(e, Engine.toolStack) === ""
        selectTool(usable ? lastTool : Engine.toolStack ? Tools.toolMove : Tools.toolBrush)
    }
    Component.onCompleted: {
        if (toolDockWidth > 100) { toolDockWidth = Theme.wToolDock; rightDockWidth = Theme.wRightDock }
        Qt.callLater(restoreTool)   // after Settings has loaded lastTool
    }
    Settings {
        category: "shell"
        property alias windowWidth: win.width
        property alias windowHeight: win.height
        property alias toolDockVisible: win.toolDockVisible
        property alias rightDockVisible: win.rightDockVisible
        property alias optionsBarVisible: win.optionsBarVisible
        property alias rulersVisible: win.rulersVisible
        property alias showGuides: win.showGuides
        property alias lockGuides: win.lockGuides
        property alias snapToGuides: win.snapToGuides
        property alias snapGuides: win.snapGuides
        property alias snapGrid: win.snapGrid
        property alias snapCanvas: win.snapCanvas
        property alias snapLayers: win.snapLayers
        property alias snapPaths: win.snapPaths
        property alias showGrid: win.showGrid
        property alias gridSubdivisions: win.gridSubdivisions
        property alias toolsTwoColumns: win.toolsTwoColumns
        property alias toolDockWidth: win.toolDockWidth
        property alias rightDockWidth: win.rightDockWidth
        property alias lastTool: win.lastTool
    }
    function editPaintColour(background) { if (background) bgColorDialog.open(); else colorDialog.open() }
    function revealPanels() { rightDockVisible = true; panelsHidden = false; canvasOnly = false; if (screenMode === 2) screenMode = 1 }
    function showToolProperties() { revealPanels(); rightDock.activate("tooloptions") }
    function showPanel(id) { revealPanels();rightDock.activate(id) }
    function showProperties() { revealPanels(); rightDock.showProperties() }
    function showTypography(paragraph) { revealPanels(); rightDock.showTypography(paragraph) }
    readonly property alias workspaces: workspaces
    readonly property alias workspaceDialog: workspaceDialog
    WorkspacePresets {
        id: workspaces
        shell: win
        onLoadWarning: (message) => { win.statusMessage = message; win.statusSeverity = 1 }
    }
    WorkspaceDialog { id: workspaceDialog; parent: C.Overlay.overlay; workspaces: win.workspaces }
    function captureWorkspaceLayout() {
        return {version:1, toolsVisible:toolDockVisible, panelsVisible:rightDockVisible,
            optionsVisible:optionsBarVisible, rulersVisible:rulersVisible, twoColumns:toolsTwoColumns,
            rightWidth:Math.round(rightDockWidth), panels:rightDock.captureWorkspaceLayout()}
    }
    function applyWorkspaceLayout(state) {
        if (!WorkspaceLayout.valid(state)) return false
        toolDockVisible = state.toolsVisible; rightDockVisible = state.panelsVisible
        optionsBarVisible = state.optionsVisible; rulersVisible = state.rulersVisible
        toolsTwoColumns = state.twoColumns
        rightDockWidth = Math.max(Math.round(Theme.wRightDock * Theme.densityScale), Math.min(520, state.rightWidth))
        canvasOnly = false; panelsHidden = false
        if (screenMode === 2) screenMode = 1
        rightDock.applyWorkspaceLayout(state.panels)
        return true
    }
    function resetLayout() {
        toolsTwoColumns = false
        rightDock.resetPanels()
        toolDockVisible = true; rightDockVisible = true
        optionsBarVisible = true; rulersVisible = true; canvasOnly = false; panelsHidden = false
        toolDockWidth = Theme.wToolDock; rightDockWidth = Theme.wRightDock
        workspaces.markEssentials()
    }
    function about() {
        // Show the application and engine version together.
        win.statusMessage = Theme.appName + " — engine " + Engine.version
        win.statusSeverity = 0
    }

    // exposed to the title bar's menus
    readonly property alias aiFillDialog: aiFillDialog
    readonly property alias rawDevelopDialog: rawDevelopDialog
    readonly property alias preferencesDialog: preferencesDialog
    readonly property alias colourDialog: colourDialog
    readonly property alias proofSetupDialog: proofSetupDialog
    readonly property alias recoveryDialog: recoveryDialog
    readonly property alias openDialog: openDialog
    readonly property alias openLayersDialog: openLayersDialog
    readonly property alias newImageDialog: newImageDialog
    readonly property alias metadataDialog: metadataDialog
    readonly property alias exportDialog: exportDialog
    readonly property alias imageSizeDialog: imageSizeDialog
    readonly property alias upscaleDialog: upscaleDialog
    readonly property alias canvasSizeDialog: canvasSizeDialog
    readonly property alias newGuideDialog: newGuideDialog
    readonly property alias refineSelectionDialog: refineSelectionDialog
    readonly property alias colorRangeDialog: colorRangeDialog
    readonly property alias extendSelectionDialog: extendSelectionDialog
    readonly property alias modifySelectionDialog: modifySelectionDialog
    readonly property alias quickMaskOptionsDialog: quickMaskOptionsDialog
    readonly property alias loadSelectionDialog: loadSelectionDialog
    readonly property alias layerStyleDialog: layerStyleDialog
    readonly property alias globalLightDialog: globalLightDialog
    readonly property alias savePresetDialog: savePresetDialog
    readonly property alias gridDialog: gridDialog
    readonly property alias canvas: docArea.canvas
    readonly property alias rightDock: rightDock

    Connections {
        target: canvas
        function onShortcutToolRequested(tool) { win.selectTool(tool) }
        function onNumericEntryInterrupted() { Engine.resetNumericEntry() }
    }

    function selectTool(t) {
        Engine.tool = t
        canvas.refreshCursor()
        // Startup restores the tool after a command-line RAW has already opened its dialog.
        if (!Engine.textEditing && !rawDevelopDialog.visible) canvas.forceActiveFocus()
    }

    property var rememberedTools: ({ brush: Tools.toolBrush, fill: Tools.toolGradient,
                                    sample: Tools.toolPicker, marquee: Tools.toolRectSelect, selection: Tools.toolWand, retouch: Tools.toolHeal })
    readonly property var toolGroups: ({ brush: [Tools.toolBrush, Tools.toolPencil],
        fill: [Tools.toolGradient, Tools.toolBucket], sample: [Tools.toolPicker, Tools.toolMeasure],
        marquee: [Tools.toolRectSelect, Tools.toolEllipseSelect],
        selection: [Tools.toolWand, Tools.toolQuickSelect, Tools.toolObjectSelect],
        retouch: [Tools.toolHeal, Tools.toolRemove, Tools.toolPatch, Tools.toolAwareMove, Tools.toolExtend, Tools.toolRedEye] })
    function selectToolGroup(group, cycle, shortcut) {
        const members = toolGroups[group]
        const current = members.indexOf(Engine.tool)
        const target = cycle ? members[(current + 1) % members.length] : rememberedTools[group]
        if (shortcut !== undefined) canvas.toolShortcut(target, Engine.shortcutFor(shortcut))
        else selectTool(target)
    }
    Connections {
        target: Engine
        function onBrushChanged() { if (Engine.tool === Tools.toolRemove || Engine.tool === Tools.toolQuickSelect) canvas.repaint() }
        function onToolChanged() {
            canvas.refreshCursor()
            canvas.cancelSelectionGesture()
            for (const group in win.toolGroups)
                if (win.toolGroups[group].indexOf(Engine.tool) >= 0) win.rememberedTools[group] = Engine.tool
            win.lastTool = Engine.tool
        }
    }

    AppTitleBar {
        id: titleBar
        visible: win.screenMode !== 2
        height: visible ? implicitHeight : 0
        enabled: !Documents.active
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        target: win
        shell: win
    }

    ContextOptionsBar {
        id: optionsBar
        enabled: !Documents.active
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        visible: win.optionsBarVisible && !win.canvasOnly && win.screenMode !== 2
        height: visible ? Theme.hOptionsBar : 0
        canvas: docArea.canvas
        onEditDone: {
            Engine.textEditFinished()
            canvas.forceActiveFocus()
        }
    }

    C.SplitView {
        id: body
        // Dock and document tab drag handlers can otherwise grab a press
        // through the modal selection preview on short windows.
        enabled: !Documents.active && !selectionPopup.visible && !upscaleDialog.visible
        anchors.top: optionsBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: statusBar.top
        orientation: Qt.Horizontal
        handle: SplitterHandle {
            pressed: C.SplitHandle.pressed
            hovered: C.SplitHandle.hovered
        }

        ToolDock {
            id: toolDock
            objectName: "toolDock"
            canvas: docArea.canvas
            visible: win.toolDockVisible && !win.canvasOnly && win.screenMode !== 2
            twoColumns: win.toolsTwoColumns
            optionsOpen: docArea.toolbarOptionsOpen
            C.SplitView.preferredWidth: (win.toolsTwoColumns ? Theme.szToolCell * 2 : Theme.szToolCell) + Theme.s3
            C.SplitView.minimumWidth: C.SplitView.preferredWidth
            C.SplitView.maximumWidth: C.SplitView.preferredWidth
            onColumnsToggled: win.toolsTwoColumns = !win.toolsTwoColumns
            onScreenModeRequested: win.cycleScreenMode(1)
            onToolPicked: (t, cell) => {
                win.selectTool(t)
                if (Engine.tool === t) docArea.showToolOptions(toolDock, cell)
            }
            onFgClicked: colorDialog.open()
            onBgClicked: bgColorDialog.open()
            onQuickMaskOptions: if (Engine.hasImage) quickMaskOptionsDialog.show()
        }

        DocumentArea {
            id: docArea
            C.SplitView.fillWidth: true
            C.SplitView.minimumWidth: 480
            rulersVisible: win.rulersVisible && win.screenMode !== 2
            onOpenRequested: openDialog.open()
        }

        RightDock {
            id: rightDock
            shell: win
            visible: win.rightDockVisible && !win.canvasOnly && !win.panelsHidden && win.screenMode !== 2
            C.SplitView.preferredWidth: win.rightDockWidth
            C.SplitView.minimumWidth: Math.round(Theme.wRightDock * Theme.densityScale)
            C.SplitView.maximumWidth: 520
            onWidthChanged: if (body.resizing) win.rightDockWidth = width
            canvas: docArea.canvas
        }
    }

    DropArea {
        objectName: "panelFloatDrop"
        x: docArea.mapToItem(win.contentItem,0,0).x
        y: docArea.mapToItem(win.contentItem,0,0).y
        width: docArea.width; height: docArea.height
        keys: ["application/x-omaimage-panel"]
        onEntered: drag => { drag.accepted=rightDock.acceptsDrag(drag) }
        onDropped: event => {
            if (!rightDock.acceptsDrag(event)) return
            const id=event.getDataAsString("application/x-omaimage-panel"), point=mapToGlobal(event.x,event.y)
            event.accept(Qt.MoveAction)
            Qt.callLater(() => rightDock.floatPanel(id,point))
        }
        Rectangle {
            anchors.fill: parent; visible: parent.containsDrag
            color: "transparent"; border.width: 2; border.color: Theme.accent
            Text { anchors.centerIn:parent; text:qsTr("Release to float panel"); color:Theme.textPrimary; font.family:Theme.fontFamily; font.pixelSize:Theme.fsControl }
        }
    }

    DocumentStatusBar {
        id: statusBar
        visible: win.screenMode !== 2
        height: visible ? implicitHeight : 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        canvas: docArea.canvas
        message: win.statusMessage
        messageSeverity: win.statusSeverity
    }

    // canvas wiring (the CanvasView lives in DocumentArea)
    Connections {
        target: docArea.canvas
        function onPickRequested(x, y) { Engine.pickAt(x, y) }
        function onSampleRequested(x, y) { Engine.addSamplePoint(x, y) }
        function onFilterPickRequested(x, y) { Engine.filterPickAt(x, y) }
        function onFilterPickDragged(dy) { Engine.filterPickDrag(dy) }
        function onTextRequested(x, y, pad) {
            Engine.textClickAt(x, y, pad)
            Engine.refreshDocState()
            Layers.touchThumbnails()
        }
        function onTextBoxRequested(x, y, w, h) {
            Engine.textBoxAt(x, y, w, h)
            Engine.refreshDocState()
            Layers.touchThumbnails()
        }
        function onRemoveRequested(coordinates, diameter) {
            Fill.remove(coordinates, diameter)
            removeProgressDialog.show()
        }
        function onStrokeFinished() {
            Engine.refreshDocState()      // dirty dot on the tab
            Layers.touchThumbnails()
        }
        function onToolStackChanged() { Engine.tsSync() }   // Foreground Select's state drives its options bar
        function onPathsEdited() { Engine.pathsEdited(); Engine.refreshDocState() }
        function onGuidesEdited() { Engine.refreshDocState() }
        function onShapeLineRequested(x0, y0, x1, y1) {
            Engine.shapeAddLine(x0, y0, x1, y1)
            Engine.refreshDocState()
            Layers.touchThumbnails()
        }
        function onShapeRequested(x, y, w, h) {
            Engine.shapeAdd(x, y, w, h)
            Engine.refreshDocState()
            Layers.touchThumbnails()
        }
    }
    Binding { target: docArea.canvas; property: "shapeKind"; value: Engine.shapeKind }
    Binding { target: docArea.canvas; property: "customShape"; value: ShapeLib.currentGeometry }
    Binding { target: docArea.canvas; property: "shapeCornerRadius"; value: Engine.shapeCornerRadius }
    Binding { target: docArea.canvas; property: "shapeSides"; value: Engine.shapeSides }
    Binding { target: docArea.canvas; property: "shapeStarInner"; value: Engine.shapeStarInner }
    Binding { target: docArea.canvas; property: "shapeLineWeight"; value: Engine.shapeLineWeight }
    Binding { target: docArea.canvas; property: "showGuides"; value: win.showGuides }
    Binding { target: docArea.canvas; property: "lockGuides"; value: win.lockGuides }
    Binding { target: Engine; property: "snap"; value: win.snapToGuides }
    Binding { target: Engine; property: "snapGuides"; value: win.snapGuides }
    Binding { target: Engine; property: "snapGrid"; value: win.snapGrid && win.showGrid }
    Binding { target: Engine; property: "snapCanvas"; value: win.snapCanvas }
    Binding { target: Engine; property: "snapLayers"; value: win.snapLayers }
    Binding { target: Engine; property: "snapPaths"; value: win.snapPaths }
    Binding { target: Engine; property: "gridSubdivisions"; value: win.gridSubdivisions }
    Binding { target: docArea.canvas; property: "showGrid"; value: win.showGrid }
    Binding { target: docArea.canvas; property: "filterPick"; value: Engine.filterPickMode > 0 }

    Connections {
        target: Engine
        function onTextEditDone() { canvas.forceActiveFocus() }
        function onPathsChanged() { canvas.repaint() }
        function onGuidesChanged() { canvas.repaint() }
        function onGridChanged() { canvas.repaint() }
    }

    readonly property var filterDialog: rightDock.effectEditor
    Connections { target:rightDock.effectEditor;function onClosed(){canvas.forceActiveFocus()} }
    FilterSearchDialog { id: filterSearchDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    FontBrowserDialog {
        id: fontBrowserDialog
        parent: C.Overlay.overlay
        // Let multi-file opens finish before presenting the active tab's prompt.
        readonly property bool canPrompt: !visible && !Documents.active && !FontLib.busy
            && !recoveryDialog.visible && !rawDevelopDialog.visible && FontLib.missingPrompt >= 0
        function offerRepair() { if (canPrompt) showRepair(FontLib.missingPrompt) }
        onCanPromptChanged: if (canPrompt) Qt.callLater(offerRepair)
        onClosed: canvas.forceActiveFocus()
    }
    NewImageDialog { id: newImageDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    ArtboardDialog { id: artboardDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    readonly property var selectionDialog: selectionPopup
    SelectionDialog {
        id: selectionPopup
        parent: C.Overlay.overlay
        onSetupRequested: aiSetupPopup.show(false, true)
        onClosed: canvas.forceActiveFocus()
    }
    readonly property var aiSetupDialog: aiSetupPopup
    LocalAiSetupDialog {
        id: aiSetupPopup
        parent: C.Overlay.overlay
        onClosed: {
            if (selectionPopup.visible) LocalSelection.refreshModels()
            else if (!preferencesDialog.visible) canvas.forceActiveFocus()
        }
    }
    Connections {
        target: AiSetup
        function onOffer(firstRun) {
            if (!recoveryDialog.visible && !rawDevelopDialog.visible && !Documents.active && !Engine.hasImage)
                aiSetupPopup.show(firstRun)
        }
        function onCompleted(success) {
            if (success && selectionPopup.visible) LocalSelection.refreshModels()
            if (!aiSetupPopup.visible) {
                win.statusMessage = AiSetup.problem || AiSetup.message
                win.statusSeverity = AiSetup.problem ? 1 : 0
            }
        }
    }
    readonly property var assistDialog: assistPopup
    AssistDialog { id:assistPopup; parent:C.Overlay.overlay; onClosed:canvas.forceActiveFocus() }
    readonly property var printProduction: printProductionDialog
    readonly property var studio: studioDialog
    PrintProductionDialog { id:printProductionDialog; parent:C.Overlay.overlay; onClosed:canvas.forceActiveFocus() }
    StudioDialog { id:studioDialog; parent:C.Overlay.overlay; onClosed:canvas.forceActiveFocus() }
    readonly property var photoWarp: photoWarpDialog
    PhotoWarpDialog { id:photoWarpDialog; parent:C.Overlay.overlay; onClosed:canvas.forceActiveFocus() }
    MetadataDialog { id:metadataDialog; parent:C.Overlay.overlay; onClosed:canvas.forceActiveFocus() }
    ImageSizeDialog {
        id: imageSizeDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    UpscaleDialog {
        id: upscaleDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    CanvasSizeDialog {
        id: canvasSizeDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    NewGuideDialog {
        id: newGuideDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    GridDialog {
        id: gridDialog
        shell: win
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    AiFillDialog {
        id: aiFillDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    RawDevelopDialog {
        id: rawDevelopDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    RemoveProgressDialog {
        id: removeProgressDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    ExtendSelectionDialog { id: extendSelectionDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    ColorRangeDialog {
        id: colorRangeDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    RefineSelectionDialog {
        id: refineSelectionDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    ModifySelectionDialog {
        id: modifySelectionDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    QuickMaskOptionsDialog {
        id: quickMaskOptionsDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    LoadSelectionDialog {
        id: loadSelectionDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    LayerStyleDialog {
        id: layerStyleDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    BrushEditorDialog {
        id: brushEditorDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    PatternEditorDialog { id: patternEditorDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    BitmapBrushDialog { id: bitmapBrushDialog; parent: C.Overlay.overlay; onClosed: {if(BrushLib.pipeDraft.frames.length>0)pipeBrushDialog.forceActiveFocus();else canvas.forceActiveFocus()} }
    PipeBrushDialog {id: pipeBrushDialog;parent: C.Overlay.overlay;onClosed: canvas.forceActiveFocus()}
    PressureCurveDialog {
        id: pressureCurveDialog;parent: C.Overlay.overlay;onClosed: canvas.forceActiveFocus()
        onVisibleChanged: win.stagedDraftsChanged()
    }
    ShapeLibraryDialog {
        id: shapeLibraryDialog;parent: C.Overlay.overlay;onClosed: canvas.forceActiveFocus()
        onHasDraftChanged: win.stagedDraftsChanged()
        onDraftEpochChanged: win.stagedDraftsChanged()
    }
    GradientEditorDialog {
        id: gradientEditorDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    readonly property var resourceDraftDialogs: ({generated: brushEditorDialog, pattern: patternEditorDialog,
        gradient: gradientEditorDialog, pipe: pipeBrushDialog, bitmap: bitmapBrushDialog})
    signal stagedDraftsChanged()
    TextDraftState { id: textDraftState; editor: docArea.textEditor; barRoot: optionsBar; dockRoot: rightDock; dockRoots: rightDock.inputRoots }
    // Effect sessions: the one dialog control the engine does not hold
    // (the filter's "smart" choice) and the Layer Style page being shown.
    function effectUiState() {
        const state={}
        if (filterDialog.opened) state.smart=filterDialog.smart
        if (layerStyleDialog.opened) state.page=layerStyleDialog.page
        return state
    }
    function restoreEffectUi(state) {
        if (!Engine.filterActive || !filterDialog.opened) return false
        if (typeof state.smart !== "boolean") return false
        filterDialog.smart=state.smart
        return true
    }
    function textRecoveryState() { return textDraftState.capture() }
    function textRecoveryEpoch() { return Engine.textEditing ? Engine.textEditEpoch : "" }
    function closeTextRecovery() { textDraftState.cancel() }
    function canRestoreTextRecovery(state) { return !Engine.textEditing && textDraftState.valid(state) }
    function restoreTextRecovery(state) {
        if (!canRestoreTextRecovery(state)) return false
        if (state.input !== null) {
            canvasOnly=false
            if (state.input.key.startsWith("textPanel")) { revealPanels(); rightDock.revealTextInput(state.input.key) }
            else optionsBarVisible=true
        }
        const restored = textDraftState.restore(state)
        if (restored && state.input !== null && state.input.key.startsWith("textPanel"))
            rightDock.revealTextInput(state.input.key)
        return restored
    }
    // Read the source values synchronously from draft-change handlers, before
    // dependent QML bindings would otherwise have been refreshed.
    property alias shapeDraftRevision: shapeLibraryDialog.geometryRevision
    property alias shapeDraftEpoch: shapeLibraryDialog.draftEpoch
    readonly property bool stagedEditorOpen: pressureCurveDialog.visible || shapeLibraryDialog.visible
    function stagedUiKinds() {
        const keys=[]
        if (pressureCurveDialog.visible) keys.push("pressure")
        if (shapeLibraryDialog.hasDraft) keys.push("shape")
        return keys
    }
    function stagedUiState() {
        const state={}
        if (pressureCurveDialog.visible) state.pressure=pressureCurveDialog.recoveryState()
        if (shapeLibraryDialog.hasDraft) state.shape=shapeLibraryDialog.recoveryControls()
        return state
    }
    function stagedUiGeometry() { return shapeLibraryDialog.recoveryGeometry() }
    function canRestoreStagedUi(states) {
        try { states = JSON.parse(JSON.stringify(states)) } catch (error) { return false }
        if (stagedEditorOpen) return false
        const keys = Object.keys(states)
        if (keys.length > 2 || keys.some(key => key !== "pressure" && key !== "shape")) return false
        return (!states.pressure || pressureCurveDialog.validRecoveryState(states.pressure))
            && (!states.shape || shapeLibraryDialog.validRecoveryState(states.shape))
    }
    function restoreStagedUi(states) {
        try { states = JSON.parse(JSON.stringify(states)) } catch (error) { return false }
        if (!canRestoreStagedUi(states)) return false
        const dialogs={pressure:pressureCurveDialog, shape:shapeLibraryDialog}
        // Open the focused editor last so unfinished controls keep their focus.
        const keys=Object.keys(states).sort((a,b) => Number(states[a].focused)-Number(states[b].focused))
        for (const key of keys) if (!dialogs[key].restoreRecoveryState(states[key])) return false
        return true
    }
    function closeStagedUi() { pressureCurveDialog.close(); shapeLibraryDialog.close() }
    function resourceDraftUi() {
        const state = {version: 1, dialogs: {}}
        for (const key of Object.keys(resourceDraftDialogs)) {
            const dialog = resourceDraftDialogs[key]
            if (dialog.visible) state.dialogs[key] = dialog.recoveryState()
        }
        return state
    }
    function restoreResourceDraftUi(state) {
        // QVariantList arrives from C++ as a sequence wrapper. Normalize the
        // data-only boundary before validating ordinary JavaScript arrays.
        try { state = JSON.parse(JSON.stringify(state)) } catch (error) { return false }
        if (!state || state.version !== 1 || !state.dialogs) return false
        const keys = Object.keys(state.dialogs)
        for (const key of keys) {
            const dialog = resourceDraftDialogs[key]
            if (!dialog || !dialog.visible || !dialog.validRecoveryState(state.dialogs[key])
                || !DraftState.hasInput(dialog.contentItem, state.dialogs[key].input)) return false
        }
        for (const key of keys) resourceDraftDialogs[key].restoreRecoveryState(state.dialogs[key])
        // Restore focus only after every model signal and dialog reset has run.
        for (const key of keys) {
            const dialog = resourceDraftDialogs[key], saved = state.dialogs[key]
            if (saved.focused && saved.input === null) {
                DraftState.finishInput(dialog.contentItem)
                dialog.forceActiveFocus()
            }
            if (saved.input !== null && !DraftState.restoreInput(dialog.contentItem, saved.input)) return false
        }
        if (state.dialogs.gradient) gradientEditorDialog.restoreRecoveryPicker(state.dialogs.gradient)
        return true
    }
    function closeRecoveredResourceUi(kinds) {
        for (const kind of kinds) {
            if (kind === 0) { bitmapBrushDialog.close(); pipeBrushDialog.close(); brushEditorDialog.close() }
            else if (kind === 1) patternEditorDialog.close()
            else if (kind === 2) gradientEditorDialog.closeRecovery()
        }
    }
    ColourDialog { id: colourDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    ProofSetupDialog { id: proofSetupDialog; parent: C.Overlay.overlay; onClosed: canvas.forceActiveFocus() }
    PreferencesDialog {
        id: preferencesDialog
        onSetupRequested: aiSetupPopup.show(false)
    }
    // Interface density from Preferences
    Binding { target: Theme; property: "density"; value: Engine.prefDensity }
    GlobalLightDialog {
        id: globalLightDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    SavePresetDialog {
        id: savePresetDialog
        parent: C.Overlay.overlay
        onClosed: canvas.forceActiveFocus()
    }
    Connections {
        target: Engine
        function onStyleOpened(kind) { if (Engine.styleActive) { win.raise(); win.requestActivate(); layerStyleDialog.show(kind) } }
    }
    Connections {
        target: Engine
        function onDialogRequested(name) {
            win.raise(); win.requestActivate()
            if (name === "help") { win.openHelp(Engine.tool); return }
            if (name === "preferences") { preferencesDialog.show(); return }
            if (name === "pressure-curves") { pressureCurveDialog.show(); return }
            if (name === "shape-library") { shapeLibraryDialog.show(); return }
            if (name === "text-colour") { textColorDialog.selectedColor=Engine.textColor; textColorDialog.open(); return }
            if (name === "font-browser") { fontBrowserDialog.show(); return }
            if (!Engine.hasImage || Engine.filterActive) return
            if (name === "image-size") imageSizeDialog.show()
            else if (name === "new-artboard") artboardDialog.show()
            else if (name === "canvas-size") canvasSizeDialog.show()
            else if (name === "new-guide") newGuideDialog.show()
            else if (name === "grid") gridDialog.show()
            else if (name === "sel-grow") modifySelectionDialog.showOp("grow")
            else if (name === "sel-shrink") modifySelectionDialog.showOp("shrink")
            else if (name === "sel-border") modifySelectionDialog.showOp("border")
            else if (name === "sel-feather") modifySelectionDialog.showOp("feather")
            else if (name === "quick-mask-options") quickMaskOptionsDialog.show()
            else if (name === "load-selection") loadSelectionDialog.show()
            else if (name === "global-light") globalLightDialog.show()
            else if (name === "save-preset") savePresetDialog.show()
            else if (name === "filter-search") filterSearchDialog.show()
        }
    }

    // Default editing shortcuts, stored independently of stable action IDs.
    // Menu labels and actual activation always resolve through the same table.
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+N")); onActivated: newImageDialog.show() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+O")); onActivated: openDialog.open() }
    Shortcut { enabled: !Documents.active && Engine.hasImage; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+O")); onActivated: openLayersDialog.open() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+S")); onActivated: Documents.save() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+S")); onActivated: Documents.saveAs() }
    Shortcut { enabled: !Documents.active && Engine.hasImage; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("save-copy")); onActivated: Documents.saveCopy() }
    Shortcut { enabled: !Documents.active && Engine.hasImage && Documents.canRevert(Engine.currentDoc); sequence: (Engine.shortcutsRevision, Engine.shortcutFor("revert")); onActivated: Documents.requestRevert(Engine.currentDoc) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+E"));      onActivated: if (Engine.hasImage) exportDialog.show() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+W"));            onActivated: if (Engine.hasImage) Documents.requestClose(Engine.currentDoc) }
    Shortcut { enabled: !Documents.active && Engine.hasImage; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("close-all")); onActivated: Documents.requestCloseAll() }
    Shortcut { enabled: !Documents.active && Engine.docCount > 1; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("close-others")); onActivated: Documents.requestCloseOthers(Engine.currentDoc) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Tab"));          onActivated: Engine.selectDocStep(1) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Tab"));    onActivated: Engine.selectDocStep(-1) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+V"));        onActivated: if (Engine.hasImage) win.splitView = !win.splitView }
    Shortcut { sequence: (Engine.shortcutsRevision, Engine.shortcutFor("F1"));                                             onActivated: win.openHelp(Engine.tool) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Q"));            onActivated: win.close() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+R"));            onActivated: win.rulersVisible = !win.rulersVisible }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+;"));            onActivated: win.showGuides = !win.showGuides }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+;"));        onActivated: win.lockGuides = !win.lockGuides }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+;"));      onActivated: win.snapToGuides = !win.snapToGuides }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+'"));            onActivated: win.showGrid = !win.showGrid }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+]"));        onActivated: canvas.rotateView(15) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+["));        onActivated: canvas.rotateView(-15) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+0"));        onActivated: canvas.resetView() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+M"));        onActivated: canvas.viewMirror = !canvas.viewMirror }
    // Tab hides the docks in the reference implementation — only while the canvas has
    // focus, so a text field keeps its Tab
    Shortcut { sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Tab")); enabled: !Documents.active && (canvas.activeFocus); onActivated: win.canvasOnly = !win.canvasOnly }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("F11"));               onActivated: win.cycleScreenMode(1) }
    Shortcut { enabled: !Documents.active && !Engine.filterActive && !Engine.styleActive; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Z")); onActivated: Engine.undo() }
    Shortcut { enabled: !Documents.active && !Engine.filterActive && !Engine.styleActive; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Z"));      onActivated: Engine.redo() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+N"));      onActivated: if (Engine.hasImage) Layers.newLayer() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+G"));            onActivated: Layers.groupSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+J"));            onActivated: if (Layers.hasSelection && !Layers.filterRowSelected) Layers.layerViaCopy(false) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+G")); onActivated: Layers.toggleClipping() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+G")); onActivated: Layers.ungroupSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+J")); onActivated: Layers.layerViaCopy(true) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("duplicate-layer")); onActivated: Layers.duplicateSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+E")); onActivated: Layers.mergeSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("merge-visible")); onActivated: Layers.mergeVisible() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+E")); onActivated: Layers.stampSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+Shift+E")); onActivated: Layers.stampVisible() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+C")); onActivated: Engine.editCopyMerged() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+V")); onActivated: Engine.editPasteInPlace() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+D")); onActivated: Engine.reselect() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+]"));            onActivated: Layers.raiseSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+["));            onActivated: Layers.lowerSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+]"));      onActivated: Layers.toFrontSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+["));      onActivated: Layers.toBackSelected() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+L"));            onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterBegin("gimp:levels", qsTr("Levels")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+M"));            onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterBegin("gimp:curves", qsTr("Curves")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+U"));            onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterBegin("oma:ps-hue-saturation", qsTr("Hue/Saturation")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+B"));            onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterBegin("oma:ps-color-balance", qsTr("Color Balance")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+Ctrl+F"));      onActivated: if (!Engine.filterActive) Engine.fadeBegin() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+U"));      onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterApplyNow("gimp:desaturate", qsTr("Desaturate")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+I"));            onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterApplyNow("gegl:invert-gamma", qsTr("Invert")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+Shift+L"));  onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.autoContrast() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+I"));        onActivated: if (Engine.hasImage && !Engine.filterActive) imageSizeDialog.show() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+C"));        onActivated: if (Engine.hasImage && !Engine.filterActive) canvasSizeDialog.show() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+0"));            onActivated: canvas.zoomFit() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+1"));            onActivated: canvas.zoomActual() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl++"));            onActivated: canvas.zoomBy(1.25) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+-"));            onActivated: canvas.zoomBy(0.8) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("B"));                 onActivated: win.selectToolGroup("brush", false, "B") }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && Tools.isPaint(Engine.tool); sequence: (Engine.shortcutsRevision, Engine.shortcutFor("previous-brush")); onActivated: BrushLib.selectStep(-1) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && Tools.isPaint(Engine.tool); sequence: (Engine.shortcutsRevision, Engine.shortcutFor("next-brush")); onActivated: BrushLib.selectStep(1) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && Tools.isPaint(Engine.tool); sequence: (Engine.shortcutsRevision, Engine.shortcutFor("first-brush")); onActivated: BrushLib.selectStep(-1, true) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && Tools.isPaint(Engine.tool); sequence: (Engine.shortcutsRevision, Engine.shortcutFor("last-brush")); onActivated: BrushLib.selectStep(1, true) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+B"));           onActivated: win.selectToolGroup("brush", true, "Shift+B") }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("S"));                 onActivated: canvas.toolShortcut(Tools.toolClone, Engine.shortcutFor("S")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("J"));                 onActivated: win.selectToolGroup("retouch", false, "J") }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+J")); onActivated: win.selectToolGroup("retouch", true, "Shift+J") }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("O"));                 onActivated: canvas.toolShortcut(Tools.toolDodge, Engine.shortcutFor("O")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("X"));                 onActivated: Engine.swapColors() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("D"));                 onActivated: Engine.defaultColors() }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("E"));                 onActivated: canvas.toolShortcut(Tools.toolEraser, Engine.shortcutFor("E")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("I"));                 onActivated: win.selectToolGroup("sample", false, "I") }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("G"));                 onActivated: win.selectToolGroup("fill", false, "G") }
    Shortcut { autoRepeat: false; enabled: !Documents.active;
        sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+G"))   // PS: bucket and gradient share the G slot
        onActivated: win.selectToolGroup("fill", true, "Shift+G")
    }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("T"));                 onActivated: canvas.toolShortcut(Tools.toolText, Engine.shortcutFor("T")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("R"));                 onActivated: canvas.toolShortcut(Tools.toolRotateView, Engine.shortcutFor("R")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+I"));           onActivated: win.selectToolGroup("sample", true, "Shift+I") }
    Shortcut { autoRepeat: false; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("V")); enabled: !Documents.active && (Engine.toolStack); onActivated: canvas.toolShortcut(Tools.toolMove, Engine.shortcutFor("V")) }
    Shortcut { autoRepeat: false; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("M")); enabled: !Documents.active && (Engine.toolStack); onActivated: win.selectToolGroup("marquee", false, "M") }
    Shortcut { autoRepeat: false; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+M")); enabled: !Documents.active && (Engine.toolStack); onActivated:
        win.selectToolGroup("marquee", true, "Shift+M") }
    Shortcut { sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+D")); enabled: !Documents.active && Engine.hasImage; onActivated: Engine.deselect() }
    Shortcut { enabled: !Documents.active && Engine.selectionPresent && !Engine.busy && !Engine.filterActive && !Engine.quickMask
        sequence: (Engine.shortcutsRevision, Engine.shortcutFor("refine-selection")); onActivated: refineSelectionDialog.show() }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+W")); onActivated: win.selectToolGroup("selection", true, "Shift+W") }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("W")); onActivated: win.selectToolGroup("selection", false, "W") }
    Shortcut { autoRepeat: false; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("L")); enabled: !Documents.active && (Engine.toolStack); onActivated: canvas.toolShortcut(Tools.toolLasso, Engine.shortcutFor("L")) }
    Shortcut { sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+A")); enabled: !Documents.active && Engine.hasImage; onActivated: Engine.selectAll() }
    Shortcut { sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+I")); enabled: !Documents.active && Engine.hasImage; onActivated: Engine.selectInverse() }
    Shortcut { autoRepeat: false; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("C")); enabled: !Documents.active && (Engine.toolStack); onActivated: canvas.toolShortcut(Tools.toolCrop, Engine.shortcutFor("C")) }
    Shortcut { sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Q")); enabled: !Documents.active && (Engine.hasImage); onActivated: Engine.toggleQuickMask() }
    Shortcut { autoRepeat: false; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+T")); enabled: !Documents.active && (Engine.toolStack); onActivated: win.selectTool(Tools.toolTransform) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+X"));   onActivated: if (Engine.hasImage) Engine.editCut() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+C"));  onActivated: if (Engine.hasImage) Engine.editCopy() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+V")); onActivated: if (Engine.hasImage) Engine.editPaste() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("]"));                 onActivated: Engine.brushSize = Math.min(300, Engine.brushSize * 1.15 + 1) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("["));                 onActivated: Engine.brushSize = Math.max(1, Engine.brushSize / 1.15 - 1) }

    Shortcut { enabled: !Documents.active && canvas.activeFocus && !Engine.busy; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("select-layer-above")); onActivated: Layers.selectStep(-1) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && !Engine.busy; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("select-layer-below")); onActivated: Layers.selectStep(1) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && !Engine.busy; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("extend-layer-above")); onActivated: Layers.selectStep(-1, true) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && !Engine.busy; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("extend-layer-below")); onActivated: Layers.selectStep(1, true) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus && !Engine.busy; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("lock-transparency")); onActivated: Layers.setSelectedLock(0, !Layers.selectedLock(0)) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+K")); onActivated: preferencesDialog.show() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+Shift+K")); onActivated: { preferencesDialog.page = 5; preferencesDialog.show() } }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+F")); onActivated: if (Engine.hasImage && !Engine.filterActive) Engine.filterRepeatLast() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+F")); onActivated: if (Engine.hasImage && !Engine.filterActive) filterSearchDialog.show() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("help-search")); onActivated: win.searchHelp() }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Y")); onActivated: if (Colour.proofProfile.length > 0) Colour.setProofEnabled(!Colour.proofEnabled) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Y")); onActivated: if (Colour.proofEnabled) Colour.setGamutWarning(!Colour.gamutWarning) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+F6")); onActivated: if (Engine.hasImage && !Engine.filterActive) modifySelectionDialog.showOp("feather") }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("P")); onActivated: canvas.toolShortcut(Tools.toolPen, Engine.shortcutFor("P")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("U")); onActivated: canvas.toolShortcut(Tools.toolShape, Engine.shortcutFor("U")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("K")); onActivated: canvas.toolShortcut(Tools.toolInk, Engine.shortcutFor("K")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("H")); onActivated: canvas.toolShortcut(Tools.toolHand, Engine.shortcutFor("H")) }
    Shortcut { autoRepeat: false; enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Z")); onActivated: canvas.toolShortcut(Tools.toolZoom, Engine.shortcutFor("Z")) }
    Shortcut { enabled: !Documents.active; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+F")); onActivated: win.cycleScreenMode(-1) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+Tab")); onActivated: win.panelsHidden = !win.panelsHidden }
    Shortcut { enabled: !Documents.active && canvas.activeFocus; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+]")); onActivated: Engine.brushHardness = Math.min(1, Engine.brushHardness + 0.25) }
    Shortcut { enabled: !Documents.active && canvas.activeFocus; sequence: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+[")); onActivated: Engine.brushHardness = Math.max(0, Engine.brushHardness - 0.25) }

    Connections {
        target: Engine
        function onMessage(severity, domain, text) {
            win.statusMessage = "[" + domain + "] " + text
            win.statusSeverity = severity
        }
        function onImageChanged() { canvas.reloadImage() }
        function onImageResized() { canvas.reloadImage() }
        function onDirtyRegion(x, y, w, h) { canvas.updateRegion(x, y, w, h) }
    }

    FileDialog {
        id: openDialog
        objectName: "openImageDialog"
        title: qsTr("Open")
        fileMode: FileDialog.OpenFiles
        options: FileDialog.HideNameFilterDetails
        // The Qt Quick chooser on Linux matches globs case-sensitively. A camera
        // card can contain .DNG, .dng and mixed-case suffixes in the same folder.
        function fileFilter(label, patterns) {
            // Some choosers show the beginning of the pattern list even with
            // HideNameFilterDetails. Lead with readable examples.
            const globs = patterns.replace(/[a-z]/g, c => "[" + c + c.toUpperCase() + "]")
            return label + " (" + patterns + " " + globs + ")"
        }
        readonly property string rawPatterns: "*.dng *.DNG " + Raw.nameFilters.filter(p => p !== "*.dng").join(" ")
        nameFilters: [fileFilter(qsTr("Images"), "*.psd *.psb *.png *.jpg *.jpeg *.webp *.tif *.tiff *.bmp *.exr " + rawPatterns),
                      fileFilter(qsTr("RAW"), rawPatterns),
                      qsTr("DNG files") + " (*.dng *.DNG *.Dng *.DnG *.dNG *.dNg *.DNg *.dnG)",
                      qsTr("All files (*)")]
        onAccepted: {for (const file of selectedFiles) if (!Engine.openForUser(file)) break}
    }
    FileDialog {
        id: openLayersDialog
        objectName: "openLayersDialog"
        title: qsTr("Open as Layers")
        fileMode: FileDialog.OpenFiles
        options: openDialog.options
        nameFilters: openDialog.nameFilters
        onAccepted: {
            const before = FontLib.missing.length
            for (const file of selectedFiles) if (!Documents.openAsLayers(file)) break
            if (FontLib.missing.length > before) FontLib.offerMissing()
        }
    }
    ExportDialog {id:exportDialog;parent:C.Overlay.overlay;onClosed:canvas.forceActiveFocus()}
    FileDialog {
        id: smartSourceDialog
        objectName: "smartSourceDialog"
        property int mode: 0
        property int documentId: -1
        property int layerId: -1
        title: mode === 3 ? qsTr("Relink Smart Object to File") : mode === 2 ? qsTr("Replace Smart Object Contents") : mode === 1 ? qsTr("Place Linked") : qsTr("Place Embedded")
        fileMode: FileDialog.OpenFile
        options: openDialog.options
        nameFilters: openDialog.nameFilters
        onAccepted: Engine.smartApplySource(mode, documentId, layerId, selectedFile)
        Connections {
            target: Engine
            function onSmartSourceRequested(mode, documentId, layerId) {
                smartSourceDialog.mode = mode
                smartSourceDialog.documentId = documentId
                smartSourceDialog.layerId = layerId
                smartSourceDialog.open()
            }
        }
    }
    DocumentCloseDialog { parent: C.Overlay.overlay }
    RecoveryDialog { id: recoveryDialog; parent: C.Overlay.overlay }
    Component { id: referenceWindowComponent; ReferenceWindow {} }
    Component {
        id: helpWindowComponent
        HelpWindow { findShortcut: (Engine.shortcutsRevision, Engine.shortcutFor("help-search")) }
    }
    ProgressCard {
        // Keep the open indicator in the canvas, even with a wide dock.
        readonly property point middle: docArea.mapToItem(win.contentItem, docArea.width / 2, docArea.height / 2)
        x: Math.round(opening ? middle.x - width / 2 : (parent.width - width) / 2)
        y: Math.round(opening ? middle.y - height / 2 : statusBar.y - height - 16)
        z: 50
    }
    Connections {
        target: Recovery
        function onProblem(message) { win.statusMessage=message;win.statusSeverity=1 }
    }
    FileDialog {
        id: documentSaveDialog
        objectName: "documentSaveDialog"
        title: Documents.copying ? qsTr("Save a copy of the document") : qsTr("Save OmaImage document")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Layered document (*.psd)"), qsTr("Large document (*.psb)")]
        defaultSuffix: selectedNameFilter.index === 1 ? "psb" : "psd"
        onAccepted: Documents.acceptPath(selectedFile)
        onRejected: if(Documents.awaitingPath)Documents.cancel()
        Connections {
            target: Documents
            function onSavePathRequested(suggested) { documentSaveDialog.selectedFile=suggested;documentSaveDialog.open() }
            function onSavePathDismissed() { documentSaveDialog.close() }
        }
    }
    ColorDialog {
        id: colorDialog
        title: qsTr("Foreground colour — sRGB values")
        selectedColor: Engine.brushColor
        onAccepted: Engine.brushColor = selectedColor
    }
    ColorDialog {
        id: textColorDialog
        title: qsTr("Text colour — sRGB values")
        onAccepted: Engine.textColor = selectedColor
    }
    ColorDialog {
        id: bgColorDialog
        title: qsTr("Background colour — sRGB values")
        selectedColor: Engine.backgroundColor
        onAccepted: Engine.backgroundColor = selectedColor
    }
}
