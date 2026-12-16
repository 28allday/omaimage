import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Select ▸ Load Selection…: a saved channel becomes the selection — as a
// new selection, or added to / subtracted from / intersected with the
// current one (the reference editor’s Operation group). One undo step.
Popup {
    id: dlg
    objectName: "loadSelectionDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 340
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    property var channels: []
    property alias channelIndex: chanCombo.currentIndex
    property alias operation: opCombo.currentIndex      // 0 new 1 add 2 subtract 3 intersect
    property bool haveSelection: false

    function show() {
        channels = Engine.savedSelections()
        if (channels.length === 0) return
        haveSelection = Engine.hasSelection()
        chanCombo.model = channels.map(c => c.name)
        chanCombo.currentIndex = 0
        opCombo.currentIndex = 0
        open()
    }
    function ok() {
        const c = channels[chanCombo.currentIndex]
        if (c !== undefined) Engine.channelToSelectionOp(c.id, haveSelection ? opCombo.currentIndex : 0)
        close()
    }
    function cancel() { close() }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("Load Selection")
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        GridLayout {
            columns: 2
            columnSpacing: 8; rowSpacing: 6
            Text { text: qsTr("Channel:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            ComboField {
                id: chanCombo
                Layout.preferredWidth: 200
                model: []
            }
            Text { text: qsTr("Operation:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            ComboField {
                id: opCombo
                Layout.preferredWidth: 200
                enabled: dlg.haveSelection
                model: [qsTr("New Selection"), qsTr("Add to Selection"),
                        qsTr("Subtract from Selection"), qsTr("Intersect with Selection")]
                currentIndex: 0
            }
        }
        Text {
            visible: !dlg.haveSelection
            Layout.fillWidth: true
            text: qsTr("Nothing is selected, so the channel becomes a new selection.")
            wrapMode: Text.WordWrap
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            DlgButton { label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { label: qsTr("OK"); primary: true; onClicked: dlg.ok() }
        }
    }
}
