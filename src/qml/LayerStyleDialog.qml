import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

// Layer ▸ Layer Style: the reference editor’s dialog. The effects down the left with
// a check each, the chosen effect's settings on the right, everything live
// on the canvas. Each change goes straight to the engine inside one undo
// group: OK keeps it as a single History step, Cancel / Esc unwinds it.
// Engine.styleBegin(kind) opens the session and this dialog on that page.
Popup {
    id: dlg
    objectName: "layerStyleDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 660
    x: styleTitle.position.x
    y: styleTitle.position.y

    property int page: 0      // the kind shown on the right (bridge OMA_STYLE_*)
    // A fill layer's fill (Engine.fillBegin): its one overlay page, without the effects list or
    // the overlay's own blend and opacity, which a fill does not have.
    readonly property int fillMode: Engine.styleFill
    property int rev: 0       // bump to re-read every value from the engine
    // the reference editor’s list order; the engine's pipeline order is its own business
    readonly property var order: [3, 2, 4, 5, 8, 6, 7, 9, 1, 0]
    readonly property string pageName: page === 10 ? qsTr("Blend If") : Engine.styleNames[page] !== undefined ? Engine.styleNames[page] : ""

    // What each knob does, by the engine property it drives (the labels
    // alone would borrow the painting tools' hints: a brush's Size, a nib's
    // Angle). Inner effects shrink their edge where outer ones spread it.
    function knobHint(kind, prop) {
        const inner = kind === 4 || kind === 5
        switch (prop) {
        case "opacity": case "fx-opacity": return qsTr("How solid the effect is.")
        case "grow-radius": return inner ? qsTr("How far the inside edge is thickened before it is softened. High values give a harder edge.")
                                         : qsTr("How far the edge is thickened before it is softened. High values give a harder edge.")
        case "radius": case "size": return kind === 2 ? qsTr("How wide the stroke is, in pixels.")
                                                      : qsTr("How far the effect reaches from the edge, in pixels.")
        case "noise": return qsTr("Adds grain to the effect, which keeps a long soft edge from banding.")
        case "range": return qsTr("Which part of the glow the contour shapes.")
        case "jitter": return qsTr("Varies the colours and opacity of a gradient glow at random.")
        case "depth": return qsTr("How deep the bevel looks. Higher values give stronger light and shade.")
        case "angle": return kind === 7 ? qsTr("Which way the gradient runs.") : qsTr("Which direction the light comes from.")
        case "altitude": return qsTr("How high the light stands above the surface. Low light gives long, strong shading.")
        case "highlight": return qsTr("How strong the lit side of the bevel is.")
        case "shadow": return qsTr("How strong the shaded side of the bevel is.")
        case "distance": return qsTr("How far the effect is moved away from the layer, in pixels.")
        case "pattern-angle": return qsTr("Rotates the pattern around its origin.")
        case "pattern-scale": case "scale": return kind === 7 ? qsTr("How far the gradient stretches, as a share of the layer.")
                                        : qsTr("How large the pattern is drawn, as a share of its own size.")
        case "pattern-offset-x": case "offset-x": return qsTr("Moves the pattern sideways, in pixels.")
        case "pattern-offset-y": case "offset-y": return qsTr("Moves the pattern up or down, in pixels.")
        }
        return ""
    }

    function show(kind) {
        if (!Engine.styleActive) return
        if (kind < 0) {
            kind = 0
            for (let i = 0; i < order.length; i++)
                if (Engine.styleEnabled(order[i])) { kind = order[i]; break }
        } else if (kind < 10 && !Engine.styleEnabled(kind)) {
            Engine.styleSetEnabled(kind, true)   // PS: picking an effect from the menu turns it on
        }
        page = kind
        blendEditor.error = ""
        rev++
        open()
        body.forceActiveFocus()
    }
    function ok()     { Engine.styleEnd(true); close() }
    function cancel() { Engine.styleEnd(false); close() }
    function setEnabled(kind, on) { Engine.styleSetEnabled(kind, on); rev++ }
    function isOn(kind) { rev; return kind === 10 || Engine.styleEnabled(kind) }
    function get(kind, prop) { rev; return Engine.styleGet(kind, prop) }
    function set(kind, prop, v) { if (Engine.styleSet(kind, prop, v)) rev++ }
    function resetPage() { if (page === 10) blendEditor.reset(); else Engine.styleReset(page); rev++ }

    Connections {
        target: Engine
        function onStyleChanged() { if (!Engine.styleActive && dlg.opened) dlg.close() }
    }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    // ── building blocks ────────────────────────────────────────────────
    component Knob: SliderField {
        property int kind
        property string prop
        property real scale: 1          // shown = engine × scale
        tooltip: dlg.knobHint(kind, prop)
        Layout.fillWidth: true
        labelWidth: 96
        value: { dlg.rev; return Engine.styleGet(kind, prop) * scale }
        onEdited: (v) => dlg.set(kind, prop, v / scale)
    }
    // the reference editor’s Angle + Distance over the op's x/y offset:
    // x = -cos(angle)·d, y = sin(angle)·d (screen y grows downward), so
    // 120° puts the shadow below-right, as the light comes from upper-left
    component OffsetKnobs: ColumnLayout {
        id: off
        property int kind
        readonly property real ox: { dlg.rev; return Engine.styleGet(kind, "x") }
        readonly property real oy: { dlg.rev; return Engine.styleGet(kind, "y") }
        readonly property real distance: Math.hypot(ox, oy)
        readonly property real angle: { dlg.rev; return Engine.styleGet(kind, "light-angle") }
        property real maxDistance: 250
        spacing: 6
        function push(a, d) {
            if (Engine.styleSetOffset(kind, a, d)) dlg.rev++
        }
        SliderField {
            objectName: "angle"
            Layout.fillWidth: true; labelWidth: 96
            label: qsTr("Angle"); from: -180; to: 180; decimals: 0; suffix: "°"
            tooltip: dlg.knobHint(off.kind, "angle")
            value: off.angle
            onEdited: (v) => off.push(v, off.distance)
        }
        SliderField {
            objectName: "distance"
            Layout.fillWidth: true; labelWidth: 96
            label: qsTr("Distance"); from: 0; to: off.maxDistance; decimals: 0; suffix: " px"
            tooltip: dlg.knobHint(off.kind, "distance")
            value: off.distance
            onEdited: (v) => off.push(off.angle, v)
        }
    }
    component ColourRow: RowLayout {
        id: crow
        property int kind
        property int which: 0           // 1 = the effect's second colour
        property string caption: qsTr("Colour")
        readonly property color colour: { dlg.rev; return which ? Engine.styleColor2(kind) : Engine.styleColor(kind) }
        spacing: Theme.s2
        Text {
            Layout.preferredWidth: 96
            text: crow.caption
            color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        }
        Rectangle {
            objectName: "swatch"
            Layout.preferredWidth: 44; Layout.preferredHeight: 22
            radius: Theme.rControl
            color: { Colour.revision; return Colour.swatch(crow.colour) }
            border.width: Theme.hairline; border.color: Theme.borderStrong
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: pick.open() }
            Accessible.role: Accessible.Button
            Accessible.name: crow.caption
        }
        Item { Layout.fillWidth: true }
        ColorDialog {
            id: pick
            selectedColor: crow.colour
            onAccepted: {
                const c = Qt.rgba(selectedColor.r, selectedColor.g, selectedColor.b, 1)
                if (crow.which) Engine.styleSetColor2(crow.kind, c); else Engine.styleSetColor(crow.kind, c)
                dlg.rev++
            }
        }
    }
    component BlendRow: RowLayout {
        id: brow
        property int kind
        spacing: Theme.s2
        Text {
            Layout.preferredWidth: 96
            text: qsTr("Blend Mode")
            color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        }
        DarkCombo {
            objectName: "blend"
            Layout.preferredWidth: 150
            model: Layers.blendModeNames
            currentIndex: { dlg.rev; return Math.round(Engine.styleGet(brow.kind, "fx-blend")) }
            onActivated: (i) => dlg.set(brow.kind, "fx-blend", i)
        }
        Item { Layout.fillWidth: true }
    }
    component CheckRow: RowLayout {
        id: ck
        property int kind
        property string prop
        property string caption
        readonly property bool on: { dlg.rev; return Engine.styleGet(kind, prop) !== 0 }
        spacing: Theme.s2
        Text {
            Layout.preferredWidth: 96
            text: ck.caption
            color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        }
        Rectangle {
            objectName: "check-" + ck.prop
            width: 12; height: 12; radius: 2
            color: ck.on ? Theme.accent : Theme.controlBg
            border.color: ck.on ? Theme.accent : Theme.border
            Icon { visible: ck.on; anchors.centerIn: parent; name: "check"; size: 10; color: Theme.accentText }
            TapHandler { onTapped: { dlg.set(ck.kind, ck.prop, ck.on ? 0 : 1); dlg.rev++ } }
            Accessible.role: Accessible.CheckBox
            Accessible.name: ck.caption
            Accessible.checked: ck.on
        }
        Item { Layout.fillWidth: true }
    }
    component Section: Text {
        Layout.topMargin: 4
        color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        font.weight: Theme.wHeading
    }
    component Page: ColumnLayout {
        property int kind
        visible: dlg.page === kind
        enabled: dlg.isOn(kind)
        Layout.fillWidth: true
        spacing: 6
    }

    contentItem: ColumnLayout {
        id: body
        spacing: 8
        focus: true
        Keys.onReturnPressed: dlg.ok()
        Keys.onEnterPressed: dlg.ok()
        Keys.onEscapePressed: dlg.cancel()

        RowLayout {
            Layout.fillWidth: true
            DraggablePopupTitle {
                id: styleTitle
                objectName: "layerStyleTitle"
                popup: dlg
                initialPosition: Qt.point(dlg.parent ? dlg.parent.width - dlg.width - 24 : 0, 24)
                text: dlg.fillMode === 1 ? qsTr("Color Fill") : dlg.fillMode === 2 ? qsTr("Gradient Fill")
                    : dlg.fillMode === 3 ? qsTr("Pattern Fill") : qsTr("Layer Style")
                Layout.fillWidth: true
                Layout.fillHeight: true
            }
            Toggle {
                objectName: "styleVisibleToggle"
                visible: !dlg.fillMode
                label: qsTr("Show effects")
                checked: { dlg.rev; return Engine.styleVisible() }
                onClicked: { Engine.styleSetVisible(checked); dlg.rev++ }
            }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        RowLayout {
            Layout.fillWidth: true
            spacing: 14

            // ── the effects list ───────────────────────────────────────
            ColumnLayout {
                visible: !dlg.fillMode
                Layout.preferredWidth: 180
                Layout.alignment: Qt.AlignTop
                spacing: 2
                Text {
                    text: qsTr("Styles")
                    color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                    font.weight: Theme.wHeading
                    Layout.bottomMargin: 4
                }
                DlgButton {
                    objectName: "blendIfPage"
                    Layout.fillWidth: true
                    label: qsTr("Blend If")
                    onClicked: { dlg.page = 10; dlg.rev++ }
                }
                Repeater {
                    model: dlg.order
                    delegate: Rectangle {
                        id: row
                        required property int modelData
                        readonly property int kind: modelData
                        readonly property bool on: dlg.isOn(kind)
                        readonly property bool current: dlg.page === kind
                        objectName: "styleRow" + kind
                        Layout.fillWidth: true
                        implicitHeight: Theme.hRow + 2
                        radius: Theme.rControl
                        color: current ? Theme.controlBg : "transparent"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
                            spacing: Theme.s2
                            Rectangle {   // the check
                                objectName: "styleCheck" + row.kind
                                width: 12; height: 12; radius: 2
                                color: row.on ? Theme.accent : Theme.controlBg
                                border.color: row.on ? Theme.accent : Theme.border
                                Icon { visible: row.on; anchors.centerIn: parent; name: "check"; size: 10; color: Theme.accentText }
                                TapHandler { onTapped: dlg.setEnabled(row.kind, !row.on) }
                                Accessible.role: Accessible.CheckBox
                                Accessible.name: Engine.styleNames[row.kind]
                                Accessible.checked: row.on
                            }
                            Text {
                                Layout.fillWidth: true
                                text: Engine.styleNames[row.kind]
                                color: row.current ? Theme.textPrimary : row.on ? Theme.textSecondary : Theme.textMuted
                                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                                elide: Text.ElideRight
                                // PS: clicking the name shows its page and turns it on
                                TapHandler { onTapped: { if (!row.on) dlg.setEnabled(row.kind, true); dlg.page = row.kind } }
                            }
                        }
                    }
                }
            }

            Rectangle { visible: !dlg.fillMode; Layout.fillHeight: true; width: 1; color: Theme.windowBg }

            // ── the pages ──────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                Layout.minimumHeight: 250
                spacing: 6
                Text {
                    text: dlg.pageName
                    color: Theme.textPrimary
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl; font.weight: Theme.wHeading
                }
                Text {
                    visible: !dlg.isOn(dlg.page)
                    text: qsTr("Off — tick it in the list to turn it on.")
                    color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                }

                BlendIfEditor {
                    id: blendEditor
                    Layout.fillWidth: true
                    visible: dlg.page === 10
                    contextRevision: dlg.rev
                }
                Page {   // Drop Shadow: oma:dropshadow (gegl:dropshadow + Use Global Light)
                    kind: 0
                    Section { text: qsTr("Structure") }
                    Knob { kind: 0; prop: "opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    OffsetKnobs { kind: 0; Layout.fillWidth: true }
                    CheckRow { kind: 0; prop: "use-global-light"; caption: qsTr("Use Global Light"); Layout.fillWidth: true }
                    Knob { kind: 0; prop: "grow-radius"; label: qsTr("Spread"); from: 0; to: 100; decimals: 0; suffix: " px" }
                    Knob { kind: 0; prop: "radius"; label: qsTr("Size"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    Knob { kind: 0; prop: "noise"; label: qsTr("Noise"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 0; Layout.fillWidth: true }
                }
                Page {   // Outer Glow: oma:outer-glow, beneath the layer
                    kind: 1
                    Section { text: qsTr("Structure") }
                    BlendRow { kind: 1; Layout.fillWidth: true }
                    Knob { kind: 1; prop: "opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    Knob { kind: 1; prop: "noise"; label: qsTr("Noise"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 1; Layout.fillWidth: true }
                    Section { text: qsTr("Elements") }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Technique"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "outerGlowTechnique"
                            Layout.preferredWidth: 110
                            model: [qsTr("Softer"), qsTr("Precise")]
                            currentIndex: { dlg.rev; return Math.round(Engine.styleGet(1, "technique")) }
                            onActivated: (i) => dlg.set(1, "technique", i)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    Knob { kind: 1; prop: "grow-radius"; label: qsTr("Spread"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    Knob { kind: 1; prop: "radius"; label: qsTr("Size"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    Section { text: qsTr("Quality") }
                    Knob { kind: 1; prop: "range"; scale: 100; label: qsTr("Range"); from: 1; to: 100; decimals: 0; suffix: "%" }
                    Knob { kind: 1; prop: "jitter"; label: qsTr("Jitter"); from: 0; to: 100; decimals: 0; suffix: "%" }
                }
                Page {   // Stroke: a hard-edged grow behind the layer
                    kind: 2
                    Section { text: qsTr("Structure") }
                    Knob { kind: 2; prop: "size"; label: qsTr("Size"); from: 1; to: 250; decimals: 0; suffix: " px" }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Position"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "strokePosition"
                            Layout.preferredWidth: 130
                            model: [qsTr("Outside"), qsTr("Inside"), qsTr("Centre")]
                            currentIndex: { dlg.rev; return Math.round(Engine.styleGet(2, "position")) }
                            onActivated: (i) => dlg.set(2, "position", i)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    Knob { kind: 2; prop: "fx-opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 2; Layout.fillWidth: true; visible: !strokePattern.visible }
                    ColumnLayout {
                        id: strokePattern
                        visible: { dlg.rev; return Engine.styleGet(2, "pattern-fill") !== 0 }
                        Layout.fillWidth: true
                        spacing: 6
                        Section { text: qsTr("Pattern") }
                        RowLayout {
                            Text { Layout.preferredWidth: 96; text: qsTr("Replace pattern"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                            DarkCombo {
                                objectName: "strokePatternPick"
                                Layout.preferredWidth: 170
                                model: Engine.patternNames
                                currentIndex: -1
                                displayText: qsTr("Choose pattern…")
                                onActivated: (i) => { Engine.styleSetPattern(2, i); dlg.rev++ }
                            }
                        }
                        Knob { kind: 2; prop: "pattern-scale"; label: qsTr("Scale"); from: 1; to: 1000; decimals: 0; suffix: "%" }
                        Knob { kind: 2; prop: "pattern-angle"; label: qsTr("Angle"); from: -180; to: 180; decimals: 0; suffix: "°" }
                        Knob { kind: 2; prop: "pattern-offset-x"; label: qsTr("Offset X"); from: -500; to: 500; decimals: 0; suffix: " px" }
                        Knob { kind: 2; prop: "pattern-offset-y"; label: qsTr("Offset Y"); from: -500; to: 500; decimals: 0; suffix: " px" }
                        CheckRow { kind: 2; prop: "pattern-linked"; caption: qsTr("Link with Layer"); Layout.fillWidth: true }
                    }
                }
                Page {   // Bevel & Emboss: oma:bevel
                    kind: 3
                    Section { text: qsTr("Structure") }
                    Knob { kind: 3; prop: "depth"; label: qsTr("Depth"); from: 1; to: 1000; decimals: 0; suffix: "%" }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Direction"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "bevelDirection"
                            Layout.preferredWidth: 110
                            model: [qsTr("Up"), qsTr("Down")]
                            currentIndex: { dlg.rev; return Engine.styleGet(3, "down") !== 0 ? 1 : 0 }
                            onActivated: (i) => dlg.set(3, "down", i)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    Knob { kind: 3; prop: "size"; label: qsTr("Size"); from: 0; to: 50; decimals: 0; suffix: " px" }
                    Section { text: qsTr("Shading") }
                    Knob { kind: 3; prop: "angle"; label: qsTr("Angle"); from: 0; to: 360; decimals: 0; suffix: "°" }
                    Knob { kind: 3; prop: "altitude"; label: qsTr("Altitude"); from: 0; to: 90; decimals: 0; suffix: "°" }
                    CheckRow { kind: 3; prop: "use-global-light"; caption: qsTr("Use Global Light"); Layout.fillWidth: true }
                    Knob { kind: 3; prop: "highlight"; scale: 100; label: qsTr("Highlight"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    Knob { kind: 3; prop: "shadow"; scale: 100; label: qsTr("Shadow"); from: 0; to: 100; decimals: 0; suffix: "%" }
                }
                Page {   // Inner Shadow: oma:innershadow (gegl:inner-glow + Use Global Light)
                    kind: 4
                    Section { text: qsTr("Structure") }
                    Knob { kind: 4; prop: "opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    OffsetKnobs { kind: 4; maxDistance: 100; Layout.fillWidth: true }
                    CheckRow { kind: 4; prop: "use-global-light"; caption: qsTr("Use Global Light"); Layout.fillWidth: true }
                    Knob { kind: 4; prop: "grow-radius"; label: qsTr("Choke"); from: 1; to: 30; decimals: 0; suffix: " px" }
                    Knob { kind: 4; prop: "radius"; label: qsTr("Size"); from: 0; to: 40; decimals: 0; suffix: " px" }
                    Knob { kind: 4; prop: "noise"; label: qsTr("Noise"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 4; Layout.fillWidth: true }
                }
                Page {   // Inner Glow: oma:inner-glow, blended by the filter
                    kind: 5
                    Section { text: qsTr("Structure") }
                    BlendRow { kind: 5; Layout.fillWidth: true }
                    Knob { kind: 5; prop: "opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    Knob { kind: 5; prop: "noise"; label: qsTr("Noise"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 5; Layout.fillWidth: true }
                    Section { text: qsTr("Elements") }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Technique"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "glowTechnique"
                            Layout.preferredWidth: 110
                            model: [qsTr("Softer"), qsTr("Precise")]
                            currentIndex: { dlg.rev; return Math.round(Engine.styleGet(5, "technique")) }
                            onActivated: (i) => dlg.set(5, "technique", i)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Source"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "glowSource"
                            Layout.preferredWidth: 110
                            model: [qsTr("Edge"), qsTr("Center")]
                            currentIndex: { dlg.rev; return Math.round(Engine.styleGet(5, "source")) }
                            onActivated: (i) => dlg.set(5, "source", i)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    Knob { kind: 5; prop: "grow-radius"; label: qsTr("Choke"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    Knob { kind: 5; prop: "radius"; label: qsTr("Size"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    Section { text: qsTr("Quality") }
                    Knob { kind: 5; prop: "range"; scale: 100; label: qsTr("Range"); from: 1; to: 100; decimals: 0; suffix: "%" }
                    Knob { kind: 5; prop: "jitter"; label: qsTr("Jitter"); from: 0; to: 100; decimals: 0; suffix: "%" }
                }
                Page {   // Color Overlay: gegl:color-overlay, blended by the filter
                    kind: 6
                    Section { text: qsTr("Colour") }
                    BlendRow { kind: 6; visible: !dlg.fillMode; Layout.fillWidth: true }
                    Knob { kind: 6; visible: !dlg.fillMode; prop: "fx-opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 6; Layout.fillWidth: true }
                }
                Page {   // Satin: oma:satin, blended by the filter
                    kind: 8
                    Section { text: qsTr("Structure") }
                    BlendRow { kind: 8; Layout.fillWidth: true }
                    Knob { kind: 8; prop: "fx-opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    ColourRow { kind: 8; Layout.fillWidth: true }
                    Knob { kind: 8; prop: "angle"; label: qsTr("Angle"); from: -180; to: 180; decimals: 0; suffix: "°" }
                    Knob { kind: 8; prop: "distance"; label: qsTr("Distance"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    Knob { kind: 8; prop: "size"; label: qsTr("Size"); from: 0; to: 250; decimals: 0; suffix: " px" }
                    CheckRow { kind: 8; prop: "invert"; caption: qsTr("Invert"); Layout.fillWidth: true }
                }
                Page {   // Gradient Overlay: oma:gradient-overlay, blended by the filter
                    kind: 7
                    Section { text: qsTr("Gradient") }
                    BlendRow { kind: 7; visible: !dlg.fillMode; Layout.fillWidth: true }
                    Knob { kind: 7; visible: !dlg.fillMode; prop: "fx-opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Preset"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "gradientPreset"
                            Layout.preferredWidth: 150
                            model: Engine.gradientPresetNames
                            currentIndex: -1
                            displayText: qsTr("Choose…")
                            onActivated: (i) => { Engine.styleApplyGradientPreset(i); dlg.rev++ }
                        }
                        Item { Layout.fillWidth: true }
                    }
                    ColourRow { kind: 7; which: 0; caption: qsTr("Colour 1"); Layout.fillWidth: true }
                    ColourRow { kind: 7; which: 1; caption: qsTr("Colour 2"); Layout.fillWidth: true }
                    CheckRow { kind: 7; prop: "reverse"; caption: qsTr("Reverse"); Layout.fillWidth: true }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Style"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "gradientStyle"
                            Layout.preferredWidth: 130
                            model: [qsTr("Linear"), qsTr("Radial"), qsTr("Angle"), qsTr("Reflected"), qsTr("Diamond")]
                            currentIndex: { dlg.rev; return Math.round(Engine.styleGet(7, "style")) }
                            onActivated: (i) => dlg.set(7, "style", i)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    CheckRow { kind: 7; prop: "align"; caption: qsTr("Align with Layer"); Layout.fillWidth: true }
                    Knob { kind: 7; prop: "angle"; label: qsTr("Angle"); from: -180; to: 180; decimals: 0; suffix: "°" }
                    Knob { kind: 7; prop: "scale"; label: qsTr("Scale"); from: 10; to: 150; decimals: 0; suffix: "%" }
                }
                Page {   // Pattern Overlay: oma:pattern-overlay, blended by the filter
                    kind: 9
                    Section { text: qsTr("Pattern") }
                    BlendRow { kind: 9; visible: !dlg.fillMode; Layout.fillWidth: true }
                    Knob { kind: 9; visible: !dlg.fillMode; prop: "fx-opacity"; scale: 100; label: qsTr("Opacity"); from: 0; to: 100; decimals: 0; suffix: "%" }
                    RowLayout {
                        spacing: Theme.s2
                        Text { Layout.preferredWidth: 96; text: qsTr("Pattern"); color: Theme.textSecondary; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel }
                        DarkCombo {
                            objectName: "patternPick"
                            Layout.preferredWidth: 170
                            model: Engine.patternNames
                            currentIndex: { dlg.rev; return Math.max(0, Engine.styleGetPattern(9)) }
                            onActivated: (i) => { Engine.styleSetPattern(9, i); dlg.rev++ }
                        }
                        Item { Layout.fillWidth: true }
                    }
                    Knob { kind: 9; prop: "scale"; label: qsTr("Scale"); from: 10; to: 400; decimals: 0; suffix: "%" }
                    Knob { kind: 9; prop: "offset-x"; label: qsTr("Offset X"); from: -500; to: 500; decimals: 0; suffix: " px" }
                    Knob { kind: 9; prop: "offset-y"; label: qsTr("Offset Y"); from: -500; to: 500; decimals: 0; suffix: " px" }
                }
                Item { Layout.fillHeight: true }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            DlgButton { label: qsTr("Reset to Default"); enabled: dlg.isOn(dlg.page); onClicked: dlg.resetPage() }
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "styleCancel"; label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "styleOk"; label: qsTr("OK"); primary: true; onClicked: dlg.ok() }
        }
    }
}
