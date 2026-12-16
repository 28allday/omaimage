import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic as C
import "ui"

// Keep the menus and window controls on the first row. Only the workspace
// tabs move to a second row if the gap between them is too narrow.
Rectangle {
    id: root
    objectName: "appTitleBar"
    property Window target: null
    // The shell (Main.qml): dialogs, tool selection, the canvas.
    property var shell: null
    readonly property bool can: Engine.hasImage && !Engine.filterActive
    // filters and adjustments are unavailable on a group;
    // a Smart Object of it takes them.
    readonly property bool canHistory: can && !Engine.styleActive
    readonly property bool canStack: can && !Engine.busy && !Engine.styleActive && Layers.selectedCount>=2 && !Layers.filterRowSelected
    readonly property bool canFilter: can && !Layers.selectedIsGroup
    // A run of filter entries: every one opens the generic live-preview
    // dialog on its GEGL op. { n: display name, op: "gegl:…" }
    component FxItems: Repeater {
        delegate: SMenuItem {
            required property var modelData
            text: modelData.n + "…"
            enabled: root.canFilter
            onTriggered: Engine.filterBegin(modelData.op, modelData.n)
        }
    }
    // Select ▸ Load Selection's model: the saved channels, re-read whenever
    // the document or its item tree changes (a function call binds to nothing)
    property int channelsRev: 0
    readonly property var savedSelections: (channelsRev, Engine.hasImage ? Engine.savedSelections() : [])
    Connections {
        target: Engine
        function onDocsChanged() { root.channelsRev++ }
        function onImageChanged() { root.channelsRev++ }
    }
    Connections {
        target: Layers
        function onLayersChanged() { root.channelsRev++ }
    }

    implicitHeight: Theme.hTitleBar * (workspaceBar.stacked ? 2 : 1)
    color: Theme.panelBg

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width; height: Theme.hairline
        color: Theme.border
    }

    // Window gestures belong to the title and the empty bar, so they
    // cannot steal clicks from the menus or document action buttons.
    component WindowDragArea: Item {
        TapHandler {
            onDoubleTapped: if (root.target)
                root.target.visibility = root.target.visibility === Window.Maximized
                                         ? Window.Windowed : Window.Maximized
        }
        DragHandler {
            target: null
            onActiveChanged: if (active && root.target) root.target.startSystemMove()
        }
    }
    WindowDragArea {
        anchors.left: parent.left; anchors.right: identity.right
        height: Theme.hTitleBar
    }
    WindowDragArea {
        x: menuBar.x + menuBar.width
        width: Math.max(0, (workspaceBar.stacked ? windowActions.x : workspaceBar.x) - x)
        height: Theme.hTitleBar
    }
    WindowDragArea {
        x: workspaceBar.x + workspaceBar.width
        width: Math.max(0, (workspaceBar.stacked ? root.width : windowActions.x) - x)
        y: workspaceBar.y
        height: Theme.hTitleBar
    }
    WindowDragArea {
        visible: workspaceBar.stacked
        width: workspaceBar.x
        y: workspaceBar.y
        height: Theme.hTitleBar
    }

    // ── identity ────────────────────────────────────────────────────────
    Row {
        id: identity
        anchors.left: parent.left
        anchors.leftMargin: Theme.s3
        anchors.verticalCenter: menuBar.verticalCenter
        spacing: Theme.s2
        Image {
            anchors.verticalCenter: parent.verticalCenter
            width: 18; height: 18
            source: OmaAssetPath + "/omaimage.svg"
            sourceSize: Qt.size(44, 44)
            smooth: true
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: Theme.appName
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsControl
            font.weight: Theme.wHeading
            color: Theme.textPrimary
        }
    }

    // ── menus ───────────────────────────────────────────────────────────
    C.MenuBar {
        id: menuBar
        objectName: "applicationMenuBar"
        anchors.left: identity.right
        anchors.leftMargin: Theme.s4
        height: Theme.hTitleBar
        background: Item {}
        delegate: C.MenuBarItem {
            id: mbi
            implicitHeight: menuBar.height
            horizontalPadding: Theme.s2
            verticalPadding: 0
            contentItem: Text {
                text: mbi.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsControl
                color: mbi.highlighted ? Theme.textPrimary : Theme.textSecondary
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: Theme.rControl
                color: mbi.highlighted ? Theme.controlBg : "transparent"
            }
        }

        StyledMenu {
            title: qsTr("File")
            SMenuItem { objectName:"scriptPlugins"; text:qsTr("Scripts and Plug-ins…"); enabled:!Engine.busy && !Documents.active; onTriggered:root.shell.studio.showPage(0) }
            SMenuItem { objectName:"cloudActions"; text:qsTr("Cloud Actions…"); enabled:!Engine.busy && !Documents.active; onTriggered:root.shell.studio.showPage(1) }
            SMenuItem { text: qsTr("New Image…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+N")); enabled: !Documents.active; onTriggered: root.shell.newImageDialog.show() }
            SMenuItem { objectName:"assistNew"; text:qsTr("Generate Image…"); enabled:root.shell.assistDialog.canGenerate; onTriggered:root.shell.assistDialog.show("generate",true) }
            SMenuItem { text: qsTr("Open…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+O")); onTriggered: root.shell.openDialog.open() }
            SMenuItem { text: qsTr("Open as Layers…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+O")); enabled: Engine.hasImage && !Documents.active; onTriggered: root.shell.openLayersDialog.open() }
            SMenuItem { objectName: "placeEmbeddedMenuItem"; text: qsTr("Place Embedded…"); enabled: root.can && !Documents.active && !Engine.busy && !Engine.styleActive; onTriggered: Engine.smartChooseSource(0) }
            SMenuItem { objectName: "placeLinkedMenuItem"; text: qsTr("Place Linked…"); enabled: root.can && !Documents.active && !Engine.busy && !Engine.styleActive; onTriggered: Engine.smartChooseSource(1) }
            StyledMenu {
                id: recentMenu;title:qsTr("Open Recent")
                Instantiator {
                    model: Documents.recentDocuments
                    delegate: SMenuItem {
                        required property var modelData
                        text:modelData.name;enabled:modelData.available && !Documents.active
                        onTriggered:Engine.openForUser(modelData.url)
                        tooltip: modelData.path
                    }
                    onObjectAdded: (index, object) => recentMenu.insertItem(index,object)
                    onObjectRemoved: (index, object) => recentMenu.removeItem(object)
                }
                SMenuItem {text:qsTr("No recent documents");visible:Documents.recentDocuments.length===0;enabled:false}
                MenuSep {}
                SMenuItem {text:qsTr("Clear Recent");enabled:Documents.recentDocuments.length>0;onTriggered:Documents.clearRecent()}
            }
            SMenuItem { text: qsTr("Save"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+S")); enabled: Engine.hasImage; onTriggered: Documents.save() }
            SMenuItem { text: qsTr("Save As…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+S")); enabled: Engine.hasImage; onTriggered: Documents.saveAs() }
            SMenuItem { text: qsTr("Save Copy…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("save-copy")); enabled: Engine.hasImage && !Documents.active; onTriggered: Documents.saveCopy() }
            SMenuItem { text: qsTr("Revert…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("revert")); enabled: Engine.hasImage && !Documents.active && Documents.canRevert(Engine.currentDoc); onTriggered: Documents.requestRevert(Engine.currentDoc) }
            SMenuItem { text: qsTr("File Information…"); enabled: Engine.hasImage && !Documents.active; onTriggered: root.shell.metadataDialog.show() }
            SMenuItem { text: qsTr("Export As…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+E")); enabled: Engine.hasImage && !Documents.active; onTriggered: root.shell.exportDialog.show() }
            SMenuItem { objectName:"printProduction"; text:qsTr("Print Production…"); enabled:root.can && !Engine.busy && !Documents.active; onTriggered:root.shell.printProduction.show() }
            SMenuItem { text: qsTr("Session Recovery…"); onTriggered: root.shell.recoveryDialog.show() }
            MenuSep {}
            SMenuItem { text: qsTr("Close"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+W")); enabled: Engine.hasImage; onTriggered: Documents.requestClose(Engine.currentDoc) }
            SMenuItem { text: qsTr("Close All"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("close-all")); enabled: Engine.hasImage && !Documents.active; onTriggered: Documents.requestCloseAll() }
            SMenuItem { text: qsTr("Close Others"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("close-others")); enabled: Engine.docCount > 1 && !Documents.active; onTriggered: Documents.requestCloseOthers(Engine.currentDoc) }
            SMenuItem { text: qsTr("Quit"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Q")); onTriggered: root.target.close() }
        }
        StyledMenu {
            title: qsTr("Edit")
            SMenuItem { text: qsTr("Undo"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Z")); enabled: root.canHistory; onTriggered: Engine.undo() }
            SMenuItem { text: qsTr("Redo"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Z")); enabled: root.canHistory; onTriggered: Engine.redo() }
            SMenuItem {
                text: Engine.fadeTitle === "" ? qsTr("Fade…") : qsTr("Fade %1…").arg(Engine.fadeTitle)
                shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+Ctrl+F"))
                enabled: Engine.fadeTitle !== "" && !Engine.filterActive
                onTriggered: Engine.fadeBegin()
            }
            MenuSep {}
            SMenuItem { text: qsTr("Cut"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+X")); enabled: Engine.hasImage; onTriggered: Engine.editCut() }
            SMenuItem { text: qsTr("Copy"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+C")); enabled: Engine.hasImage; onTriggered: Engine.editCopy() }
            SMenuItem { text: qsTr("Copy Merged"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+C")); enabled: root.can; onTriggered: Engine.editCopyMerged() }
            SMenuItem { text: qsTr("Paste in Place"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+V")); enabled: root.can; onTriggered: Engine.editPasteInPlace() }
            SMenuItem { text: qsTr("Paste"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+V")); enabled: Engine.hasImage; onTriggered: Engine.editPaste() }
            MenuSep {}
            SMenuItem { objectName: "aiFillMenuItem"; text: qsTr("AI Fill…")
                tooltip: qsTr("Select the area to remove, then preview the background repair on this computer.")
                enabled: root.shell.aiFillDialog.available
                onTriggered: root.shell.aiFillDialog.show() }
            SMenuItem { text: qsTr("Fill Foreground"); enabled: Engine.hasImage; onTriggered: Engine.editFill(0) }
            SMenuItem { text: qsTr("Fill Background"); enabled: Engine.hasImage; onTriggered: Engine.editFill(1) }
            SMenuItem { text: qsTr("Clear"); enabled: Engine.hasImage; onTriggered: Engine.editClear() }
            MenuSep {}
            SMenuItem { text: qsTr("Free Transform"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+T")); enabled: Engine.hasImage && Engine.toolStack; onTriggered: root.shell.selectTool(Tools.toolTransform) }
            StyledMenu {
                title: qsTr("Transform")
                SMenuItem { text: qsTr("Scale"); enabled: Engine.hasImage && Engine.toolStack; onTriggered: root.shell.selectTool(Tools.toolScale) }
                SMenuItem { text: qsTr("Rotate"); enabled: Engine.hasImage && Engine.toolStack; onTriggered: root.shell.selectTool(Tools.toolRotate) }
                SMenuItem { text: qsTr("Perspective"); enabled: Engine.hasImage && Engine.toolStack; onTriggered: root.shell.selectTool(Tools.toolPerspective) }
                SMenuItem { text: qsTr("Handle Transform"); enabled: Engine.hasImage && Engine.toolStack; onTriggered: root.shell.selectTool(Tools.toolHandle) }
                SMenuItem { text: qsTr("Liquify (Warp)"); enabled: Engine.hasImage && Engine.toolStack; onTriggered: root.shell.selectTool(Tools.toolWarp) }
                MenuSep {}
                SMenuItem { objectName:"photoPuppet"; text:qsTr("Puppet Warp…"); enabled:root.can && Layers.selectedCount===1 && !Engine.busy; onTriggered:root.shell.photoWarp.show(1) }
                SMenuItem { objectName:"photoPerspective"; text:qsTr("Perspective Warp…"); enabled:root.can && Layers.selectedCount===1 && !Engine.busy; onTriggered:root.shell.photoWarp.show(2) }
                SMenuItem { objectName:"photoScale"; text:qsTr("Content-Aware Scale…"); enabled:root.can && Layers.selectedCount===1 && !Engine.busy; onTriggered:root.shell.photoWarp.show(3) }
            }
            MenuSep {}
            SMenuItem { text: qsTr("Keyboard Shortcuts…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+Shift+K")); onTriggered: { root.shell.preferencesDialog.page = 5; root.shell.preferencesDialog.show() } }
            SMenuItem { text: qsTr("Preferences…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+K")); onTriggered: Engine.requestDialog("preferences") }
        }
        StyledMenu {
            title: qsTr("Image")
            StyledMenu {
                title: qsTr("Adjustments")
                SMenuItem { text: qsTr("Light…"); enabled: root.can; onTriggered: Engine.filterBeginByOp("oma:light") }
                SMenuItem { text: qsTr("Clarity / Dehaze…"); enabled: root.can; onTriggered: Engine.filterBeginByOp("oma:clarity-dehaze") }
                SMenuItem { text: qsTr("Grain…"); enabled: root.can; onTriggered: Engine.filterBeginByOp("oma:grain") }
                MenuSep {}
                SMenuItem { text: qsTr("Brightness/Contrast…"); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-brightness-contrast", qsTr("Brightness/Contrast")) }
                SMenuItem { text: qsTr("Levels…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+L")); enabled: root.can; onTriggered: Engine.filterBegin("gimp:levels", qsTr("Levels")) }
                SMenuItem { text: qsTr("Curves…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+M")); enabled: root.can; onTriggered: Engine.filterBegin("gimp:curves", qsTr("Curves")) }
                SMenuItem { text: qsTr("Exposure…"); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-exposure", qsTr("Exposure")) }
                SMenuItem { text: qsTr("Shadows/Highlights…"); enabled: root.can; onTriggered: Engine.filterBegin("gegl:shadows-highlights", qsTr("Shadows/Highlights")) }
                MenuSep {}
                SMenuItem { text: qsTr("Vibrance…"); enabled: root.can; onTriggered: Engine.filterBeginByOp("oma:vibrance") }
                SMenuItem { text: qsTr("Hue/Saturation…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+U")); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-hue-saturation", qsTr("Hue/Saturation")) }
                SMenuItem { text: qsTr("Color Balance…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+B")); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-color-balance", qsTr("Color Balance")) }
                SMenuItem { text: qsTr("Black & White…"); enabled: root.can; onTriggered: Engine.filterBegin("gegl:mono-mixer", qsTr("Black & White")) }
                SMenuItem { text: qsTr("Photo Filter…"); enabled: root.can; onTriggered: Engine.filterBeginByOp("oma:ps-photo-filter") }
                SMenuItem { text: qsTr("Channel Mixer…"); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-channel-mixer", qsTr("Channel Mixer")) }
                SMenuItem { text: qsTr("Selective Color…"); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-selective-color", qsTr("Selective Color")) }
                MenuSep {}
                SMenuItem { text: qsTr("Threshold…"); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-threshold", qsTr("Threshold")) }
                SMenuItem { text: qsTr("Posterize…"); enabled: root.can; onTriggered: Engine.filterBegin("oma:ps-posterize", qsTr("Posterize")) }
                MenuSep {}
                SMenuItem { text: qsTr("Auto Tone"); enabled: root.can; onTriggered: Engine.filterApplyNow("gegl:stretch-contrast", qsTr("Auto Tone")) }
                SMenuItem { text: qsTr("Auto Color"); enabled: root.can; onTriggered: Engine.filterApplyNow("gegl:color-enhance", qsTr("Auto Color")) }
                SMenuItem { text: qsTr("Equalize"); enabled: root.can; onTriggered: Engine.equalize() }
                MenuSep {}
                SMenuItem { text: qsTr("Desaturate"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+U")); enabled: root.can; onTriggered: Engine.filterApplyNow("gimp:desaturate", qsTr("Desaturate")) }
                SMenuItem { text: qsTr("Invert"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+I")); enabled: root.can; onTriggered: Engine.filterApplyNow("gegl:invert-gamma", qsTr("Invert")) }
            }
            SMenuItem { text: qsTr("Auto Contrast"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+Shift+L")); enabled: root.can; onTriggered: Engine.autoContrast() }
            MenuSep {}
            SMenuItem { text: qsTr("Image Size…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+I")); enabled: root.can; onTriggered: root.shell.imageSizeDialog.show() }
            SMenuItem {
                objectName: "aiUpscaleMenuItem"
                text: qsTr("AI Upscale…")
                enabled: root.can && root.shell.upscaleDialog.available
                onTriggered: root.shell.upscaleDialog.show()
            }
            SMenuItem { text: qsTr("Canvas Size…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+C")); enabled: root.can; onTriggered: root.shell.canvasSizeDialog.show() }
            SMenuItem { objectName:"assistExtend"; text:qsTr("AI Extend…"); enabled:root.shell.assistDialog.available; onTriggered:root.shell.assistDialog.show("extend") }
            StyledMenu {
                title: qsTr("Image Rotation")
                SMenuItem { text: qsTr("180°"); enabled: root.can; onTriggered: Engine.imageRotate(2) }
                SMenuItem { text: qsTr("90° Clockwise"); enabled: root.can; onTriggered: Engine.imageRotate(1) }
                SMenuItem { text: qsTr("90° Counter Clockwise"); enabled: root.can; onTriggered: Engine.imageRotate(3) }
                MenuSep {}
                SMenuItem { text: qsTr("Flip Canvas Horizontal"); enabled: root.can; onTriggered: Engine.imageFlip(false) }
                SMenuItem { text: qsTr("Flip Canvas Vertical"); enabled: root.can; onTriggered: Engine.imageFlip(true) }
            }
        }
        StyledMenu {
            title: qsTr("Layer")
            SMenuItem { text: qsTr("New Layer"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+N")); enabled: Engine.hasImage; onTriggered: Layers.newLayer() }
            SMenuItem { objectName:"newArtboardMenuItem"; text:qsTr("New Artboard…"); enabled:root.can && !Engine.busy && !Engine.styleActive && !Engine.textEditing && !Documents.active; onTriggered:Engine.requestDialog("new-artboard") }
            LayerFillMenu {}
            LayerAdjustmentMenu {}
            SmartObjectMenu {}
            SMenuItem {
                text: Layers.filterRowSelected ? qsTr("Delete Smart Filter") : qsTr("Delete Layer")
                enabled: Engine.hasImage && Layers.hasSelection
                onTriggered: Layers.removeSelected()
            }
            SMenuItem { text: qsTr("Duplicate Layer"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("duplicate-layer")); enabled: Engine.hasImage && Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.duplicateSelected() }
            SMenuItem { text: qsTr("Group Layers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+G")); enabled: Engine.hasImage && Layers.hasSelection; onTriggered: Layers.groupSelected() }
            SMenuItem { objectName: "layerViaCopyMenuItem"; text: qsTr("Layer via Copy"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+J")); enabled: root.can && Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.layerViaCopy(false) }
            SMenuItem { text: qsTr("Layer via Cut"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+J")); enabled: root.can && Layers.hasSelection && !Layers.filterRowSelected && Engine.selectionPresent; onTriggered: Layers.layerViaCopy(true) }
            SMenuItem { text: qsTr("Ungroup Layers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+G")); enabled: root.can && Layers.selectedIsGroup; onTriggered: Layers.ungroupSelected() }
            SMenuItem { text: qsTr("Merge Down / Layers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+E")); enabled: root.can && Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.mergeSelected() }
            SMenuItem { text: qsTr("Merge Visible"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("merge-visible")); enabled: root.can && true; onTriggered: Layers.mergeVisible() }
            SMenuItem { text: qsTr("Stamp Layers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+E")); enabled: root.can && Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.stampSelected() }
            SMenuItem { text: qsTr("Stamp Visible"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+Shift+E")); enabled: root.can && true; onTriggered: Layers.stampVisible() }
            MenuSep {}
            SMenuItem { text: Layers.selectedIsClipped ? qsTr("Release Clipping Mask") : qsTr("Create Clipping Mask"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+G")); enabled: root.can && Layers.selectedCount === 1 && !Layers.filterRowSelected; onTriggered: Layers.toggleClipping() }
            LayerMaskMenu {}
            ShapeLayerMenu {}
            // Type, a fill or a shape as plain pixels (a fill keeps its path as a vector mask).
            SMenuItem { text: qsTr("Rasterize Layer"); enabled: Engine.hasImage && !Engine.filterActive; onTriggered: Layers.rasterizeSelected() }
            LayerStyleMenu {}
            StyledMenu {
                title:qsTr("Photograph Stack")
                SMenuItem { objectName:"photoAlign"; enabled:root.canStack; text:qsTr("Auto-Align Layers"); onTriggered:Editing.photoStack(0) }
                SMenuItem { objectName:"photoBlend"; enabled:root.canStack; text:qsTr("Auto-Blend Layers"); onTriggered:Editing.photoStack(1) }
                MenuSep {}
                SMenuItem { objectName:"photoPanorama"; enabled:root.canStack; text:qsTr("Panorama"); onTriggered:Editing.photoStack(2) }
                SMenuItem { objectName:"photoFocus"; enabled:root.canStack; text:qsTr("Focus Stack"); onTriggered:Editing.photoStack(3) }
            }
            LayerAlignMenu {}
            LayerDistributeMenu {}
            MenuSep {}
            SMenuItem { text: qsTr("Bring to Front"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+]")); enabled: Engine.hasImage && Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.toFrontSelected() }
            SMenuItem { text: qsTr("Bring Forward"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+]")); enabled: Engine.hasImage && Layers.hasSelection; onTriggered: Layers.raiseSelected() }
            SMenuItem { text: qsTr("Send Backward"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+[")); enabled: Engine.hasImage && Layers.hasSelection; onTriggered: Layers.lowerSelected() }
            SMenuItem { text: qsTr("Send to Back"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+[")); enabled: Engine.hasImage && Layers.hasSelection && !Layers.filterRowSelected; onTriggered: Layers.toBackSelected() }
            MenuSep {}
            SMenuItem { text: qsTr("Add Alpha Channel"); enabled: Engine.hasImage && Layers.hasSelection; onTriggered: Layers.addAlphaToSelected() }
            MenuSep {}
            SMenuItem { text: qsTr("Merge Smart Filters"); enabled: Engine.hasImage && Layers.selectedHasFilters && !Layers.selectedIsAdjustment && !Engine.filterActive; onTriggered: Layers.mergeFilters() }
            MenuSep {}
            SMenuItem { text: qsTr("Set Filter Mask from Selection"); enabled: Engine.hasImage && Layers.filterRowSelected && !Engine.filterActive; onTriggered: Layers.maskSelectedFromSelection() }
            SMenuItem { text: qsTr("Delete Filter Mask"); enabled: Engine.hasImage && Layers.filterRowSelected && !Engine.filterActive; onTriggered: Layers.maskSelectedClear() }
        }
        StyledMenu {
            title: qsTr("Type")
            SMenuItem { text: qsTr("Font Manager…"); onTriggered: Engine.requestDialog("font-browser") }
            SMenuItem { text: qsTr("Text Properties"); onTriggered: { root.shell.selectTool(Tools.toolText); root.shell.showToolProperties() } }
            SMenuItem { text: qsTr("Character"); onTriggered: root.shell.showTypography(false) }
            SMenuItem { text: qsTr("Paragraph"); onTriggered: root.shell.showTypography(true) }
            MenuSep {}
            SMenuItem { text: qsTr("Align Left"); enabled: Engine.textLayerSelected; onTriggered: Engine.textJustify = 0 }
            SMenuItem { text: qsTr("Align Centre"); enabled: Engine.textLayerSelected; onTriggered: Engine.textJustify = 2 }
            SMenuItem { text: qsTr("Align Right"); enabled: Engine.textLayerSelected; onTriggered: Engine.textJustify = 1 }
            SMenuItem { text: qsTr("Justify"); enabled: Engine.textLayerSelected; onTriggered: Engine.textJustify = 3 }
            MenuSep {}
            SMenuItem { text: qsTr("Commit Text"); enabled: Engine.textEditing; onTriggered: Engine.textEditFinished() }
            SMenuItem { text: qsTr("Cancel Text"); enabled: Engine.textEditing; onTriggered: Engine.textEditCancelled() }
        }
        StyledMenu {
            // Menu.visible would OPEN the popup, so the menu always shows;
            // selection needs the tool stack, the items just disable.
            title: qsTr("Select")
            SMenuItem { objectName:"assistSubject"; text:qsTr("Subject…"); enabled:root.can && root.shell.selectionDialog.available; onTriggered:root.shell.selectionDialog.show("subject") }
            SMenuItem { objectName:"assistSky"; text:qsTr("Sky…"); enabled:root.can && root.shell.selectionDialog.available; onTriggered:root.shell.selectionDialog.show("sky") }
            SMenuItem { objectName:"assistPeople"; text:qsTr("People…"); enabled:root.can && root.shell.selectionDialog.available; onTriggered:root.shell.selectionDialog.show("people") }
            SMenuItem { objectName:"assistAnimal"; text:qsTr("Animal…"); enabled:root.can && root.shell.selectionDialog.available; onTriggered:root.shell.selectionDialog.show("animal") }
            SMenuItem { objectName:"assistObject"; text:qsTr("Object…"); enabled:root.can && root.shell.selectionDialog.available; onTriggered:root.shell.selectionDialog.show("object") }
            MenuSep {}
            SMenuItem { objectName: "colorRangeMenu"; text: qsTr("Color Range…"); enabled: root.can && !Engine.quickMask
                onTriggered: root.shell.colorRangeDialog.show() }
            SMenuItem { objectName: "growColorMenu"; text: qsTr("Grow by Color…"); enabled: root.can && Engine.selectionPresent && !Engine.quickMask
                onTriggered: root.shell.extendSelectionDialog.show(true) }
            SMenuItem { objectName: "similarColorMenu"; text: qsTr("Similar Colors…"); enabled: root.can && Engine.selectionPresent && !Engine.quickMask
                onTriggered: root.shell.extendSelectionDialog.show(false) }
            SMenuItem { objectName: "transformSelectionMenu"; text: qsTr("Transform Selection"); enabled: root.can && Engine.toolStack && Engine.selectionPresent && !Engine.quickMask
                onTriggered: { if (Engine.selectTransform()) root.shell.canvas.forceActiveFocus() } }
            MenuSep {}
            SMenuItem { text: qsTr("All"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+A")); enabled: root.can; onTriggered: Engine.selectAll() }
            SMenuItem { text: qsTr("None"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+D")); enabled: root.can; onTriggered: Engine.deselect() }
            SMenuItem { text: qsTr("Reselect"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+D")); enabled: root.can && Engine.reselectAvailable; onTriggered: Engine.reselect() }
            SMenuItem { text: qsTr("Invert"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+I")); enabled: root.can; onTriggered: Engine.selectInverse() }
            MenuSep {}
            StyledMenu {
                title: qsTr("Modify")
                enabled: root.can && Engine.selectionPresent
                SMenuItem { objectName: "smoothSelectionMenu"; text: qsTr("Smooth…"); onTriggered: root.shell.modifySelectionDialog.showOp("smooth") }
                SMenuItem { text: qsTr("Border…");  onTriggered: root.shell.modifySelectionDialog.showOp("border") }
                SMenuItem { text: qsTr("Sharpen");  onTriggered: Engine.selectSharpen() }
                SMenuItem { text: qsTr("Grow…");    onTriggered: root.shell.modifySelectionDialog.showOp("grow") }
                SMenuItem { text: qsTr("Shrink…");  onTriggered: root.shell.modifySelectionDialog.showOp("shrink") }
                SMenuItem { text: qsTr("Feather…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Shift+F6")); onTriggered: root.shell.modifySelectionDialog.showOp("feather") }
            }
            MenuSep {}
            SMenuItem { objectName: "refineSelectionMenu"; text: qsTr("Select and Mask…")
                shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("refine-selection"))
                enabled: root.can && Engine.selectionPresent && !Engine.quickMask
                onTriggered: root.shell.refineSelectionDialog.show() }
            SMenuItem { objectName: "refineEdgeBrushMenu"; text: qsTr("Refine Edge Brush…")
                enabled: root.can && Engine.toolStack && Engine.selectionPresent && !Engine.quickMask
                onTriggered: root.shell.modifySelectionDialog.showOp("edge-brush") }
            // Quick Mask: the selection becomes a red channel the brush paints
            // (black masks, white selects); the same item leaves it again.
            // Undo can flip the state, so the check re-binds after a trigger.
            SMenuItem { objectName: "quickMaskMenuItem"; text: qsTr("Edit in Quick Mask Mode"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Q")); checkable: true; checked: Engine.quickMask
                        enabled: Engine.hasImage
                        onTriggered: { Engine.toggleQuickMask(); checked = Qt.binding(() => Engine.quickMask) } }
            SMenuItem { text: qsTr("Quick Mask Options…"); enabled: Engine.hasImage; onTriggered: root.shell.quickMaskOptionsDialog.show() }
            MenuSep {}
            // saved selections live in the Channels panel; these are the
            // standard way in. The Load list re-reads on every change.
            SMenuItem { text: qsTr("Save Selection"); enabled: Engine.hasImage && Engine.toolStack
                        onTriggered: { if (Engine.channelSaveSelection() >= 0) root.shell.rightDock.activate("channels") } }
            SMenuItem { text: qsTr("Load Selection…"); enabled: Engine.hasImage && root.savedSelections.length > 0
                        onTriggered: root.shell.loadSelectionDialog.show() }
            MenuSep {}
            SMenuItem { text: qsTr("Selection to Path"); enabled: Engine.hasImage && Engine.toolStack; onTriggered: { Engine.pathFromSelection(); root.shell.rightDock.activate("paths") } }
            SMenuItem { text: qsTr("Path to Selection"); enabled: Engine.hasImage && Engine.selectedPathId >= 0; onTriggered: Engine.pathToSelection(Engine.selectedPath()) }
        }
        StyledMenu {
            title: qsTr("Filter")
            SMenuItem { objectName:"assistGenerate"; text:qsTr("Generate Image…"); enabled:root.shell.assistDialog.canGenerate; onTriggered:root.shell.assistDialog.show("generate") }
            SMenuItem { objectName:"assistEdit"; text:qsTr("Edit with Prompt…"); enabled:root.can && root.shell.assistDialog.available; onTriggered:root.shell.assistDialog.show("edit") }
            MenuSep {}
            SMenuItem {
                text: Engine.lastFilterTitle === "" ? qsTr("Last Filter") : qsTr("Last Filter: %1").arg(Engine.lastFilterTitle)
                shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+F"))
                enabled: root.canFilter && Engine.lastFilterTitle !== ""
                onTriggered: Engine.filterRepeatLast()
            }
            StyledMenu {
                title: qsTr("Recent")
                enabled: Engine.recentFilters.length > 0
                Repeater {
                    model: Engine.recentFilters
                    SMenuItem {
                        required property int index
                        required property var modelData
                        text: modelData.title + "…"
                        enabled: root.canFilter
                        onTriggered: Engine.filterReopenRecent(index)
                    }
                }
            }
            SMenuItem { text: qsTr("Search Filters…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+F")); enabled: root.canFilter; onTriggered: Engine.requestDialog("filter-search") }
            MenuSep {}
            // the layer becomes a Smart Object, and the filters then applied to it stay editable.
            SMenuItem { text: qsTr("Convert for Smart Filters"); enabled: Engine.hasImage && Layers.hasSelection && !Layers.filterRowSelected && !Documents.active && !Engine.busy && !Engine.filterActive && !Engine.styleActive; onTriggered: Engine.smartConvert() }
            MenuSep {}
            // the original filters only: OmaImage offers no effect that
            // The reference editor cannot open (Engine.filterCatalog is the same list).
            StyledMenu {
                title: qsTr("Blur")
                FxItems { model: [
                    { n: qsTr("Box Blur"), op: "gegl:box-blur" },
                    { n: qsTr("Gaussian Blur"), op: "gegl:gaussian-blur" },
                    { n: qsTr("Lens Blur"), op: "gegl:lens-blur" },
                    { n: qsTr("Motion Blur"), op: "gegl:motion-blur-linear" },
                    { n: qsTr("Radial Blur (Spin)"), op: "gegl:motion-blur-circular" },
                    { n: qsTr("Radial Blur (Zoom)"), op: "gegl:motion-blur-zoom" },
                    { n: qsTr("Smart Blur"), op: "gegl:bilateral-filter" },
                    { n: qsTr("Surface Blur"), op: "gegl:gaussian-blur-selective" }] }
            }
            StyledMenu {
                title: qsTr("Distort")
                FxItems { model: [
                    { n: qsTr("Pinch"), op: "oma:ps-pinch" },
                    { n: qsTr("Polar Coordinates"), op: "gegl:polar-coordinates" },
                    { n: qsTr("Ripple"), op: "gegl:ripple" },
                    { n: qsTr("Spherize"), op: "gegl:spherize" },
                    { n: qsTr("Twirl"), op: "gegl:whirl-pinch" },
                    { n: qsTr("Wave"), op: "gegl:waves" }] }
            }
            StyledMenu {
                title: qsTr("Noise")
                FxItems { model: [
                    { n: qsTr("Add Noise"), op: "gegl:noise-rgb" },
                    { n: qsTr("Dust & Scratches"), op: "oma:ps-dust-scratches" },
                    { n: qsTr("Median"), op: "gegl:median-blur" },
                    { n: qsTr("Reduce Noise"), op: "gegl:noise-reduction" }] }
            }
            StyledMenu {
                title: qsTr("Pixelate")
                FxItems { model: [
                    { n: qsTr("Color Halftone"), op: "gegl:newsprint" },
                    { n: qsTr("Crystallize"), op: "oma:ps-crystallize" },
                    { n: qsTr("Facet"), op: "oma:ps-facet" },
                    { n: qsTr("Mosaic"), op: "gegl:pixelize" }] }
            }
            StyledMenu {
                title: qsTr("Render")
                FxItems { model: [
                    { n: qsTr("Clouds"), op: "gegl:plasma" },
                    { n: qsTr("Lens Flare"), op: "gegl:lens-flare" }] }
            }
            StyledMenu {
                title: qsTr("Sharpen")
                FxItems { model: [
                    { n: qsTr("Smart Sharpen"), op: "oma:ps-smart-sharpen" },
                    { n: qsTr("Unsharp Mask"), op: "gegl:unsharp-mask" }] }
            }
            StyledMenu {
                title: qsTr("Stylize")
                FxItems { model: [
                    { n: qsTr("Emboss"), op: "gegl:emboss" },
                    { n: qsTr("Find Edges"), op: "gegl:edge" },
                    { n: qsTr("Oil Paint"), op: "gegl:oilify" },
                    { n: qsTr("Wind"), op: "gegl:wind" }] }
            }
            StyledMenu {
                title: qsTr("Video")
                FxItems { model: [
                    { n: qsTr("De-Interlace"), op: "gegl:deinterlace" }] }
            }
            StyledMenu {
                title: qsTr("Other")
                FxItems { model: [
                    { n: qsTr("High Pass"), op: "gegl:high-pass" },
                    { n: qsTr("Maximum"), op: "oma:ps-maximum" },
                    { n: qsTr("Minimum"), op: "oma:ps-minimum" },
                    { n: qsTr("Offset"), op: "oma:ps-offset" }] }
            }
        }
        StyledMenu {
            title: qsTr("View")
            SMenuItem { objectName: "hdrPreviewAction"; text: qsTr("HDR Preview"); enabled: Engine.hasImage && !Engine.busy; onTriggered: HdrPreview.open(root.shell) }
            SMenuItem { text: qsTr("Colour Management…"); onTriggered: root.shell.colourDialog.show() }
            SMenuItem { text: qsTr("Proof Setup…"); onTriggered: root.shell.proofSetupDialog.show() }
            SMenuItem { text: qsTr("Proof Colours"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Y")); checkable: true; checked: Colour.proofEnabled
                        enabled: Colour.proofProfile.length > 0
                        onTriggered: { Colour.setProofEnabled(!Colour.proofEnabled); checked = Qt.binding(() => Colour.proofEnabled) } }
            SMenuItem { text: qsTr("Gamut Warning"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Y")); checkable: true; checked: Colour.gamutWarning
                        enabled: Colour.proofEnabled
                        onTriggered: { Colour.setGamutWarning(!Colour.gamutWarning); checked = Qt.binding(() => Colour.gamutWarning) } }
            MenuSep {}
            SMenuItem { text: qsTr("Fit on Screen"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+0")); onTriggered: root.shell.canvas.zoomFit() }
            SMenuItem { text: qsTr("100%"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+1")); onTriggered: root.shell.canvas.zoomActual() }
            SMenuItem { text: qsTr("Zoom In"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl++")); onTriggered: root.shell.canvas.zoomBy(1.25) }
            SMenuItem { text: qsTr("Zoom Out"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+-")); onTriggered: root.shell.canvas.zoomBy(0.8) }
            MenuSep {}
            MenuSep {}
            StyledMenu {
                title: qsTr("Rotate View")
                SMenuItem { text: qsTr("15° Clockwise"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+]")); onTriggered: root.shell.canvas.rotateView(15) }
                SMenuItem { text: qsTr("15° Counter Clockwise"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+[")); onTriggered: root.shell.canvas.rotateView(-15) }
                SMenuItem { text: qsTr("90° Clockwise"); onTriggered: root.shell.canvas.rotateView(90) }
                SMenuItem { text: qsTr("90° Counter Clockwise"); onTriggered: root.shell.canvas.rotateView(-90) }
                SMenuItem { text: qsTr("180°"); onTriggered: root.shell.canvas.rotateView(180) }
                MenuSep {}
                SMenuItem { text: qsTr("Reset View"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+0")); enabled: root.shell.canvas.viewRotation !== 0 || root.shell.canvas.viewMirror; onTriggered: root.shell.canvas.resetView() }
            }
            SMenuItem { text: qsTr("Mirror View"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+M")); checkable: true; checked: root.shell.canvas.viewMirror; onTriggered: root.shell.canvas.viewMirror = !root.shell.canvas.viewMirror }
            MenuSep {}
            SMenuItem { text: qsTr("Rulers"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+R")); checkable: true; checked: root.shell.rulersVisible; onTriggered: root.shell.rulersVisible = !root.shell.rulersVisible }
            SMenuItem { text: qsTr("Show Guides"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+;")); checkable: true; checked: root.shell.showGuides; onTriggered: root.shell.showGuides = !root.shell.showGuides }
            SMenuItem { text: qsTr("Lock Guides"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+;")); checkable: true; checked: root.shell.lockGuides; onTriggered: root.shell.lockGuides = !root.shell.lockGuides }
            SMenuItem { text: qsTr("Clear Guides"); enabled: (Engine.guidesRevision, Engine.hasImage && Engine.guideCount() > 0); onTriggered: Engine.guidesClear() }
            SMenuItem { text: qsTr("New Guide…"); enabled: Engine.hasImage; onTriggered: root.shell.newGuideDialog.show() }
            SMenuItem { text: qsTr("Show Grid"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+'")); checkable: true; checked: root.shell.showGrid; onTriggered: root.shell.showGrid = !root.shell.showGrid }
            SMenuItem { text: qsTr("Grid Settings…"); enabled: Engine.hasImage; onTriggered: root.shell.gridDialog.show() }
            MenuSep {}
            SMenuItem { text: qsTr("Snap"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+;")); checkable: true; checked: root.shell.snapToGuides; onTriggered: root.shell.snapToGuides = !root.shell.snapToGuides }
            StyledMenu {
                title: qsTr("Snap To")
                SMenuItem { text: qsTr("Guides"); checkable: true; checked: root.shell.snapGuides; onTriggered: root.shell.snapGuides = !root.shell.snapGuides }
                SMenuItem { text: qsTr("Grid"); checkable: true; checked: root.shell.snapGrid; enabled: root.shell.showGrid; onTriggered: root.shell.snapGrid = !root.shell.snapGrid }
                SMenuItem { text: qsTr("Document Bounds"); checkable: true; checked: root.shell.snapCanvas; onTriggered: root.shell.snapCanvas = !root.shell.snapCanvas }
                SMenuItem { text: qsTr("Layers"); checkable: true; checked: root.shell.snapLayers; onTriggered: root.shell.snapLayers = !root.shell.snapLayers }
                SMenuItem { text: qsTr("Paths"); checkable: true; checked: root.shell.snapPaths; onTriggered: root.shell.snapPaths = !root.shell.snapPaths }
            }
            MenuSep {}
            SMenuItem { text: qsTr("Split View"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Alt+V")); checkable: true; checked: root.shell.splitView; enabled: Engine.hasImage; onTriggered: root.shell.splitView = !root.shell.splitView }
            SMenuItem { text: qsTr("New Reference Window"); enabled: Engine.hasImage; onTriggered: root.shell.openReferenceWindow() }
            SMenuItem { text: qsTr("Next Document"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Tab")); enabled: Engine.docCount > 1; onTriggered: Engine.selectDocStep(1) }
            SMenuItem { text: qsTr("Previous Document"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Tab")); enabled: Engine.docCount > 1; onTriggered: Engine.selectDocStep(-1) }
            MenuSep {}
            SMenuItem { text: qsTr("Canvas Only"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Tab")); checkable: true; checked: root.shell.canvasOnly; onTriggered: root.shell.canvasOnly = !root.shell.canvasOnly }
            SMenuItem { text: qsTr("Next Screen Mode"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("F11")); checkable: true; checked: root.target.visibility === Window.FullScreen; onTriggered: root.shell.cycleScreenMode(1) }
        }
        StyledMenu {
            title: qsTr("Window")
            WorkspaceMenu { shell: root.shell }
            SMenuItem { objectName:"timeline"; text:qsTr("Frame Timeline…"); enabled:root.can && !Engine.busy && !Documents.active; onTriggered:root.shell.studio.showPage(2) }
            MenuSep {}
            SMenuItem { text: qsTr("Tools"); checkable: true; checked: root.shell.toolDockVisible; onTriggered: root.shell.toolDockVisible = !root.shell.toolDockVisible }
            SMenuItem { text: qsTr("Options Bar"); checkable: true; checked: root.shell.optionsBarVisible; onTriggered: root.shell.optionsBarVisible = !root.shell.optionsBarVisible }
            SMenuItem { text: qsTr("Panels"); checkable: true; checked: root.shell.rightDockVisible; onTriggered: root.shell.rightDockVisible = !root.shell.rightDockVisible }
            MenuSep {}
            SMenuItem { text: qsTr("Layers"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.activate("layers") } }
            SMenuItem { text: qsTr("Channels"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.activate("channels") } }
            SMenuItem { text: qsTr("Paths"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.activate("paths") } }
            SMenuItem { text: qsTr("History"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.activate("history") } }
            SMenuItem { objectName:"windowLayerComps"; text:qsTr("Layer Comps"); onTriggered:root.shell.showPanel("layercomps") }
            MenuSep {}
            SMenuItem { text: qsTr("Properties"); onTriggered: root.shell.showProperties() }
            SMenuItem { text:qsTr("Tool Options");onTriggered:root.shell.showToolProperties() }
            Repeater {
                model:[{id:"glyphs",name:qsTr("Glyphs")},{id:"textstyles",name:qsTr("Text Styles")},{id:"effects",name:qsTr("Effects")},{id:"actions",name:qsTr("Actions")}]
                SMenuItem { required property var modelData;text:modelData.name;onTriggered:{root.shell.revealPanels();root.shell.rightDock.activate(modelData.id)} }
            }
            SMenuItem { text: qsTr("Color"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.activate("color") } }
            SMenuItem { objectName: "windowCharacter"; text: qsTr("Character"); onTriggered: root.shell.showTypography(false) }
            SMenuItem { objectName: "windowParagraph"; text: qsTr("Paragraph"); onTriggered: root.shell.showTypography(true) }
            SMenuItem { text: qsTr("Libraries"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.selectResource(0) } }
            SMenuItem { text: qsTr("Adjustments"); onTriggered: { root.shell.revealPanels(); root.shell.rightDock.activate("adjustments") } }
            StyledMenu {
                title: qsTr("Tool Choices")
                Repeater {
                    model: Tools.list.filter(e => e.tool >= 0)
                    SMenuItem {
                        required property var modelData
                        text: modelData.name
                        shortcut: modelData.key !== undefined ? (Engine.shortcutsRevision, Engine.shortcutFor(modelData.key)) : ""
                        enabled: Tools.blocked(modelData, Engine.toolStack) === ""
                        onTriggered: root.shell.selectTool(modelData.tool)
                    }
                }
            }
            SMenuItem { text: qsTr("Reset Layout"); onTriggered: root.shell.resetLayout() }
        }
        StyledMenu {
            title: qsTr("Help")
            SMenuItem { text: qsTr("%1 Help").arg(Theme.appName); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("F1")); onTriggered: root.shell.openHelp(Engine.tool) }
            SMenuItem { text: qsTr("Help for the Current Tool"); enabled: Engine.tool >= 0; onTriggered: root.shell.openHelp(Engine.tool) }
            SMenuItem { text: qsTr("Search Help…"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("help-search")); onTriggered: root.shell.searchHelp() }
            MenuSep {}
            SMenuItem { text: qsTr("Getting Started"); onTriggered: root.shell.openHelpTopic(qsTr("Opening and creating pictures")) }
            SMenuItem { text: qsTr("Local AI Guide"); onTriggered: root.shell.openHelpTopic(qsTr("Local AI tools")) }
            SMenuItem { objectName: "localAiSetupMenu"; text: qsTr("Local AI Setup…"); onTriggered: root.shell.aiSetupDialog.show(false) }
            SMenuItem { text: qsTr("Terminal Commands"); onTriggered: root.shell.openHelpTopic(qsTr("Terminal commands")) }
            SMenuItem { text: qsTr("Agent Skill"); onTriggered: root.shell.openHelpTopic(qsTr("Agent skill")) }
            SMenuItem { text: qsTr("Keyboard Shortcuts"); onTriggered: root.shell.openHelpTopic(qsTr("Keyboard shortcuts")) }
            SMenuItem { text: qsTr("Pen and Tablet"); onTriggered: root.shell.openHelpTopic(qsTr("Pen and tablet")) }
            SMenuItem { text: qsTr("If Something Goes Wrong"); onTriggered: root.shell.openHelpTopic(qsTr("If something goes wrong")) }
            MenuSep {}
            SMenuItem { text: qsTr("About OmaImage"); onTriggered: root.shell.about() }
        }
    }

    WorkspaceBar {
        id: workspaceBar
        workspaces: root.shell.workspaces
        readonly property real start: menuBar.x + menuBar.width + Theme.s2
        readonly property real end: windowActions.x - Theme.s2
        availableWidth: end - start
        readonly property real center: Math.round((root.width - width) / 2)
        x: stacked ? center : Math.round(Math.max(start, Math.min(center, end - width)))
        y: stacked ? Theme.hTitleBar : 0
        height: Theme.hTitleBar
    }

    // ── document actions + window controls ──────────────────────────────
    Row {
        id: windowActions
        objectName: "titleActions"
        anchors.right: parent.right
        anchors.rightMargin: Theme.s2
        anchors.verticalCenter: menuBar.verticalCenter
        spacing: Theme.s1

        IconButton {
            iconName: "save"; shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+S"))
            readonly property bool dirty: Engine.docCount > 0 && Engine.docDirty(Engine.currentDoc)
            text: dirty ? qsTr("Save (unsaved changes)") : qsTr("Save")
            iconColor: dirty ? Theme.accent : Theme.textSecondary
            enabled: Engine.hasImage
            anchors.verticalCenter: parent.verticalCenter
            onClicked: Documents.save()
        }
        IconButton {
            iconName: "undo-2"; text: qsTr("Undo"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Z"))
            enabled: root.canHistory
            anchors.verticalCenter: parent.verticalCenter
            onClicked: Engine.undo()
        }
        IconButton {
            iconName: "redo-2"; text: qsTr("Redo"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+Shift+Z"))
            enabled: root.canHistory
            anchors.verticalCenter: parent.verticalCenter
            onClicked: Engine.redo()
        }
        IconButton {
            id: workspaceButton
            objectName: "workspaceSwitcher"
            iconName: "layout-grid"; text: qsTr("Workspace: %1").arg(root.shell.workspaces.activeName)
            iconColor: root.shell.workspaces.isCustom(root.shell.workspaces.activeId) ? Theme.accent : Theme.textSecondary
            down: pressed || workspaceMenu.visible
            anchors.verticalCenter: parent.verticalCenter
            onClicked: workspaceMenu.popup(workspaceButton, 0, workspaceButton.height)
            WorkspaceMenu { id: workspaceMenu; shell: root.shell; showBuiltins: false }
        }
        IconButton {
            objectName: "titlePreferences"
            iconName: "settings"; text: qsTr("Preferences"); shortcut: (Engine.shortcutsRevision, Engine.shortcutFor("Ctrl+K"))
            anchors.verticalCenter: parent.verticalCenter
            onClicked: Engine.requestDialog("preferences")
        }

        Item { width: Theme.s2; height: 1 }

        IconButton {
            iconName: "minus"; text: qsTr("Minimise")
            anchors.verticalCenter: parent.verticalCenter
            onClicked: if (root.target) root.target.showMinimized()
        }
        IconButton {
            iconName: "square"; text: qsTr("Maximise")
            anchors.verticalCenter: parent.verticalCenter
            onClicked: if (root.target)
                root.target.visibility = root.target.visibility === Window.Maximized
                                         ? Window.Windowed : Window.Maximized
        }
        IconButton {
            iconName: "x"; text: qsTr("Close")
            anchors.verticalCenter: parent.verticalCenter
            iconColor: hovered ? Theme.danger : Theme.textSecondary
            onClicked: if (root.target) root.target.close()
        }
    }
}
