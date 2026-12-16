import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

Flickable {
    id: panel
    objectName: "workspaceProperties"
    readonly property var selection: Editing.selection
    readonly property bool single: selection.id >= 0 && selection.count === 1
    readonly property bool canEdit: single && !Engine.busy && !Engine.filterActive && !Engine.textEditing && !Engine.styleActive
    property var shell
    contentHeight: column.implicitHeight + Theme.s3*2
    clip: true; boundsBehavior: Flickable.StopAtBounds
    C.ScrollBar.vertical: ScrollBar {}
    readonly property real positionRowsBottom: column.y + posGrid.y + propertyYItem.y + propertyYItem.height
    readonly property int labelWidth: 76
    component Label: Text {
        Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textSecondary
    }
    component PropertyLabel: Label {
        Layout.fillWidth: false
        Layout.preferredWidth: panel.labelWidth
    }
    component PropertyNumber: ValueField {
        id: number
        required property string propertyKey
        property int editDocument: -1
        property int editLayer: -1
        readonly property bool typing: inputItem.activeFocus
        onTypingChanged: if (typing) { editDocument=panel.selection.document; editLayer=panel.selection.id }
        Connections { target:Editing;function onChanged(){
            if(number.typing && (number.editDocument!==panel.selection.document || number.editLayer!==panel.selection.id)) {
                number.inputItem.cancelEdit=true;number.inputItem.hasEdit=false;number.inputItem.focus=false
            }
        } }
        Layout.fillWidth: true
        value: panel.selection[propertyKey] || 0
        onEdited: value => Editing.set((typing || inputItem.hasEdit) ? editDocument : panel.selection.document, (typing || inputItem.hasEdit) ? editLayer : panel.selection.id, propertyKey, value)
    }
    ColumnLayout {
        id: column
        x: Theme.s3; y: Theme.s2; width: panel.width-Theme.s3*2; spacing: Theme.s1
        Label { text: panel.selection.count>1 ? qsTr("%1 layers selected").arg(panel.selection.count) : panel.selection.kind; color: Theme.accent; font.weight: Font.DemiBold }
        Label {
            id: layerName
            visible: panel.single
            Layout.minimumWidth: 0
            text: panel.selection.name
            font.pixelSize: Theme.fsHeading
            color: Theme.textPrimary
            wrapMode: Text.NoWrap
            elide: Text.ElideMiddle
            HoverHandler { id: nameHover }
            Tip { visible: nameHover.hovered && layerName.truncated; text: layerName.text }
        }
        Label { visible: !Engine.hasImage; text: qsTr("Open an image or create a document to start editing.") }
        Label { visible: panel.selection.count>1; text: qsTr("Use Layers to change several layers together. Select one layer for its properties.") }
        GridLayout {
            id: posGrid
            Layout.fillWidth: true; columns: 2; columnSpacing: Theme.s2; rowSpacing: Theme.s1
            visible: panel.single; enabled: panel.canEdit && !panel.selection.positionLocked && !panel.selection.adjustment
            PropertyLabel { text: qsTr("X position") }
            PropertyNumber { objectName:"propertyX"; propertyKey:"x"; label:qsTr("X position"); decimals:0; suffix:"px"; from:-100000;to:100000 }
            PropertyLabel { text: qsTr("Y position") }
            PropertyNumber { id: propertyYItem; objectName:"propertyY"; propertyKey:"y"; label:qsTr("Y position"); decimals:0; suffix:"px"; from:-100000;to:100000 }
            PropertyLabel { text: qsTr("Width") }
            PropertyNumber { objectName:"propertyWidth"; propertyKey:"width"; label:panel.selection.artboard ? qsTr("Artboard width") : qsTr("Layer width"); decimals:0; suffix:"px";from:1;to:32768;enabled:!panel.selection.contentLocked }
            PropertyLabel { text: qsTr("Height") }
            PropertyNumber { objectName:"propertyHeight"; propertyKey:"height"; label:panel.selection.artboard ? qsTr("Artboard height") : qsTr("Layer height"); decimals:0;suffix:"px";from:1;to:32768;enabled:!panel.selection.contentLocked }
        }
        Label { visible: panel.single && panel.selection.artboard; text: qsTr("Resizing changes the artboard boundary and keeps its contents at their current size.") }
        ColumnLayout {
            visible: panel.single && panel.selection.artboard
            enabled: panel.canEdit && !panel.selection.contentLocked
            Layout.fillWidth: true
            Label { text: qsTr("Artboard background"); color: Theme.accent }
            ComboField {
                objectName: "propertyArtboardBackground"; Layout.fillWidth: true
                Accessible.name: qsTr("Artboard background")
                model: [qsTr("White"),qsTr("Black"),qsTr("Transparent"),qsTr("Custom")]
                currentIndex: panel.selection.artboardBackground-1
                onActivated: i => Editing.set(panel.selection.document,panel.selection.id,"artboardBackground",i+1)
            }
            Label { visible: panel.selection.artboardBackground===4; text: qsTr("Document RGB (0–255)") }
            GridLayout {
                visible: panel.selection.artboardBackground===4
                Layout.fillWidth: true; columns: 2; columnSpacing: Theme.s2
                PropertyLabel { text: qsTr("Red") }
                PropertyNumber { objectName:"propertyArtboardRed"; propertyKey:"artboardRed"; label:qsTr("Artboard red in document RGB"); from:0; to:255; decimals:3 }
                PropertyLabel { text: qsTr("Green") }
                PropertyNumber { objectName:"propertyArtboardGreen"; propertyKey:"artboardGreen"; label:qsTr("Artboard green in document RGB"); from:0; to:255; decimals:3 }
                PropertyLabel { text: qsTr("Blue") }
                PropertyNumber { objectName:"propertyArtboardBlue"; propertyKey:"artboardBlue"; label:qsTr("Artboard blue in document RGB"); from:0; to:255; decimals:3 }
            }
        }
        Label { visible: panel.single && panel.selection.positionLocked; text: qsTr("Position is locked. Unlock it in Layers to move or resize.") }
        SliderField {
            objectName: "propertyOpacity"
            visible: panel.single; enabled: panel.canEdit; Layout.fillWidth: true
            label: qsTr("Opacity"); labelWidth: panel.labelWidth
            from: 0; to: 100; decimals: 0; suffix: "%"; value: panel.selection.opacity * 100
            onEdited: v => Editing.set(panel.selection.document, panel.selection.id, "opacity", v / 100)
        }
        SliderField {
            objectName: "propertyFill"
            visible: panel.single; enabled: panel.canEdit; Layout.fillWidth: true
            label: qsTr("Fill"); labelWidth: panel.labelWidth
            from: 0; to: 100; decimals: 0; suffix: "%"; value: panel.selection.fill * 100
            onEdited: v => Editing.set(panel.selection.document, panel.selection.id, "fill", v / 100)
        }
        ComboField {
            visible:panel.single;enabled:panel.canEdit;Layout.fillWidth:true;Accessible.name:qsTr("Layer blend mode")
            model:Layers.blendModeNames;currentIndex:Layers.selectedBlendIndex
            onActivated:i=>Editing.set(panel.selection.document,panel.selection.id,"blend",i)
        }
        ColumnLayout {
            visible:panel.single && panel.selection.hasMask;Layout.fillWidth:true;enabled:panel.canEdit
            Label { text:qsTr("Layer mask");color:Theme.accent }
            Toggle { objectName:"propertyMaskEnabled";label:qsTr("Mask enabled");checked:panel.selection.maskEnabled;onToggled:Editing.set(panel.selection.document,panel.selection.id,"maskEnabled",checked) }
            Toggle { objectName:"propertyMaskEdit";label:qsTr("Paint on mask");checked:panel.selection.maskEdit;onToggled:Editing.set(panel.selection.document,panel.selection.id,"maskEdit",checked) }
            Toggle { label:qsTr("Show mask alone");checked:panel.selection.maskShow;onToggled:Editing.set(panel.selection.document,panel.selection.id,"maskShow",checked) }
        }
        ToolButton { visible:panel.single && !panel.selection.hasMask;enabled:panel.canEdit;text:qsTr("Add layer mask");onClicked:Layers.maskAdd(0) }
        RowLayout {
            visible:panel.selection.text;Layout.fillWidth:true
            ToolButton { text:qsTr("Character");onClicked:panel.shell.showTypography(false) }
            ToolButton { text:qsTr("Paragraph");onClicked:panel.shell.showTypography(true) }
        }
        ColumnLayout {
            visible:panel.selection.shape;Layout.fillWidth:true;enabled:panel.canEdit && !panel.selection.contentLocked
            Label { text:qsTr("Shape appearance");color:Theme.accent }
            Toggle { label:qsTr("Filled");checked:{Layers.revision;return Layers.vectorFill()}
            onToggled:Layers.setVectorFill(checked) }
            Toggle { label:qsTr("Stroke");checked:{Layers.revision;return Layers.vectorStroke()}
            onToggled:Layers.setVectorStroke(checked) }
            ValueField { label:qsTr("Stroke width");Layout.fillWidth:true;from:0;to:1000;suffix:"px";value:{Layers.revision;return Layers.vectorStrokeWidth()}
            onEdited:v=>Layers.setVectorStrokeWidth(v) }
        }
        ColumnLayout {
            visible:panel.selection.smart;Layout.fillWidth:true
            Label { text:panel.selection.link ? qsTr("Linked source: %1").arg(panel.selection.link) : qsTr("Source is embedded in this document.") }
            ToolButton { text:qsTr("Edit source contents");enabled:panel.canEdit;onClicked:Engine.smartEditContents() }
            ToolButton { text:qsTr("Replace source…");enabled:panel.canEdit;onClicked:Engine.smartChooseSource(2) }
            ToolButton { visible:panel.selection.link!=="";text:qsTr("Refresh linked source");enabled:panel.canEdit;onClicked:Engine.smartRefresh() }
        }
        Label { visible:panel.selection.effects.length>0;text:qsTr("Editable effects");color:Theme.accent }
        Repeater {
            model:panel.selection.effects
            ToolButton { required property var modelData;Layout.fillWidth:true;text:modelData.name;enabled:panel.canEdit;onClicked:Engine.filterEditExisting(panel.selection.id,modelData.index) }
        }
        Rectangle { Layout.fillWidth:true;height:Theme.hairline;color:Theme.border }
        Label { text:qsTr("Document");color:Theme.accent;visible:Engine.hasImage }
        Label { visible:Engine.hasImage;text:qsTr("%1 × %2 px · %3 ppi").arg(Engine.docWidth).arg(Engine.docHeight).arg(Engine.docResolution) }
        Label { visible:Engine.hasImage;text:{Engine.docWidth;Engine.imagePath;Editing.selection;const d=Engine.docInfo();return (d.precision||"")+"\n"+(d.profile||"")} }
        ToolButton { visible:Engine.hasImage;enabled:!Engine.busy && !Engine.filterActive;text:qsTr("Image size…");onClicked:Engine.requestDialog("image-size") }
        Label { visible:Editing.error!=="";text:Editing.error }
    }
}
