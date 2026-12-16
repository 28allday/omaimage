import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Image ▸ Canvas Size… (Alt+Ctrl+C). New size in pixels (or relative
// deltas), a 3×3 anchor for where the old canvas sits, and the colour
// the Background extends with. Shrinking crops. ONE undo step.
Popup {
    id: dlg
    objectName: "canvas-sizeDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 400
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    property int origWidth: 1
    property int origHeight: 1
    property int newWidth: 1
    property int newHeight: 1
    property bool relative: false
    property int anchorX: 1      // 0 left, 1 centre, 2 right
    property int anchorY: 1
    readonly property var fillNames: [qsTr("Background"), qsTr("Foreground"), qsTr("White"),
                                      qsTr("Gray"), qsTr("Transparent")]
    // FillType: 0 fg, 1 bg, 3 white, 2 CIELAB middle gray; -1 = transparent
    readonly property var fillValues: [1, 0, 3, 2, -1]
    property int fillIndex: 0
    property bool syncing: false

    function show() {
        origWidth = Engine.docWidth; origHeight = Engine.docHeight
        newWidth = origWidth; newHeight = origHeight
        relative = false; syncFields()
        open()
        wField.focusAndSelect()
    }
    function ok() {
        const ox = Math.round((newWidth - origWidth) * anchorX / 2)
        const oy = Math.round((newHeight - origHeight) * anchorY / 2)
        Engine.canvasResize(newWidth, newHeight, ox, oy, fillValues[fillIndex])
        close()
    }
    function cancel() { close() }

    function syncFields() {
        syncing = true
        wField.value = relative ? newWidth - origWidth : newWidth
        hField.value = relative ? newHeight - origHeight : newHeight
        syncing = false
    }
    onNewWidthChanged: if (!syncing) syncFields()
    onNewHeightChanged: if (!syncing) syncFields()
    onRelativeChanged: syncFields()
    function widthEdited() {
        if (syncing) return
        syncing = true
        newWidth = Math.max(1, Math.round(relative ? origWidth + wField.value : wField.value))
        syncing = false
    }
    function heightEdited() {
        if (syncing) return
        syncing = true
        newHeight = Math.max(1, Math.round(relative ? origHeight + hField.value : hField.value))
        syncing = false
    }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        id: body
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("Canvas Size")
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        RowLayout {
            Layout.fillWidth: true
            spacing: 16

            GridLayout {
                columns: 2
                columnSpacing: 8; rowSpacing: 6
                Layout.alignment: Qt.AlignTop

                Text { text: qsTr("Current Size:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                Text {
                    text: dlg.origWidth + " × " + dlg.origHeight + " px"
                    color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
                }
                Text { text: qsTr("New Size:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                Text {
                    text: dlg.newWidth + " × " + dlg.newHeight + " px"
                    color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
                }

                Text { text: qsTr("Width:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                NumField {
                    id: wField
                    Layout.preferredWidth: 96
                    minimum: dlg.relative ? -1e9 : 1
                    suffix: "px"
                    onEdited: dlg.widthEdited()
                    onEnterPressed: dlg.ok()
                    KeyNavigation.tab: hField
                }
                Text { text: qsTr("Height:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                NumField {
                    id: hField
                    Layout.preferredWidth: 96
                    minimum: dlg.relative ? -1e9 : 1
                    suffix: "px"
                    onEdited: dlg.heightEdited()
                    onEnterPressed: dlg.ok()
                    KeyNavigation.tab: wField
                }
                Item { width: 1; height: 1 }
                RowLayout {
                    spacing: 6
                    Rectangle {
                        width: 12; height: 12; radius: 2
                        color: dlg.relative ? Theme.accent : Theme.controlBg
                        border.color: Theme.border
                        TapHandler { onTapped: dlg.relative = !dlg.relative }
                    }
                    Text { text: qsTr("Relative"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
                }
            }

            ColumnLayout {
                spacing: 4
                Layout.alignment: Qt.AlignTop
                Text { text: qsTr("Anchor:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                Grid {
                    columns: 3; spacing: 2
                    Repeater {
                        model: 9
                        delegate: Rectangle {
                            required property int index
                            readonly property int ax: index % 3
                            readonly property int ay: Math.floor(index / 3)
                            readonly property bool on: ax === dlg.anchorX && ay === dlg.anchorY
                            width: 26; height: 22; radius: 2
                            color: on ? Theme.accent : Theme.controlBg
                            border.color: Theme.border
                            Text {
                                anchors.centerIn: parent
                                // arrows point from the anchor toward the growth
                                text: parent.on ? "●"
                                    : ["↖", "↑", "↗", "←", "·", "→", "↙", "↓", "↘"][
                                        (parent.ay - dlg.anchorY + 1) * 3 + (parent.ax - dlg.anchorX + 1)] ?? ""
                                color: parent.on ? "white" : Theme.textSecondary
                                font.pixelSize: 12
                            }
                            TapHandler { onTapped: { dlg.anchorX = parent.ax; dlg.anchorY = parent.ay } }
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text { text: qsTr("Canvas extension color:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                Layout.fillWidth: true
                model: dlg.fillNames
                currentIndex: dlg.fillIndex
                onActivated: (i) => dlg.fillIndex = i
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
