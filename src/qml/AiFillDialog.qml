import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

C.Popup {
    id: dlg
    objectName: "aiFillDialog"
    modal: true
    focus: true
    dim: true
    closePolicy: C.Popup.CloseOnEscape
    padding: 16
    width: Math.min(960, parent ? parent.width - 24 : 960)
    height: Math.min(650, parent ? parent.height - 24 : 650)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0

    property bool useAi: true
    property bool automatic: true
    property int contextRadius: 64
    property int submittedRadius: -1
    readonly property int radius: useAi && automatic ? 0 : contextRadius
    readonly property bool pending: radius !== submittedRadius
    readonly property bool available: Engine.hasImage && Engine.selectionPresent && !Engine.busy
                                      && !Engine.quickMask && !Engine.filterActive && !Engine.styleActive
                                      && !Engine.textEditing && !Documents.active && !Fill.active

    function show() {
        if (!available || visible) return
        useAi = true
        automatic = true
        open()
        calculate()
        cancelButton.forceActiveFocus()
    }
    function calculate() {
        submittedRadius = radius
        Fill.start(submittedRadius, useAi)
    }
    function choose(ai) {
        if (useAi === ai) return
        useAi = ai
        calculate()
    }
    function apply() {
        if (!pending && Fill.ready && Fill.apply()) close()
    }
    function cancel() {
        Fill.cancel()
        close()
    }
    onClosed: Fill.cancel()
    Connections {
        target: Fill
        function onChanged() {
            if (!dlg.visible || Fill.busy) return
            if (Fill.error) status.Accessible.announce(Fill.error)
            else if (Fill.ready) status.Accessible.announce(qsTr("Preview ready. Apply creates a new layer."))
        }
    }

    component Caption: Text {
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        textFormat: Text.PlainText
        color: Theme.textSecondary
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    component Method: DlgButton {
        required property bool ai
        primary: dlg.useAi === ai
        Accessible.role: Accessible.RadioButton
        Accessible.checked: primary
        onClicked: dlg.choose(ai)
    }
    component Panel: ColumnLayout {
        required property bool result
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredWidth: 440
        Layout.minimumWidth: 0
        spacing: 6
        Caption {
            text: result ? qsTr("After") : qsTr("Before")
            color: Theme.textPrimary
            font.bold: true
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            color: Theme.controlBg
            border.color: Theme.border
            radius: Theme.rControl
            Image {
                objectName: result ? "fillAfterImage" : "fillBeforeImage"
                anchors.fill: parent
                anchors.margins: 6
                source: result ? Fill.after : Fill.before
                fillMode: Image.PreserveAspectFit
                smooth: true
                cache: false
                Accessible.role: Accessible.Graphic
                Accessible.name: result ? qsTr("Fill preview") : qsTr("Original image")
            }
            ColumnLayout {
                anchors.centerIn: parent
                width: Math.max(0, parent.width - 32)
                visible: result && Fill.busy
                spacing: 12
                C.BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: visible && Fill.busy
                    implicitWidth: 36
                    implicitHeight: 36
                }
                Caption {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: dlg.useAi ? qsTr("Rebuilding the background…") : qsTr("Matching nearby texture…")
                }
            }
        }
    }

    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 12
        Keys.onEscapePressed: dlg.cancel()
        RowLayout {
            Layout.fillWidth: true
            Caption {
                Layout.fillWidth: true
                text: qsTr("AI Fill")
                color: Theme.textPrimary
                font.bold: true
                font.pixelSize: Theme.fsTitle
            }
            Caption {
                text: (dlg.useAi ? qsTr("On this computer  ·  LaMa") : qsTr("On this computer  ·  Texture"))
                      + (Fill.backend ? "  ·  " + Fill.backend : "")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Method {
                objectName: "fillLama"
                label: qsTr("LaMa")
                ai: true
                tooltip: qsTr("Remove an object and rebuild the background with local AI.")
            }
            Method {
                objectName: "fillTexture"
                label: qsTr("Texture")
                ai: false
                tooltip: qsTr("Copy matching patches of texture from the surrounding image.")
            }
            Item { Layout.fillWidth: true }
            Caption { text: qsTr("Context") }
            ValueField {
                objectName: "fillContext"
                tooltip: qsTr("Set how far to look outside the repair in pixels. To cover a larger area, adjust the selection.")
                Layout.preferredWidth: 88
                visible: !dlg.useAi || !dlg.automatic
                enabled: !Fill.busy
                label: qsTr("Surrounding context in pixels")
                from: 8
                to: 512
                decimals: 0
                suffix: "px"
                value: dlg.contextRadius
                onEdited: v => dlg.contextRadius = Math.round(v)
            }
            Toggle {
                objectName: "fillAuto"
                tooltip: qsTr("Let LaMa choose how much of the surrounding picture to use. Turn off to set the distance yourself.")
                visible: dlg.useAi
                enabled: !Fill.busy
                label: qsTr("Auto")
                checked: dlg.automatic
                onToggled: dlg.automatic = checked
            }
            DlgButton {
                objectName: "fillRecalculate"
                tooltip: qsTr("Build a fresh preview with the current method and context.")
                label: qsTr("Recalculate")
                enabled: !Fill.busy
                onClicked: dlg.calculate()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12
            Panel { result: false }
            Panel { result: true }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Caption {
                id: status
                objectName: "fillStatus"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                color: Fill.error || dlg.pending ? Theme.textPrimary : Theme.textSecondary
                text: dlg.pending ? qsTr("Recalculate to preview the new context.")
                      : Fill.error ? Fill.error
                      : qsTr("Apply creates a separate layer and keeps your selection.")
                wrapMode: Text.WordWrap
                elide: Text.ElideNone
            }
            DlgButton {
                id: cancelButton
                objectName: "fillCancel"
                label: qsTr("Cancel")
                onClicked: dlg.cancel()
            }
            DlgButton {
                objectName: "fillApply"
                tooltip: qsTr("Add the repair as a separate layer and keep the selection. Ctrl+Z undoes the repair.")
                label: qsTr("Apply")
                primary: true
                enabled: Fill.ready && !dlg.pending
                onClicked: dlg.apply()
            }
        }
    }
}
