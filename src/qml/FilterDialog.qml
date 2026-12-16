import QtQuick
import "ui"
import QtQuick.Controls.Basic as C
import QtQuick.Dialogs
import QtQuick.Layouts

// The one dialog behind Image ▸ Adjustments and the Filter menu. Rows
// come from Engine.filterProps (introspected from the op's config), so
// every GEGL op gets a live-preview dialog without per-filter QML.
// Enter commits, Esc cancels, like the engine's own filter tools.
Item {
    id: dlg
    objectName: "filterDialog"
    property bool opened: false
    // Height the docked panel needs to show the whole session without scrolling.
    readonly property real contentNeeded: body.implicitHeight + Theme.s3*2
    signal closed()
    function open(){opened=true}
    function close(){opened=false;closed()}
    property var rows: []
    // PSD: filters on a Smart Object stay editable. Remembered for
    // the session; editing an existing effect always writes back to it.
    property bool smart: false
    readonly property bool pixelsOnly: ["oma:light", "oma:clarity-dehaze", "oma:grain"].includes(Engine.filterOp)
    readonly property int splitAt: {
        if (Engine.filterOp !== "gimp:levels") return rows.length
        for (let i = 0; i < rows.length; i++) if (rows[i].name === "low-input") return i
        return rows.length
    }

    function show() { smart = Engine.filterSmartRequested || Engine.filterEditing; rows = Engine.filterProps; open(); body.forceActiveFocus() }
    function ok()     { Engine.filterCommit(smart || Engine.filterEditing); close() }
    function cancel() { Engine.filterCancel(); close() }
    function reset()  { Engine.filterReset(); rows = Engine.filterProps }

    Connections {
        target: Engine
        function onFilterOpened() { dlg.show() }
        function onImageChanged() {
            if (dlg.opened && !Engine.filterActive) dlg.close()
            else if (!dlg.opened && Engine.filterActive) {
                dlg.rows = Engine.filterProps
                dlg.open()
            }
        }
        // the engine side ended the session (commit/cancel from code,
        // e.g. the demo) — follow it
        function onFilterChanged() {
            if (!Engine.filterActive && dlg.opened) dlg.close()
            else if (Engine.filterActive && dlg.opened) dlg.rows = Engine.filterProps
        }
    }

component PropRows: Repeater {
        delegate: RowLayout {
            id: propRow
            required property var modelData
            property real actualValue: modelData.value
            readonly property bool codeGrid: modelData.codeGrid === true
            readonly property real codeDivisor: codeGrid ? modelData.codeDivisor : 1
            // Endpoints display byte codes; gamma displays its usual ratio.
            readonly property real displayDivisor: codeGrid && modelData.name === "gamma" ? 100 : 1
            function toCode(raw) {
                if (!codeGrid) return raw
                const nearest = Math.round(raw * codeDivisor)
                return nearest / codeDivisor === raw ? nearest : raw * codeDivisor
            }
            function showCode(code) {
                const shown = code / displayDivisor
                return Number.isInteger(code) && displayDivisor === 100 ? shown.toFixed(2) : String(shown)
            }
            Layout.fillWidth: true
            // Generic filter editors can use the wider scrolling content.
            // PSD code entry must fit the visible dock without horizontal scrolling.
            Layout.maximumWidth: codeGrid ? Math.max(0, filterViewport.width - Theme.s2*2) : Number.POSITIVE_INFINITY
            Layout.alignment: Qt.AlignLeft
            spacing: 8
            Text {
                objectName: "filterCodeLabel_" + modelData.name
                Layout.preferredWidth: 110
                Layout.minimumWidth: propRow.codeGrid ? 110 : -1
                Layout.maximumWidth: propRow.codeGrid ? 110 : Number.POSITIVE_INFINITY
                text: modelData.label
                color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                wrapMode: propRow.codeGrid ? Text.WordWrap : Text.NoWrap
                elide: propRow.codeGrid ? Text.ElideNone : Text.ElideRight
            }
            // double / int → slider + readout
            SlimSlider {
                id: slider
                visible: modelData.type === 0 || modelData.type === 1
                Layout.fillWidth: true
                objectName: "filterCodeSlider_" + modelData.name
                Layout.minimumWidth: propRow.codeGrid ? 0 : -1
                Layout.preferredWidth: propRow.codeGrid ? 0 : -1
                from: propRow.codeGrid ? modelData.codeMin : modelData.min
                to: propRow.codeGrid ? modelData.codeMax : modelData.max
                stepSize: propRow.codeGrid || modelData.type === 1 ? 1 : 0
                snapMode: propRow.codeGrid ? C.Slider.SnapAlways : C.Slider.NoSnap
                value: propRow.toCode(propRow.actualValue)
                onMoved: {
                    if (propRow.codeGrid) Engine.filterSetCode(modelData.index, value)
                    else if (Engine.filterSliderMoved) Engine.filterSliderMoved(modelData.index, value)
                    else Engine.filterSet(modelData.index, value)
                }
                Connections {
                    target: Engine
                    function onFilterValueSet(i, v) {
                        if (i === modelData.index) { propRow.actualValue = v; slider.value = propRow.toCode(v) }
                    }
                }
            }
            Text {
                visible: slider.visible && !propRow.codeGrid
                Layout.preferredWidth: 52
                horizontalAlignment: Text.AlignRight
                text: modelData.type === 1 ? Math.round(slider.value)
                                           : slider.value.toFixed(2)
                color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
            }
            EntryField {
                id: codeField
                objectName: "filterCodeField_" + modelData.name
                visible: slider.visible && propRow.codeGrid
                Layout.preferredWidth: 70
                Layout.minimumWidth: 70
                Layout.maximumWidth: 70
                property bool userEdited: false
                text: propRow.showCode(propRow.toCode(propRow.actualValue))
                color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
                horizontalAlignment: Text.AlignRight
                selectByMouse: true
                validator: DoubleValidator {
                    bottom: modelData.codeMin / propRow.displayDivisor
                    top: modelData.codeMax / propRow.displayDivisor
                    decimals: propRow.displayDivisor === 100 ? 2 : 0
                    notation: DoubleValidator.StandardNotation; locale: "C"
                }
                background: Rectangle {
                    color: Theme.controlBg; radius: Theme.rControl
                    border.color: codeField.activeFocus ? Theme.accent : Theme.border
                }
                function refreshText() { text = Qt.binding(() => propRow.showCode(propRow.toCode(propRow.actualValue))) }
                function commitText() {
                    if (userEdited && acceptableInput)
                        Engine.filterSetCode(modelData.index, Number(text) * propRow.displayDivisor)
                    userEdited = false; refreshText()
                }
                onTextEdited: userEdited = true
                onEditingFinished: commitText()
                Keys.onReturnPressed: (event) => { commitText(); event.accepted = true }
                Keys.onEnterPressed: (event) => { commitText(); event.accepted = true }
                Keys.onUpPressed: {
                    Engine.filterSetCode(modelData.index, propRow.toCode(propRow.actualValue) + 1)
                    userEdited = false; refreshText()
                }
                Keys.onDownPressed: {
                    Engine.filterSetCode(modelData.index, propRow.toCode(propRow.actualValue) - 1)
                    userEdited = false; refreshText()
                }
                Keys.onEscapePressed: { userEdited = false; refreshText(); focus = false }
            }
            // bool → checkbox
            Rectangle {
                visible: modelData.type === 2
                property bool on: modelData.value !== 0
                width: 12; height: 12; radius: 2
                color: on ? Theme.accent : Theme.controlBg
                border.color: Theme.border
                TapHandler {
                    onTapped: {
                        parent.on = !parent.on
                        Engine.filterSet(modelData.index, parent.on ? 1 : 0)
                    }
                }
            }
            Item { visible: modelData.type === 2; Layout.fillWidth: true }
            // enum → combo
            DarkCombo {
                id: enumCombo
                visible: modelData.type === 3
                Layout.fillWidth: true
                model: modelData.choices
                currentIndex: modelData.value
                onActivated: (i) => Engine.filterSet(modelData.index, i)
                Connections {   // values set from code (demo, presets) show too
                    target: Engine
                    function onFilterValueSet(i, v) {
                        if (i === modelData.index) enumCombo.currentIndex = v
                    }
                }
            }
            // colour → swatch that opens the picker
            Rectangle {
                id: swatch
                objectName: "filterSwatch"
                visible: modelData.type === 4
                property color colour: modelData.type === 4 ? modelData.color : "transparent"
                Layout.preferredWidth: 44; Layout.preferredHeight: 22
                radius: Theme.rControl
                color: { Colour.revision; return Colour.swatch(colour) }
                border.width: Theme.hairline; border.color: Theme.borderStrong
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: pick.open() }
                Accessible.role: Accessible.Button
                Accessible.name: modelData.label
                Connections {
                    target: Engine
                    function onFilterColorSet(i, c) { if (i === modelData.index) swatch.colour = c }
                }
                ColorDialog {
                    id: pick
                    selectedColor: swatch.colour
                    onAccepted: Engine.filterSetColor(modelData.index, selectedColor)
                }
            }
            Item { visible: modelData.type === 4; Layout.fillWidth: true }
        }
    }


    Text { anchors.fill:parent;anchors.margins:Theme.s3;visible:!dlg.opened;text:qsTr("Select an effect in Properties, or add an adjustment to begin.");wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel }
    Flickable {
        id: filterViewport
        objectName: "filterPropViewport"
        anchors.fill:parent;contentWidth:Math.max(width,340);contentHeight:body.implicitHeight+Theme.s3*2;clip:true;visible:dlg.opened
        boundsBehavior:Flickable.StopAtBounds
        C.ScrollBar.vertical:ScrollBar {}
        C.ScrollBar.horizontal:ScrollBar {}
    ColumnLayout {
        x:Theme.s2;y:Theme.s2;width:parent.width-Theme.s2*2
        id: body
        spacing: 8
        focus: true
        Keys.onReturnPressed: dlg.ok()
        Keys.onEnterPressed: dlg.ok()
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: Engine.filterTitle
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Text {
            visible: Engine.filterNativePreview
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase
            text: qsTr("The preview may differ from the saved image. Apply keeps this filter enabled and uses the previewed stack. Cancel restores the saved appearance.")
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        // Levels: PS puts the histogram between the channel rows and the
        // input sliders, so the rows split at "low-input"
        // A Fade re-blends only: no prop rows, histogram or editors
        PropRows { model: Engine.filterFading ? [] : dlg.rows.slice(0, dlg.splitAt) }
        Loader {
            active: Engine.filterOp === "gimp:levels" && !Engine.filterFading
            visible: active
            sourceComponent: Component { HistogramView {} }
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 4
        }
        PropRows { model: Engine.filterFading ? [] : dlg.rows.slice(dlg.splitAt) }
        RowLayout {   // Levels: Auto + black / grey / white point eyedroppers
            visible: Engine.filterOp === "gimp:levels" && !Engine.filterFading
            Layout.fillWidth: true
            spacing: 6
            Item { Layout.preferredWidth: 110 }
            DlgButton { label: qsTr("Auto"); onClicked: Engine.levelsAuto() }
            Item { Layout.fillWidth: true }
            Repeater {
                model: [{ mode: 1, fill: "#000000", tip: qsTr("Set black point") },
                        { mode: 2, fill: "#808080", tip: qsTr("Set grey point") },
                        { mode: 3, fill: "#ffffff", tip: qsTr("Set white point") }]
                delegate: Rectangle {
                    required property var modelData
                    readonly property bool armed: Engine.filterPickMode === modelData.mode
                    width: 26; height: 22; radius: 3
                    color: armed ? Theme.accent : Theme.controlBg
                    border.color: armed ? Theme.accent : Theme.border
                    Rectangle {   // the sample swatch behind a little dropper glyph
                        anchors.centerIn: parent
                        width: 12; height: 12; radius: 2
                        color: parent.modelData.fill
                        border.color: Theme.textMuted
                    }
                    Text {
                        anchors.right: parent.right; anchors.bottom: parent.bottom
                        anchors.margins: 1
                        text: "✎"; color: parent.armed ? "white" : Theme.textSecondary; font.pixelSize: 8
                    }
                    TapHandler {
                        onTapped: Engine.filterPickMode = parent.armed ? 0 : parent.modelData.mode
                    }
                    Tip { visible: hover.hovered; text: parent.modelData.tip }
                    HoverHandler { id: hover }
                }
            }
        }
        Loader {
            active: Engine.curveAvailable && !Engine.filterFading
            visible: active
            sourceComponent: Component { CurveEditor {} }
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 4
        }

        // Blending (PSD Fade / Smart Filter blending options)
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 2
            spacing: 8
            Text {
                Layout.preferredWidth: 110
                text: qsTr("Blending")
                color: Theme.textMuted; font.pixelSize: Theme.fsLabel
            }
            DarkCombo {
                id: blendCombo
                Layout.preferredWidth: 120
                model: Layers.blendModeNames
                currentIndex: Engine.filterBlendIndex
                onActivated: (i) => Engine.filterBlendIndex = i
                Connections { target: Engine; function onFilterBlendChanged() { blendCombo.currentIndex = Engine.filterBlendIndex } }
            }
            SlimSlider {
                id: opacitySlider
                Layout.fillWidth: true
                from: 0; to: 1
                value: Engine.filterOpacity
                onMoved: Engine.filterOpacity = value
                Connections { target: Engine; function onFilterBlendChanged() { opacitySlider.value = Engine.filterOpacity } }
            }
            Text {
                Layout.preferredWidth: 52
                horizontalAlignment: Text.AlignRight
                text: Math.round(opacitySlider.value * 100) + "%"
                color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            visible: !Engine.filterEditing && !Engine.filterFading && !dlg.pixelsOnly
            spacing: 6
            Rectangle {
                width: 12; height: 12; radius: 2
                color: dlg.smart ? Theme.accent : Theme.controlBg
                border.color: Theme.border
                TapHandler { onTapped: dlg.smart = !dlg.smart }
            }
            Text {
                Layout.fillWidth:true;wrapMode:Text.WordWrap;text: qsTr("Keep this effect editable")
                color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
            }
        }
        RowLayout {   // split view: original one side of the line, filtered the other
            visible: !Engine.filterFading
            spacing: 6
            Rectangle {
                width: 12; height: 12; radius: 2
                color: Engine.filterSplit ? Theme.accent : Theme.controlBg
                border.color: Theme.border
                TapHandler { onTapped: Engine.filterSplit = !Engine.filterSplit }
            }
            Text {
                Layout.fillWidth:true;wrapMode:Text.WordWrap;text: qsTr("Compare with original")
                color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
            }
            DlgButton {
                visible: Engine.filterSplit
                label: Engine.filterSplitVertical ? qsTr("Left | Right") : qsTr("Top | Bottom")
                onClicked: Engine.filterSplitVertical = !Engine.filterSplitVertical
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            DlgButton { visible: !Engine.filterFading; label: qsTr("Reset"); onClicked: dlg.reset() }
            Item { Layout.fillWidth: true }
            DlgButton { objectName:"effectCancel";label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName:"effectApply";label: qsTr("Apply"); primary: true; onClicked: dlg.ok() }
        }
    }
    }
}
