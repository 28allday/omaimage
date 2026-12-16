import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs
import "ui"

// Paths: one row per path (eye, name), the selected one draws solid on
// the canvas, the others dashed. Double-click loads a path as the
// selection. Footer: new, from selection, to selection, stroke, fill,
// duplicate, import SVG, delete.
Item {
    id: panel
    property var entries: []
    readonly property int selectedId: Engine.hasImage && panel.entries.length >= 0 ? Engine.selectedPath() : -1
    property real strokeWidth: 4
    function refresh() { entries = Engine.pathEntries() }
    Component.onCompleted: refresh()
    Connections {
        target: Engine
        function onPathsChanged() { panel.refresh() }
        function onDocsChanged() { panel.refresh() }
        function onImageChanged() { panel.refresh() }
    }
    Connections {
        target: Layers
        function onLayersChanged() { panel.refresh() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        ListView {
            id: list
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.topMargin: Theme.s1
            clip: true
            model: panel.entries
            boundsBehavior: Flickable.StopAtBounds
            C.ScrollBar.vertical: ScrollBar {}
            delegate: Item {
                id: row
                objectName: "pathRow"
                required property int index
                required property var modelData
                property bool editing: false
                width: list.width; height: Theme.hRow + Theme.s2
                Rectangle {
                    anchors.fill: parent; anchors.margins: 2
                    radius: Theme.rControl
                    color: row.modelData.selected ? Theme.controlBg
                         : hover.hovered ? Theme.hovered(Theme.panelBg) : "transparent"
                    border.width: row.modelData.selected ? Theme.hairline : 0
                    border.color: Theme.accent
                }
                HoverHandler { id: hover }
                TapHandler {
                    onTapped: Engine.pathSelect(row.modelData.id)
                    onDoubleTapped: {
                        row.editing = true
                        nameEdit.text = row.modelData.name
                        nameEdit.forceActiveFocus()
                        nameEdit.selectAll()
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
                    spacing: Theme.s2
                    IconButton {
                        objectName: "pathEye"
                        iconName: row.modelData.visible ? "eye" : "eye-off"
                        iconColor: row.modelData.visible ? Theme.textSecondary : Theme.textMuted
                        text: row.modelData.visible ? qsTr("Hide") : qsTr("Show")
                        implicitWidth: 20; implicitHeight: 20
                        onClicked: Engine.pathSetVisible(row.modelData.id, !row.modelData.visible)
                    }
                    Icon { name: "pen-tool"; size: 14; color: row.modelData.selected ? Theme.accent : Theme.textMuted }
                    Text {
                        visible: !row.editing
                        Layout.fillWidth: true
                        text: row.modelData.name
                        textFormat: Text.PlainText
                        font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                        color: row.modelData.selected ? Theme.textPrimary : Theme.textSecondary
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        visible: row.editing
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.hControl - 2
                        radius: Theme.rControl
                        color: Theme.windowBg
                        border.width: Theme.hairline; border.color: Theme.accent
                        TextInput {
                            id: nameEdit
                            anchors.fill: parent
                            anchors.leftMargin: Theme.s1; anchors.rightMargin: Theme.s1
                            verticalAlignment: TextInput.AlignVCenter
                            color: Theme.textPrimary
                            font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                            selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                            clip: true; selectByMouse: true
                            onAccepted: { row.editing = false; Engine.pathRename(row.modelData.id, text) }
                            Keys.onEscapePressed: row.editing = false
                            onActiveFocusChanged: if (!activeFocus) row.editing = false
                        }
                    }
                    IconButton {
                        iconName: "square-dashed"; text: qsTr("Path to Selection")
                        implicitWidth: 20; implicitHeight: 20
                        onClicked: Engine.pathToSelection(row.modelData.id)
                    }
                }
            }
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.hDockHeader
            Layout.leftMargin: Theme.s2; Layout.rightMargin: Theme.s2
            spacing: Theme.s1
            IconButton { objectName: "pathNewButton"; iconName: "plus"; text: qsTr("New Path"); enabled: Engine.hasImage; onClicked: Engine.pathNew() }
            IconButton {
                iconName: "lasso-select"; text: qsTr("Selection to Path")
                enabled: Engine.hasImage && Engine.toolStack
                onClicked: Engine.pathFromSelection()
            }
            IconButton { iconName: "copy"; text: qsTr("Duplicate Path"); enabled: panel.selectedId >= 0; onClicked: Engine.pathDuplicate(panel.selectedId) }
            IconButton { iconName: "paintbrush"; text: qsTr("Stroke Path with the foreground colour"); enabled: panel.selectedId >= 0 && Layers.hasSelection; onClicked: Engine.pathStroke(panel.selectedId, panel.strokeWidth) }
            ValueField {
                Layout.preferredWidth: 60
                label: qsTr("Stroke width")
                from: 1; to: 200; decimals: 0; suffix: "px"
                value: panel.strokeWidth
                onEdited: (v) => panel.strokeWidth = v
            }
            IconButton { iconName: "paint-bucket"; text: qsTr("Fill Path with the foreground colour"); enabled: panel.selectedId >= 0 && Layers.hasSelection; onClicked: Engine.pathFill(panel.selectedId) }
            IconButton { iconName: "upload"; text: qsTr("Import SVG…"); enabled: Engine.hasImage; onClicked: svgDialog.open() }
            Item { Layout.fillWidth: true }
            IconButton {
                iconName: "trash-2"; text: qsTr("Delete Path")
                iconColor: hovered ? Theme.danger : Theme.textSecondary
                enabled: panel.selectedId >= 0
                onClicked: Engine.pathRemove(panel.selectedId)
            }
        }
    }
    FileDialog {
        id: svgDialog
        nameFilters: ["SVG (*.svg)"]
        onAccepted: Engine.pathImportSvg(selectedFile)
    }
    EmptyState {
        visible: Engine.hasImage && panel.entries.length === 0
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -Theme.hDockHeader
        iconName: "pen-tool"
        description: qsTr("No paths. Make a selection and use Selection to Path, or import an SVG.")
    }
    EmptyState {
        visible: !Engine.hasImage
        anchors.centerIn: parent
        iconName: "pen-tool"
        description: qsTr("No document")
    }
}
