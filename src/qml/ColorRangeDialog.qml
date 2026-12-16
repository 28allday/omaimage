import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "colorRangeDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: 16
    width: Math.min(1060, parent ? parent.width - 24 : 1060)
    height: Math.min(620, parent ? parent.height - 24 : 620)
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property int rangeMode: 0
    property real fuzziness: 32
    property real low: 0
    property real high: 255
    property int operation: 0
    property bool inverted: false
    property bool merged: true

    function show() {
        rangeMode = 0; fuzziness = 32; low = 0; high = 255
        operation = 0; inverted = false; merged = true; picker.currentIndex = 0
        ColorRange.begin(merged)
        open(); refresh(); fuzzinessField.forceActiveFocus()
    }
    function refresh() {
        if (!visible) return false
        return ColorRange.update(rangeMode, fuzziness, low, high, inverted, operation)
    }
    function chooseMode(mode) {
        rangeMode = mode
        low = mode === 2 ? 85 : mode === 3 ? 170 : 0
        high = mode === 1 ? 85 : mode === 2 ? 170 : 255
        refresh()
    }
    function sampleAt(x, y, modifiers) {
        refreshTimer.stop()
        if (!refresh() || sourceImage.paintedWidth <= 0 || sourceImage.paintedHeight <= 0) return
        const px = (x - (sourceImage.width-sourceImage.paintedWidth)/2)/sourceImage.paintedWidth
        const py = (y - (sourceImage.height-sourceImage.paintedHeight)/2)/sourceImage.paintedHeight
        const mode = (modifiers & Qt.AltModifier) ? 2 : (modifiers & Qt.ShiftModifier) ? 1 : picker.currentIndex
        ColorRange.sample(px, py, mode)
    }
    function ok() {
        refreshTimer.stop()
        if (refresh() && ColorRange.apply()) close()
    }
    function cancel() { if (ColorRange.busy) ColorRange.cancel(); else close() }
    onFuzzinessChanged: if (visible) refreshTimer.restart()
    onLowChanged: if (visible) refreshTimer.restart()
    onHighChanged: if (visible) refreshTimer.restart()
    onOperationChanged: if (visible) refreshTimer.restart()
    onInvertedChanged: if (visible) refreshTimer.restart()
    onClosed: { refreshTimer.stop(); ColorRange.cancel() }
    Timer { id: refreshTimer; interval: 120; onTriggered: dlg.refresh() }
    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 12
        Keys.onEscapePressed: dlg.cancel()
        Text { text: qsTr("Color Range"); color: Theme.textPrimary; font.pixelSize: Theme.fsHeading; font.bold: true }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 18
            ColumnLayout {
                Layout.fillWidth: true; Layout.fillHeight: true
                RowLayout {
                    Layout.fillWidth: true; Layout.fillHeight: true; spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.fillHeight: true
                        Text { text: qsTr("Image — click to sample"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                        Rectangle {
                            Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredWidth: 330
                            color: "#333333"; border.color: Theme.border
                            Image { anchors.fill: parent; anchors.margins: 1; source: "ui/checkerboard.svg"; fillMode: Image.Tile }
                            Image {
                                id: sourceImage
                                objectName: "colorRangeSourceImage"
                                anchors.fill: parent; anchors.margins: 8
                                source: ColorRange.image; fillMode: Image.PreserveAspectFit; smooth: true
                                MouseArea {
                                    objectName: "colorRangeSampler"
                                    anchors.fill: parent
                                    enabled: dlg.rangeMode === 0 && !ColorRange.busy
                                    cursorShape: Qt.CrossCursor
                                    onClicked: (mouse) => dlg.sampleAt(mouse.x, mouse.y, mouse.modifiers)
                                }
                            }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.fillHeight: true
                        Text { text: qsTr("Resulting selection"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                        Rectangle {
                            Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredWidth: 330
                            color: "#222222"; border.color: Theme.border
                            Image { objectName: "colorRangeMaskImage"; anchors.fill: parent; anchors.margins: 8
                                source: ColorRange.preview; fillMode: Image.PreserveAspectFit; smooth: true }
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("White selects, black excludes and grey partially selects. Shift-click adds a colour; Alt-click excludes one. Previewing leaves your current selection unchanged.")
                    color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                }
            }
            Flickable {
                Layout.preferredWidth: 280; Layout.minimumWidth: 250; Layout.maximumWidth: 280; Layout.fillHeight: true
                contentHeight: controls.implicitHeight; clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: controls
                    width: parent.width - 12; spacing: 12
                    enabled: !ColorRange.busy
                    ComboField {
                        objectName: "colorRangeMode"; Layout.fillWidth: true; caption: qsTr("Select")
                        model: [qsTr("Sampled colours"), qsTr("Shadows"), qsTr("Midtones"), qsTr("Highlights")]
                        currentIndex: dlg.rangeMode
                        onActivated: (index) => dlg.chooseMode(index)
                    }
                    ComboField {
                        id: picker
                        objectName: "colorRangePickMode"; Layout.fillWidth: true; enabled: dlg.rangeMode === 0
                        caption: qsTr("Pick"); model: [qsTr("Replace samples"), qsTr("Add sample"), qsTr("Exclude sample")]
                    }
                    Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; visible: dlg.rangeMode === 0
                        text: qsTr("%1 included · %2 excluded").arg(ColorRange.positiveCount).arg(ColorRange.negativeCount)
                        color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                    DlgButton { objectName: "colorRangeClear"; label: qsTr("Clear samples"); visible: dlg.rangeMode === 0
                        onClicked: ColorRange.clearSamples() }
                    Text { text: qsTr("Fuzziness"); color: Theme.textPrimary; font.pixelSize: Theme.fsLabel }
                    SliderField { id: fuzzinessField; objectName: "colorRangeFuzziness"; Layout.fillWidth: true; labelWidth: 0
                        label: qsTr("Fuzziness")
                        from: 0; to: 255; decimals: 0; value: dlg.fuzziness; onEdited: (value) => dlg.fuzziness = value }
                    Text { visible: dlg.rangeMode !== 0; text: qsTr("Tonal range"); color: Theme.textPrimary; font.pixelSize: Theme.fsLabel }
                    SliderField { objectName: "colorRangeLow"; Layout.fillWidth: true; visible: dlg.rangeMode !== 0
                        label: qsTr("From"); from: 0; to: 255; decimals: 0; value: dlg.low
                        onEdited: (value) => { dlg.low = value; if (dlg.high < value) dlg.high = value } }
                    SliderField { objectName: "colorRangeHigh"; Layout.fillWidth: true; visible: dlg.rangeMode !== 0
                        label: qsTr("To"); from: 0; to: 255; decimals: 0; value: dlg.high
                        onEdited: (value) => { dlg.high = value; if (dlg.low > value) dlg.low = value } }
                    Toggle { objectName: "colorRangeMerged"; Layout.fillWidth: true; label: qsTr("Sample all visible layers")
                        checked: dlg.merged; onToggled: { dlg.merged = checked; ColorRange.begin(checked); dlg.refresh() } }
                    Toggle { objectName: "colorRangeInvert"; Layout.fillWidth: true; label: qsTr("Invert range")
                        checked: dlg.inverted; onToggled: dlg.inverted = checked }
                    ComboField { objectName: "colorRangeOperation"; Layout.fillWidth: true; caption: qsTr("Selection")
                        model: [qsTr("Replace"), qsTr("Add"), qsTr("Subtract"), qsTr("Intersect")]
                        currentIndex: dlg.operation; onActivated: (index) => dlg.operation = index }
                }
            }
        }
        Text { Layout.fillWidth: true; visible: ColorRange.error.length > 0; text: ColorRange.error
            color: Theme.textPrimary; wrapMode: Text.WordWrap; font.pixelSize: Theme.fsLabel }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "colorRangeCancel"; label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton { objectName: "colorRangeApply"; label: qsTr("Apply"); primary: true
                enabled: ColorRange.canApply; onClicked: dlg.ok() }
        }
    }
}
