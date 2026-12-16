import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// Colour components on top, saved selections below. The eye toggles
// visibility; the check on a component is whether painting touches it.
// Footer: save the selection as a channel, load one back, delete.
Item {
    id: panel
    property var entries: []
    property int currentRow: -1
    readonly property var current: currentRow >= 0 && currentRow < entries.length ? entries[currentRow] : null
    readonly property bool channelChosen: current !== null && !current.component
    function refresh() {
        entries = Engine.channelEntries()
        if (currentRow >= entries.length) currentRow = -1
    }
    Component.onCompleted: refresh()
    Connections {
        target: Engine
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
            section.property: "component"
            section.delegate: Item {
                required property string section
                width: list.width; height: section === "true" ? 0 : Theme.hRow
                Text {
                    visible: parent.height > 0
                    anchors.left: parent.left; anchors.leftMargin: Theme.s3
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Saved selections")
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                    font.weight: Theme.wHeading; color: Theme.textMuted
                }
            }
            delegate: Item {
                id: row
                required property int index
                required property var modelData
                readonly property bool isCurrent: index === panel.currentRow
                width: list.width; height: Theme.hRow + Theme.s2
                Rectangle {
                    anchors.fill: parent; anchors.margins: 2
                    radius: Theme.rControl
                    color: row.isCurrent ? Theme.controlBg
                         : hover.hovered ? Theme.hovered(Theme.panelBg) : "transparent"
                    border.width: row.isCurrent ? Theme.hairline : 0
                    border.color: Theme.accent
                }
                HoverHandler { id: hover }
                TapHandler {
                    onTapped: panel.currentRow = row.index
                    onDoubleTapped: if (!row.modelData.component) Engine.channelToSelection(row.modelData.key)
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
                    spacing: Theme.s2
                    IconButton {
                        objectName: "channelEye"
                        iconName: row.modelData.visible ? "eye" : "eye-off"
                        iconColor: row.modelData.visible ? Theme.textSecondary : Theme.textMuted
                        text: row.modelData.visible ? qsTr("Hide") : qsTr("Show")
                        implicitWidth: 20; implicitHeight: 20
                        onClicked: Engine.channelSetVisible(row.modelData.component, row.modelData.key, !row.modelData.visible)
                    }
                    Rectangle { // swatch: component colour, or a grey mask glyph
                        Layout.preferredWidth: 14; Layout.preferredHeight: 14
                        radius: 2
                        // a saved selection / the quick mask shows its overlay colour
                        color: !row.modelData.component ? Qt.rgba(row.modelData.color.r, row.modelData.color.g, row.modelData.color.b, 1)
                             : row.modelData.name === "Red" ? Theme.channelRed
                             : row.modelData.name === "Green" ? Theme.channelGreen
                             : row.modelData.name === "Blue" ? Theme.channelBlue
                             : Theme.textSecondary
                        opacity: row.modelData.visible ? 1 : 0.4
                        border.width: row.modelData.component ? 0 : Theme.hairline
                        border.color: Theme.borderStrong
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.modelData.name
                        textFormat: Text.PlainText
                        font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                        color: row.isCurrent ? Theme.textPrimary : Theme.textSecondary
                        elide: Text.ElideRight
                    }
                    IconButton { // component: takes part in painting
                        visible: row.modelData.component
                        iconName: row.modelData.active ? "check" : "circle"
                        iconColor: row.modelData.active ? Theme.accent : Theme.textMuted
                        text: row.modelData.active ? qsTr("Painting affects this channel") : qsTr("Excluded from painting")
                        implicitWidth: 20; implicitHeight: 20
                        onClicked: Engine.channelSetActive(row.modelData.key, !row.modelData.active)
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
            IconButton {
                iconName: "save"; text: qsTr("Save Selection as Channel")
                enabled: Engine.hasImage && Engine.toolStack
                onClicked: Engine.channelSaveSelection()
            }
            IconButton {
                iconName: "square-dashed"; text: qsTr("Load Channel as Selection")
                enabled: panel.channelChosen
                onClicked: Engine.channelToSelection(panel.current.key)
            }
            Item { Layout.fillWidth: true }
            IconButton {
                iconName: "trash-2"; text: qsTr("Delete Channel")
                iconColor: hovered ? Theme.danger : Theme.textSecondary
                enabled: panel.channelChosen
                onClicked: Engine.channelRemove(panel.current.key)
            }
        }
    }
    EmptyState {
        visible: !Engine.hasImage
        anchors.centerIn: parent
        iconName: "layers"
        description: qsTr("No document")
    }
}
