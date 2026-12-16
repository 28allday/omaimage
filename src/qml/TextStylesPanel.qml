import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"
Flickable {
    id:panel
    objectName:"workspaceTextStyles"
    contentHeight:body.implicitHeight+Theme.s2
    clip:true;boundsBehavior:Flickable.StopAtBounds
    C.ScrollBar.vertical:ScrollBar {}
    ColumnLayout { id:body;width:panel.width
    spacing:Theme.s2
    Text { Layout.fillWidth:true;Layout.margins:Theme.s2;text:qsTr("Apply a preset by name or link a whole text layer. Replace updates linked layers in this document.");wrapMode:Text.WordWrap;color:Theme.textMuted;font.pixelSize:Theme.fsLabel }
    SearchField { id:name;objectName:"textStyleName";Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2;placeholder:qsTr("Style name") }
    ComboField { id:kind;Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2;model:[qsTr("Character preset"),qsTr("Paragraph preset")] }
    RowLayout {
        Layout.margins:Theme.s2
        ToolButton { objectName:"saveTextStyle";text:qsTr("Save");enabled:Typography.available;onClicked:TextLibrary.save(name.text,kind.currentIndex===1) }
        ToolButton { text:qsTr("Replace");enabled:Typography.available && name.text.trim()!=="";onClicked:TextLibrary.save(name.text,kind.currentIndex===1,true) }
    }
    RowLayout {
        visible: TextLibrary.linkedStyle !== ""
        Layout.fillWidth:true;Layout.leftMargin:Theme.s2;Layout.rightMargin:Theme.s2
        Text {
            Layout.fillWidth:true
            text:qsTr("Linked to %1").arg(TextLibrary.linkedStyle)
            textFormat:Text.PlainText;elide:Text.ElideRight
            color:Theme.textPrimary;font.pixelSize:Theme.fsLabel
        }
        ToolButton { objectName:"unlinkTextStyle";text:qsTr("Unlink");enabled:!Engine.busy;onClicked:TextLibrary.unlink() }
    }
    ListView {
        Layout.fillWidth:true;Layout.preferredHeight:160;clip:true;model:TextLibrary.styles
        C.ScrollBar.vertical:ScrollBar {}
        delegate:RowLayout {
            required property var modelData;required property int index;width:ListView.view.width;height:Theme.hControl+Theme.s2
            ToolButton {
                id: applyStyle
                Layout.fillWidth:true
                Layout.minimumWidth:0
                text:modelData.name
                Accessible.name:qsTr("Apply %1").arg(text)
                enabled:Typography.available && !Engine.busy && !Engine.filterActive && !Engine.styleActive
                onClicked:TextLibrary.apply(index)
                contentItem:Text {
                    text:applyStyle.text
                    textFormat:Text.PlainText
                    font.pixelSize:Theme.fsControl
                    color:Theme.textSecondary
                    verticalAlignment:Text.AlignVCenter
                    elide:Text.ElideRight
                    leftPadding:Theme.s2
                }
                C.ToolTip.text:text
                C.ToolTip.visible:hovered && contentItem.truncated
            }
            ToolButton {
                objectName:"linkTextStyle"+index;text:qsTr("Link")
                Accessible.name:qsTr("Link text layer to %1").arg(modelData.name)
                enabled:Typography.available && !Engine.busy && !Engine.filterActive && !Engine.styleActive
                onClicked:TextLibrary.link(index)
            }
            IconButton {
                objectName:"refreshTextStyle"+index;iconName:"refresh-cw"
                text:qsTr("Update layers linked to %1 in this document").arg(modelData.name)
                enabled:!Engine.busy && !Engine.filterActive && !Engine.styleActive
                onClicked:TextLibrary.updateLinked(index)
            }
            IconButton { iconName:"trash-2";text:qsTr("Delete preset %1").arg(modelData.name);onClicked:TextLibrary.remove(index) }
        }
    }
    Text { Layout.fillWidth:true;Layout.margins:Theme.s2;visible:TextLibrary.error!=="";text:TextLibrary.error;wrapMode:Text.WordWrap;color:Theme.textSecondary;font.pixelSize:Theme.fsLabel }
}
}
