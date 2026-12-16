import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// View ▸ New Guide… : one guide at an exact pixel position. the reference editor’s
// dialog, minus units — the position is in image pixels. ONE undo step.
Popup {
    id: dlg
    objectName: "new-guideDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 300
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    property bool vertical: false
    property int position: 0

    function show() {
        vertical = false
        position = Math.round(Engine.docHeight / 2)
        posField.value = position
        open()
        posField.focusAndSelect()
    }
    function ok() {
        Engine.guideAdd(vertical, position)
        close()
    }
    function cancel() { close() }
    onVerticalChanged: {   // keep a sane default when the axis flips
        const max = vertical ? Engine.docWidth : Engine.docHeight
        if (position > max) { position = Math.round(max / 2); posField.value = position }
    }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("New Guide")
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        GridLayout {
            columns: 2
            columnSpacing: 8; rowSpacing: 6
            Text { text: qsTr("Orientation:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            SegmentedControl {
                Layout.alignment: Qt.AlignLeft
                labels: [qsTr("Horizontal"), qsTr("Vertical")]
                currentIndex: dlg.vertical ? 1 : 0
                onActivated: (i) => dlg.vertical = i === 1
            }
            Text { text: qsTr("Position:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField {
                id: posField
                Layout.preferredWidth: 110
                minimum: 0
                maximum: dlg.vertical ? Engine.docWidth : Engine.docHeight
                suffix: "px"
                onEdited: dlg.position = Math.round(value)
                onEnterPressed: dlg.ok()
            }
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
