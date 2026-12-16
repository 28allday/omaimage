import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// Keep a single implementation of each setting. Only instantiate a second
// set of controls while the popup is in use. The dock can be hidden or torn off.
C.Popup {
    id: popup
    objectName: "canvasToolPopup"
    required property Item canvas
    readonly property var shell: canvas.Window.window
    property int tool: -1
    property int document: -1
    property bool pending: false
    property point anchorPoint
    property Item toolbar: null
    parent: toolbar || C.Overlay.overlay
    // A toolbar pick leaves the canvas ready for the very first stroke.
    // Right-click menus must still consume the click that dismisses them.
    modal: !toolbar
    dim: false
    focus: !toolbar
    padding: Theme.hairline
    margins: Theme.s2
    closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutside
    width: Math.min(Math.round(366 * Theme.densityScale),
                    toolbar ? shell.width - toolbar.width - 2 * margins : parent ? parent.width - 2 * margins : 366)
    height: Math.min(body.item ? body.item.optionsHeight + 2 * padding : Theme.hDockHeader,
                     parent ? Math.max(0, parent.height - 2 * margins) : 600)
    x: toolbar ? toolbar.width + Theme.s1
       : Math.max(margins, !parent || anchorPoint.x + Theme.s1 + width + margins <= parent.width
                ? anchorPoint.x + Theme.s1 : anchorPoint.x - width - Theme.s1)
    y: Math.max(margins, Math.min(toolbar ? anchorPoint.y - toolbar.scrollOffset : anchorPoint.y + Theme.s1,
                                  parent ? parent.height - height - margins : 0))

    function showAt(p) {
        if (visible) close()
        toolbar = null
        const anchor = canvas.mapToItem(parent, p.x, p.y)
        anchorPoint = Qt.point(Math.round(anchor.x), Math.round(anchor.y))
        showOptions()
    }
    function showBeside(dock, cell) {
        if (visible) close()
        toolbar = dock
        // Store the row in content coordinates so it follows a scrolling strip.
        anchorPoint = Qt.point(0, Math.round(cell.mapToItem(dock, 0, 0).y + dock.scrollOffset))
        showOptions()
    }
    function showOptions() {
        tool = Engine.tool
        document = Engine.currentDoc
        pending = canvas.hasPendingTool()
        body.active = true
        open()
    }
    // Keep the same modality until the next open. Changing it while Qt
    // delivers an outside press would swallow the first canvas stroke.
    onClosed: body.active = false
    Connections {
        target: popup.toolbar
        enabled: popup.visible
        function onVisibleChanged() { if (!popup.toolbar.visible) popup.close() }
        function onGroupOpening() { popup.close() }
    }
    Connections {
        target: Engine
        enabled: popup.visible
        function onToolChanged() { if (Engine.tool !== popup.tool) popup.close() }
        function onDocsChanged() { if (Engine.currentDoc !== popup.document || (!popup.toolbar && !Engine.hasImage)) popup.close() }
    }
    background: Rectangle { color: Theme.panelBg; border.color: Theme.borderStrong; radius: Theme.rMenu }
    contentItem: Loader {
        id: body
        active: false
        sourceComponent: ToolOptionsPanel {
            objectName: "canvasToolOptions"
            canvas: popup.canvas
            contextPopup: popup
        }
    }

    component Command: DlgButton {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
    }
    readonly property Component quickActions: Component {
        ColumnLayout {
            id: actions
            spacing: 0
            enabled: Engine.hasImage
            readonly property bool selectionTool: [
                Tools.toolRectSelect, Tools.toolEllipseSelect, Tools.toolLasso, Tools.toolMagnetic,
                Tools.toolRow, Tools.toolColumn, Tools.toolWand, Tools.toolQuickSelect,
                Tools.toolObjectSelect, Tools.toolFgSelect, Tools.toolPatch, Tools.toolAwareMove, Tools.toolExtend
            ].includes(popup.tool)
            readonly property var library: popup.tool === Tools.toolPatternStamp || popup.tool === Tools.toolBucket
                ? PatternLib : popup.tool === Tools.toolGradient ? GradientLib : BrushLib

            OptionRow {
                visible: popup.pending && !(popup.tool === Tools.toolFgSelect && Engine.fgState >= 1)
                Command {
                    objectName: "contextApply"
                    label: popup.tool === Tools.toolPen ? qsTr("Finish Path") : qsTr("Apply")
                    primary: true
                    onClicked: { popup.close(); popup.canvas.applyPendingTool() }
                }
                Command {
                    objectName: "contextCancel"
                    label: qsTr("Cancel Tool")
                    onClicked: { popup.close(); popup.canvas.cancelCanvasTool() }
                }
            }
            OptionRow {
                visible: actions.selectionTool && !popup.pending
                enabled: !Engine.quickMask
                Command {
                    objectName: "contextSelectAll"; label: qsTr("Select All")
                    onClicked: { popup.close(); Engine.selectAll() }
                }
                Command {
                    objectName: "contextDeselect"; label: qsTr("Deselect")
                    enabled: Engine.selectionPresent
                    onClicked: { popup.close(); Engine.deselect() }
                }
                Command {
                    objectName: "contextInvert"; label: qsTr("Invert")
                    enabled: Engine.selectionPresent
                    onClicked: { popup.close(); Engine.selectInverse() }
                }
            }
            OptionRow {
                visible: actions.selectionTool && !popup.pending && !Engine.quickMask && Engine.selectionPresent
                Command {
                    objectName: "contextRefine"; label: qsTr("Select and Mask…")
                    onClicked: { popup.close(); popup.shell.refineSelectionDialog.show() }
                }
                Command {
                    objectName: "contextFeather"; label: qsTr("Feather…")
                    onClicked: { popup.close(); popup.shell.modifySelectionDialog.showOp("feather") }
                }
                Command {
                    objectName: "contextTransformSelection"; label: qsTr("Transform")
                    enabled: Engine.toolStack
                    onClicked: { popup.close(); if (Engine.selectTransform()) popup.canvas.forceActiveFocus() }
                }
            }
            OptionRow {
                visible: (popup.tool === Tools.toolMove ||
                         ((actions.selectionTool || popup.tool === Tools.toolRemove) && Engine.selectionPresent))
                         && !popup.pending && !Engine.quickMask
                Command {
                    objectName: "contextAiFill"
                    visible: Engine.selectionPresent
                    label: qsTr("AI Fill…")
                    enabled: !!popup.shell && popup.shell.aiFillDialog.available
                    onClicked: { popup.close(); popup.shell.aiFillDialog.show() }
                }
                Command {
                    objectName: "contextAiUpscale"
                    visible: popup.tool === Tools.toolMove
                    label: qsTr("AI Upscale…")
                    enabled: !!popup.shell && popup.shell.upscaleDialog.available
                    onClicked: { popup.close(); popup.shell.upscaleDialog.show() }
                }
            }
            OptionRow {
                visible: popup.tool === Tools.toolMove && !popup.pending
                Command {
                    objectName: "contextFreeTransform"; label: qsTr("Free Transform")
                    enabled: Engine.toolStack
                    onClicked: { popup.close(); popup.shell.selectTool(Tools.toolTransform) }
                }
                Command {
                    objectName: "contextDuplicate"; label: qsTr("Duplicate Layer")
                    enabled: Layers.selectedCount === 1 && !Layers.filterRowSelected
                    onClicked: { popup.close(); Layers.duplicateSelected() }
                }
            }
            OptionRow {
                visible: popup.tool === Tools.toolHand || popup.tool === Tools.toolZoom
                Command { label: qsTr("Zoom In"); onClicked: popup.canvas.zoomBy(1.25) }
                Command { label: qsTr("Zoom Out"); onClicked: popup.canvas.zoomBy(0.8) }
            }
            OptionRow {
                visible: popup.tool === Tools.toolRotateView
                Command { objectName: "contextTurnLeft"; label: qsTr("Rotate Left 90°"); onClicked: popup.canvas.rotateView(-90) }
                Command { label: qsTr("Rotate Right 90°"); onClicked: popup.canvas.rotateView(90) }
            }
            OptionRow {
                visible: popup.tool === Tools.toolRotateView
                Command { label: qsTr("Mirror View"); onClicked: popup.canvas.viewMirror = !popup.canvas.viewMirror }
                Command { label: qsTr("Reset View"); onClicked: popup.canvas.resetView() }
            }
            OptionRow {
                visible: (Tools.isPaint(popup.tool) && popup.tool !== Tools.toolInk)
                         || popup.tool === Tools.toolBucket || popup.tool === Tools.toolGradient
                label: actions.library === GradientLib ? qsTr("Gradient")
                       : actions.library === PatternLib ? qsTr("Pattern") : qsTr("Brush")
                Rectangle {
                    width: Theme.hControl; height: width
                    radius: Theme.rControl
                    color: actions.library === BrushLib ? "#E6E9EF" : Theme.controlBg
                    Image {
                        anchors.fill: parent; anchors.margins: 2
                        fillMode: Image.PreserveAspectFit
                        source: visible && actions.library.currentIndex >= 0
                                ? "image://reslib/" + actions.library.kind + "/" + actions.library.currentIndex + "?" + Colour.revision : ""
                    }
                }
                ComboField {
                    id: preset
                    objectName: "contextPreset"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Accessible.name: qsTr("Tool preset")
                    model: visible ? actions.library : null
                    textRole: "name"
                    valueRole: "libIndex"
                    displayText: actions.library.currentName
                    currentValue: actions.library.currentIndex
                    enabled: count > 0
                    onActivated: i => {
                        if (!actions.library.select(valueAt(i))) return
                        if (popup.tool === Tools.toolBucket) Engine.bucketFillMode = 2
                        if (popup.tool === Tools.toolGradient) Engine.gradientLibrary = true
                    }
                }
            }
        }
    }
}
