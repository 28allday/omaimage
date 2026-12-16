import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg;objectName:"metadataDialog"
    modal:true;focus:true;dim:false;closePolicy:Popup.NoAutoClose
    padding:18;width:760
    x:parent ? Math.round((parent.width-width)/2) : 0
    y:parent ? Math.round((parent.height-height)/2) : 0
    property int documentId:-1
    property string path:""
    property var fields:["","","","",""]
    property var originalFields:[]
    property var tags:[]
    property string error:""
    readonly property var labels:[qsTr("Title"),qsTr("Authors"),qsTr("Description"),qsTr("Keywords"),qsTr("Copyright")]
    readonly property bool hasChanges:clearOther.checked || JSON.stringify(fields)!==JSON.stringify(originalFields)
    function show() {
        if (!Engine.hasImage || Documents.active) return
        const info=Documents.metadataInfo()
        documentId=info.id;path=info.path;fields=Array.from(info.fields);originalFields=fields.slice()
        tags=Array.from(info.tags);error="";search.text="";clearOther.checked=false;tabs.currentIndex=0;open()
    }
    function apply() {
        if (!hasChanges) {close();return}
        if (Documents.applyMetadata(documentId,fields,clearOther.checked))close()
        else error=Documents.error
    }
    background:Rectangle {color:Theme.panelBg;radius:Theme.rPanel;border.color:Theme.borderStrong}
    contentItem:ColumnLayout {
        spacing:10
        Keys.onEscapePressed:dlg.close()
        Text {text:qsTr("File Information");color:Theme.textPrimary;font.pixelSize:Theme.fsBase;font.bold:true}
        Text {
            id: filePath
            Layout.fillWidth:true;text:dlg.path;textFormat:Text.PlainText;elide:Text.ElideMiddle
            color:Theme.textMuted;font.pixelSize:Theme.fsLabel
            HoverHandler { id: pathHover }
            Tip { visible: pathHover.hovered && filePath.truncated; text: filePath.text }
        }
        RowLayout {
            id:tabs;Layout.fillWidth:true;spacing:0
            property int currentIndex:0
            TabButton {text:qsTr("Description");checked:tabs.currentIndex===0;onClicked:tabs.currentIndex=0}
            TabButton {objectName:"metadataAllTab";text:qsTr("All Metadata (%1)").arg(dlg.tags.length);checked:tabs.currentIndex===1;onClicked:tabs.currentIndex=1}
            Item {Layout.fillWidth:true}
        }
        StackLayout {
            currentIndex:tabs.currentIndex;Layout.fillWidth:true;Layout.preferredHeight:366
            ColumnLayout {
                spacing:8
                Repeater {
                    model:5
                    RowLayout {
                        id:metadataRow
                        required property int index
                        Layout.fillWidth:true;spacing:12
                        Text {
                            id: fieldLabel
                            Layout.preferredWidth: 88
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: field.topPadding
                            text: dlg.labels[metadataRow.index]
                            color: Theme.textMuted
                            font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                        }
                        ScrollView {
                            // Leave room for whole lines, including the editor's insets.
                            readonly property int rows: [1, 3, 5, 3, 1][metadataRow.index]
                            Layout.fillWidth: true
                            Layout.preferredHeight: rows * fieldLabel.implicitHeight + field.topPadding + field.bottomPadding
                            clip: true
                            TextArea {
                                id:field;property int fieldIndex:metadataRow.index
                                objectName:"metadataField"+fieldIndex
                                text:dlg.fields[fieldIndex];textFormat:TextEdit.PlainText;wrapMode:TextEdit.Wrap;selectByMouse:true;color:Theme.textPrimary
                                font: fieldLabel.font
                                leftPadding: Theme.s2; rightPadding: Theme.s2
                                placeholderTextColor:Theme.textMuted
                                placeholderText:fieldIndex===1 || fieldIndex===3 ? qsTr("One per line") : ""
                                Accessible.name:dlg.labels[fieldIndex]
                                onTextChanged:if(fieldIndex>=0 && fieldIndex<5 && dlg.fields[fieldIndex]!==text) {
                                    const copy=dlg.fields.slice();copy[fieldIndex]=text;dlg.fields=copy
                                }
                                background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:field.activeFocus ? Theme.accent : Theme.border}
                            }
                        }
                    }
                }
                Item {Layout.fillHeight:true}
                CheckBox {
                    id:clearOther;objectName:"metadataClearOther"
                    text:qsTr("Remove other metadata; keep the fields above and image properties")
                    spacing:8;leftPadding:0
                    indicator:Rectangle {
                        implicitWidth:16;implicitHeight:16;y:(parent.height-height)/2;radius:2
                        color:clearOther.checked ? Theme.accent : Theme.controlBg
                        border.color:clearOther.visualFocus ? Theme.textPrimary : clearOther.checked ? Theme.accent : Theme.borderStrong
                        Icon {anchors.centerIn:parent;name:"check";size:12;color:Theme.accentText;visible:clearOther.checked}
                    }
                    contentItem:Text {
                        text:clearOther.text;leftPadding:clearOther.indicator.width+clearOther.spacing
                        color:Theme.textSecondary;font.family:Theme.fontFamily;font.pixelSize:Theme.fsLabel;verticalAlignment:Text.AlignVCenter
                    }
                }
            }
            ColumnLayout {
                EntryField {
                    id:search;objectName:"metadataSearch";Layout.fillWidth:true;placeholderText:qsTr("Filter tags and values…")
                    color:Theme.textPrimary;placeholderTextColor:Theme.textMuted;font.pixelSize:Theme.fsControl;selectByMouse:true
                    background:Rectangle {color:Theme.controlBg;radius:Theme.rControl;border.color:search.activeFocus ? Theme.accent : Theme.border}
                }
                ListView {
                    objectName:"metadataTagList"
                    Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:8
                    model:dlg.tags.filter(row=>(row.tag+" "+row.value).toLowerCase().indexOf(search.text.toLowerCase())>=0)
                    ScrollBar.vertical:ScrollBar {}
                    delegate:Column {
                        required property var modelData
                        width:ListView.view.width;spacing:3
                        Text {width:parent.width;text:parent.modelData.tag;textFormat:Text.PlainText;wrapMode:Text.WrapAnywhere;color:Theme.accent;font.pixelSize:Theme.fsLabel}
                        TextEdit {width:parent.width;text:parent.modelData.value;textFormat:TextEdit.PlainText;readOnly:true;selectByMouse:true;wrapMode:TextEdit.WrapAnywhere;color:Theme.textSecondary;font.pixelSize:Theme.fsLabel}
                    }
                }
            }
        }
        Text {Layout.fillWidth:true;visible:dlg.error.length>0;text:dlg.error;textFormat:Text.PlainText;wrapMode:Text.WordWrap;color:Theme.textPrimary}
        RowLayout {
            Layout.alignment:Qt.AlignRight;spacing:8
            DlgButton {objectName:"metadataCancel";label:qsTr("Cancel");onClicked:dlg.close()}
            DlgButton {objectName:"metadataApply";label:qsTr("Apply");primary:true;enabled:dlg.hasChanges && !Documents.active;onClicked:dlg.apply()}
        }
    }
}
