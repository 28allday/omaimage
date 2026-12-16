import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import "ui"

// The bar under the title bar: the current tool and its most-used
// controls. The full set lives in the Tool Options panel on the right.
Rectangle {
    id: bar
    enabled: !Engine.filterActive
    height: Theme.hOptionsBar
    color: Theme.panelBg
    signal editDone()   // hand keyboard focus back to the canvas
    property Item canvas: null   // Rotate View reads and writes the view here
    readonly property int tool: Engine.tool
    readonly property bool paint: Tools.isPaint(tool)
    property int optionRevision: 0
    Connections { target: Engine; function onToolChanged() { bar.optionRevision++ } function onTsStateChanged() { bar.optionRevision++ } }
    readonly property bool marquee: tool === Tools.toolRectSelect || tool === Tools.toolEllipseSelect || tool === Tools.toolLasso || tool === Tools.toolMagnetic
    // Every tool on TransformOptions: they share interpolation, clipping
    // and the preview, so they share the controls for them.
    readonly property bool transforming: tool === Tools.toolTransform || tool === Tools.toolScale
                                      || tool === Tools.toolRotate || tool === Tools.toolPerspective
                                      || tool === Tools.toolHandle || tool === Tools.toolWarp
    readonly property int cropStyleIndex: {
        optionRevision
        return !Engine.toolOptionBool("fixed-rule-active") ? 0 : Engine.toolOptionInt("fixed-rule") === 3 ? 2 : 1
    }
    readonly property int selectionStyleIndex: {
        optionRevision
        return !Engine.toolOptionBool("fixed-rule-active") ? 0 : Engine.toolOptionInt("fixed-rule") === 3 ? 2 : 1
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width; height: Theme.hairline
        color: Theme.border
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s3
        anchors.rightMargin: Theme.s2
        spacing: Theme.s3

        Icon { name: Tools.icon(bar.tool); color: Theme.accent }
        Text {
            text: Engine.transformingSelection ? qsTr("Transform Selection") : Tools.name(bar.tool)
            textFormat: Text.PlainText
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
            font.weight: Theme.wHeading
            color: Theme.textPrimary
        }
        Rectangle { Layout.preferredWidth: Theme.hairline; Layout.preferredHeight: 20; color: Theme.border }

        SegmentedControl {
            objectName: "selectionModeBar"
            visible: bar.marquee
            enabled: Engine.toolStack
            icons: ["square", "plus", "minus", "copy"]
            names: [qsTr("New selection"), qsTr("Add to selection"), qsTr("Subtract from selection"), qsTr("Intersect selection")]
            currentIndex: { bar.optionRevision; return [2, 0, 1, 3].indexOf(Engine.toolOptionInt("operation")) }
            onActivated: (i) => Engine.setToolOptionInt("operation", [2, 0, 1, 3][i])
        }
        Text { visible: bar.marquee; text: qsTr("Feather"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
        ValueField {
            objectName: "selectionFeatherBar"
            visible: bar.marquee
            enabled: Engine.toolStack
            Layout.preferredWidth: 76
            label: qsTr("Feather"); suffix: "px"; from: 0; to: 1000; decimals: 1
            value: { bar.optionRevision; return Engine.toolOptionBool("feather") ? Engine.toolOptionDouble("feather-radius") : 0 }
            onEdited: (v) => { Engine.setToolOptionBool("feather", v > 0); Engine.setToolOptionDouble("feather-radius", v) }
        }
        Toggle {
            visible: bar.marquee; enabled: Engine.toolStack; label: qsTr("Anti-alias")
            checked: { bar.optionRevision; return Engine.toolOptionBool("antialias") }
            onToggled: Engine.setToolOptionBool("antialias", checked)
        }
        SliderField {
            visible: bar.tool === Tools.toolMagnetic
            objectName: "magneticRadiusBar"
            Layout.preferredWidth: 216
            label: qsTr("Edge radius"); labelWidth: 70
            from: 1; to: 32; decimals: 0; suffix: "px"
            value: { bar.optionRevision; return Engine.toolOptionDouble("edge-radius") }
            onEdited: (v) => Engine.setToolOptionDouble("edge-radius", v)
        }
        SliderField {
            visible: bar.tool === Tools.toolPatch || bar.tool === Tools.toolAwareMove || bar.tool === Tools.toolExtend
            objectName: "repairAdaptationBar"
            Layout.preferredWidth: 240
            label: qsTr("Adaptation"); labelWidth: 78
            from: 0; to: 100; decimals: 0; suffix: "%"
            value: { bar.optionRevision; return Engine.toolOptionDouble("adaptation") }
            onEdited: (v) => Engine.setToolOptionDouble("adaptation", v)
        }
        ComboField {
            id: selectionStyle
            objectName: "selectionStyleBar"
            visible: bar.tool === Tools.toolRectSelect || bar.tool === Tools.toolEllipseSelect
            enabled: Engine.toolStack
            Layout.preferredWidth: 180
            caption: qsTr("Style")
            tooltip: qsTr("Draw freely or constrain the outline to an aspect ratio or exact dimensions.")
            model: [qsTr("Normal"), qsTr("Fixed Ratio"), qsTr("Fixed Size")]
            currentIndex: bar.selectionStyleIndex
            onActivated: (i) => {
                Engine.setToolOptionBool("fixed-rule-active", i !== 0)
                Engine.setToolOptionInt("fixed-rule", i === 2 ? 3 : 0)
                currentIndex = Qt.binding(() => bar.selectionStyleIndex)
            }
        }
        Text { visible: selectionStyle.visible && bar.selectionStyleIndex > 0; text: qsTr("W"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
        ValueField {
            objectName: "selectionWidthBar"
            visible: selectionStyle.visible && bar.selectionStyleIndex > 0
            enabled: Engine.toolStack
            Layout.preferredWidth: 76
            label: qsTr("Width"); from: 0.01; to: 20000; decimals: 2
            readonly property string option: bar.selectionStyleIndex === 1 ? "aspect-numerator" : "desired-fixed-size-width"
            value: { bar.optionRevision; return Engine.toolOptionDouble(option) }
            onEdited: (v) => Engine.setToolOptionDouble(option, v)
        }
        Text { visible: selectionStyle.visible && bar.selectionStyleIndex > 0; text: qsTr("H"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
        ValueField {
            objectName: "selectionHeightBar"
            visible: selectionStyle.visible && bar.selectionStyleIndex > 0
            enabled: Engine.toolStack
            Layout.preferredWidth: 76
            label: qsTr("Height"); from: 0.01; to: 20000; decimals: 2
            readonly property string option: bar.selectionStyleIndex === 1 ? "aspect-denominator" : "desired-fixed-size-height"
            value: { bar.optionRevision; return Engine.toolOptionDouble(option) }
            onEdited: (v) => Engine.setToolOptionDouble(option, v)
        }
        DlgButton {
            visible: bar.marquee || bar.tool === Tools.toolWand || bar.tool === Tools.toolQuickSelect || bar.tool === Tools.toolObjectSelect
            label: qsTr("Select and Mask…")
            enabled: Engine.hasImage && Engine.selectionPresent && !Engine.quickMask && !Engine.busy
            onClicked: bar.Window.window.refineSelectionDialog.show()
        }
        Toggle {
            visible: bar.tool === Tools.toolTransform || bar.tool === Tools.toolScale
            label: qsTr("Keep proportions")
            checked: Engine.transformKeepRatio
            onToggled: { Engine.transformKeepRatio = checked; bar.editDone() }
        }
        // ── Move ────────────────────────────────────────────────────
        ComboField {
            objectName: "moveTargetBar"
            visible: bar.tool === Tools.toolMove
            enabled: Engine.toolStack
            Layout.preferredWidth: 150
            caption: qsTr("Move")
            model: [qsTr("Layer"), qsTr("Selection"), qsTr("Path")]
            currentIndex: { bar.optionRevision; return Engine.toolOptionInt("move-type") }
            onActivated: (i) => { Engine.setToolOptionInt("move-type", i); currentIndex = Qt.binding(() => { bar.optionRevision; return Engine.toolOptionInt("move-type") }) }
        }
        Toggle {
            objectName: "moveAutoSelectBar"
            visible: bar.tool === Tools.toolMove
            enabled: Engine.toolStack
            label: qsTr("Pick layer under pointer")
            checked: { bar.optionRevision; return !Engine.toolOptionBool("move-current") }
            onToggled: Engine.setToolOptionBool("move-current", !checked)
        }
        // ── Crop ────────────────────────────────────────────────────
        ComboField {
            id: cropStyle
            objectName: "cropStyleBar"
            visible: bar.tool === Tools.toolCrop
            enabled: Engine.toolStack
            Layout.preferredWidth: 180
            caption: qsTr("Style")
            tooltip: qsTr("Draw freely or constrain the outline to an aspect ratio or exact dimensions.")
            model: [qsTr("Normal"), qsTr("Fixed Ratio"), qsTr("Fixed Size")]
            currentIndex: bar.cropStyleIndex
            onActivated: (i) => {
                Engine.setToolOptionBool("fixed-rule-active", i !== 0)
                Engine.setToolOptionInt("fixed-rule", i === 2 ? 3 : 0)
                currentIndex = Qt.binding(() => bar.cropStyleIndex)
            }
        }
        ValueField {
            objectName: "cropWidthBar"
            visible: cropStyle.visible && bar.cropStyleIndex > 0
            enabled: Engine.toolStack
            Layout.preferredWidth: 76
            label: qsTr("Width"); from: 0.01; to: 20000; decimals: 2
            readonly property string option: bar.cropStyleIndex === 1 ? "aspect-numerator" : "desired-fixed-size-width"
            value: { bar.optionRevision; return Engine.toolOptionDouble(option) }
            onEdited: (v) => Engine.setToolOptionDouble(option, v)
        }
        ValueField {
            objectName: "cropHeightBar"
            visible: cropStyle.visible && bar.cropStyleIndex > 0
            enabled: Engine.toolStack
            Layout.preferredWidth: 76
            label: qsTr("Height"); from: 0.01; to: 20000; decimals: 2
            readonly property string option: bar.cropStyleIndex === 1 ? "aspect-denominator" : "desired-fixed-size-height"
            value: { bar.optionRevision; return Engine.toolOptionDouble(option) }
            onEdited: (v) => Engine.setToolOptionDouble(option, v)
        }
        Toggle {
            objectName: "cropLayerOnlyBar"
            visible: bar.tool === Tools.toolCrop && bar.width >= 1500
            enabled: Engine.toolStack
            label: qsTr("Selected layer only")
            checked: { bar.optionRevision; return Engine.toolOptionBool("layer-only") }
            onToggled: Engine.setToolOptionBool("layer-only", checked)
        }
        Toggle {
            objectName: "cropGrowBar"
            visible: bar.tool === Tools.toolCrop && bar.width >= 1720
            enabled: Engine.toolStack
            label: qsTr("Allow growing")
            checked: { bar.optionRevision; return Engine.toolOptionBool("allow-growing") }
            onToggled: Engine.setToolOptionBool("allow-growing", checked)
        }
        // ── Colour Picker ───────────────────────────────────────────
        Toggle {
            objectName: "pickerMergedBar"
            visible: bar.tool === Tools.toolPicker
            label: qsTr("Sample all layers")
            checked: { bar.optionRevision; return Engine.toolOptionBool("sample-merged") }
            onToggled: Engine.setToolOptionBool("sample-merged", checked)
        }
        Toggle {
            objectName: "pickerAverageBar"
            visible: bar.tool === Tools.toolPicker
            label: qsTr("Average")
            checked: { bar.optionRevision; return Engine.toolOptionBool("sample-average") }
            onToggled: Engine.setToolOptionBool("sample-average", checked)
        }
        SliderField {
            objectName: "pickerRadiusBar"
            visible: { bar.optionRevision; return bar.tool === Tools.toolPicker && Engine.toolOptionBool("sample-average") }
            Layout.preferredWidth: 170
            label: qsTr("Radius"); labelWidth: 46
            from: 1; to: 300; decimals: 0; suffix: "px"
            value: { bar.optionRevision; return Engine.toolOptionDouble("average-radius") }
            onEdited: (v) => Engine.setToolOptionDouble("average-radius", v)
        }
        // ── Transform family ────────────────────────────────────────
        ComboField {
            objectName: "transformInterpolationBar"
            visible: bar.transforming && bar.width >= 1500
            enabled: Engine.toolStack
            Layout.preferredWidth: 178
            caption: qsTr("Interpolation")
            model: [qsTr("None"), qsTr("Linear"), qsTr("Cubic"), qsTr("NoHalo"), qsTr("LoHalo")]
            currentIndex: { bar.optionRevision; return Engine.toolOptionInt("interpolation") }
            onActivated: (i) => { Engine.setToolOptionInt("interpolation", i); currentIndex = Qt.binding(() => { bar.optionRevision; return Engine.toolOptionInt("interpolation") }) }
        }
        ComboField {
            objectName: "transformClipBar"
            visible: bar.transforming && bar.width >= 1720
            enabled: Engine.toolStack
            Layout.preferredWidth: 208
            caption: qsTr("Clipping")
            model: [qsTr("Adjust"), qsTr("Clip"), qsTr("Crop to result"), qsTr("Crop with aspect")]
            currentIndex: { bar.optionRevision; return Engine.toolOptionInt("clip") }
            onActivated: (i) => { Engine.setToolOptionInt("clip", i); currentIndex = Qt.binding(() => { bar.optionRevision; return Engine.toolOptionInt("clip") }) }
        }
        // ── Warp ────────────────────────────────────────────────────
        ComboField {
            objectName: "warpBehaviourBar"
            visible: bar.tool === Tools.toolWarp
            enabled: Engine.toolStack
            Layout.preferredWidth: 228
            caption: qsTr("Behaviour")
            model: [qsTr("Move pixels"), qsTr("Grow area"), qsTr("Shrink area"), qsTr("Swirl clockwise"), qsTr("Swirl anticlockwise"), qsTr("Erase warping"), qsTr("Smooth warping")]
            currentIndex: { bar.optionRevision; return Engine.toolOptionInt("behavior") }
            onActivated: (i) => { Engine.setToolOptionInt("behavior", i); currentIndex = Qt.binding(() => { bar.optionRevision; return Engine.toolOptionInt("behavior") }) }
        }
        SliderField {
            objectName: "warpSizeBar"
            visible: bar.tool === Tools.toolWarp
            Layout.preferredWidth: 160
            label: qsTr("Size"); labelWidth: 30
            from: 1; to: 1000; decimals: 0; suffix: "px"
            value: { bar.optionRevision; return Engine.toolOptionDouble("effect-size") }
            onEdited: (v) => Engine.setToolOptionDouble("effect-size", v)
        }
        SliderField {
            objectName: "warpStrengthBar"
            visible: bar.tool === Tools.toolWarp && bar.width >= 1500
            Layout.preferredWidth: 170
            label: qsTr("Strength"); labelWidth: 54
            from: 1; to: 100; decimals: 0
            value: { bar.optionRevision; return Engine.toolOptionDouble("effect-strength") }
            onEdited: (v) => Engine.setToolOptionDouble("effect-strength", v)
        }
        // ── Hand and Zoom: the view, not the pixels ─────────────────
        DlgButton {
            objectName: "viewFitBar"
            visible: bar.tool === Tools.toolHand || bar.tool === Tools.toolZoom
            label: qsTr("Fit on screen")
            enabled: Engine.hasImage
            onClicked: if (bar.canvas) bar.canvas.zoomFit()
        }
        DlgButton {
            objectName: "viewActualBar"
            visible: bar.tool === Tools.toolHand || bar.tool === Tools.toolZoom
            label: qsTr("100%")
            enabled: Engine.hasImage
            onClicked: if (bar.canvas) bar.canvas.zoomActual()
        }
        // Common paint controls stay visible at the minimum window width.
        ComboField {
            visible: bar.paint
            Layout.preferredWidth: 204
            caption: qsTr("Mode")
            model: Layers.blendModeNames
            currentIndex: Engine.brushBlendIndex
            onActivated: (i) => Engine.brushBlendIndex = i
        }
        SliderField {
            visible: Engine.brushHasFlow
            Layout.preferredWidth: 150
            label: qsTr("Flow"); labelWidth: 30
            from: 0; to: 100; decimals: 0; suffix: "%"
            value: Math.round(Engine.brushFlow * 100)
            onEdited: (v) => Engine.brushFlow = v / 100
        }
        // Narrow windows drop the secondary sliders first; the full set
        // is always in Properties.
        SliderField {
            visible: bar.paint
            Layout.preferredWidth: 150
            label: qsTr("Opacity"); labelWidth: 46
            from: 0; to: 100; decimals: 0; suffix: "%"
            value: Math.round(Engine.brushOpacity * 100)
            onEdited: (v) => Engine.brushOpacity = v / 100
        }
        SliderField {
            visible: bar.paint
            Layout.preferredWidth: 150
            label: qsTr("Size"); labelWidth: 30
            from: 1; to: 300; decimals: 0; suffix: "px"
            value: Engine.brushSize
            onEdited: (v) => Engine.brushSize = v
        }
        SliderField {
            visible: bar.paint && bar.width >= 1650
            Layout.preferredWidth: 190
            label: qsTr("Hardness"); labelWidth: 52
            from: 0; to: 100; decimals: 0; suffix: "%"
            value: Math.round(Engine.brushHardness * 100)
            onEdited: (v) => Engine.brushHardness = v / 100
        }
        Text {
            visible: bar.tool === Tools.toolClone || bar.tool === Tools.toolHeal
            text: qsTr("Alt-click sets source")
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
        }

        Toggle {
            objectName: "brushDynamicsToggle"
            visible: bar.paint
            label: qsTr("Dynamics")
            checked: Engine.brushDynamics
            onToggled: Engine.brushDynamics = checked
        }

        // dodge / burn, blur / sharpen
        ComboField {
            visible: bar.tool === Tools.toolDodge
            Layout.preferredWidth: 110
            model: [qsTr("Dodge"), qsTr("Burn")]
            currentIndex: Engine.dodgeBurn ? 1 : 0
            onActivated: (i) => Engine.dodgeBurn = i === 1
        }
        ComboField {   // secondary controls step in as width allows
            visible: bar.tool === Tools.toolDodge && bar.width >= 1500
            Layout.preferredWidth: 160
            caption: qsTr("Range")
            model: [qsTr("Shadows"), qsTr("Midtones"), qsTr("Highlights")]
            currentIndex: Engine.dodgeRange
            onActivated: (i) => Engine.dodgeRange = i
        }
        SliderField {
            visible: bar.tool === Tools.toolDodge && bar.width >= 1720
            Layout.preferredWidth: 200
            label: qsTr("Exposure"); labelWidth: 56
            from: 0; to: 100; decimals: 0; suffix: "%"
            value: Math.round(Engine.dodgeExposure)
            onEdited: (v) => Engine.dodgeExposure = v
        }
        ComboField {
            visible: bar.tool === Tools.toolConvolve
            Layout.preferredWidth: 110
            model: [qsTr("Blur"), qsTr("Sharpen")]
            currentIndex: Engine.convolveSharpen ? 1 : 0
            onActivated: (i) => Engine.convolveSharpen = i === 1
        }
        SliderField {
            visible: bar.tool === Tools.toolConvolve && bar.width >= 1500
            Layout.preferredWidth: 150
            label: qsTr("Rate"); labelWidth: 30
            from: 0; to: 100; decimals: 0; suffix: "%"
            value: Math.round(Engine.convolveRate)
            onEdited: (v) => Engine.convolveRate = v
        }

        SliderField {
            visible: bar.tool === Tools.toolWand
            objectName: "wandToleranceBar"
            Layout.preferredWidth: 240
            label: qsTr("Tolerance"); labelWidth: 60
            from: 0; to: 255; decimals: 0
            value: Engine.wandOptions.tolerance
            tooltip: qsTr("Lower Tolerance if too much is selected. Turn on Contiguous in Tool Options to stay in one connected area.")
            onEdited: (v) => Engine.setWandOption("tolerance", v)
        }
        SliderField {
            visible: bar.tool === Tools.toolQuickSelect || bar.tool === Tools.toolRemove
            Layout.preferredWidth: 240
            label: qsTr("Brush size"); labelWidth: 70
            from: 1; to: 300; decimals: 0; suffix: "px"
            value: Engine.brushSize
            onEdited: (v) => Engine.brushSize = v
        }
        Toggle {
            objectName: "aiRemoveBar"
            visible: bar.tool === Tools.toolRemove
            label: qsTr("AI Fill")
            tooltip: qsTr("Use LaMa to rebuild the background under each Remove stroke on this computer.")
            checked: Fill.aiBrush
            onToggled: Fill.aiBrush = checked
        }
        // bucket
        ComboField {
            visible: bar.tool === Tools.toolBucket
            Layout.preferredWidth: 150
            caption: qsTr("Fill")
            model: [qsTr("Foreground"), qsTr("Background"), qsTr("Pattern")]
            tooltip: qsTr("Use the foreground colour, background colour or selected pattern.")
            currentIndex: Engine.bucketFillMode
            onActivated: (i) => Engine.bucketFillMode = i
        }
        SliderField {
            visible: bar.tool === Tools.toolBucket
            Layout.preferredWidth: 240
            label: qsTr("Tolerance"); labelWidth: 60
            from: 0; to: 255; decimals: 0
            value: Engine.bucketTolerance
            onEdited: (v) => Engine.bucketTolerance = v
        }

        // gradient
        ComboField {
            visible: bar.tool === Tools.toolGradient
            Layout.preferredWidth: 130
            caption: qsTr("Shape")
            model: [qsTr("Linear"), qsTr("Radial")]
            tooltip: qsTr("Linear runs from start to end. Radial spreads out from the starting point.")
            currentIndex: Engine.gradientType
            onActivated: (i) => Engine.gradientType = i
        }
        ComboField {
            visible: bar.tool === Tools.toolGradient
            Layout.preferredWidth: 260
            caption: qsTr("Colours")
            model: Tools.gradientSources(GradientLib.currentName)
            tooltip: qsTr("Use foreground and background colours or the preset selected in Gradients.")
            currentIndex: Engine.gradientLibrary ? 1 : 0
            onActivated: (i) => Engine.gradientLibrary = (i === 1)
        }

        // shape tool
        ComboField {
            visible: bar.tool === Tools.toolShape
            Layout.preferredWidth: 228
            caption: qsTr("Shape")
            model: [qsTr("Rectangle"), qsTr("Ellipse"), qsTr("Rounded Rectangle"), qsTr("Polygon"), qsTr("Star"), qsTr("Line"), qsTr("Custom")]
            currentIndex: Engine.shapeKind
            onActivated: (i) => Engine.shapeKind = i
        }
        SliderField {
            visible: bar.tool === Tools.toolShape && Engine.shapeKind === 2 && bar.width >= 1480
            Layout.preferredWidth: 170
            label: qsTr("Radius"); labelWidth: 46
            from: 0; to: 200; decimals: 0; suffix: "px"
            value: Engine.shapeCornerRadius
            onEdited: (v) => Engine.shapeCornerRadius = v
        }
        SliderField {
            visible: bar.tool === Tools.toolShape && (Engine.shapeKind === 3 || Engine.shapeKind === 4) && bar.width >= 1480
            Layout.preferredWidth: 150
            label: Engine.shapeKind === 4 ? qsTr("Points") : qsTr("Sides"); labelWidth: 46
            from: 3; to: 24; decimals: 0
            value: Engine.shapeSides
            onEdited: (v) => Engine.shapeSides = v
        }
        SliderField {
            visible: bar.tool === Tools.toolShape && Engine.shapeKind === 4 && bar.width >= 1480
            Layout.preferredWidth: 150
            label: qsTr("Inner"); labelWidth: 40
            from: 5; to: 95; decimals: 0; suffix: "%"
            value: Engine.shapeStarInner * 100
            onEdited: (v) => Engine.shapeStarInner = v / 100
        }
        SliderField {
            visible: bar.tool === Tools.toolShape && Engine.shapeKind === 5 && bar.width >= 1480
            Layout.preferredWidth: 160
            label: qsTr("Weight"); labelWidth: 46
            from: 1; to: 100; decimals: 0; suffix: "px"
            value: Engine.shapeLineWeight
            onEdited: (v) => Engine.shapeLineWeight = v
        }
        Toggle {
            visible: bar.tool === Tools.toolShape
            label: qsTr("Fill")
            checked: Engine.shapeFill; onToggled: Engine.shapeFill = checked
        }
        Toggle {
            visible: bar.tool === Tools.toolShape
            label: qsTr("Stroke")
            checked: Engine.shapeStroke; onToggled: Engine.shapeStroke = checked
        }
        DlgButton {
            visible: bar.tool === Tools.toolShape && bar.width >= 1480
            label: qsTr("From Selection")
            enabled: Engine.hasImage && !Engine.filterActive
            onClicked: Engine.shapeFromSelection()
        }
        SliderField {
            visible: bar.tool === Tools.toolShape
            Layout.preferredWidth: 150
            label: qsTr("Width"); labelWidth: 40
            from: 1; to: 200; decimals: 0; suffix: "px"
            enabled: Engine.shapeStroke
            value: Engine.shapeStrokeWidth
            onEdited: (v) => Engine.shapeStrokeWidth = v
        }

        // pen tool: what to make of the path being drawn
        Text {
            visible: bar.tool === Tools.toolPen
            text: Engine.penActive ? qsTr("Drawing: click the first point or Enter to finish, Esc cancels")
                                   : qsTr("Click adds, drag curves · drag an anchor, handle or segment to edit · Alt converts · Ctrl-click deletes")
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
            elide: Text.ElideRight; Layout.maximumWidth: 560
        }
        DlgButton {
            visible: bar.tool === Tools.toolPen
            label: qsTr("Selection")
            enabled: Engine.selectedPathId >= 0 && !Engine.penActive
            onClicked: Engine.pathToSelection(Engine.selectedPath())
        }
        DlgButton {
            visible: bar.tool === Tools.toolPen
            label: qsTr("Shape Layer")
            enabled: Engine.selectedPathId >= 0 && !Engine.penActive
            onClicked: Engine.vectorLayerFromPath(Engine.selectedPath())
        }

        // Rotate View: the angle (typed or scrubbed), mirror, reset
        ValueField {
            visible: bar.tool === Tools.toolRotateView
            Layout.preferredWidth: 150
            label: qsTr("Rotation Angle")
            from: -180; to: 180; decimals: 1; suffix: "°"; step: 1
            enabled: bar.canvas && bar.canvas.hasImage
            value: bar.canvas ? bar.canvas.viewRotation : 0
            onEdited: (v) => bar.canvas.viewRotation = v
        }
        Toggle {
            visible: bar.tool === Tools.toolRotateView
            label: qsTr("Mirror")
            checked: bar.canvas ? bar.canvas.viewMirror : false
            onToggled: bar.canvas.viewMirror = checked
        }
        DlgButton {
            visible: bar.tool === Tools.toolRotateView
            label: qsTr("Reset View")
            enabled: bar.canvas && (bar.canvas.viewRotation !== 0 || bar.canvas.viewMirror)
            onClicked: bar.canvas.resetView()
        }
        Text {
            visible: bar.tool === Tools.toolRotateView && bar.width >= 1300
            text: qsTr("Drag to turn the view · Shift snaps to 15° · Esc cancels")
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
        }

        // Measure: the reference editor’s ruler readouts (X Y W H A L, image px),
        // Straighten Layer and Clear
        Text {
            objectName: "measureReadout"
            visible: bar.tool === Tools.toolMeasure
            readonly property var c: bar.canvas
            readonly property bool has: c && c.measureActive
            text: has ? "X " + Math.round(c.measureX) + "  Y " + Math.round(c.measureY)
                        + "  W " + Math.round(c.measureW) + "  H " + Math.round(c.measureH)
                        + "  A " + (Math.round(c.measureAngle * 10) / 10) + "°"
                        + "  L " + (Math.round(c.measureLength * 10) / 10) + " px"
                      : qsTr("Drag a line on the canvas")
            font.family: has ? Theme.monoFamily : Theme.fontFamily; font.pixelSize: Theme.fsLabel
            color: has ? Theme.textPrimary : Theme.textMuted
        }
        DlgButton {
            objectName: "measureStraighten"
            visible: bar.tool === Tools.toolMeasure
            label: qsTr("Straighten Layer")
            enabled: bar.canvas && bar.canvas.measureActive && Layers.hasSelection
                     && !Layers.selectedIsGroup && bar.canvas.straightenAngle !== 0
            onClicked: { if (Engine.straightenLayer(bar.canvas.straightenAngle)) bar.canvas.clearMeasure() }
        }
        DlgButton {
            visible: bar.tool === Tools.toolMeasure
            label: qsTr("Clear")
            enabled: bar.canvas && bar.canvas.measureActive
            onClicked: bar.canvas.clearMeasure()
        }

        // Foreground Select: the upstream tool's three states — outline,
        // paint the trimap (draw mode + stroke width), preview the matte;
        // Select and Cancel are its dialog buttons
        Text {
            objectName: "fgHint"
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState <= 0
            text: qsTr("Drag or click an outline round the subject; Enter continues")
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
        }
        ComboField {
            objectName: "fgDrawMode"
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState >= 1
            Layout.preferredWidth: 150
            caption: qsTr("Paint")
            model: [qsTr("Foreground"), qsTr("Background"), qsTr("Unknown")]
            currentIndex: { Engine.fgState; return Engine.toolOptionInt("draw-mode") }
            onActivated: (i) => Engine.setToolOptionInt("draw-mode", i)
        }
        ValueField {
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState >= 1
            Layout.preferredWidth: 130
            label: qsTr("Stroke")
            from: 1; to: 500; decimals: 0; suffix: "px"; step: 1
            value: { Engine.fgState; return Engine.toolOptionInt("stroke-width") }
            onEdited: (v) => Engine.setToolOptionInt("stroke-width", Math.round(v))
        }
        DlgButton {
            objectName: "fgPreview"
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState >= 1
            label: Engine.fgPreview ? qsTr("Edit marks") : qsTr("Preview mask")
            tooltip: qsTr("Calculate the matte, or return to painting foreground and background marks")
            onClicked: { Engine.fgSetPreview(!Engine.fgPreview); if (bar.canvas) bar.canvas.repaint() }
        }
        DlgButton {
            objectName: "fgSelect"
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState >= 1
            label: qsTr("Select"); primary: true
            tooltip: qsTr("Apply the matte to the selection")
            enabled: Engine.fgCanApply
            onClicked: { Engine.fgSelect(); if (bar.canvas) bar.canvas.repaint() }
        }
        DlgButton {
            objectName: "fgCancel"
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState >= 1
            label: qsTr("Cancel")
            tooltip: qsTr("Discard the marks and keep the original selection")
            onClicked: { Engine.fgCancel(); if (bar.canvas) bar.canvas.repaint() }
        }
        Text {
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState === 1 && bar.width >= 1800
            text: qsTr("Paint over the subject · Enter previews · Esc cancels")
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
        }
        Text {
            visible: bar.tool === Tools.toolFgSelect && Engine.fgState === 2 && bar.width >= 1800
            text: qsTr("Enter selects · Esc goes back to painting")
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
        }

        // Type tool: content field (edits the selected text layer live),
        // font and size. One line high, so a line break shows as ↵
        // (Shift+Enter inserts one; Enter still commits).
        Rectangle {
            visible: bar.tool === Tools.toolText
            Layout.preferredWidth: 200; Layout.preferredHeight: Theme.hControl
            color: Theme.controlBg; radius: Theme.rControl
            border.width: Theme.hairline
            border.color: textField.activeFocus ? Theme.accent : Theme.border
            TextInput {
                id: textField
                objectName: "textContentInput"
                readonly property string nl: "↵"
                anchors.fill: parent
                anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
                verticalAlignment: TextInput.AlignVCenter
                color: Theme.textPrimary
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                clip: true
                text: Engine.textString.replace(/\n/g, nl)
                onTextEdited: Engine.textString = text.split(nl).join("\n")
                function newline() {
                    if (selectedText.length) remove(selectionStart, selectionEnd)
                    insert(cursorPosition, nl)   // programmatic: no textEdited
                    Engine.textString = text.split(nl).join("\n")
                }
                Keys.onReturnPressed: (e) => {
                    if (e.modifiers & Qt.ShiftModifier) newline(); else bar.editDone()
                }
                Keys.onEnterPressed: (e) => {
                    if (e.modifiers & Qt.ShiftModifier) newline(); else bar.editDone()
                }
                // Escape drops the edit here as it does in the canvas editor.
                Keys.onEscapePressed: { Engine.textEditCancelled(); if (bar.canvas) bar.canvas.forceActiveFocus() }
                // A Type click edits ON the canvas (DocumentArea's
                // editor takes the focus); this field mirrors it live.
            }
            Text {
                anchors.fill: parent
                anchors.leftMargin: Theme.s2
                verticalAlignment: Text.AlignVCenter
                visible: textField.text === "" && !textField.activeFocus
                text: qsTr("Click the canvas to place text")
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
            }
        }
        IconButton {
            visible: bar.tool === Tools.toolText
            iconName: "type"; text: qsTr("Browse fonts")
            onClicked: Engine.requestDialog("font-browser")
        }
        ComboField {
            id: fontCombo
            visible: bar.tool === Tools.toolText
            Layout.preferredWidth: 160
            model: []
            // first fill blocks on the async font load — only once the
            // Type tool is actually in use
            onVisibleChanged: if (visible && model.length === 0) reloadFonts()
            function reloadFonts() {
                model = Engine.fontList()
                syncIndex()
            }
            function syncIndex() {
                const i = model.indexOf(Engine.textFont)
                if (i >= 0) currentIndex = i
            }
            onActivated: (i) => Engine.textFont = model[i]
            Connections {
                target: Engine
                function onFontsChanged() { fontCombo.reloadFonts() }
                function onTextChanged() {
                    if (fontCombo.visible && fontCombo.model.length)
                        fontCombo.syncIndex()
                }
            }
        }
        ValueField {
            visible: bar.tool === Tools.toolText
            objectName: "textBarSize"
            Layout.preferredWidth: 72
            label: qsTr("Text size")
            from: 6; to: 1000; decimals: 0; suffix: "px"
            value: { Typography.style; return Engine.textSize }
            onEdited: (v) => Engine.textSize = v
        }
        // paragraph text: a Type DRAG draws the box; this switches the
        // selected layer between point and box text and sizes the box
        Toggle {
            visible: bar.tool === Tools.toolText && Engine.textLayerSelected
            label: qsTr("Box")
            checked: Engine.textBoxFixed; onToggled: Engine.textBoxFixed = checked
        }
        ValueField {
            visible: bar.tool === Tools.toolText && Engine.textBoxFixed
            objectName: "textBarWidth"
            Layout.preferredWidth: 80
            label: qsTr("Box width")
            from: 1; to: 20000; decimals: 0; suffix: "px"
            value: Engine.textBoxWidth
            onEdited: (v) => Engine.textBoxWidth = v
        }
        ValueField {
            visible: bar.tool === Tools.toolText && Engine.textBoxFixed
            objectName: "textBarHeight"
            Layout.preferredWidth: 80
            label: qsTr("Box height")
            from: 1; to: 20000; decimals: 0; suffix: "px"
            value: Engine.textBoxHeight
            onEdited: (v) => Engine.textBoxHeight = v
        }

        Item { Layout.fillWidth: true }

        Text {
            visible: Engine.busy || Engine.progressActive
            text: Engine.progressActive && Engine.progressText
                  ? Engine.progressText : qsTr("busy…")
            textFormat: Text.PlainText
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            color: Theme.accent
            elide: Text.ElideMiddle
            Layout.maximumWidth: 280
        }

        IconButton {
            objectName: "allToolOptions"
            iconName: "sliders-horizontal"; text: qsTr("Tool properties")
            onClicked: { const w = bar.Window.window; if (w) w.showToolProperties() }
        }
    }
}
