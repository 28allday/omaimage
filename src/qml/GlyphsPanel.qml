import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"
ColumnLayout {
    id: panel
    objectName:"workspaceGlyphs"
    property var glyphs:[]
    function refresh(){if(visible)glyphs=TextLibrary.glyphs(Engine.textFont,block.currentIndex,search.text)}
    onVisibleChanged:refresh()
    Connections { target:Typography;function onChanged(){panel.refresh()} }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s2;text:Engine.textFont;textFormat:Text.PlainText;wrapMode:Text.Wrap;color:Theme.textPrimary;font.pixelSize:Theme.fsLabel }
    ComboField { id:block;Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2;model:[qsTr("Latin"),qsTr("Greek & Cyrillic"),qsTr("Punctuation"),qsTr("Currency"),qsTr("Arrows & mathematics"),qsTr("Symbols"),qsTr("Ligatures"),qsTr("Emoji")];onActivated:panel.refresh() }
    SearchField { id:search;objectName:"glyphSearch";Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2;placeholder:qsTr("Find character or U+ code");onTextChanged:panel.refresh() }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s2;text:Engine.textEditing?qsTr("Click a character to insert it at the caret."):qsTr("Edit text on the canvas to insert a character.");wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel }
    GridView {
        Layout.fillWidth:true;Layout.fillHeight:true;Layout.preferredHeight:cellHeight;clip:true;cellWidth:56;cellHeight:58;model:panel.glyphs
        C.ScrollBar.vertical:ScrollBar {}
        delegate:ToolButton {
            required property var modelData
            objectName:"glyph-"+modelData.code
            width:54;height:56;text:modelData.text;font.family:modelData.family;font.styleName:modelData.face;font.pixelSize:28
            enabled:Engine.textEditing
            contentItem:Text { text:modelData.text;font.family:modelData.family;font.styleName:modelData.face;font.pixelSize:28;color:Theme.textPrimary;horizontalAlignment:Text.AlignHCenter;verticalAlignment:Text.AlignVCenter }
            C.ToolTip.text:modelData.code;C.ToolTip.visible:hovered
            Accessible.name:modelData.code
            onClicked:Typography.insert(modelData.text)
        }
        Text { anchors.centerIn:parent;visible:panel.glyphs.length===0;text:qsTr("No matching characters in this font.");color:Theme.textMuted;font.pixelSize:Theme.fsLabel;width:parent.width-20;wrapMode:Text.WordWrap }
    }
}
