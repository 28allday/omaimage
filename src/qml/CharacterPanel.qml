import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import "ui"

TextFormatPanel {
    id: panel
    objectName: "workspaceCharacter"
    heading: Typography.scope

    Text {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
        visible: (Typography.style.mixed || []).length > 0
        text: qsTr("Selection contains mixed formatting.")
        wrapMode: Text.WordWrap
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        color: Theme.textMuted
    }
    Text {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
        visible: Typography.error !== ""
        text: Typography.error
        wrapMode: Text.WordWrap
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        color: Theme.textSecondary
    }
    OptionRow {
        label: qsTr("Font")
        ComboField {
            id: fontCombo
            objectName: "characterFont"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Accessible.name: qsTr("Font")
            model: []
            displayText: (Typography.style.mixed || []).indexOf("font") >= 0 ? qsTr("Mixed fonts") : Engine.textFont
            currentIndex: model.indexOf(Engine.textFont)
            function loadFonts() { if (panel.visible && model.length === 0) model = Engine.fontList() }
            Connections { target: Engine; function onFontsChanged() { fontCombo.model = Engine.fontList() } }
            Component.onCompleted: loadFonts()
            onVisibleChanged: loadFonts()
            onActivated: (i) => {
                Engine.textFont = model[i]
                currentIndex = Qt.binding(() => model.indexOf(Engine.textFont))
            }
        }
        IconButton {
            objectName: "characterFontBrowser"
            iconName: "search"; text: qsTr("Browse fonts")
            onClicked: Engine.requestDialog("font-browser")
        }
    }
    OptionRow {
        label: qsTr("Size")
        ValueField {
            objectName: "textPanelSize"
            Layout.fillWidth: true
            label: qsTr("Text size")
            from: 6; to: 1000; decimals: 0; suffix: "px"
            value: { Typography.style; return Engine.textSize }
            onEdited: (v) => Engine.textSize = v
        }
    }
    OptionRow {
        label: qsTr("Tracking")
        ValueField {
            objectName: "textPanelTracking"
            Layout.fillWidth: true
            label: qsTr("Tracking")
            from: -50; to: 200; decimals: 0; suffix: "px"
            value: { Typography.style; return Engine.textLetterSpacing }
            onEdited: (v) => Engine.textLetterSpacing = v
        }
    }
    OptionRow {
        label: qsTr("Width")
        ValueField {
            objectName: "textPanelHorizontalScale"
            Layout.fillWidth: true
            enabled: Typography.available
            label: qsTr("Horizontal scale")
            tooltip: qsTr("Stretch or squeeze the selected characters horizontally.")
            from: 1; to: 1000; decimals: 0; suffix: "%"
            value: Typography.style.hscale || 100
            onEdited: (v) => Typography.set("hscale", v)
        }
    }
    OptionRow {
        label: qsTr("Height")
        ValueField {
            objectName: "textPanelVerticalScale"
            Layout.fillWidth: true
            enabled: Typography.available
            label: qsTr("Vertical scale")
            tooltip: qsTr("Stretch or squeeze the selected characters vertically. Line spacing still follows the font size.")
            from: 1; to: 1000; decimals: 0; suffix: "%"
            value: Typography.style.vscale || 100
            onEdited: (v) => Typography.set("vscale", v)
        }
    }
    OptionRow {
        label: qsTr("Kerning")
        ComboField {
            objectName: "characterKerning"
            Layout.fillWidth: true
            enabled: Typography.available
            Accessible.name: qsTr("Kerning")
            readonly property var modes: ["metrics", "optical", "none"]
            model: [qsTr("Metrics"), qsTr("Optical"), qsTr("None")]
            currentIndex: Math.max(0, modes.indexOf(Typography.style.kerning || "metrics"))
            onActivated: (i) => Typography.set("kerning", modes[i])
        }
        ValueField {
            objectName: "characterKerningValue"
            Layout.preferredWidth: 72
            enabled: Typography.available
            label: qsTr("Kerning value")
            tooltip: qsTr("Space added after the selected characters, or after the character before the cursor, in thousandths of an em. The font's own kerning is off there.")
            from: -1000; to: 10000; decimals: 0
            value: Typography.style.kerningValue || 0
            onEdited: (v) => Typography.set("kerningValue", Math.round(v))
        }
    }
    Repeater {
        objectName: "characterAxes"
        model: { Typography.style; return typeof Typography.fontAxes === "function" ? Typography.fontAxes() : [] }
        OptionRow {
            required property var modelData
            label: modelData.name
            ValueField {
                objectName: "characterAxis_" + modelData.tag
                Layout.fillWidth: true
                enabled: Typography.available
                label: modelData.name
                tooltip: qsTr("Variable font axis %1 (%2 to %3).").arg(modelData.tag).arg(modelData.min).arg(modelData.max)
                from: modelData.min; to: modelData.max; decimals: modelData.max - modelData.min > 20 ? 0 : 1
                value: { const a = Typography.style.axes || {}; return a[modelData.tag] !== undefined ? a[modelData.tag] : modelData.value }
                onEdited: (v) => { const a = {}; a[modelData.tag] = v; Typography.set("axes", a) }
            }
        }
    }
    OptionRow {
        label: qsTr("Colour")
        ToolButton {
            objectName: "characterColour"
            Layout.fillWidth: true
            text: qsTr("Choose colour…")
            onClicked: Engine.requestDialog("text-colour")
        }
        Rectangle {
            width: 26; height: 22; radius: Theme.rControl
            color: { Colour.revision; return Colour.swatch(Engine.textColor) }
            border.color: Theme.borderStrong
        }
    }
    GridLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
        columns: width < 224 ? 1 : 2
        rowSpacing: 0; columnSpacing: Theme.s2
        enabled: Typography.available
        Repeater {
            model: [{key:"bold", label:qsTr("Faux bold")}, {key:"italic", label:qsTr("Faux italic")},
                {key:"underline", label:qsTr("Underline")}, {key:"strike", label:qsTr("Strikethrough")},
                {key:"allCaps", label:qsTr("All caps")}, {key:"smallCaps", label:qsTr("Small caps")}]
            delegate: Toggle {
                required property var modelData
                objectName: "character_" + modelData.key
                Layout.fillWidth: true
                label: modelData.label
                checked: Typography.style[modelData.key] === true
                focusPolicy: Qt.TabFocus
                onClicked: Typography.set(modelData.key, checked)
            }
        }
    }
    OptionRow {
        label: qsTr("Position")
        ComboField {
            objectName: "characterScript"
            Layout.fillWidth: true
            enabled: Typography.available
            model: [qsTr("Normal"), qsTr("Superscript"), qsTr("Subscript")]
            currentIndex: Typography.style.script || 0
            onActivated: (index) => Typography.set("script", index)
        }
    }
    OptionRow {
        label: qsTr("Baseline")
        ValueField {
            objectName: "textPanelBaseline"
            Layout.fillWidth: true
            enabled: Typography.available
            label: qsTr("Baseline shift")
            tooltip: qsTr("Move the selected characters above or below the baseline.")
            from: -500; to: 500; decimals: 1; suffix: "px"
            value: Typography.style.baseline || 0
            onEdited: (value) => Typography.set("baseline", value)
        }
    }
    ToolButton {
        Layout.leftMargin:Theme.s3;text:qsTr("Glyphs and symbols");onClicked:{const w=panel.Window.window;if(w && w.showPanel)w.showPanel("glyphs")}
    }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s3;text:qsTr("Text shape");color:Theme.accent;font.pixelSize:Theme.fsLabel }
    OptionRow {
        label:qsTr("Layout")
        ComboField {
            objectName:"characterShape";Layout.fillWidth:true
            Accessible.name:qsTr("Text layout")
            enabled:Typography.available && !Engine.busy && !Engine.filterActive && !Engine.styleActive
            model:[qsTr("Horizontal"),qsTr("Vertical"),qsTr("On selected path"),
                   qsTr("Arc"),qsTr("Arc lower"),qsTr("Arc upper"),qsTr("Arch"),qsTr("Bulge"),
                   qsTr("Shell lower"),qsTr("Shell upper"),qsTr("Flag"),qsTr("Wave"),qsTr("Fish"),
                   qsTr("Rise"),qsTr("Fisheye"),qsTr("Inflate"),qsTr("Squeeze"),qsTr("Twist")]
            currentIndex:Typography.shape.kind
            onActivated:(i)=>Typography.setShape(i,Typography.shape.kind>=3?Typography.shape.bend:35)
        }
    }
    OptionRow {
        label:qsTr("Bend")
        visible:Typography.shape.kind>=3
        ValueField {
            objectName:"characterBend";Layout.fillWidth:true;label:qsTr("Warp bend")
            from:-100;to:100;decimals:1;suffix:"%"
            value:Typography.shape.bend
            onEdited:(v)=>Typography.setShape(Typography.shape.kind,v)
        }
    }
    Text {
        Layout.fillWidth:true;Layout.leftMargin:Theme.s3;Layout.rightMargin:Theme.s3
        visible:Typography.shapeError!==""
        text:Typography.shapeError;wrapMode:Text.WordWrap;color:Theme.textSecondary;font.pixelSize:Theme.fsLabel
    }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s3;text:qsTr("OpenType features");color:Theme.accent;font.pixelSize:Theme.fsLabel }
    Repeater {
        model:[{tag:"liga",label:qsTr("Standard ligatures")},{tag:"dlig",label:qsTr("Discretionary ligatures")},{tag:"kern",label:qsTr("Font kerning")},
            {tag:"smcp",label:qsTr("True small caps")},{tag:"onum",label:qsTr("Old-style figures")},{tag:"tnum",label:qsTr("Tabular figures")},{tag:"frac",label:qsTr("Fractions")},{tag:"ss01",label:qsTr("Stylistic set 1")}]
        OptionRow {
            required property var modelData
            label:modelData.label
            labelWidth: 122
            minimumFieldWidth: 120
            ComboField { Layout.fillWidth:true;enabled:Typography.available;model:[qsTr("Font default"),qsTr("Off"),qsTr("On")];currentIndex:{Typography.style;return Typography.feature(modelData.tag)+1}
            onActivated:i=>Typography.setFeature(modelData.tag,i-1) }
        }
    }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s3;text:qsTr("A feature changes the text only when the chosen font supports it.");wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel }
    ToolButton {
        Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
        text: qsTr("Reset character formatting")
        enabled: Typography.available
        onClicked: Typography.reset()
    }
    OptionRow {
        label: qsTr("Leading")
        hint: qsTr("Extra space between lines. Zero uses the font's normal line spacing.")
        ValueField {
            objectName: "textPanelLeading"
            Layout.fillWidth: true
            label: qsTr("Leading")
            tooltip: qsTr("Extra space between lines. Zero uses the font's normal line spacing.")
            from: -50; to: 300; decimals: 0; suffix: "px"
            value: Engine.textLineSpacing
            onEdited: (v) => Engine.textLineSpacing = v
        }
    }
    Text {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3; Layout.topMargin: Theme.s1
        text: qsTr("Leading adds to the font's normal line spacing.")
        wrapMode: Text.WordWrap
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        color: Theme.textMuted
    }
}
