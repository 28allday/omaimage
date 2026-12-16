import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "extendSelectionDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: Math.min(400, parent ? parent.width - 24 : 400)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    property bool contiguous: true
    property string error: ""
    property bool applying: false
    function show(grow) {
        contiguous = grow
        error = ""
        tolerance.value = Engine.wandOptions.tolerance
        merged.checked = Engine.wandOptions.sampleMerged
        diagonal.checked = Engine.wandOptions.diagonal
        open()
        tolerance.focusAndSelect()
    }
    function ok() {
        if (applying) return
        applying = true
        const result = Engine.selectExtendColor(contiguous, tolerance.value, merged.checked, diagonal.checked)
        applying = false
        if (result === 0) { close(); return }
        error = result === 2 ? qsTr("Cancelled. Your selection is unchanged.")
            : result === 3 ? qsTr("This selection needs more working memory. Try a smaller selected area or increase memory in Preferences.")
            : qsTr("Select visible pixels with at least 50% selection coverage and finish any current edit first. Choose one layer or enable Sample all visible layers.")
    }
    function cancel() { if (!applying) close() }
    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }
    contentItem: ColumnLayout {
        spacing: 10
        enabled: !dlg.applying
        Keys.onEscapePressed: dlg.cancel()
        Text { text: dlg.contiguous ? qsTr("Grow by Color") : qsTr("Similar Colors")
            color: Theme.textPrimary; font.pixelSize: Theme.fsBase; font.bold: true }
        Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fsLabel
            text: dlg.contiguous ? qsTr("Extend into connected areas matching colours in your selection.")
                                 : qsTr("Add matching colours across the image, including separate areas.") }
        RowLayout {
            Text { text: qsTr("Tolerance:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField { id: tolerance; objectName: "extendSelectionTolerance"; minimum: 0; maximum: 255; decimals: 0
                Layout.preferredWidth: 110; onEnterPressed: dlg.ok() }
        }
        Toggle { id: merged; objectName: "extendSelectionMerged"; label: qsTr("Sample all visible layers"); Layout.fillWidth: true }
        Toggle { id: diagonal; objectName: "extendSelectionDiagonal"; visible: dlg.contiguous
            label: qsTr("Connect diagonal neighbours"); Layout.fillWidth: true }
        Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fsLabel
            text: qsTr("Colours are sampled where selection coverage is at least 50%. Existing soft edges are kept. Transparent pixels are excluded.") }
        Text { Layout.fillWidth: true; visible: dlg.error.length > 0; text: dlg.error; wrapMode: Text.WordWrap
            color: Theme.textPrimary; font.pixelSize: Theme.fsLabel }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "extendSelectionApply"; label: qsTr("Apply"); primary: true; onClicked: dlg.ok() }
        }
    }
}
