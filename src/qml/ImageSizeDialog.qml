import QtQuick
import "ui"
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Image ▸ Image Size… (Alt+Ctrl+I). Pixels or percent, constrained
// proportions, resample method, resolution. With Resample off only the
// resolution (print size) changes. OK = ONE undo step.
Popup {
    id: dlg
    objectName: "image-sizeDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 14
    width: 400
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 3) : 0

    property int origWidth: 1
    property int origHeight: 1
    property real origRes: 72
    property int newWidth: 1
    property int newHeight: 1
    property real newRes: 72
    property int unit: 0   // 0 px, 1 %, 2 in, 3 cm, 4 mm
    readonly property bool percent: unit === 1
    property bool constrain: true
    // Fit To: scale the image to FIT WITHIN the preset bounds (aspect
    // kept), PSD-style; presets with a resolution also set it
    readonly property var fitPresets: [
        { name: qsTr("Custom") },
        { name: qsTr("Original Size"), w: 0, h: 0 },
        { name: "1280 × 720 (HD)",       w: 1280, h: 720 },
        { name: "1920 × 1080 (Full HD)", w: 1920, h: 1080 },
        { name: "3840 × 2160 (4K UHD)",  w: 3840, h: 2160 },
        { name: "1080 × 1080 " + qsTr("(Square)"), w: 1080, h: 1080 },
        { name: "A4 300 ppi",        w: 2481, h: 3507, res: 300 },
        { name: "A3 300 ppi",        w: 3507, h: 4960, res: 300 },
        { name: "US Letter 300 ppi", w: 2550, h: 3300, res: 300 },
        { name: "4 × 6 in 300 ppi",  w: 1200, h: 1800, res: 300 }
    ]
    function applyFit(i) {
        const f = fitPresets[i]
        if (f.w === undefined) return
        fitCombo.currentIndex = i
        syncing = true
        if (f.w === 0) { newWidth = origWidth; newHeight = origHeight }
        else {
            const sc = Math.min(f.w / origWidth, f.h / origHeight)
            newWidth  = Math.max(1, Math.round(origWidth  * sc))
            newHeight = Math.max(1, Math.round(origHeight * sc))
        }
        if (f.res !== undefined) newRes = f.res
        syncing = false
        syncFields()
    }
    property bool resample: true
    // combo index → InterpolationType
    readonly property var interpNames: [qsTr("Automatic (Bicubic)"), qsTr("Nearest Neighbor"),
                                        qsTr("Bilinear"), qsTr("Bicubic"), qsTr("NoHalo"), qsTr("LoHalo")]
    readonly property var interpValues: [2, 0, 1, 2, 3, 4]
    property int interpIndex: 0
    property bool syncing: false

    function show() {
        origWidth = Engine.docWidth; origHeight = Engine.docHeight
        origRes = Engine.docResolution
        newWidth = origWidth; newHeight = origHeight; newRes = origRes
        unit = 0; fitCombo.currentIndex = 0; syncFields()
        interpIndex = Math.max(0, interpValues.indexOf(Engine.prefInterpolation, 1))   // Preferences > Resampling
        open()
        wField.focusAndSelect()
    }
    function ok() {
        if (!resample) {
            if (Math.abs(newRes - origRes) > 1e-6) Engine.setDocResolution(newRes)
        } else {
            Engine.imageScale(newWidth, newHeight, interpValues[interpIndex],
                              Math.abs(newRes - origRes) > 1e-6 ? newRes : -1)
        }
        close()
    }
    function cancel() { close() }

    // field values live in display units; newWidth/newHeight stay pixels.
    // Physical units go through the CURRENT resolution field.
    readonly property var unitScale: [1, 1, 1, 2.54, 25.4]   // per inch
    function toDisp(px, orig) {
        if (unit === 0) return px
        if (unit === 1) return px * 100 / orig
        return px / newRes * unitScale[unit]
    }
    function fromDisp(d, orig) {
        let px = d
        if (unit === 1) px = d * orig / 100
        else if (unit >= 2) px = d * newRes / unitScale[unit]
        return Math.max(1, Math.round(px))
    }
    function syncFields() {
        syncing = true
        wField.value = toDisp(newWidth, origWidth)
        hField.value = toDisp(newHeight, origHeight)
        rField.value = newRes
        syncing = false
    }
    onNewWidthChanged: if (!syncing) syncFields()
    onNewHeightChanged: if (!syncing) syncFields()
    onUnitChanged: syncFields()

    function widthEdited() {
        if (syncing) return
        fitCombo.currentIndex = 0   // a hand edit is Custom again
        syncing = true
        newWidth = fromDisp(wField.value, origWidth)
        if (constrain) {
            newHeight = Math.max(1, Math.round(newWidth * origHeight / origWidth))
            hField.value = toDisp(newHeight, origHeight)
        }
        syncing = false
    }
    function heightEdited() {
        if (syncing) return
        fitCombo.currentIndex = 0
        syncing = true
        newHeight = fromDisp(hField.value, origHeight)
        if (constrain) {
            newWidth = Math.max(1, Math.round(newHeight * origWidth / origHeight))
            wField.value = toDisp(newWidth, origWidth)
        }
        syncing = false
    }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }

    contentItem: ColumnLayout {
        id: body
        spacing: 8
        Keys.onEscapePressed: dlg.cancel()

        Text {
            text: qsTr("Image Size")
            color: Theme.textPrimary
            font.pixelSize: Theme.fsBase; font.bold: true
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.windowBg }

        GridLayout {
            columns: 3
            columnSpacing: 8; rowSpacing: 6
            Layout.fillWidth: true

            Text { text: qsTr("Fit To:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                id: fitCombo
                Layout.columnSpan: 2
                Layout.fillWidth: true
                enabled: dlg.resample
                model: dlg.fitPresets.map(f => f.name)
                onActivated: (i) => dlg.applyFit(i)
            }

            Text { text: qsTr("Dimensions:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            Text {
                Layout.columnSpan: 2
                text: dlg.newWidth + " × " + dlg.newHeight + " px" +
                      "   " + qsTr("Image Size:") + " " + dlg.sizeLabel(dlg.newWidth * dlg.newHeight * 4)
                color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
            }

            Text { text: qsTr("Width:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField {
                id: wField
                Layout.preferredWidth: 96
                enabled: dlg.resample
                decimals: dlg.unit === 0 ? 0 : 2
                onEdited: dlg.widthEdited()
                onEnterPressed: dlg.ok()
                KeyNavigation.tab: hField
            }
            DarkCombo {
                id: unitCombo
                Layout.preferredWidth: 108
                enabled: dlg.resample
                model: [qsTr("Pixels"), qsTr("Percent"), qsTr("Inches"), qsTr("Centimeters"), qsTr("Millimeters")]
                currentIndex: dlg.unit
                onActivated: (i) => dlg.unit = i
            }

            Text { text: qsTr("Height:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField {
                id: hField
                Layout.preferredWidth: 96
                enabled: dlg.resample
                decimals: dlg.unit === 0 ? 0 : 2
                onEdited: dlg.heightEdited()
                onEnterPressed: dlg.ok()
                KeyNavigation.tab: rField
            }
            RowLayout {
                spacing: 6
                Rectangle {
                    width: 12; height: 12; radius: 2
                    color: dlg.constrain ? Theme.accent : Theme.controlBg
                    border.color: Theme.border
                    TapHandler { onTapped: dlg.constrain = !dlg.constrain }
                }
                Text { text: qsTr("Constrain Proportions"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            }

            Text { text: qsTr("Resolution:"); color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
            NumField {
                id: rField
                Layout.preferredWidth: 96
                decimals: 1
                minimum: 1; maximum: 10000
                onEdited: {
                    dlg.newRes = value
                    if (dlg.unit >= 2) {   // physical fields follow, the res field keeps its caret
                        dlg.syncing = true
                        wField.value = dlg.toDisp(dlg.newWidth, dlg.origWidth)
                        hField.value = dlg.toDisp(dlg.newHeight, dlg.origHeight)
                        dlg.syncing = false
                    }
                }
                onEnterPressed: dlg.ok()
                KeyNavigation.tab: wField
            }
            Text {
                text: qsTr("pixels/inch") + "   " + qsTr("Print:") + " " +
                      (dlg.newWidth / dlg.newRes).toFixed(2) + " × " +
                      (dlg.newHeight / dlg.newRes).toFixed(2) + " in"
                color: Theme.textMuted; font.pixelSize: Theme.fsLabel
            }

            RowLayout {
                Layout.columnSpan: 3
                spacing: 6
                Rectangle {
                    width: 12; height: 12; radius: 2
                    color: dlg.resample ? Theme.accent : Theme.controlBg
                    border.color: Theme.border
                    TapHandler {
                        onTapped: {
                            dlg.resample = !dlg.resample
                            if (!dlg.resample) { dlg.newWidth = dlg.origWidth; dlg.newHeight = dlg.origHeight }
                        }
                    }
                }
                Text { text: qsTr("Resample:"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
                DarkCombo {
                    Layout.fillWidth: true
                    enabled: dlg.resample
                    model: dlg.interpNames
                    currentIndex: dlg.interpIndex
                    onActivated: (i) => dlg.interpIndex = i
                }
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

    function sizeLabel(bytes) {
        if (bytes >= 1024 * 1024) return (bytes / (1024 * 1024)).toFixed(1) + " MB"
        return Math.max(1, Math.round(bytes / 1024)) + " KB"
    }
}
