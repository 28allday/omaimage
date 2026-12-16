import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Select ▸ Modify ▸ Grow / Shrink / Border / Feather / Smooth. One radius (Border
// also picks an edge style); each is a single undo step on the current
// selection. Sharpen needs no dialog (it takes no radius).
Popup {
    id: dlg
    objectName: "modifySelectionDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 320
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    // "grow" | "shrink" | "border" | "feather"
    property string op: "grow"
    readonly property bool isBorder: op === "border"
    readonly property bool isFeather: op === "feather"
    readonly property bool isSmooth: op === "smooth"
    readonly property bool isEdgeBrush: op === "edge-brush"
    property string error: ""
    readonly property var titles: ({ grow: qsTr("Grow Selection"), shrink: qsTr("Shrink Selection"),
                                     border: qsTr("Border Selection"), feather: qsTr("Feather Selection"), smooth: qsTr("Smooth Selection"), "edge-brush": qsTr("Refine Edge Brush") })

    function showOp(which) {
        op = which
        error = ""
        radiusField.value = isEdgeBrush ? 8 : isFeather ? 5 : isBorder ? 10 : 4
        open()
        radiusField.focusAndSelect()
    }
    function ok() {
        if (isSmooth && !Engine.selectSmooth(Math.round(radiusField.value))) {
            error = qsTr("Smoothing was cancelled or could not be applied. Keep a selection active and finish any current edit first.")
            return
        }
        if (isEdgeBrush && !Engine.selectionRefineBrush(Math.round(radiusField.value))) {
            error = qsTr("Choose one visible image layer and a smaller radius, leaving foreground and background. Finish any current edit first.")
            return
        }
        if (op === "grow")         Engine.selectGrow(Math.round(radiusField.value))
        else if (op === "shrink")  Engine.selectShrink(Math.round(radiusField.value))
        else if (op === "border")  Engine.selectBorder(Math.round(radiusField.value), styleCombo.currentIndex)
        else if (op === "feather") Engine.selectFeather(radiusField.value)
        close()
    }
    function cancel() { close() }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: dlg.titles[dlg.op]
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        GridLayout {
            columns: 2
            columnSpacing: 8; rowSpacing: 6
            Text { text: dlg.isFeather ? qsTr("Radius:") : qsTr("Amount:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField {
                id: radiusField
                Layout.preferredWidth: 110
                minimum: dlg.isFeather ? 0.1 : 1
                maximum: dlg.isEdgeBrush || dlg.isSmooth ? 100 : 2000
                decimals: dlg.isFeather ? 1 : 0
                suffix: "px"
                onEnterPressed: dlg.ok()
            }
            Text { visible: dlg.isBorder; text: qsTr("Edge:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            ComboField {
                id: styleCombo
                visible: dlg.isBorder
                Layout.preferredWidth: 130
                model: [qsTr("Hard"), qsTr("Smooth"), qsTr("Feathered")]
                currentIndex: 1
            }
        }

        Text { Layout.fillWidth: true; visible: dlg.isEdgeBrush; wrapMode: Text.WordWrap
            text: qsTr("The radius sets an uncertain band around the selection. Brush Foreground, Background or Unknown in Tool Options, then Preview mask and Select. Cancel keeps the original selection.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
        Text { Layout.fillWidth: true; visible: dlg.error.length > 0; text: dlg.error; wrapMode: Text.WordWrap
            color: Theme.textPrimary; font.pixelSize: Theme.fsLabel }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            DlgButton { label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { label: dlg.isEdgeBrush ? qsTr("Begin") : qsTr("OK"); primary: true; onClicked: dlg.ok() }
        }
    }
}
