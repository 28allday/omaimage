import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "brushEditorDialog"
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: Theme.s4
    width: 590
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    readonly property var draft: BrushLib.brushDraft

    function recoveryState() { return DraftState.capture(dlg, brushName) }
    function validRecoveryState(state) { return DraftState.valid(state) }
    function restoreRecoveryState(state) { brushName.text = state.name }

    function save() {
        DraftState.finishInput(dlg.contentItem)
        dlg.forceActiveFocus()
        if (BrushLib.saveBrush(brushName.text)) {
            Engine.notify(0, qsTr("Brush saved: %1"), BrushLib.currentName)
            close()
        }
    }
    function cancel() { close() }
    onClosed: BrushLib.cancelBrush()
    Connections {
        target: BrushLib
        function onBrushEditorOpened(name) {
            brushName.text = name
            dlg.open()
            brushName.forceActiveFocus()
            brushName.selectAll()
        }
    }
    background: Rectangle { color: Theme.panelBg; radius: Theme.rPanel; border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: Theme.s3
        Keys.onEscapePressed: dlg.cancel()
        Text {
            text: BrushLib.draftUpdatesCurrent ? qsTr("Edit Brush") : qsTr("New Brush")
            color: Theme.textPrimary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase; font.bold: true
        }
        Text {
            Layout.fillWidth: true
            text: BrushLib.draftUpdatesCurrent ? qsTr("Save updates this custom brush in your library.")
                                              : qsTr("Save adds a custom brush to your library.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Text { text: qsTr("Name"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            EntryField {
                id: brushName
                objectName: "brushEditorName"
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.hControl + 4
                selectByMouse: true
                color: Theme.textPrimary
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                Accessible.name: qsTr("Brush name")
                background: Rectangle {
                    color: Theme.controlBg; radius: Theme.rControl
                    border.color: brushName.activeFocus ? Theme.accent : Theme.border
                }
                Keys.onReturnPressed: dlg.save()
                Keys.onEnterPressed: dlg.save()
                Keys.onEscapePressed: dlg.cancel()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s4
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                spacing: Theme.s2
                Rectangle {
                    Layout.preferredWidth: 200; Layout.preferredHeight: 200
                    color: "#E6E9EF"; radius: Theme.rControl
                    Image {
                        id: preview
                        objectName: "brushEditorPreview"
                        anchors.centerIn: parent
                        width: sourceSize.width; height: sourceSize.height
                        source: dlg.visible ? "image://reslib/editor?" + BrushLib.draftRevision : ""
                        cache: false
                        smooth: true
                    }
                }
                Text {
                    Layout.preferredWidth: 200
                    text: qsTr("Live tip preview\nLarge tips scale to fit.")
                    horizontalAlignment: Text.AlignHCenter
                    color: Theme.textMuted; font.pixelSize: Theme.fsLabel
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.s2
                RowLayout {
                    Layout.fillWidth: true
                    Text { Layout.preferredWidth: 68; text: qsTr("Shape"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
                    DarkCombo {
                        objectName: "brushEditorShape"
                        Layout.fillWidth: true
                        implicitHeight: Theme.hControl
                        model: [qsTr("Round"), qsTr("Square"), qsTr("Diamond")]
                        currentIndex: dlg.draft.shape
                        onActivated: BrushLib.setBrushDraft("shape", currentIndex)
                    }
                }
                SliderField {
                    objectName: "brushEditorDiameter"
                    Layout.fillWidth: true; labelWidth: 68
                    label: qsTr("Diameter"); from: 0.2; to: Math.max(1000, dlg.draft.diameter)
                    value: dlg.draft.diameter; decimals: 1; suffix: "px"; readoutWidth: 88
                    onEdited: (v) => BrushLib.setBrushDraft("diameter", v)
                }
                SliderField {
                    objectName: "brushEditorHardness"
                    Layout.fillWidth: true; labelWidth: 68
                    label: qsTr("Hardness"); from: 0; to: 100; stepSize: 1; decimals: 0; suffix: "%"
                    value: dlg.draft.hardness
                    onEdited: (v) => BrushLib.setBrushDraft("hardness", v)
                }
                SliderField {
                    objectName: "brushEditorAspect"
                    Layout.fillWidth: true; labelWidth: 68
                    label: qsTr("Aspect"); from: 1; to: 20; stepSize: 0.1; decimals: 1
                    value: dlg.draft.aspect
                    onEdited: (v) => BrushLib.setBrushDraft("aspect", v)
                }
                SliderField {
                    objectName: "brushEditorAngle"
                    Layout.fillWidth: true; labelWidth: 68
                    label: qsTr("Angle"); from: 0; to: 180; stepSize: 1; decimals: 0; suffix: "°"
                    value: dlg.draft.angle
                    onEdited: (v) => BrushLib.setBrushDraft("angle", v)
                }
                SliderField {
                    objectName: "brushEditorSpikes"
                    Layout.fillWidth: true; labelWidth: 68
                    label: qsTr("Spikes"); from: 2; to: 20; stepSize: 1; decimals: 0
                    value: dlg.draft.spikes
                    onEdited: (v) => BrushLib.setBrushDraft("spikes", v)
                }
                SliderField {
                    objectName: "brushEditorSpacing"
                    Layout.fillWidth: true; labelWidth: 68
                    label: qsTr("Spacing"); from: 1; to: 500; stepSize: 1; decimals: 0; suffix: "%"
                    value: dlg.draft.spacing
                    onEdited: (v) => BrushLib.setBrushDraft("spacing", v)
                }
            }
        }
        Text {
            Layout.fillWidth: true
            visible: BrushLib.draftError !== ""
            text: BrushLib.draftError
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            color: Theme.textPrimary; font.pixelSize: Theme.fsLabel
        }
        Rectangle { Layout.fillWidth: true; height: Theme.hairline; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "brushEditorCancel"; label: qsTr("Cancel"); onClicked: dlg.cancel() }
            DlgButton {
                objectName: "brushEditorSave"
                label: qsTr("Save Brush"); primary: true
                enabled: brushName.text.trim().length > 0
                onClicked: dlg.save()
            }
        }
    }
}
