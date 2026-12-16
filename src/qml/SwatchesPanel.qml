import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// Swatches: the engine's palettes as colour chips, plus the colours used
// most recently. Click sets the foreground, Alt-click the background; the
// + button keeps the current foreground in the chosen palette, which is
// made writable by creating your own. Right-click a chip to rename or
// remove it. Every edit is saved to the palette file at once.
Item {
    id: panel
    property int paletteIndex: 0
    property var entries: []
    function refresh() { entries = Engine.paletteNames.length > 0 ? Engine.paletteEntries(paletteIndex) : [] }
    onPaletteIndexChanged: refresh()
    Connections { target: Engine; function onPalettesChanged() { panel.refresh() } }
    Component.onCompleted: refresh()

    implicitHeight: layout.implicitHeight
    ColumnLayout {
        id: layout
        anchors.fill: parent
        anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
        spacing: Theme.s1
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s1
            ComboField {
                objectName: "swatchPalette"
                Layout.fillWidth: true
                tooltip: qsTr("Which palette to show. New palettes are made from the button beside this one.")
                model: Engine.paletteNames
                currentIndex: panel.paletteIndex
                onActivated: (i) => panel.paletteIndex = i
            }
            IconButton {
                objectName: "swatchAdd"
                iconName: "plus"; text: qsTr("Add the foreground colour to this palette")
                enabled: Engine.paletteNames.length > 0 && Engine.paletteWritable(panel.paletteIndex)
                onClicked: Engine.paletteAdd(panel.paletteIndex, Engine.brushColor, Engine.brushColor.toString().toUpperCase())
            }
            IconButton {
                iconName: "folder-open"; text: qsTr("New palette of your own")
                onClicked: { const i = Engine.paletteNew(qsTr("My Swatches")); if (i >= 0) panel.paletteIndex = i }
            }
        }
        Text {
            visible: Engine.paletteNames.length > 0 && !Engine.paletteWritable(panel.paletteIndex)
            text: qsTr("A built-in palette: make your own to add to it")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel; wrapMode: Text.WordWrap; Layout.fillWidth: true
        }
        Flickable {
            Layout.preferredHeight: 42
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true
            contentHeight: chips.height
            C.ScrollBar.vertical: ScrollBar {}
            Flow {
                id: chips
                objectName: "swatchChips"
                width: parent.width
                spacing: 3
                Repeater {
                    model: panel.entries
                    Rectangle {
                        required property int index
                        required property var modelData
                        width: 18; height: 18; radius: 2
                        color: modelData.color
                        border.color: chipHover.hovered ? Theme.accent : Theme.border
                        HoverHandler { id: chipHover }
                        Tip { visible: chipHover.hovered; text: modelData.name }
                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onClicked: (m) => {
                                if (m.button === Qt.RightButton) { chipMenu.entry = index; chipMenu.popup(); return }
                                if (m.modifiers & Qt.AltModifier) Engine.backgroundColor = modelData.color
                                else Engine.brushColor = modelData.color
                            }
                        }
                    }
                }
            }
        }
        Text { text: qsTr("Recent"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel; visible: Engine.recentColours.length > 0 }
        Flow {
            objectName: "recentChips"
            Layout.fillWidth: true
            spacing: 3
            Repeater {
                model: Engine.recentColours
                Rectangle {
                    id: recentChip
                    required property var modelData
                    width: 18; height: 18; radius: 2
                    color: modelData
                    border.color: Theme.border
                    HoverHandler { id: recentHover }
                    Tip {
                        visible: recentHover.hovered
                        text: qsTr("A colour you used recently. Click to take it as the foreground colour.")
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: (m) => { if (m.modifiers & Qt.AltModifier) Engine.backgroundColor = modelData; else Engine.brushColor = modelData }
                    }
                }
            }
        }
    }
    StyledMenu {
        id: chipMenu
        property int entry: -1
        SMenuItem { text: qsTr("Rename…"); enabled: Engine.paletteWritable(panel.paletteIndex); onTriggered: { renameField.text = panel.entries[chipMenu.entry].name; renamePopup.open() } }
        SMenuItem { text: qsTr("Set to foreground colour"); enabled: Engine.paletteWritable(panel.paletteIndex); onTriggered: Engine.paletteSetEntry(panel.paletteIndex, chipMenu.entry, Engine.brushColor, panel.entries[chipMenu.entry].name) }
        SMenuItem { text: qsTr("Remove"); enabled: Engine.paletteWritable(panel.paletteIndex); onTriggered: Engine.paletteRemove(panel.paletteIndex, chipMenu.entry) }
    }
    C.Popup {
        id: renamePopup
        objectName: "swatchRenamePopup"
        parent: C.Overlay.overlay
        modal: true; padding: 12
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 3) : 0
        background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }
        contentItem: ColumnLayout {
            spacing: 8
            Text { text: qsTr("Swatch name"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            SearchField { id: renameField; Layout.preferredWidth: 220; height: Theme.hControl; placeholder: qsTr("Name"); live: false
                onAccepted: { Engine.paletteSetEntry(panel.paletteIndex, chipMenu.entry, panel.entries[chipMenu.entry].color, renameField.text); renamePopup.close() } }
            RowLayout { Item { Layout.fillWidth: true }
                DlgButton { label: qsTr("Cancel"); onClicked: renamePopup.close() }
                DlgButton { label: qsTr("Rename"); primary: true; onClicked: { Engine.paletteSetEntry(panel.paletteIndex, chipMenu.entry, panel.entries[chipMenu.entry].color, renameField.text); renamePopup.close() } } }
        }
    }
}
