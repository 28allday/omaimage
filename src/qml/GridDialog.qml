import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// View ▸ Grid Settings… : the image grid's spacing and offset in pixels.
// The grid belongs to the image (it saves with an XCF); changing it is
// not an undo step's preferences.
Popup {
    id: dlg
    objectName: "gridDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 320
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    // the shell owns subdivisions (a remembered preference); the image
    // owns spacing and offset
    property var shell: null
    function show() {
        xsField.value = Engine.gridSpacingX; ysField.value = Engine.gridSpacingY
        xoField.value = Engine.gridOffsetX;  yoField.value = Engine.gridOffsetY
        subField.value = shell ? shell.gridSubdivisions : Engine.gridSubdivisions
        open()
        xsField.focusAndSelect()
    }
    function ok() {
        Engine.setGrid(xsField.value, ysField.value, xoField.value, yoField.value)
        if (shell) shell.gridSubdivisions = Math.round(subField.value)
        else Engine.gridSubdivisions = Math.round(subField.value)
        close()
    }
    function cancel() { close() }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("Grid Settings")
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        GridLayout {
            columns: 4
            columnSpacing: 8; rowSpacing: 6
            Text { text: qsTr("Spacing:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField { id: xsField; Layout.preferredWidth: 84; minimum: 1; suffix: "px"; onEnterPressed: dlg.ok(); KeyNavigation.tab: ysField }
            Text { text: "×"; color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField { id: ysField; Layout.preferredWidth: 84; minimum: 1; suffix: "px"; onEnterPressed: dlg.ok(); KeyNavigation.tab: xoField }
            Text { text: qsTr("Offset:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField { id: xoField; Layout.preferredWidth: 84; minimum: -1e9; suffix: "px"; onEnterPressed: dlg.ok(); KeyNavigation.tab: yoField }
            Text { text: "×"; color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField { id: yoField; Layout.preferredWidth: 84; minimum: -1e9; suffix: "px"; onEnterPressed: dlg.ok(); KeyNavigation.tab: subField }
            Text { text: qsTr("Subdivisions:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField { id: subField; objectName: "subField"; Layout.preferredWidth: 84; minimum: 1; maximum: 64; onEnterPressed: dlg.ok(); KeyNavigation.tab: xsField }
            Item { Layout.columnSpan: 2 }
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("View ▸ Show Grid draws it; Snap To ▸ Grid pulls drags onto it (subdivisions included) while it shows.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel; wrapMode: Text.WordWrap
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
