import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import "ui"

Popup {
    id: dlg
    objectName: "colourDialog"
    modal: true
    dim: false
    closePolicy: Popup.NoAutoClose
    padding: 16
    width: 600
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    property var configInfo: ({})
    property string selectedDisplay: ""
    property string selectedView: ""
    property double exposure: 0
    property string problem: ""
    property string profileName: ""
    property string inputSpace: "Automatic (ICC)"
    property string outputSpace: "Source profile"
    function inspect(keep) {
        configInfo = Colour.inspect(configPath.text, keep ? selectedDisplay : "")
        problem = configInfo.error || ""
        if (problem) return
        selectedDisplay = configInfo.display
        if (!keep || (configInfo.views || []).indexOf(selectedView) < 0)
            selectedView = configInfo.view
        if (inputSpace !== "Automatic (ICC)" && (configInfo.fileSpaces || []).indexOf(inputSpace) < 0) inputSpace = "Automatic (ICC)"
        if (outputSpace !== "Source profile" && (configInfo.fileSpaces || []).indexOf(outputSpace) < 0) outputSpace = "Source profile"
    }
    function show() {
        profileName = Colour.documentProfile()
        configPath.text = Colour.configPath
        selectedDisplay = Colour.display
        selectedView = Colour.view
        exposure = Colour.exposure
        inputSpace = Colour.inputSpace
        outputSpace = Colour.outputSpace
        cmykProfile.text = Colour.assumedCmykProfile
        inspect(true)
        if (!problem) problem = Colour.error
        open()
        body.forceActiveFocus()
    }
    function accept() {
        if (Colour.configureWithCmyk(configPath.text, selectedDisplay, selectedView, exposure, true, inputSpace, outputSpace, cmykProfile.text)) close()
        else problem = Colour.error
    }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    FileDialog {
        id: filePicker
        title: qsTr("Open Colour Configuration")
        nameFilters: [qsTr("OCIO configuration (*.ocio *.ocioz)"), qsTr("All files (*)")]
        onAccepted: { configPath.text = decodeURIComponent(selectedFile.toString().replace(/^file:\/\//, "")); dlg.inspect(false) }
    }
    FileDialog {
        id: cmykPicker
        title: qsTr("Assumed CMYK Input Profile")
        nameFilters: [qsTr("ICC profiles (*.icc *.icm)"), qsTr("All files (*)")]
        onAccepted: cmykProfile.text = decodeURIComponent(selectedFile.toString().replace(/^file:\/\//, ""))
    }
    contentItem: ColumnLayout {
        id: body
        spacing: 12
        focus: true
        Keys.onEscapePressed: dlg.close()
        Text { text: qsTr("Colour Management"); color: Theme.textPrimary; font.pixelSize: Theme.fsBase; font.bold: true }
        Text {
            text: qsTr("OpenColorIO · %1").arg(dlg.configInfo.name || "")
            color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
        }
        Text { text: qsTr("Suite configuration"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
        RowLayout {
            Layout.fillWidth: true
            EntryField {
                id: configPath
                objectName: "colourConfigPath"
                Layout.fillWidth: true
                placeholderText: qsTr("Oma Colour 1 (default)")
                color: Theme.textPrimary; font.pixelSize: Theme.fsLabel
                selectByMouse: true
                onEditingFinished: dlg.inspect(false)
                background: Rectangle { color: Theme.controlBg; radius: Theme.rControl; border.color: configPath.activeFocus ? Theme.accent : Theme.border }
            }
            DlgButton { label: qsTr("Browse…"); onClicked: filePicker.open() }
        }
        DlgButton {
            objectName: "colourDefault"
            label: qsTr("Use suite default")
            onClicked: { configPath.text = ""; dlg.exposure = 0; dlg.inputSpace = "Automatic (ICC)"; dlg.outputSpace = "Source profile"; dlg.inspect(false) }
        }
        Text {
            text: qsTr("Working space: Linear Rec.709 · 32-bit float")
            color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("New imports"); Layout.preferredWidth: 90; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "colourInputSpace"; Layout.fillWidth: true
                model: ["Automatic (ICC)"].concat(dlg.configInfo.fileSpaces || [])
                currentIndex: model.indexOf(dlg.inputSpace)
                onActivated: i => dlg.inputSpace = model[i]
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Untagged CMYK"); Layout.preferredWidth: 90; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            EntryField {
                id: cmykProfile; objectName: "colourAssumedCmykProfile"
                Layout.fillWidth: true
                placeholderText: qsTr("No assumed profile")
                color: Theme.textPrimary; font.pixelSize: Theme.fsLabel; selectByMouse: true
                background: Rectangle { color: Theme.controlBg; radius: Theme.rControl; border.color: cmykProfile.activeFocus ? Theme.accent : Theme.border }
            }
            DlgButton { label: qsTr("Browse…"); onClicked: cmykPicker.open() }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("For new CMYK imports without an ICC profile, choose the working CMYK profile used by the source application. Native files retain this assumption; PSD exports remain untagged. Leave blank for the default conversion.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Export space"); Layout.preferredWidth: 90; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "colourOutputSpace"; Layout.fillWidth: true
                model: ["Source profile"].concat(dlg.configInfo.fileSpaces || [])
                currentIndex: model.indexOf(dlg.outputSpace)
                onActivated: i => dlg.outputSpace = model[i]
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Display"); Layout.preferredWidth: 90; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "colourDisplay"
                Layout.fillWidth: true
                model: dlg.configInfo.displays || []
                currentIndex: model.indexOf(dlg.selectedDisplay)
                onActivated: i => { dlg.selectedDisplay = model[i]; dlg.inspect(true) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("View"); Layout.preferredWidth: 90; color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            DarkCombo {
                objectName: "colourView"
                Layout.fillWidth: true
                model: dlg.configInfo.views || []
                currentIndex: model.indexOf(dlg.selectedView)
                onActivated: i => dlg.selectedView = model[i]
            }
        }
        SliderField {
            objectName: "colourExposure"
            Layout.fillWidth: true
            label: qsTr("Exposure"); labelWidth: 90
            from: -10; to: 10; decimals: 2; suffix: qsTr(" EV"); readoutWidth: 96
            value: dlg.exposure
            onEdited: v => dlg.exposure = v
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Input colour is converted into the linear working space. Save writes PSD or PSB; exports use the chosen output space and precision. Display and exposure affect previews only. Configuration output spaces require OpenEXR. This window uses SDR presentation.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Document profile: %1").arg(dlg.profileName)
            color: Theme.textSecondary; font.pixelSize: Theme.fsLabel
        }
        // What the display actually is, and what the window surface actually
        // got. Both are read from the running system, not assumed.
        Text {
            objectName: "colourDisplays"
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: {
                const list = Graphics.displays()
                const names = list.map(function(d) {
                    const label = (d.model || d.name || qsTr("Display"))
                    return label + " " + d.width + "×" + d.height +
                           " @ " + Math.round(d.refreshHz) + " Hz" +
                           (d.deepColour ? qsTr(" · deep colour") : "")
                })
                const s = Graphics.surface()
                return qsTr("Displays: %1 · Surface: %2").arg(names.join("; ")).arg(s.obtained)
            }
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        Text {
            objectName: "colourError"
            visible: text.length > 0
            text: dlg.problem
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            color: Theme.danger; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "colourCancel"; label: qsTr("Cancel"); onClicked: dlg.close() }
            DlgButton { objectName: "colourApply"; label: qsTr("OK"); primary: true; onClicked: dlg.accept() }
        }
    }
}
