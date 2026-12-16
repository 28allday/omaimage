import QtQuick
import QtQuick.Layouts
import "ui"

TextFormatPanel {
    objectName: "workspaceParagraph"
    OptionRow {
        label: qsTr("Align")
        ComboField {
            objectName: "paragraphAlignment"
            Layout.fillWidth: true
            Accessible.name: qsTr("Paragraph alignment")
            readonly property var toEngine: [0, 2, 1, 3]
            model: [qsTr("Left"), qsTr("Center"), qsTr("Right"), qsTr("Justify")]
            currentIndex: toEngine.indexOf(Engine.textJustify)
            onActivated: (i) => {
                Engine.textJustify = toEngine[i]
                currentIndex = Qt.binding(() => toEngine.indexOf(Engine.textJustify))
            }
        }
    }
    OptionRow {
        label: qsTr("Type")
        ComboField {
            objectName: "paragraphType"
            Layout.fillWidth: true
            Accessible.name: qsTr("Text type")
            enabled: Engine.textLayerSelected
            model: [qsTr("Point"), qsTr("Paragraph")]
            currentIndex: Engine.textBoxFixed ? 1 : 0
            onActivated: (i) => {
                Engine.textBoxFixed = (i === 1)
                currentIndex = Qt.binding(() => Engine.textBoxFixed ? 1 : 0)
            }
        }
    }
    OptionRow {
        label: qsTr("Width")
        enabled: Engine.textLayerSelected && Engine.textBoxFixed
        ValueField {
            objectName: "textPanelWidth"
            Layout.fillWidth: true
            label: qsTr("Paragraph width")
            from: 1; to: 4000; decimals: 0; suffix: "px"
            value: Engine.textBoxWidth
            onEdited: (v) => Engine.textBoxWidth = v
        }
    }
    OptionRow {
        label: qsTr("Height")
        enabled: Engine.textLayerSelected && Engine.textBoxFixed
        ValueField {
            objectName: "textPanelHeight"
            Layout.fillWidth: true
            label: qsTr("Paragraph height")
            from: 1; to: 4000; decimals: 0; suffix: "px"
            value: Engine.textBoxHeight
            onEdited: (v) => Engine.textBoxHeight = v
        }
    }
    OptionRow {
        label:qsTr("First indent")
        ValueField { objectName:"textPanelIndent";Layout.fillWidth:true;label:qsTr("First-line indent");enabled:Typography.available;from:-8192;to:8192;decimals:1;suffix:"px";value:{Typography.style;return Typography.indent()}
            onEdited:v=>Typography.setIndent(v) }
    }
    OptionRow {
        label:qsTr("Language")
        ComboField { Layout.fillWidth:true;enabled:Typography.available;readonly property var codes:["","en","fr","de","es","it","ar","he"];model:[qsTr("Automatic"),qsTr("English"),qsTr("French"),qsTr("German"),qsTr("Spanish"),qsTr("Italian"),qsTr("Arabic"),qsTr("Hebrew")];currentIndex:Math.max(0,codes.indexOf(Typography.style.language||""));onActivated:i=>Typography.set("language",codes[i]) }
    }
    Toggle { Layout.leftMargin:Theme.s3;enabled:Typography.available;label:qsTr("Keep selected words together");checked:Typography.style.noBreak===true;onToggled:Typography.set("noBreak",checked) }
    Toggle { Layout.leftMargin:Theme.s3;enabled:Typography.available;label:qsTr("Allow inserted hyphens");checked:Typography.style.hyphenate!==false;onToggled:Typography.set("hyphenate",checked) }
    Text {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3; Layout.topMargin: Theme.s1
        text: qsTr("With the Type tool, click for point text or drag to draw a paragraph box.")
        wrapMode: Text.WordWrap
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        color: Theme.textMuted
    }
}
