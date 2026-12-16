import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Controls.Basic as C
import "ui"

// The full option set for the current tool, in expandable rows. Controls
// the engine does not expose yet are present but disabled, with the reason
// in their tooltip — the layout stays stable as the engine grows.
Rectangle {
    id: panel
    color: Theme.panelBg
    readonly property int tool: Engine.tool
    property Item canvas: null   // Measure readouts
    property var contextPopup: null
    readonly property int optionsHeight: Math.ceil(optionsScroll.contentHeight + header.height + Theme.hairline)
    function dismiss() { if (contextPopup) contextPopup.close() }
    readonly property bool paint: Tools.isPaint(tool)
    readonly property string notYet: qsTr("Not exposed by the engine yet")
    // Every tool on TransformOptions: they share interpolation, clipping
    // and the preview, so they share the controls for them.
    readonly property bool transforming: tool === Tools.toolTransform || tool === Tools.toolScale
                                      || tool === Tools.toolRotate || tool === Tools.toolPerspective
                                      || tool === Tools.toolHandle || tool === Tools.toolWarp
    // Options read off the engine's own tool options: the revision counter
    // re-reads them whenever the tool or its state changes.
    property int optionRevision: 0
    Connections {
        target: Engine
        function onToolChanged() { panel.optionRevision++ }
        function onTsStateChanged() { panel.optionRevision++ }
    }
    readonly property int cropStyleIndex: {
        optionRevision
        return !Engine.toolOptionBool("fixed-rule-active") ? 0 : Engine.toolOptionInt("fixed-rule") === 3 ? 2 : 1
    }
    Rectangle {
        anchors.top: parent.top
        width: parent.width; height: Theme.hairline
        color: Theme.border
    }

    // The close button stays reachable even when the options need scrolling.
    RowLayout {
        id: header
        anchors.top: parent.top
        anchors.topMargin: Theme.hairline
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: Theme.s3
        anchors.rightMargin: Theme.s1
        height: Theme.hDockHeader
        Icon { visible: !!panel.contextPopup; name: Tools.icon(panel.tool); color: Theme.accent }
        Text {
            Layout.fillWidth: true
            elide: Text.ElideRight
            text: !panel.contextPopup ? qsTr("Tool Options")
                  : Engine.transformingSelection ? qsTr("Transform Selection") : Tools.name(panel.tool)
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsHeading
            font.weight: Theme.wHeading; color: Theme.textPrimary
        }
        IconButton {
            objectName: "toolHelp"
            iconName: "info"
            text: qsTr("How to use %1").arg(Tools.name(panel.tool))
            shortcut: Engine.shortcutFor("F1")
            onClicked: { const w = panel.Window.window; const tool = panel.tool; panel.dismiss(); if (w) w.openHelp(tool) }
        }
        IconButton {
            objectName: "resetToolOptions"
            iconName: "rotate-ccw"
            text: panel.tool === Tools.toolText ? qsTr("Reset defaults for new text") : qsTr("Reset tool options")
            visible: panel.paint || panel.tool === Tools.toolBucket || panel.tool === Tools.toolGradient
                  || panel.tool === Tools.toolMagicEraser || panel.tool === Tools.toolRedEye
                  || panel.tool === Tools.toolShape || panel.tool === Tools.toolText
                  || selOpts.visible || panel.tool === Tools.toolFgSelect || panel.tool === Tools.toolWand || panel.tool === Tools.toolQuickSelect || panel.tool === Tools.toolRemove
                  || repairOptions.visible || panel.tool === Tools.toolRotateView || panel.tool === Tools.toolMeasure
            enabled: !Engine.busy && !Engine.filterActive
            onClicked: {
                if (panel.tool === Tools.toolRotateView && panel.canvas) panel.canvas.resetView()
                else if (panel.tool === Tools.toolMeasure && panel.canvas) panel.canvas.clearMeasure()
                else Engine.resetToolOptions()
                if (panel.tool === Tools.toolRemove) Fill.aiBrush = false
                if (panel.canvas) {
                    panel.canvas.refreshCursor()
                    if (!panel.contextPopup) panel.canvas.forceActiveFocus()
                }
            }
        }
        IconButton {
            visible: !!panel.contextPopup
            objectName: "closeToolPopup"
            iconName: "x"; text: qsTr("Close tool options")
            onClicked: {
                if (panel.canvas && !Engine.textEditing) panel.canvas.forceActiveFocus()
                panel.dismiss()
            }
        }
    }

    Flickable {
        id: optionsScroll
        objectName: "toolOptionsScroll"
        anchors.fill: parent
        anchors.topMargin: header.y + header.height
        contentHeight: col.implicitHeight + Theme.s3
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        C.ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: col
            width: parent.width
            spacing: 0

            RowLayout {
                visible: !panel.contextPopup
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
                Layout.bottomMargin: Theme.s2
                spacing: Theme.s2
                Icon { name: Tools.icon(panel.tool); color: Theme.accent }
                Text {
                    text: Engine.transformingSelection ? qsTr("Transform Selection") : Tools.name(panel.tool)
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
                    color: Theme.textPrimary
                }
            }

            Loader {
                Layout.fillWidth: true
                active: !!panel.contextPopup
                sourceComponent: panel.contextPopup ? panel.contextPopup.quickActions : null
                visible: active
            }

            Toggle {
                visible: panel.tool === Tools.toolTransform || panel.tool === Tools.toolScale
                objectName: "transformKeepRatio"
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
                Layout.bottomMargin: Theme.s2
                label: qsTr("Keep proportions")
                checked: Engine.transformKeepRatio
                onToggled: Engine.transformKeepRatio = checked
            }
            Text {
                visible: panel.tool === Tools.toolTransform || panel.tool === Tools.toolScale || panel.tool === Tools.toolRotate || panel.tool === Tools.toolPerspective
                Layout.fillWidth: true; Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
                text: panel.tool === Tools.toolTransform
                    ? qsTr("Shift toggles proportions. Alt uses the centre. Ctrl distorts corners or shears sides. Ctrl+Alt+Shift changes perspective. Enter applies; Esc cancels.")
                    : panel.tool === Tools.toolScale
                    ? qsTr("Drag a corner to scale. Shift toggles proportions; Alt scales around the centre. Enter applies, Esc cancels.")
                    : panel.tool === Tools.toolRotate
                    ? qsTr("Drag to rotate. Shift snaps to 15° steps. Enter applies, Esc cancels.")
                    : qsTr("Drag a corner to change perspective. Shift constrains its direction; Alt transforms around the centre. Enter applies, Esc cancels.")
                wrapMode: Text.WordWrap; color: Theme.textMuted
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            }
            // ── paint tools ────────────────────────────────────────────
            OptionRow { visible: Engine.brushHasFlow; label: qsTr("Flow")
                SliderField {
                    objectName: "brushFlowControl"
                    Layout.fillWidth: true
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Engine.brushFlow * 100)
                    onEdited: (v) => Engine.brushFlow = v / 100
                }
            }
            OptionRow { visible: panel.paint; label: qsTr("Mode")
                ComboField {
                    Layout.fillWidth: true
                    model: Layers.blendModeNames
                    currentIndex: Engine.brushBlendIndex
                    onActivated: (i) => Engine.brushBlendIndex = i
                } }
            OptionRow { visible: panel.paint || panel.tool === Tools.toolMagicEraser || panel.tool === Tools.toolRedEye; label: qsTr("Opacity")
                SliderField {
                    objectName: "toolOptOpacity"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Engine.brushOpacity * 100)
                    onEdited: (v) => Engine.brushOpacity = v / 100
                } }
            OptionRow { visible: panel.paint || panel.tool === Tools.toolRedEye; label: panel.tool === Tools.toolRedEye ? qsTr("Pupil size") : qsTr("Size")
                SliderField {
                    objectName: "brushSizeOption"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 300; decimals: 0; suffix: "px"
                    value: Engine.brushSize
                    onEdited: (v) => Engine.brushSize = v
                } }
            OptionRow { visible: panel.paint; label: qsTr("Hardness")
                SliderField {
                    objectName: "brushHardnessOption"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Engine.brushHardness * 100)
                    onEdited: (v) => Engine.brushHardness = v / 100
                } }
            OptionRow { visible: panel.paint; label: qsTr("Spacing")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 200; decimals: 0; suffix: "%"
                    value: Math.round(Engine.brushSpacing * 100)
                    onEdited: (v) => Engine.brushSpacing = v / 100
                } }
            OptionRow { visible: panel.paint; label: qsTr("Force")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Engine.brushForce * 100)
                    onEdited: (v) => Engine.brushForce = v / 100
                } }
            OptionRow { visible: panel.tool === Tools.toolPClone; label: qsTr("Mode")
                hint: qsTr("Set the perspective plane first, then switch to Paint and Ctrl-click a source.")
                ComboField {
                    objectName: "pcloneMode"
                    Layout.fillWidth: true
                    model: [qsTr("Modify Perspective"), qsTr("Paint")]
                    currentIndex: { Engine.tool; Engine.fgState; return Engine.toolOptionInt("clone-mode") }
                    onActivated: (i) => Engine.setToolOptionInt("clone-mode", i)
                } }
            OptionRow { visible: panel.tool === Tools.toolInk; label: qsTr("Nib")
                ComboField {
                    objectName: "inkBlobType"
                    Layout.fillWidth: true
                    model: [qsTr("Circle"), qsTr("Square"), qsTr("Diamond")]
                    currentIndex: Engine.inkBlobType
                    onActivated: (i) => Engine.inkBlobType = i
                } }
            OptionRow { visible: panel.tool === Tools.toolInk; label: qsTr("Aspect")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 10; decimals: 1
                    value: Engine.inkAspect
                    onEdited: (v) => Engine.inkAspect = v
                } }
            OptionRow { visible: panel.tool === Tools.toolInk; label: qsTr("Angle")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: -90; to: 90; decimals: 0; suffix: "°"
                    value: Engine.inkAngle
                    onEdited: (v) => Engine.inkAngle = v
                } }
            OptionRow { visible: panel.paint; label: qsTr("Smoothing")
                ComboField {
                    objectName: "brushSmoothingMode"
                    Layout.fillWidth: true
                    model: [qsTr("Off"), qsTr("On")]
                    currentIndex: Engine.brushSmoothing ? 1 : 0
                    onActivated: (i) => Engine.brushSmoothing = i === 1
                } }
            OptionRow { visible: panel.paint && Engine.brushSmoothing; label: qsTr("Strength")
                hint: qsTr("Increase smoothing to steady the line. The stroke will follow farther behind the pointer.")
                SliderField {
                    objectName: "brushSmoothingQuality"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 100; decimals: 0
                    value: Engine.brushSmoothingQuality
                    onEdited: (v) => Engine.brushSmoothingQuality = v
                } }
            OptionRow { visible: panel.paint && Engine.brushSmoothing; label: qsTr("Weight")
                SliderField {
                    objectName: "brushSmoothingFactor"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 3; to: 1000; decimals: 0
                    value: Engine.brushSmoothingFactor
                    onEdited: (v) => Engine.brushSmoothingFactor = v
                } }
            OptionRow { visible: panel.paint; label: qsTr("Dynamics")
                ComboField {
                    objectName: "brushDynamicsMode"
                    Layout.fillWidth: true
                    model: [qsTr("Off"), qsTr("On")]
                    currentIndex: Engine.brushDynamics ? 1 : 0
                    onActivated: (i) => Engine.brushDynamics = i === 1
                } }
            OptionRow { visible: panel.paint && Engine.brushDynamics; label: qsTr("Pressure")
                ComboField {
                    objectName: "brushPressureMode"
                    Layout.fillWidth: true
                    model: [qsTr("None"), qsTr("Size"), qsTr("Opacity"), qsTr("Both")]
                    currentIndex: Engine.brushPressure
                    onActivated: (i) => Engine.brushPressure = i
                } }
            OptionRow { visible: panel.paint && Engine.brushDynamics && (Engine.brushPressure & 1); label: qsTr("Min size")
                SliderField {
                    objectName: "brushMinSize"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Engine.brushMinSize * 100
                    onEdited: (v) => Engine.brushMinSize = v / 100
                } }
            OptionRow { visible: panel.paint && Engine.brushDynamics;label: qsTr("Curves")
                DlgButton { objectName: "brushPressureCurves";Layout.fillWidth: true;Layout.minimumWidth: 0;label: qsTr("Edit…");onClicked: { panel.dismiss(); Engine.requestDialog("pressure-curves") } }
            }
            OptionRow { visible: panel.paint && Engine.brushDynamics; label: qsTr("Scatter")
                SliderField {
                    objectName: "brushScatter"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 500; decimals: 0; suffix: "%"
                    value: Engine.brushScatter * 100
                    onEdited: (v) => Engine.brushScatter = v / 100
                } }
            OptionRow { visible: panel.paint && Engine.brushDynamics; label: qsTr("Angle jitter")
                SliderField {
                    objectName: "brushAngleJitter"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 180; decimals: 0; suffix: "°"
                    value: Engine.brushAngleJitter
                    onEdited: (v) => Engine.brushAngleJitter = v
                } }
            OptionRow { visible: panel.paint && Engine.brushDynamics; label: ""
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Pressure needs a pen. Scatter and angle jitter also work with a mouse.")
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fsLabel; color: Theme.textMuted
                } }
            OptionRow { visible: panel.tool === Tools.toolClone || panel.tool === Tools.toolHeal; label: ""
                Text { text: qsTr("Alt-click sets the source"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }

            // ── dodge / burn, blur / sharpen ───────────────────────────
            OptionRow { visible: panel.tool === Tools.toolSponge; label: qsTr("Mode")
                hint: qsTr("Increase or reduce colour saturation where you brush.")
                ComboField {
                    objectName: "spongeMode"
                    Accessible.name: qsTr("Sponge mode")
                    Layout.fillWidth: true
                    model: [qsTr("Desaturate"), qsTr("Saturate")]
                    currentIndex: Engine.spongeSaturate ? 1 : 0
                    onActivated: (i) => Engine.spongeSaturate = i === 1
                } }
            OptionRow { visible: panel.tool === Tools.toolHistoryBrush; label: qsTr("Source")
                hint: qsTr("Choose a history state to paint earlier pixels back onto this layer.")
                ComboField {
                    id: historySource
                    objectName: "historyBrushSource"
                    Accessible.name: qsTr("History Brush source")
                    Layout.fillWidth: true
                    property string pinned: ""
                    displayText: pinned ? qsTr("Pinned · %1").arg(pinned) : qsTr("Previous state")
                    onPressedChanged: if (pressed) refresh()
                    function refresh() {
                        pinned = Engine.historyBrushSourceName()
                        model = Engine.historyEntries().slice(0, Engine.historyCurrent() + 1).map((entry, i) => (i + 1) + ". " + entry.name)
                    }
                    onVisibleChanged: if (visible) refresh()
                    onActivated: (i) => {
                        Engine.setHistoryBrushSource(i)
                        pinned = Engine.historyBrushSourceName()
                    }
                    Connections {
                        target: Layers
                        function onLayersChanged() {
                            if (historySource.visible) historySource.pinned = Engine.historyBrushSourceName()
                        }
                    }
                    Connections {
                        target: Engine
                        function onDocsChanged() { if (historySource.visible) historySource.refresh() }
                        function onImageChanged() { if (historySource.visible && !historySource.popup.visible) historySource.refresh() }
                    }
                } }
            OptionRow { visible: panel.tool === Tools.toolPatternStamp && !panel.contextPopup; label: qsTr("Pattern")
                Text {
                    Layout.fillWidth: true
                    text: PatternLib.currentName
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fsLabel
                } }
            OptionRow { visible: panel.tool === Tools.toolDodge; label: qsTr("Type")
                ComboField {
                    objectName: "dodgeType"
                    Layout.fillWidth: true
                    model: [qsTr("Dodge"), qsTr("Burn")]
                    currentIndex: Engine.dodgeBurn ? 1 : 0
                    onActivated: (i) => Engine.dodgeBurn = i === 1
                } }
            OptionRow { visible: panel.tool === Tools.toolDodge; label: qsTr("Range")
                ComboField {
                    objectName: "dodgeRange"
                    Layout.fillWidth: true
                    model: [qsTr("Shadows"), qsTr("Midtones"), qsTr("Highlights")]
                    currentIndex: Engine.dodgeRange
                    onActivated: (i) => Engine.dodgeRange = i
                } }
            OptionRow { visible: panel.tool === Tools.toolDodge; label: qsTr("Exposure")
                SliderField {
                    objectName: "dodgeExposure"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Engine.dodgeExposure)
                    onEdited: (v) => Engine.dodgeExposure = v
                } }
            OptionRow { visible: panel.tool === Tools.toolConvolve; label: qsTr("Type")
                ComboField {
                    objectName: "convolveType"
                    Layout.fillWidth: true
                    model: [qsTr("Blur"), qsTr("Sharpen")]
                    currentIndex: Engine.convolveSharpen ? 1 : 0
                    onActivated: (i) => Engine.convolveSharpen = i === 1
                } }
            OptionRow { visible: panel.tool === Tools.toolConvolve; label: qsTr("Rate")
                SliderField {
                    objectName: "convolveRate"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: Math.round(Engine.convolveRate)
                    onEdited: (v) => Engine.convolveRate = v
                } }

            // ── bucket ─────────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolBucket; label: qsTr("Tolerance")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 255; decimals: 0
                    value: Engine.bucketTolerance
                    onEdited: (v) => Engine.bucketTolerance = v
                } }
            OptionRow { visible: panel.tool === Tools.toolBucket; label: qsTr("Fill")
                hint: qsTr("Use the foreground colour, background colour or selected pattern.")
                ComboField {
                    objectName: "bucketFillMode"
                    Layout.fillWidth: true
                    model: [qsTr("Foreground"), qsTr("Background"), qsTr("Pattern")]
                    currentIndex: Engine.bucketFillMode
                    onActivated: (i) => Engine.bucketFillMode = i
                } }
            OptionRow { visible: panel.tool === Tools.toolBucket; label: ""
                Text {
                    text: Engine.bucketFillMode === 2
                          ? qsTr("Fills with the Patterns panel's pick: %1").arg(PatternLib.currentName)
                          : qsTr("Click fills; Ctrl-click uses the other colour")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }

            // ── gradient ───────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolGradient; label: qsTr("Shape")
                hint: qsTr("Linear runs from start to end. Radial spreads out from the starting point.")
                ComboField {
                    Layout.fillWidth: true
                    model: [qsTr("Linear"), qsTr("Radial")]
                    currentIndex: Engine.gradientType
                    onActivated: (i) => Engine.gradientType = i
                } }
            OptionRow { visible: panel.tool === Tools.toolGradient; label: qsTr("Colours")
                hint: qsTr("Use foreground and background colours or the preset selected in Gradients.")
                minimumFieldWidth: 200
                ComboField {
                    objectName: "gradientSource"
                    Layout.fillWidth: true
                    model: Tools.gradientSources(GradientLib.currentName)
                    currentIndex: Engine.gradientLibrary ? 1 : 0
                    onActivated: (i) => Engine.gradientLibrary = (i === 1)
                } }
            OptionRow { visible: panel.tool === Tools.toolGradient; label: ""
                Text { text: qsTr("Drag from start to end; pick a gradient in the Gradients panel to use it"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }

            // ── text ───────────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolText; label: ""
                DlgButton {
                    objectName: "textCharacterOpen"
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    label: qsTr("Character")
                    onClicked: { const w = panel.Window.window; panel.dismiss(); w.showTypography(false) }
                }
                DlgButton {
                    objectName: "textParagraphOpen"
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    label: qsTr("Paragraph")
                    onClicked: { const w = panel.Window.window; panel.dismiss(); w.showTypography(true) }
                }
            }
            OptionRow { visible: panel.tool === Tools.toolText; label: ""
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Character controls font and spacing. Paragraph controls alignment and text boxes. Click for point text; drag to draw a paragraph box.")
                    wrapMode: Text.WordWrap
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted
                }
            }

            // ── shape ──────────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolShape; label: qsTr("Shape")
                ComboField {
                    objectName: "shapeKind"
                    Layout.fillWidth: true
                    model: [qsTr("Rectangle"), qsTr("Ellipse"), qsTr("Rounded Rectangle"), qsTr("Polygon"), qsTr("Star"), qsTr("Line"), qsTr("Custom")]
                    currentIndex: Engine.shapeKind
                    onActivated: (i) => Engine.shapeKind = i
                } }
            OptionRow { visible: panel.tool === Tools.toolShape && Engine.shapeKind === 2; label: qsTr("Radius")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 0; to: 200; decimals: 0; suffix: "px"; value: Engine.shapeCornerRadius; onEdited: (v) => Engine.shapeCornerRadius = v } }
            OptionRow { visible: panel.tool === Tools.toolShape || panel.tool === Tools.toolPen || (!panel.contextPopup && Layers.selectedIsVector);label: qsTr("Library")
                DlgButton {objectName: "shapeLibraryOpen";Layout.fillWidth: true;Layout.minimumWidth: 0;label: qsTr("Shapes…");onClicked: { panel.dismiss(); Engine.requestDialog("shape-library") } }
            }
            Text {Layout.fillWidth: true;Layout.leftMargin: Theme.s3;Layout.rightMargin: Theme.s3;visible: panel.tool === Tools.toolShape && Engine.shapeKind===6;text: ShapeLib.currentName || qsTr("Choose a shape from the library.");wrapMode: Text.WordWrap;color: Theme.textMuted;font.pixelSize: Theme.fsLabel}
            OptionRow { visible: panel.tool === Tools.toolShape && (Engine.shapeKind === 3 || Engine.shapeKind === 4); label: Engine.shapeKind === 4 ? qsTr("Points") : qsTr("Sides")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 3; to: 24; decimals: 0; value: Engine.shapeSides; onEdited: (v) => Engine.shapeSides = v } }
            OptionRow { visible: panel.tool === Tools.toolShape && Engine.shapeKind === 4; label: qsTr("Inner")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 5; to: 95; decimals: 0; suffix: "%"; value: Engine.shapeStarInner * 100; onEdited: (v) => Engine.shapeStarInner = v / 100 } }
            OptionRow { visible: panel.tool === Tools.toolShape && Engine.shapeKind === 5; label: qsTr("Weight")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 1; to: 100; decimals: 0; suffix: "px"; value: Engine.shapeLineWeight; onEdited: (v) => Engine.shapeLineWeight = v } }
            OptionRow { visible: panel.tool === Tools.toolShape; label: qsTr("Fill")
                Toggle { checked: Engine.shapeFill; onToggled: Engine.shapeFill = checked }
                Text { Layout.fillWidth: true; text: qsTr("foreground colour"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; elide: Text.ElideRight } }
            OptionRow { visible: panel.tool === Tools.toolShape; label: qsTr("Stroke")
                Toggle { checked: Engine.shapeStroke; onToggled: Engine.shapeStroke = checked }
                Text { Layout.fillWidth: true; text: qsTr("background colour"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; elide: Text.ElideRight } }
            OptionRow { visible: panel.tool === Tools.toolShape; label: qsTr("Width")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 200; decimals: 0; suffix: "px"
                    enabled: Engine.shapeStroke
                    value: Engine.shapeStrokeWidth
                    onEdited: (v) => Engine.shapeStrokeWidth = v
                } }
            OptionRow { visible: panel.tool === Tools.toolShape; label: qsTr("Make")
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("From Selection"); enabled: Engine.hasImage && !Engine.filterActive; onClicked: Engine.shapeFromSelection() } }
            OptionRow { visible: panel.tool === Tools.toolShape; label: ""
                Layout.preferredHeight: visible ? shapeHint.implicitHeight + Theme.s2 : 0
                Text { id: shapeHint; text: Engine.shapeKind === 5 ? qsTr("Drag from start to end; Shift snaps to 45°. The line stays editable until it is rasterized") : qsTr("Drag a box; Shift keeps it square. The shape stays editable until it is rasterized"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }

            // ── pen ────────────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolPen; label: ""
                Layout.preferredHeight: visible ? penHint.implicitHeight + Theme.s2 : 0
                Text { id: penHint; text: qsTr("Click adds a corner anchor, click-drag pulls a curve. Click the first anchor to close, Enter leaves it open, Esc drops the stroke, Backspace removes the last anchor. A new click after finishing starts another subpath. With no stroke open, drag an anchor to move it, drag a handle to bend (Shift keeps the pair mirrored), click a segment to add an anchor, Alt-drag an anchor to pull handles out (Alt-click makes it a corner), Ctrl-click or Delete removes one."); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolPen; label: qsTr("Make")
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Selection"); enabled: Engine.selectedPathId >= 0 && !Engine.penActive; onClicked: Engine.pathToSelection(Engine.selectedPath()) }
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Shape"); enabled: Engine.selectedPathId >= 0 && !Engine.penActive; onClicked: Engine.vectorLayerFromPath(Engine.selectedPath()) } }

            // ── rotate view ────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolRotateView; label: ""
                Layout.preferredHeight: visible ? rotHint.implicitHeight + Theme.s2 : 0
                Text { id: rotHint; text: qsTr("Drag to rotate the view. Shift snaps to 15° steps. Set the angle, Mirror or Reset View in the options bar. View → Rotate View also offers fixed angles."); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }

            // ── measure ────────────────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolMeasure; label: ""
                Layout.preferredHeight: visible ? measHint.implicitHeight + Theme.s2 : 0
                Text { id: measHint; text: qsTr("Drag a line on the canvas to read its length and angle. Shift constrains it to 45° steps, dragging an end point moves it, Esc clears it. Straighten Layer turns the selected layer so the line lies flat (or upright, when that is nearer)."); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolMeasure && panel.canvas && panel.canvas.measureActive; label: qsTr("Start")
                Text { text: panel.canvas ? Math.round(panel.canvas.measureX) + ", " + Math.round(panel.canvas.measureY) + " px" : ""; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel; color: Theme.textPrimary; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolMeasure && panel.canvas && panel.canvas.measureActive; label: qsTr("Run")
                Text { text: panel.canvas ? Math.round(panel.canvas.measureW) + " × " + Math.round(panel.canvas.measureH) + " px" : ""; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel; color: Theme.textPrimary; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolMeasure && panel.canvas && panel.canvas.measureActive; label: qsTr("Angle")
                Text { text: panel.canvas ? (Math.round(panel.canvas.measureAngle * 10) / 10) + "°" : ""; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel; color: Theme.textPrimary; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolMeasure && panel.canvas && panel.canvas.measureActive; label: qsTr("Length")
                Text { text: panel.canvas ? (Math.round(panel.canvas.measureLength * 10) / 10) + " px" : ""; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel; color: Theme.textPrimary; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolMeasure; label: ""
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Straighten Layer")
                    enabled: panel.canvas && panel.canvas.measureActive && Layers.hasSelection && !Layers.selectedIsGroup && panel.canvas.straightenAngle !== 0
                    onClicked: { if (Engine.straightenLayer(panel.canvas.straightenAngle)) panel.canvas.clearMeasure() } }
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Clear"); enabled: panel.canvas && panel.canvas.measureActive; onClicked: panel.canvas.clearMeasure() } }

            // ── foreground select ──────────────────────────────────────
            OptionRow { visible: panel.tool === Tools.toolFgSelect; label: ""
                Layout.preferredHeight: visible ? fgHint.implicitHeight + Theme.s2 : 0
                Text { id: fgHint; text: Engine.fgState >= 1 ? qsTr("Paint Foreground, Background or Unknown. Preview mask, then Select. Cancel keeps the original selection.") : qsTr("Three steps. Drag (or click points) round the subject and press Enter. Paint over the parts that are definitely the subject — switch to Background to paint what is not, Unknown to undo a mark — then Preview mask lets the matte engine work out the edge. Select turns it into a selection; Esc goes back a step."); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; wrapMode: Text.WordWrap; Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1; label: qsTr("Paint")
                ComboField { Layout.fillWidth: true
                    model: [qsTr("Foreground"), qsTr("Background"), qsTr("Unknown")]
                    currentIndex: { Engine.fgState; return Engine.toolOptionInt("draw-mode") }
                    onActivated: (i) => Engine.setToolOptionInt("draw-mode", i) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1; label: qsTr("Stroke")
                SliderField { Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 200; decimals: 0; suffix: "px"
                    value: { Engine.fgState; return Engine.toolOptionInt("stroke-width") }
                    onEdited: (v) => Engine.setToolOptionInt("stroke-width", Math.round(v)) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1; label: qsTr("Engine")
                ComboField { Layout.fillWidth: true
                    model: [qsTr("Matting Global"), qsTr("Matting Levin")]
                    currentIndex: { Engine.fgState; return Engine.toolOptionInt("engine") }
                    onActivated: (i) => Engine.setToolOptionInt("engine", i) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1 && Engine.toolOptionInt("engine") === 0; label: qsTr("Iterations")
                SliderField { Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 10; decimals: 0
                    value: { Engine.fgState; return Engine.toolOptionInt("iterations") }
                    onEdited: (v) => Engine.setToolOptionInt("iterations", Math.round(v)) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1 && Engine.toolOptionInt("engine") === 1
                label: qsTr("Levels"); hint: qsTr("Number of downsampled levels used by the Levin matting solver")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 1; to: 10; decimals: 0
                    value: { Engine.fgState; return Engine.toolOptionInt("levels") }
                    onEdited: (v) => Engine.setToolOptionInt("levels", Math.round(v)) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1 && Engine.toolOptionInt("engine") === 1
                label: qsTr("Active"); hint: qsTr("Number of levels processed by the Levin matting solver")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 1; to: 10; decimals: 0
                    value: { Engine.fgState; return Engine.toolOptionInt("active-levels") }
                    onEdited: (v) => Engine.setToolOptionInt("active-levels", Math.round(v)) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1; label: qsTr("Preview")
                ComboField { Layout.fillWidth: true
                    model: [qsTr("On colour"), qsTr("Greyscale")]
                    currentIndex: { Engine.fgState; return Engine.toolOptionInt("preview-mode") }
                    onActivated: (i) => Engine.setToolOptionInt("preview-mode", i) } }
            OptionRow { visible: panel.tool === Tools.toolFgSelect && Engine.fgState >= 1; label: ""
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Select"); enabled: Engine.fgCanApply
                    onClicked: { Engine.fgSelect(); if (panel.canvas) panel.canvas.repaint() } }
                DlgButton { Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Cancel")
                    onClicked: { Engine.fgCancel(); if (panel.canvas) panel.canvas.repaint() } } }

            // ── the selected shape layer (any tool) ────────────────────
            // Values live on the layer; re-read whenever the layers change.
            Item {
                id: vecOpts
                visible: Layers.selectedIsVector && (!panel.contextPopup || panel.tool === Tools.toolShape || panel.tool === Tools.toolPen)
                property bool fill: true
                property bool stroke: false
                property real strokeWidth: 4
                function reload() {
                    if (!Layers.selectedIsVector) return
                    fill = Layers.vectorFill(); stroke = Layers.vectorStroke(); strokeWidth = Layers.vectorStrokeWidth()
                }
                Connections { target: Layers; function onLayersChanged() { vecOpts.reload() } }
                Component.onCompleted: reload()
            }
            RowLayout {
                visible: vecOpts.visible
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
                Layout.topMargin: Theme.s3; Layout.bottomMargin: Theme.s1
                spacing: Theme.s2
                Icon { name: "shapes"; color: Theme.accent }
                Text { text: qsTr("Shape layer"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; color: Theme.textPrimary }
            }
            OptionRow { visible: vecOpts.visible; label: qsTr("Fill")
                Toggle { objectName: "vecFill"; checked: vecOpts.fill; onToggled: Layers.setVectorFill(checked) }
                Rectangle {
                    Layout.preferredWidth: 16; Layout.preferredHeight: 16; radius: 2
                    border.width: Theme.hairline; border.color: Theme.border
                    color: { Layers.revision; Colour.revision; return Colour.swatch(Layers.vectorColor(0)) }
                }
                IconButton { iconName: "pipette"; text: qsTr("Fill with the foreground colour"); onClicked: Layers.setVectorColor(0, Engine.brushColor) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: vecOpts.visible; label: qsTr("Stroke")
                Toggle { objectName: "vecStroke"; checked: vecOpts.stroke; onToggled: Layers.setVectorStroke(checked) }
                Rectangle {
                    Layout.preferredWidth: 16; Layout.preferredHeight: 16; radius: 2
                    border.width: Theme.hairline; border.color: Theme.border
                    color: { Layers.revision; Colour.revision; return Colour.swatch(Layers.vectorColor(1)) }
                }
                IconButton { iconName: "pipette"; text: qsTr("Stroke with the foreground colour"); onClicked: Layers.setVectorColor(1, Engine.brushColor) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: vecOpts.visible; label: qsTr("Width")
                SliderField {
                    objectName: "vecWidth"
                    Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 200; decimals: 0; suffix: "px"
                    enabled: vecOpts.stroke
                    value: vecOpts.strokeWidth
                    onEdited: (v) => Layers.setVectorStrokeWidth(v)
                } }
            OptionRow { visible: vecOpts.visible; label: ""
                DlgButton { objectName: "vecRasterize"; label: qsTr("Rasterize"); onClicked: Layers.rasterizeSelected() }
                Text { Layout.fillWidth: true; text: qsTr("turns it into plain pixels"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted; elide: Text.ElideRight } }

            OptionRow { visible: panel.tool === Tools.toolWand || panel.tool === Tools.toolBackgroundEraser || panel.tool === Tools.toolMagicEraser; label: qsTr("Tolerance")
                hint: panel.tool === Tools.toolWand
                      ? qsTr("Lower Tolerance if too much is selected. Turn on Contiguous to stay in one connected area.")
                      : qsTr("Lower Tolerance to erase fewer colours. Zero matches only the sampled colour.")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 0; to: 255; decimals: 0
                    objectName: "wandToleranceOption"
                    value: Engine.wandOptions.tolerance
                    onEdited: (v) => Engine.setWandOption("tolerance", v) } }
            Repeater {
                model: [ {key: "contiguous", label: qsTr("Contiguous")},
                         {key: "sampleMerged", label: qsTr("Sample merged")},
                         {key: "antialias", label: qsTr("Anti-alias")},
                         {key: "transparent", label: qsTr("Select transparent")},
                         {key: "diagonal", label: qsTr("Diagonal neighbours")} ]
                delegate: OptionRow {
                    required property var modelData
                    visible: panel.tool === Tools.toolWand || (panel.tool === Tools.toolMagicEraser && ["contiguous","antialias","diagonal"].includes(modelData.key))
                    label: modelData.label; labelWidth: 128
                    Toggle { objectName: "wand_" + modelData.key; checked: Engine.wandOptions[modelData.key]
                        onToggled: Engine.setWandOption(modelData.key, checked) }
                    Item { Layout.fillWidth: true }
                }
            }
            OptionRow { visible: panel.tool === Tools.toolWand; label: qsTr("Feather")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 0; to: 100; decimals: 1; suffix: "px"
                    value: Engine.wandOptions.feather
                    onEdited: (v) => Engine.setWandOption("feather", v) } }
            OptionRow { visible: panel.tool === Tools.toolWand; label: ""
                Layout.preferredHeight: visible ? wandHelp.implicitHeight + Theme.s2 : 0
                Text { id: wandHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Shift adds · Alt subtracts · Shift+Alt intersects. Sample merged uses all visible layers. Exit Quick Mask before selecting.")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted } }

            OptionRow { visible: panel.tool === Tools.toolQuickSelect || panel.tool === Tools.toolRemove; label: qsTr("Brush size")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 1; to: 300; decimals: 0; suffix: "px"
                    value: Engine.brushSize; onEdited: (v) => Engine.brushSize = v } }
            OptionRow { visible: panel.tool === Tools.toolQuickSelect || panel.tool === Tools.toolObjectSelect; label: ""
                Layout.preferredHeight: visible ? guidedHelp.implicitHeight + Theme.s2 : 0
                Text { id: guidedHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: panel.tool === Tools.toolQuickSelect
                        ? qsTr("Brush inside the subject. Alt paints background to remove. Uses visible layers together. Esc cancels the stroke or the calculation. Select and Mask refines edges afterwards.")
                        : qsTr("Draw around the subject with some background outside the rectangle. Shift adds, Alt subtracts, Shift+Alt intersects. Uses visible layers together. Esc cancels.")
                    color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel } }

            Toggle {
                objectName: "aiRemoveOption"
                visible: panel.tool === Tools.toolRemove
                Layout.leftMargin: Theme.s3
                Layout.rightMargin: Theme.s3
                Layout.fillWidth: true
                label: qsTr("AI Fill")
                tooltip: qsTr("Use LaMa to rebuild the background under each Remove stroke on this computer.")
                checked: Fill.aiBrush
                onToggled: Fill.aiBrush = checked
            }
            Text {
                visible: panel.tool === Tools.toolRemove
                Layout.leftMargin: Theme.s3
                Layout.rightMargin: Theme.s3
                Layout.topMargin: Theme.s1
                Layout.bottomMargin: Theme.s1
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 0
                wrapMode: Text.WordWrap
                text: Fill.aiBrush
                    ? qsTr("Paint over an object. LaMa rebuilds the background on a new layer. A selection limits the stroke. Esc cancels.")
                    : qsTr("Paint over a small distraction to copy nearby texture onto a new layer. A selection limits the stroke. Esc cancels.")
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsLabel
            }
            // ── selection tools ────────────────────────────────────────
            // Values live on the tool's engine options object; re-read on
            // every tool switch.
            Item {
                id: selOpts
                visible: panel.tool === Tools.toolRectSelect ||
                         panel.tool === Tools.toolEllipseSelect ||
                         panel.tool === Tools.toolLasso || panel.tool === Tools.toolMagnetic
                property bool antialias: true
                property real feather: 0
                function reload() {
                    antialias = Engine.toolOptionBool("antialias")
                    feather = Engine.toolOptionBool("feather")
                            ? Engine.toolOptionDouble("feather-radius") : 0
                }
                Connections {
                    target: Engine
                    function onToolChanged() { if (selOpts.visible) selOpts.reload() }
                    function onTsStateChanged() { if (selOpts.visible) selOpts.reload() }
                }
                Component.onCompleted: if (visible) reload()
                onVisibleChanged: if (visible) reload()
            }
            OptionRow { visible: !!panel.contextPopup && selOpts.visible; label: qsTr("Mode")
                hint: qsTr("Replace the current selection, add to it, subtract from it or keep the overlap.")
                ComboField {
                    objectName: "contextSelectionMode"
                    Layout.fillWidth: true
                    enabled: Engine.toolStack
                    model: [qsTr("New selection"), qsTr("Add to selection"), qsTr("Subtract from selection"), qsTr("Intersect selection")]
                    currentIndex: { panel.optionRevision; return [2, 0, 1, 3].indexOf(Engine.toolOptionInt("operation")) }
                    onActivated: (i) => Engine.setToolOptionInt("operation", [2, 0, 1, 3][i])
                } }
            OptionRow { visible: panel.tool === Tools.toolMagnetic; label: qsTr("Edge radius")
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 1; to: 32; decimals: 0; suffix: "px"
                    value: { panel.optionRevision; return Engine.toolOptionDouble("edge-radius") }
                    onEdited: (v) => Engine.setToolOptionDouble("edge-radius", v) } }
            OptionRow { id: repairOptions; label: qsTr("Adaptation")
                visible: panel.tool === Tools.toolPatch || panel.tool === Tools.toolAwareMove || panel.tool === Tools.toolExtend
                SliderField { Layout.fillWidth: true; labelWidth: 0; from: 0; to: 100; decimals: 0; suffix: "%"
                    value: { panel.optionRevision; return Engine.toolOptionDouble("adaptation") }
                    onEdited: (v) => Engine.setToolOptionDouble("adaptation", v) } }
            OptionRow { visible: repairOptions.visible || panel.tool === Tools.toolMagnetic; label: ""
                Layout.preferredHeight: visible ? repairHelp.implicitHeight + Theme.s2 : 0
                Text { id: repairHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: Tools.entry(panel.tool).hint || ""
                    color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel } }
            OptionRow { visible: selOpts.visible; label: qsTr("Anti-alias")
                Toggle {
                    checked: selOpts.antialias
                    onToggled: { selOpts.antialias = checked; Engine.setToolOptionBool("antialias", checked) }
                }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: selOpts.visible; label: qsTr("Feather")
                SliderField {
                    Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 50; decimals: 0; suffix: "px"
                    value: selOpts.feather
                    onEdited: (v) => {
                        selOpts.feather = v
                        Engine.setToolOptionBool("feather", v > 0)
                        if (v > 0) Engine.setToolOptionDouble("feather-radius", v)
                    }
                } }

            // ── Move, Crop, Colour Picker and the transform family ─────
            // These sit on the engine's own tool options; the revision
            // counter re-reads them whenever the tool or its state changes.
            OptionRow { visible: panel.tool === Tools.toolMove; label: qsTr("Move")
                hint: qsTr("Choose whether dragging moves a layer, the selection boundary or a path.")
                ComboField { objectName: "moveTargetOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    model: [qsTr("Layer"), qsTr("Selection"), qsTr("Path")]
                    currentIndex: { panel.optionRevision; return Engine.toolOptionInt("move-type") }
                    onActivated: (i) => { Engine.setToolOptionInt("move-type", i)
                        currentIndex = Qt.binding(() => { panel.optionRevision; return Engine.toolOptionInt("move-type") }) } } }
            OptionRow { visible: panel.tool === Tools.toolMove; label: qsTr("Pick layer under pointer")
                labelWidth: 128; minimumFieldWidth: 32
                Toggle { objectName: "moveAutoSelectOption"; enabled: Engine.toolStack
                    checked: { panel.optionRevision; return !Engine.toolOptionBool("move-current") }
                    onToggled: Engine.setToolOptionBool("move-current", !checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolMove; label: ""
                Layout.preferredHeight: visible ? moveHelp.implicitHeight + Theme.s2 : 0
                Text { id: moveHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Drag moves the selected layer, or the pixels inside a selection. Shift keeps it straight. With Pick layer under pointer on, the drag takes whichever layer is topmost where you press.")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted } }

            OptionRow { visible: panel.tool === Tools.toolCrop; label: qsTr("Style")
                hint: qsTr("Draw freely or constrain the crop to an aspect ratio or exact dimensions.")
                ComboField { objectName: "cropStyleOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    model: [qsTr("Normal"), qsTr("Fixed Ratio"), qsTr("Fixed Size")]
                    currentIndex: panel.cropStyleIndex
                    onActivated: (i) => {
                        Engine.setToolOptionBool("fixed-rule-active", i !== 0)
                        Engine.setToolOptionInt("fixed-rule", i === 2 ? 3 : 0)
                        currentIndex = Qt.binding(() => panel.cropStyleIndex) } } }
            OptionRow { visible: panel.tool === Tools.toolCrop && panel.cropStyleIndex > 0; label: qsTr("Width")
                ValueField { objectName: "cropWidthOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    from: 0.01; to: 20000; decimals: 2
                    readonly property string option: panel.cropStyleIndex === 1 ? "aspect-numerator" : "desired-fixed-size-width"
                    value: { panel.optionRevision; return Engine.toolOptionDouble(option) }
                    onEdited: (v) => Engine.setToolOptionDouble(option, v) } }
            OptionRow { visible: panel.tool === Tools.toolCrop && panel.cropStyleIndex > 0; label: qsTr("Height")
                ValueField { objectName: "cropHeightOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    from: 0.01; to: 20000; decimals: 2
                    readonly property string option: panel.cropStyleIndex === 1 ? "aspect-denominator" : "desired-fixed-size-height"
                    value: { panel.optionRevision; return Engine.toolOptionDouble(option) }
                    onEdited: (v) => Engine.setToolOptionDouble(option, v) } }
            OptionRow { visible: panel.tool === Tools.toolCrop; label: qsTr("Selected layer only")
                labelWidth: 128; minimumFieldWidth: 32
                Toggle { objectName: "cropLayerOnlyOption"; enabled: Engine.toolStack
                    checked: { panel.optionRevision; return Engine.toolOptionBool("layer-only") }
                    onToggled: Engine.setToolOptionBool("layer-only", checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolCrop; label: qsTr("Allow growing")
                labelWidth: 128; minimumFieldWidth: 32
                Toggle { objectName: "cropGrowOption"; enabled: Engine.toolStack
                    checked: { panel.optionRevision; return Engine.toolOptionBool("allow-growing") }
                    onToggled: Engine.setToolOptionBool("allow-growing", checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolCrop; label: qsTr("Delete cropped pixels")
                labelWidth: 128; minimumFieldWidth: 32
                Toggle { objectName: "cropDeleteOption"; enabled: Engine.toolStack
                    checked: { panel.optionRevision; return Engine.toolOptionBool("delete-pixels") }
                    onToggled: Engine.setToolOptionBool("delete-pixels", checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolCrop; label: ""
                Layout.preferredHeight: visible ? cropHelp.implicitHeight + Theme.s2 : 0
                Text { id: cropHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Drag a rectangle, then drag its handles. Enter commits, Esc cancels.")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted } }

            OptionRow { visible: panel.tool === Tools.toolPicker; label: qsTr("Sample all layers")
                labelWidth: 128; minimumFieldWidth: 32
                Toggle { objectName: "pickerMergedOption"
                    checked: { panel.optionRevision; return Engine.toolOptionBool("sample-merged") }
                    onToggled: Engine.setToolOptionBool("sample-merged", checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: panel.tool === Tools.toolPicker; label: qsTr("Average nearby pixels")
                labelWidth: 128; minimumFieldWidth: 32
                Toggle { objectName: "pickerAverageOption"
                    checked: { panel.optionRevision; return Engine.toolOptionBool("sample-average") }
                    onToggled: Engine.setToolOptionBool("sample-average", checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: (panel.optionRevision, panel.tool === Tools.toolPicker && Engine.toolOptionBool("sample-average")); label: qsTr("Radius")
                SliderField { objectName: "pickerRadiusOption"; Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 300; decimals: 0; suffix: "px"
                    value: { panel.optionRevision; return Engine.toolOptionDouble("average-radius") }
                    onEdited: (v) => Engine.setToolOptionDouble("average-radius", v) } }
            OptionRow { visible: panel.tool === Tools.toolPicker; label: ""
                Layout.preferredHeight: visible ? pickerHelp.implicitHeight + Theme.s2 : 0
                Text { id: pickerHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Click to take a colour; it becomes the foreground. Ctrl-click takes it as the background.")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted } }

            OptionRow { visible: panel.transforming; label: qsTr("Interpolation")
                ComboField { objectName: "transformInterpolationOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    model: [qsTr("None"), qsTr("Linear"), qsTr("Cubic"), qsTr("NoHalo"), qsTr("LoHalo")]
                    currentIndex: { panel.optionRevision; return Engine.toolOptionInt("interpolation") }
                    onActivated: (i) => { Engine.setToolOptionInt("interpolation", i)
                        currentIndex = Qt.binding(() => { panel.optionRevision; return Engine.toolOptionInt("interpolation") }) } } }
            OptionRow { visible: panel.transforming; label: qsTr("Clipping")
                ComboField { objectName: "transformClipOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    model: [qsTr("Adjust"), qsTr("Clip"), qsTr("Crop to result"), qsTr("Crop with aspect")]
                    currentIndex: { panel.optionRevision; return Engine.toolOptionInt("clip") }
                    onActivated: (i) => { Engine.setToolOptionInt("clip", i)
                        currentIndex = Qt.binding(() => { panel.optionRevision; return Engine.toolOptionInt("clip") }) } } }
            OptionRow { visible: panel.transforming; label: qsTr("Show preview")
                Toggle { objectName: "transformPreviewOption"; enabled: Engine.toolStack
                    checked: { panel.optionRevision; return Engine.toolOptionBool("show-preview") }
                    onToggled: Engine.setToolOptionBool("show-preview", checked) }
                Item { Layout.fillWidth: true } }
            OptionRow { visible: (panel.optionRevision, panel.transforming && Engine.toolOptionBool("show-preview")); label: qsTr("Preview opacity")
                SliderField { objectName: "transformPreviewOpacityOption"; Layout.fillWidth: true; labelWidth: 0
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: { panel.optionRevision; return Math.round(Engine.toolOptionDouble("preview-opacity") * 100) }
                    onEdited: (v) => Engine.setToolOptionDouble("preview-opacity", v / 100) } }
            OptionRow { visible: panel.transforming; label: qsTr("Guides")
                ComboField { objectName: "transformGridOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    model: [qsTr("No guides"), qsTr("Centre lines"), qsTr("Rule of thirds"), qsTr("Rule of fifths"), qsTr("Golden sections"), qsTr("Diagonals"), qsTr("Number of lines"), qsTr("Line spacing")]
                    currentIndex: { panel.optionRevision; return Engine.toolOptionInt("grid-type") }
                    onActivated: (i) => { Engine.setToolOptionInt("grid-type", i)
                        currentIndex = Qt.binding(() => { panel.optionRevision; return Engine.toolOptionInt("grid-type") }) } } }

            OptionRow { visible: panel.tool === Tools.toolWarp; label: qsTr("Behaviour")
                ComboField { objectName: "warpBehaviourOption"; Layout.fillWidth: true; enabled: Engine.toolStack
                    model: [qsTr("Move pixels"), qsTr("Grow area"), qsTr("Shrink area"), qsTr("Swirl clockwise"), qsTr("Swirl anticlockwise"), qsTr("Erase warping"), qsTr("Smooth warping")]
                    currentIndex: { panel.optionRevision; return Engine.toolOptionInt("behavior") }
                    onActivated: (i) => { Engine.setToolOptionInt("behavior", i)
                        currentIndex = Qt.binding(() => { panel.optionRevision; return Engine.toolOptionInt("behavior") }) } } }
            OptionRow { visible: panel.tool === Tools.toolWarp; label: qsTr("Size")
                SliderField { objectName: "warpSizeOption"; Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 1000; decimals: 0; suffix: "px"
                    value: { panel.optionRevision; return Engine.toolOptionDouble("effect-size") }
                    onEdited: (v) => Engine.setToolOptionDouble("effect-size", v) } }
            OptionRow { visible: panel.tool === Tools.toolWarp; label: qsTr("Hardness")
                SliderField { objectName: "warpHardnessOption"; Layout.fillWidth: true; labelWidth: 0
                    // The engine keeps hardness as 0 to 1.
                    from: 0; to: 100; decimals: 0; suffix: "%"
                    value: { panel.optionRevision; return Math.round(Engine.toolOptionDouble("effect-hardness") * 100) }
                    onEdited: (v) => Engine.setToolOptionDouble("effect-hardness", v / 100) } }
            OptionRow { visible: panel.tool === Tools.toolWarp; label: qsTr("Strength")
                hint: qsTr("How far each stroke displaces the pixels.")
                SliderField { objectName: "warpStrengthOption"; Layout.fillWidth: true; labelWidth: 0
                    from: 1; to: 100; decimals: 0; suffix: "%"
                    value: { panel.optionRevision; return Engine.toolOptionDouble("effect-strength") }
                    onEdited: (v) => Engine.setToolOptionDouble("effect-strength", v) } }

            OptionRow { visible: panel.tool === Tools.toolHandle; label: ""
                Layout.preferredHeight: visible ? handleHelp.implicitHeight + Theme.s2 : 0
                Text { id: handleHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Click to place handles: one moves, two scale and rotate, three shear, four take perspective. Drag a handle to transform; Enter commits, Esc cancels.")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted } }

            OptionRow { visible: panel.tool === Tools.toolHand || panel.tool === Tools.toolZoom; label: qsTr("View")
                DlgButton { objectName: "viewFitOption"; label: qsTr("Fit on screen"); enabled: Engine.hasImage
                    Layout.fillWidth: true
                    onClicked: if (panel.canvas) panel.canvas.zoomFit() }
                DlgButton { objectName: "viewActualOption"; label: qsTr("100%"); enabled: Engine.hasImage
                    Layout.preferredWidth: 60
                    onClicked: if (panel.canvas) panel.canvas.zoomActual() } }
            OptionRow { visible: panel.tool === Tools.toolHand || panel.tool === Tools.toolZoom; label: ""
                Layout.preferredHeight: visible ? viewHelp.implicitHeight + Theme.s2 : 0
                Text { id: viewHelp; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: panel.tool === Tools.toolHand
                        ? qsTr("Drag to pan. Space pans with any tool. These tools change the view only; the image is untouched.")
                        : qsTr("Click to zoom in at the pointer, Alt-click to zoom out, drag a rectangle to zoom to it. These tools change the view only; the image is untouched.")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textMuted } }
        }
    }
}
