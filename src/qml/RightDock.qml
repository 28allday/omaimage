import QtQuick
import QtCore
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Window
import "ui"
import "PanelLayout.js" as PanelLayout
import "WorkspaceLayout.js" as WorkspaceLayout
import "ui/DraftState.js" as DraftState

Rectangle {
    id: dock
    objectName: "rightDock"
    color: Theme.panelBg
    required property var shell
    property Item canvas: null
    property int layersTab: 0
    property int propertiesTab: 0
    property int colourTab: 0
    property alias resourceTab: resHeader.currentIndex
    property alias toolProperties: toolPropertiesPanel
    property alias effectEditor: effectPanel
    property bool layoutRestored: false
    property bool applying: false
    property bool dragging: false
    readonly property string dragToken: Date.now().toString(36) + Math.random().toString(36)
    property var arrangement: PanelLayout.base()
    property var floatingWindows: ({})
    readonly property var panelItems: [colorPage,swatchesPage,gradientsPage,patternsPage,characterPanel,paragraphPanel,glyphsPanel,textStylesPanel,
        propertiesPanel,adjustmentsPage,librariesPage,toolPropertiesPanel,effectPanel,layersPanel,channelsPanel,pathsPanel,historyPanel,actionsPanel,layerCompsPanel,navigatorPanel,histogramPanel,infoPanel]
    readonly property var panelIds: PanelLayout.defaults.reduce((all,group) => all.concat(group),[])
    readonly property var panelTitles: [qsTr("Color"),qsTr("Swatches"),qsTr("Gradients"),qsTr("Patterns"),qsTr("Character"),qsTr("Paragraph"),qsTr("Glyphs"),qsTr("Text Styles"),
        qsTr("Properties"),qsTr("Adjustments"),qsTr("Libraries"),qsTr("Tool Options"),qsTr("Effects"),qsTr("Layers"),qsTr("Channels"),qsTr("Paths"),qsTr("History"),qsTr("Actions"),qsTr("Layer Comps"),qsTr("Navigator"),qsTr("Histogram"),qsTr("Info")]
    readonly property var inputRoots: panelItems
    function titleFor(id) { return panelIds && panelTitles ? panelTitles[panelIds.indexOf(id)] || "" : "" }
    function groupFor(id) { return arrangement.groups.findIndex(group => group.indexOf(id) >= 0) }
    function isFloating(id) { return arrangement.floating.some(row => row.id === id) }
    function windowFor(id) {
        const row=arrangement.floating.find(item => item.id === id)
        return row ? floatingWindows[row.stack || id] : null
    }
    function addFloatingTab(id,owner,pane) {
        const next=PanelLayout.join(snapshotArrangement(),id,owner,pane)
        if (!next || !setArrangement(next)) return false
        activate(id)
        return true
    }
    function dockWindow(owner) {
        let next=snapshotArrangement()
        const rows=PanelLayout.members(next,owner).sort((a,b) => a.index-b.index)
        for (const row of rows) next=PanelLayout.move(next,row.id,row.home,row.index)
        return setArrangement(next)
    }
    function acceptsDrag(event) {
        return event.getDataAsString("application/x-omaimage-panel-session") === dragToken
            && panelIds.indexOf(event.getDataAsString("application/x-omaimage-panel")) >= 0
    }
    onColourTabChanged: if (layoutRestored && !applying) activate(PanelLayout.defaults[0][colourTab])
    onPropertiesTabChanged: if (layoutRestored && !applying) activate(PanelLayout.defaults[1][propertiesTab])
    onLayersTabChanged: if (layoutRestored && !applying) activate(PanelLayout.defaults[2][layersTab])
    function activate(id) {
        if (panelIds.indexOf(id) < 0) return
        restoreArrangement()
        const group=groupFor(id)
        if (group >= 0) {
            const next=PanelLayout.copy(arrangement); next.active[group]=id; arrangement=next
            if (group === 3) navPopup.open()
        } else if (windowFor(id)) {
            const next=PanelLayout.copy(arrangement)
            PanelLayout.choose(next,id)
            arrangement=next
            const w=windowFor(id)
            w.show(); w.raise(); w.requestActivate()
        }
        applying=true
        const home=PanelLayout.home(id), index=PanelLayout.defaults[home].indexOf(id)
        if (home === 0) colourTab=index
        if (home === 1) propertiesTab=index
        if (home === 2) layersTab=index
        if (home === 3) navTab=index
        applying=false
        syncPanels(); scheduleSave()
    }
    function selectResource(index) { activate("color"); activate("libraries"); resHeader.currentIndex=index; syncResources() }
    function showNavigator(index) { navTab=index; activate(PanelLayout.defaults[3][index]) }
    function showProperties() { activate("properties") }
    function showTypography(paragraph) { activate(paragraph ? "paragraph" : "character") }
    function revealTextInput(key) {
        const paragraph=key === "textPanelWidth/valueInput" || key === "textPanelHeight/valueInput" || key === "textPanelIndent/valueInput"
        showTypography(paragraph)
        const panel=paragraph ? paragraphPanel : characterPanel
        panel.revealInput(key)
    }
    property int navTab: 0
    property var preservedInput: null
    // Reparenting can drop focus. Keep unfinished input without committing it.
    function holdInput() {
        preservedInput=pendingInput
        pendingInput=null
        if (preservedInput) return true
        for (const root of inputRoots) {
            const state=DraftState.captureInput(root)
            if (!state) continue
            const input=DraftState.inputs(root,"",[]).find(field => field.key === state.key).item
            if (DraftState.composing(input)) {
                shell.statusMessage=qsTr("Finish composing text before moving this panel.")
                return false
            }
            preservedInput={root:root,state:state}
            if (input.cancelEdit !== undefined) input.cancelEdit=true
            input.focus=false
            break
        }
        return true
    }
    property var pendingInput: null
    readonly property var pendingField: pendingInput ? (DraftState.inputs(pendingInput.root,"",[]).find(field => field.key === pendingInput.state.key) || {}).item || null : null
    Connections { target:dock.pendingField; ignoreUnknownSignals:true; function onActiveFocusChanged() { Qt.callLater(dock.restorePendingInput) } }
    function restoreDraftInput(state) {
        const root=inputRoots.find(root => DraftState.hasInput(root,state))
        if (!root || !root.visible) return false
        pendingInput={root:root,state:state}
        const w=root.Window.window
        if (w) w.requestActivate()
        Qt.callLater(restorePendingInput)
        return true
    }
    function restorePendingInput() {
        const held=pendingInput
        if (!held || !held.root.visible) return
        const w=held.root.Window.window
        if (!w || !w.active) return
        const input=pendingField
        if (!input) { pendingInput=null; return }
        // Cross-window focus notifications may follow forceActiveFocus(). Wait
        // for the field's focus handler before restoring its raw edit flags.
        if (!input.activeFocus) { input.forceActiveFocus(); return }
        pendingInput=null
        DraftState.restoreInput(held.root,held.state)
    }
    function releaseInput() {
        const held=preservedInput; preservedInput=null
        if (!held || !held.root.visible) return
        pendingInput=held
        const w=held.root.Window.window
        if (w) w.requestActivate()
        Qt.callLater(restorePendingInput)
    }
    Connections { target: dock.shell; function onActiveChanged() { Qt.callLater(dock.restorePendingInput) } }
    function syncResources() {
        // One resource editor, shared with Libraries when its dedicated page is inactive.
        const choices=[[patternsPage,libraryPatternHost,patternResource],[gradientsPage,libraryGradientHost,gradientResource],
            [swatchesPage,librarySwatchesHost,swatchesResource]]
        for (const choice of choices) {
            const host=choice[0].visible ? choice[0] : choice[1]
            if (choice[2].parent !== host) choice[2].parent=host
        }
    }
    function syncPanels() {
        const hosts=[colourGroup.content,propertiesGroup.content,layersGroup.content,navGroup.content]
        for (let i=0; i<panelIds.length; ++i) {
            const id=panelIds[i], panel=panelItems[i], group=groupFor(id), floating=windowFor(id)
            const host=group >= 0 ? hosts[group] : floating ? floating.hostFor(id) : parking
            if (panel.parent !== host) panel.parent=host
            panel.visible=group >= 0 ? arrangement.active[group] === id : !!floating && floating.selected(id)
        }
        syncResources()
    }
    function snapshotArrangement() {
        const state=PanelLayout.copy(arrangement)
        state.floating=state.floating.map(row => Object.assign(row,windowFor(row.id) ? windowFor(row.id).geometryState() : {}))
        return state
    }
    function setArrangement(state) {
        if (!PanelLayout.valid(state)) return false
        if (!holdInput()) return false
        const next=PanelLayout.normalized(state), windows=Object.assign({},floatingWindows)
        for (const row of next.floating) {
            if (row.stack) continue
            if (!windows[row.id]) windows[row.id]=floatingFactory.createObject(dock,{manager:dock,panelId:row.id})
            if (!windows[row.id]) { releaseInput(); return false }
            windows[row.id].place(row)
        }
        floatingWindows=windows; arrangement=next
        syncPanels()
        for (const id of Object.keys(windows)) {
            if (next.floating.some(row => !row.stack && row.id === id)) continue
            const w=windows[id]; delete windows[id]; w.hide(); w.destroy()
        }
        floatingWindows=Object.assign({},windows)
        releaseInput(); scheduleSave(); return true
    }
    function movePanel(id, group, index) {
        const next=PanelLayout.move(snapshotArrangement(),id,group,index)
        if (!next || !setArrangement(next)) return false
        activate(id); return true
    }
    function reorderPanel(id, delta) {
        const group=groupFor(id)
        if (group < 0) {
            const next=snapshotArrangement()
            const row=next.floating.find(item => item.id === id)
            if (!row) return false
            const tabs=PanelLayout.members(next,row.stack || id).filter(item => (item.pane || 0) === (row.pane || 0))
            const other=tabs[tabs.indexOf(row)+delta]
            if (!other) return false
            const a=next.floating.indexOf(row), b=next.floating.indexOf(other)
            next.floating[a]=other; next.floating[b]=row
            return setArrangement(next)
        }
        const index=arrangement.groups[group].indexOf(id)
        return movePanel(id,group,index+(delta > 0 ? 2 : -1))
    }
    function floatPanel(id, position) {
        if (panelIds.indexOf(id) < 0) return false
        const next=snapshotArrangement(), old=next.floating.find(row => row.id === id)
        if (old && PanelLayout.members(next,old.stack || id).length === 1) { activate(id); return true }
        const home=old ? old.home : groupFor(id), index=old ? old.index : next.groups[home].indexOf(id)
        const point=position || shell.contentItem.mapToGlobal(shell.width/2,shell.height/3)
        PanelLayout.remove(next,id)
        next.floating.push({id:id,home:home,index:index,x:Math.round(point.x),y:Math.round(point.y),width:340,height:460,
            screen:shell.screen ? shell.screen.name : ""})
        return setArrangement(next)
    }
    function dockPanel(id) {
        const row=arrangement.floating.find(row => row.id === id)
        return row ? movePanel(id,row.home,row.index) : false
    }
    onResourceTabChanged: scheduleSave()
    onNavTabChanged: scheduleSave()
    property var savedPanelValues: ({})
    function scheduleSave() { if (layoutRestored) saveTimer.restart() }
    function panelValues() {
        const values = {colourTab: colourTab, propertiesTab: propertiesTab, layersTab: layersTab,
            resourceTab: resourceTab, navigatorTab: navTab}
        const topology = snapshotArrangement()
        if (PanelLayout.valid(topology)) values.docking = JSON.stringify(topology)
        if (!legacyHeights) {
            values.colourShare = colourShare
            values.propertiesShare = propertiesShare
            // The split Colour and Properties had before the Layers divider squeezed them.
            values.colourHeld = colourHeld
            values.propertiesHeld = propertiesHeld
        }
        return values
    }
    function saveArrangement() {
        if (!layoutRestored) return
        const values = panelValues()
        let changed = false
        for (const key of Object.keys(values)) {
            if (savedPanelValues[key] === values[key]) continue
            panelSettings.setValue(key, values[key])
            savedPanelValues[key] = values[key]
            changed = true
        }
        if (changed) panelSettings.sync()
    }
    Timer { id: saveTimer; interval: 250; onTriggered: dock.saveArrangement() }
    Component { id: floatingFactory; FloatingPanel { } }
    Item { id: parking; visible: false }
    Settings {
        id: panelSettings
        category: "workspace-panels"
    }
    Component.onCompleted: Qt.callLater(restoreArrangement)
    function restoreArrangement() {
        if (layoutRestored || applying) return
        colourTab = panelSettings.value("colourTab", 0)
        propertiesTab = panelSettings.value("propertiesTab", 0)
        layersTab = panelSettings.value("layersTab", 0)
        resourceTab = panelSettings.value("resourceTab", 0)
        navTab = panelSettings.value("navigatorTab", 0)
        const c = Number(panelSettings.value("colourShare", -1))
        const p = Number(panelSettings.value("propertiesShare", -1))
        const hasShares = WorkspaceLayout.validShares(c, p)
        if (hasShares) {
            colourShare = c; propertiesShare = p
            const ch = Number(panelSettings.value("colourHeld", -1)), ph = Number(panelSettings.value("propertiesHeld", -1))
            if (WorkspaceLayout.validShares(ch, ph)) { colourHeld = ch; propertiesHeld = ph }
        }
        else {
            const sizes = panelSettings.value("sizes", "")
            if (sizes) {
                const old = legacySplit.createObject(dock)
                if (old.restoreState(sizes)) {
                    legacyHeights = [old.topHeight, old.middleHeight]
                    Qt.callLater(applyLegacyHeights)
                }
                old.destroy()
            }
        }
        const encoded = panelSettings.value("docking", "")
        let state=null
        try { state=JSON.parse(encoded) } catch (e) {}
        if (!PanelLayout.valid(state)) {
            if (encoded) shell.statusMessage=qsTr("The saved panel arrangement could not be restored. The default groups are available.")
            state=PanelLayout.base()
            state.active=[PanelLayout.defaults[0][colourTab],PanelLayout.defaults[1][propertiesTab],PanelLayout.defaults[2][layersTab],PanelLayout.defaults[3][navTab]]
            if (!PanelLayout.valid(state)) state=PanelLayout.base()
        }
        setArrangement(state)
        savedPanelValues = panelValues()
        layoutRestored = true
        if (!hasShares) {
            delete savedPanelValues.colourShare
            delete savedPanelValues.propertiesShare
            scheduleSave()
        }
        // Persist recovered or upgraded layouts once, so they reopen as restored.
        if (encoded && savedPanelValues.docking !== encoded) {
            savedPanelValues.docking = encoded
            scheduleSave()
        }
    }
    Component.onDestruction: if (layoutRestored) saveArrangement()
    // Older profiles only stored Qt's three-item SplitView state in pixels.
    Component {
        id: legacySplit
        C.SplitView {
            visible: false
            orientation: Qt.Vertical
            readonly property real topHeight: first.C.SplitView.preferredHeight
            readonly property real middleHeight: second.C.SplitView.preferredHeight
            Item { id: first }
            Item { id: second }
            Item {}
        }
    }

    property var legacyHeights: null
    function applyLegacyHeights() {
        if (!legacyHeights || groups.height <= 0) return
        const room = groups.height - layersMinimum - 2 * Theme.wSplitter
        if (room < 2 * Theme.hDockHeader) return
        const top = legacyHeights[0] > 0 ? legacyHeights[0] : colourShare * groups.height
        const middle = legacyHeights[1] > 0 ? legacyHeights[1] : propertiesShare * groups.height
        const scale = Math.min(1, room / (top + middle))
        colourShare = top * scale / groups.height
        propertiesShare = middle * scale / groups.height
        legacyHeights = null
        scheduleSave()
    }

    property real colourShare: 0.34
    property real propertiesShare: 0.30
    readonly property real layersMinimum: arrangement.active[2] === "layers"
        ? Theme.hDockHeader + layersPanel.implicitHeight : Theme.hDockHeader
    property int fitGroup: -1
    property real fitTarget: -1
    readonly property real fitShareBefore: fitGroup === 0 ? colourShare : fitGroup === 1 ? propertiesShare : -1
    // When Layers needs its minimum height, share the remaining room
    // proportionally so Properties doesn't absorb the entire shortage.
    readonly property real shareHeight: {
        const shares = colourShare + propertiesShare
        if (fitGroup >= 0 || shares <= 0) return groups.height
        const room = groups.height - layersMinimum - 2 * Theme.wSplitter
        return Math.min(groups.height, Math.max(0, room) / shares)
    }
    readonly property real colourBase: Math.round(shareHeight * colourShare)
    readonly property real propertiesBase: Math.round(shareHeight * propertiesShare)
    readonly property bool defaultUpperSplit: Math.abs(colourShare - 0.34) < 1e-6 && Math.abs(propertiesShare - 0.30) < 1e-6
    // Keep both X and Y position rows unclipped in the default Properties split at minimum height and Comfortable density.
    readonly property real propertiesBorrow: fitGroup < 0 && colourHeld < 0 && defaultUpperSplit && arrangement.active[1] === "properties" && propertiesPanel.positionRowsBottom > 0
        ? Math.min(Math.max(0, colourBase - Theme.hDockHeader),
                   Math.max(0, Theme.hDockHeader + Math.ceil(propertiesPanel.positionRowsBottom) + 2 - propertiesBase))
        : 0
    readonly property real colourTarget: fitGroup === 0 ? fitTarget : colourBase - propertiesBorrow
    readonly property real propertiesTarget: fitGroup === 1 ? fitTarget : propertiesBase + propertiesBorrow
    // The heights Colour and Properties had, as shares, before the Layers divider
    // squeezed Colour against Properties' tab bar. While they are held, room given
    // back is split in that proportion, so pulling Layers down again returns the
    // two panels instead of leaving Colour as a tab bar. A drag of their own
    // divider, or a layout applied from outside, replaces them.
    property real colourHeld: -1
    property real propertiesHeld: -1
    onColourHeldChanged: scheduleSave()
    readonly property real colourGoal: fitGroup === 0 || colourHeld < 0 ? colourTarget
        : Math.round(Math.min(groups.height * colourHeld,
            (upperGroups.height - Theme.wSplitter) * colourHeld / (colourHeld + propertiesHeld)))
    property var resizeStart: null
    function trackResize(active, between) {
        if (active) {
            resizeStart = [colourGroup.height, propertiesGroup.height]
            return
        }
        if (!resizeStart || groups.height <= 0) return
        // Qt updates the handle's preferred size before it lays out the inner
        // panels. A fast release can still see their previous frame's heights.
        const stack = Math.max(upperGroups.C.SplitView.minimumHeight,
            Math.min(upperGroups.C.SplitView.maximumHeight, upperGroups.C.SplitView.preferredHeight))
        // The held split is worked from the same stack height, not the panel's last frame.
        const wanted = between || colourHeld < 0 || fitGroup === 0 ? colourGroup.C.SplitView.preferredHeight
            : Math.round(Math.min(groups.height * colourHeld,
                (stack - Theme.wSplitter) * colourHeld / (colourHeld + propertiesHeld)))
        const top = Math.max(Theme.hDockHeader, Math.min(wanted, stack - Theme.wSplitter - Theme.hDockHeader))
        const middle = stack - Theme.wSplitter - top
        if (top !== resizeStart[0] || middle !== resizeStart[1]) {
            if (between || (colourHeld >= 0 && top >= Math.round(groups.height * colourHeld))) {
                colourHeld = -1
                propertiesHeld = -1
            } else if (colourHeld < 0 && top < resizeStart[0]) {
                // Only the Layers divider moved, so Colour is shorter because it was squeezed.
                colourHeld = resizeStart[0] / groups.height
                propertiesHeld = resizeStart[1] / groups.height
            }
            colourShare = top / groups.height
            propertiesShare = middle / groups.height
            releaseEffects()
            scheduleSave()
        }
        resizeStart = null
        // SplitView writes an absolute preferred height during a drag.
        // Restore the proportional bindings for subsequent window resizes.
        upperGroups.C.SplitView.preferredHeight = Qt.binding(() => colourTarget + propertiesTarget + Theme.wSplitter)
        colourGroup.C.SplitView.preferredHeight = Qt.binding(() => colourGoal)
    }
    function fitEffects() {
        if (!effectPanel.opened || groups.height <= 0 || resizeStart) return
        const index = groupFor("effects")
        if (fitGroup !== index) releaseEffects()
        if (index !== 0 && index !== 1) return
        const item = index === 0 ? colourGroup : propertiesGroup
        const other = index === 0 ? propertiesGroup : colourGroup
        const room = groups.height - other.height - layersMinimum - 2 * Theme.wSplitter
        const target = Math.min(Theme.hDockHeader + effectPanel.contentNeeded, room)
        if (target <= item.height + 1) return
        fitTarget = target
        fitGroup = index
    }
    function releaseEffects() {
        fitGroup = -1
        fitTarget = -1
    }
    function captureWorkspaceLayout() {
        const state={colour:colourTab,properties:propertiesTab,layers:layersTab,resources:resHeader.currentIndex,navigator:navTab,
            colourShare:colourShare, propertiesShare:propertiesShare}
        const topology=snapshotArrangement()
        if (JSON.stringify(topology.groups) !== JSON.stringify(PanelLayout.defaults) || topology.floating.length) state.docking=topology
        return state
    }
    function applyWorkspaceLayout(state) {
        legacyHeights = null
        applying=true
        colourTab=state.colour; propertiesTab=state.properties; layersTab=state.layers; navTab=state.navigator
        resHeader.currentIndex=state.resources
        const topology=state.docking || PanelLayout.base()
        if (!state.docking) topology.active=[PanelLayout.defaults[0][colourTab],PanelLayout.defaults[1][propertiesTab],PanelLayout.defaults[2][layersTab],PanelLayout.defaults[3][navTab]]
        setArrangement(topology)
        releaseEffects()
        colourHeld = -1; propertiesHeld = -1
        colourShare = state.colourShare; propertiesShare = state.propertiesShare
        navPopup.close(); applying=false
    }
    function resetPanels() {
        applyWorkspaceLayout({colour:0,properties:0,layers:0,resources:0,navigator:0,colourShare:0.34,propertiesShare:0.30})
    }
    Column {
        id: rail
        width: 28
        anchors.top: parent.top; anchors.bottom: parent.bottom
        spacing: Theme.s1
        Repeater {
            model: [{icon:"navigation",name:qsTr("Navigator")},{icon:"chart-column",name:qsTr("Histogram")},{icon:"info",name:qsTr("Info")}]
            IconButton {
                required property var modelData
                required property int index
                objectName: "workspaceAuxiliary-" + index
                implicitWidth: rail.width; iconName: modelData.icon; text: modelData.name
                onClicked: dock.showNavigator(index)
            }
        }
        Rectangle { width: rail.width-Theme.s2; x: Theme.s1; height: Theme.hairline; color: Theme.border }
        IconButton { objectName:"workspaceCharacterButton"; implicitWidth:rail.width; iconName:"type"; text:qsTr("Character"); onClicked:dock.shell.showTypography(false) }
        IconButton { objectName:"workspaceParagraphButton"; implicitWidth:rail.width; iconName:"pilcrow"; text:qsTr("Paragraph"); onClicked:dock.shell.showTypography(true) }
    }
    Rectangle { x: rail.width; width: Theme.hairline; height: parent.height; color: Theme.border }
    C.SplitView {
        id: groups
        onHeightChanged: if (dock.legacyHeights) Qt.callLater(dock.applyLegacyHeights)
        anchors.fill: parent; anchors.leftMargin: rail.width+Theme.hairline
        orientation: Qt.Vertical
        onResizingChanged: dock.trackResize(resizing, false)
        handle: SplitterHandle { vertical:true; pressed:C.SplitHandle.pressed; hovered:C.SplitHandle.hovered }
        C.SplitView {
            id: upperGroups
            orientation: Qt.Vertical
            C.SplitView.minimumHeight: 2 * Theme.hDockHeader + Theme.wSplitter
            C.SplitView.maximumHeight: Math.max(C.SplitView.minimumHeight, groups.height - dock.layersMinimum - Theme.wSplitter)
            C.SplitView.preferredHeight: dock.colourTarget + dock.propertiesTarget + Theme.wSplitter
            onResizingChanged: dock.trackResize(resizing, true)
            handle: SplitterHandle { vertical:true; pressed:C.SplitHandle.pressed; hovered:C.SplitHandle.hovered }
            DockPanelGroup {
                id: colourGroup; objectName:"colourPanelGroup"; manager:dock; groupIndex:0
                C.SplitView.maximumHeight: Math.max(Theme.hDockHeader, upperGroups.height - Theme.wSplitter - Theme.hDockHeader)
                C.SplitView.preferredHeight: dock.colourGoal
                C.SplitView.minimumHeight: Theme.hDockHeader
            }
            DockPanelGroup {
                id: propertiesGroup; objectName:"propertiesPanelGroup"; manager:dock; groupIndex:1
                C.SplitView.fillHeight: true
                C.SplitView.minimumHeight: Theme.hDockHeader
            }
        }
        DockPanelGroup {
            id: layersGroup; objectName:"layersPanelGroup"; manager:dock; groupIndex:2
            C.SplitView.fillHeight:true
            C.SplitView.minimumHeight:dock.layersMinimum
        }
    }
    C.Popup {
        id: navPopup; objectName:"workspaceNavigatorPopup"
        x:-width; y:0; width:320; height:310; padding:0
        closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutside
        background:Rectangle { color:Theme.panelBg; border.color:Theme.borderStrong }
        contentItem:DockPanelGroup { id:navGroup; manager:dock; groupIndex:3 }
    }
    ColorPanel { id:colorPage; anchors.fill:parent; visible:false }
    Item { id:swatchesPage; anchors.fill:parent; visible:false; implicitHeight:swatchesResource.implicitHeight }
    Item { id:gradientsPage; anchors.fill:parent; visible:false; implicitHeight:gradientResource.implicitHeight }
    Item { id:patternsPage; anchors.fill:parent; visible:false; implicitHeight:patternResource.implicitHeight }
    CharacterPanel { id:characterPanel; anchors.fill:parent; visible:false }
    ParagraphPanel { id:paragraphPanel; anchors.fill:parent; visible:false }
    PropertiesPanel { id:propertiesPanel;anchors.fill:parent;visible:false;shell:dock.shell }
    GlyphsPanel { id:glyphsPanel;anchors.fill:parent;visible:false }
    TextStylesPanel { id:textStylesPanel;anchors.fill:parent;visible:false }
    ActionsPanel { id:actionsPanel;anchors.fill:parent;visible:false }
    FilterDialog { id:effectPanel;anchors.fill:parent;visible:false
        onOpenedChanged:if(opened){dock.shell.revealPanels();dock.activate("effects");Qt.callLater(dock.fitEffects)} else dock.releaseEffects()
        onContentNeededChanged:if(opened)Qt.callLater(dock.fitEffects) }
    ToolOptionsPanel { id:toolPropertiesPanel; enabled:!Engine.filterActive; objectName:"workspaceToolOptions"; anchors.fill:parent; visible:false; canvas:dock.canvas }
    Item {
        id:adjustmentsPage; anchors.fill:parent; visible:false
                LayerAdjustmentMenu { id: adjustmentMenu }
                C.ScrollView {
                    anchors.fill: parent; anchors.margins: Theme.s2
                    clip: true
                    Column {
                        width: parent.width
                        Repeater {
                            model: adjustmentMenu.items
                            ToolButton {
                                required property var modelData
                                objectName: "adjustmentItem-" + modelData.op
                                width: parent.width
                                text: modelData.n; enabled: adjustmentMenu.can
                                onClicked: Engine.adjustmentLayerNew(modelData.op, modelData.n)
                            }
                        }
                    }
                }
    }
    Item {
        id:librariesPage; anchors.fill:parent; visible:false
        implicitHeight: resHeader.height + Theme.s1 + (resSearch.visible ? resSearch.height : 0)
                        + [brushResource, patternResource, gradientResource, swatchesResource][resHeader.currentIndex].implicitHeight
                DockHeader {
                    id: resHeader
                    objectName: "resHeader"
                    anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
                    tabs: [qsTr("Brushes"), qsTr("Patterns"), qsTr("Gradients"), qsTr("Swatches")]
                    readonly property var libs: [BrushLib, PatternLib, GradientLib]
                }
                SearchField {
                    id: resSearch
                    objectName: "resSearch"
                    anchors.top: resHeader.bottom; anchors.topMargin: Theme.s1
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
                    height: Theme.hControl
                    placeholder: qsTr("Filter…")
                    visible: resHeader.currentIndex < 3
                    text: resHeader.currentIndex < 3 ? resHeader.libs[resHeader.currentIndex].filter : ""
                    onTextChanged: if (resHeader.currentIndex < 3) resHeader.libs[resHeader.currentIndex].filter = text
                }
                ResourcePanel {
                    id: brushResource
                    anchors.top: resSearch.bottom; anchors.left: parent.left
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    visible: resHeader.currentIndex === 0
                    model: BrushLib
                }
                Item {
                    id: libraryPatternHost
                    anchors.top: resSearch.bottom; anchors.left: parent.left
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    visible: resHeader.currentIndex === 1
                }
                Item {
                    id: libraryGradientHost
                    anchors.top: resSearch.bottom; anchors.left: parent.left
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    visible: resHeader.currentIndex === 2
                }
                Item {
                    id: librarySwatchesHost
                    anchors.top: resHeader.bottom; anchors.topMargin: Theme.s1; anchors.left: parent.left
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    visible: resHeader.currentIndex === 3
                }
    }
    LayersPanel { id:layersPanel; anchors.fill:parent; visible:false; enabled:!Engine.filterActive }
    ChannelsPanel { id:channelsPanel; anchors.fill:parent; visible:false; enabled:!Engine.filterActive }
    PathsPanel { id:pathsPanel; anchors.fill:parent; visible:false; enabled:!Engine.filterActive }
    HistoryPanel { id:historyPanel; anchors.fill:parent; visible:false }
    LayerCompsPanel { id:layerCompsPanel; anchors.fill:parent; visible:false; engine:Engine; layers:Layers }
    NavigatorPanel { id:navigatorPanel; anchors.fill:parent; visible:false; canvas:dock.canvas }
    HistogramPanel { id:histogramPanel; anchors.fill:parent; visible:false }
    InfoPanel { id:infoPanel; anchors.fill:parent; visible:false; canvas:dock.canvas }
    ResourcePanel { id:patternResource; anchors.fill:parent; model:PatternLib }
    ResourcePanel { id:gradientResource; anchors.fill:parent; model:GradientLib }
    SwatchesPanel { id:swatchesResource; anchors.fill:parent }
}
