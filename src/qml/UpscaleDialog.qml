import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

C.Popup {
    id: dlg
    objectName: "upscaleDialog"
    modal: true
    dim: true
    focus: true
    closePolicy: C.Popup.CloseOnEscape
    width: Math.min(1060, parent ? parent.width - 24 : 1060)
    height: Math.min(648, parent ? parent.height - 24 : 648)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    padding: 18
    readonly property bool available: Engine.hasImage && !Engine.busy && !Engine.quickMask &&
        !Engine.filterActive && !Engine.styleActive && !Engine.textEditing && !Documents.active && !Fill.active
    readonly property bool interactive: Upscale.width > 0 && !Upscale.running
    property int strength: 70
    property real split: 0.5

    function show() {
        if (!available || visible) return
        strength = 70
        split = 0.5
        open()
        Upscale.begin()
        cancelButton.forceActiveFocus()
    }
    function dimensions(factor) {
        return Upscale.width ? qsTr("%1 × %2 px").arg(Upscale.width * factor).arg(Upscale.height * factor) : "—"
    }
    onClosed: {
        adjust.stop()
        Upscale.cancel()
    }
    Connections {
        target: Upscale
        function onApplied() { dlg.close() }
    }
    Timer {
        id: adjust
        interval: 300
        onTriggered: if (dlg.visible && dlg.interactive) Upscale.setStrength(dlg.strength)
    }
    component Caption: Text {
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        color: Theme.textSecondary
        elide: Text.ElideRight
        textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter
    }
    component Choice: DlgButton {
        required property int multiplier
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        label: qsTr("%1×").arg(multiplier)
        primary: Upscale.factor === multiplier
        enabled: dlg.interactive && (multiplier === 2 || Upscale.allowFour)
        Accessible.role: Accessible.RadioButton
        Accessible.checked: primary
        Accessible.name: qsTr("Enlarge %1 times").arg(multiplier)
        tooltip: qsTr("Enlarge both dimensions by %1.").arg(label)
        onClicked: Upscale.setFactor(multiplier)
    }
    component Tag: Rectangle {
        required property string title
        implicitWidth: caption.implicitWidth + 18
        implicitHeight: caption.implicitHeight + 10
        color: "#dc101722"
        radius: Theme.rControl
        Caption {
            id: caption
            anchors.centerIn: parent
            text: parent.title
            color: Theme.textPrimary
            font.pixelSize: Theme.fsLabel
            font.bold: true
        }
    }

    background: Rectangle {
        color: Theme.panelBg
        radius: Theme.rPanel
        border.color: Theme.borderStrong
    }
    contentItem: ColumnLayout {
        spacing: 14
        Component.onCompleted: parent.Accessible.name = qsTr("AI Upscale")
        RowLayout {
            Layout.fillWidth: true
            Caption {
                Layout.fillWidth: true
                text: qsTr("AI Upscale")
                font.pixelSize: Theme.fsTitle
                font.bold: true
                color: Theme.textPrimary
            }
            Caption {
                text: qsTr("On this computer  ·  Nomos8k") + (Upscale.backend ? "  ·  " + Upscale.backend : "")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 18
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 9
                Rectangle {
                    id: viewport
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: 160
                    Layout.minimumHeight: 100
                    color: "#090d14"
                    radius: Theme.rControl
                    clip: true
                    Item {
                        id: picture
                        anchors.centerIn: parent
                        readonly property real ratio: Math.min(viewport.width / Math.max(1, original.implicitWidth),
                                                               viewport.height / Math.max(1, original.implicitHeight))
                        width: Math.round(original.implicitWidth * ratio)
                        height: Math.round(original.implicitHeight * ratio)
                        readonly property int divider: Upscale.after ? Math.round(width * dlg.split) : width
                        Image { anchors.fill: parent; source: "ui/checkerboard.svg"; fillMode: Image.Tile; smooth: false }
                        Item {
                            width: picture.divider
                            height: parent.height
                            clip: true
                            Image {
                                id: original
                                width: picture.width
                                height: picture.height
                                source: Upscale.before
                                cache: false
                            }
                        }
                        Item {
                            x: picture.divider
                            width: parent.width - x
                            height: parent.height
                            clip: true
                            Image {
                                id: result
                                objectName: "upscalePreview"
                                x: -parent.x
                                width: picture.width
                                height: picture.height
                                source: Upscale.after
                                cache: false
                            }
                        }
                        Rectangle {
                            visible: Upscale.after !== ""
                            color: "white"
                            width: 2
                            height: parent.height
                            x: picture.divider - 1
                            Rectangle {
                                width: 32
                                height: 32
                                radius: 16
                                anchors.centerIn: parent
                                color: compare.activeFocus ? Theme.accent : "#e81b2431"
                                border.color: "white"
                                Caption {
                                    anchors.centerIn: parent
                                    text: "‹  ›"
                                    color: compare.activeFocus ? Theme.accentText : "white"
                                    font.pixelSize: 16
                                    font.bold: true
                                }
                            }
                        }
                    }
                    Tag {
                        anchors { left: parent.left; top: parent.top; margins: 10 }
                        title: qsTr("Original")
                        visible: Upscale.before !== ""
                    }
                    Tag {
                        anchors { right: parent.right; top: parent.top; margins: 10 }
                        title: qsTr("AI Upscale")
                        visible: Upscale.after !== ""
                    }
                    MouseArea {
                        id: compare
                        objectName: "upscaleCompare"
                        anchors.fill: parent
                        enabled: Upscale.after !== ""
                        cursorShape: Qt.SizeHorCursor
                        activeFocusOnTab: enabled
                        Accessible.role: Accessible.Slider
                        Accessible.name: qsTr("Compare original and enlarged detail")
                        Accessible.description: qsTr("Use the left and right arrows to move the divider.")
                        function moveTo(pos) { dlg.split = Math.max(0, Math.min(1, pos)) }
                        function dragTo(px) { moveTo((px - picture.x) / Math.max(1, picture.width)) }
                        onPressed: mouse => { forceActiveFocus(); dragTo(mouse.x) }
                        onPositionChanged: mouse => { if (pressed) dragTo(mouse.x) }
                        onDoubleClicked: dlg.split = 0.5
                        Keys.onLeftPressed: moveTo(dlg.split - 0.05)
                        Keys.onRightPressed: moveTo(dlg.split + 0.05)
                        Keys.onPressed: event => {
                            if (event.key !== Qt.Key_Home && event.key !== Qt.Key_End) return
                            moveTo(event.key === Qt.Key_Home ? 0 : 1)
                            event.accepted = true
                        }
                    }
                }
                Caption {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("Drag the divider to compare. Double-click to center it.")
                }
            }
            ColumnLayout {
                Layout.preferredWidth: 232
                Layout.maximumWidth: 232
                Layout.fillHeight: true
                spacing: 11
                Caption { text: qsTr("Enlarge by"); color: Theme.textPrimary; font.bold: true }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Choice { objectName: "upscale2"; multiplier: 2 }
                    Choice { objectName: "upscale4"; multiplier: 4 }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    rowSpacing: 6
                    Caption { text: qsTr("Original") }
                    Caption { Layout.fillWidth: true; horizontalAlignment: Text.AlignRight; text: dlg.dimensions(1) }
                    Caption { text: qsTr("Result"); color: Theme.textPrimary }
                    Caption {
                        objectName: "upscaleResultSize"
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight
                        text: dlg.dimensions(Upscale.factor)
                        color: Theme.accent
                        font.bold: true
                    }
                }
                Caption {
                    Layout.fillWidth: true
                    visible: Upscale.width > 0 && !Upscale.allowFour
                    text: qsTr("4× needs an original up to 8 MP and 16,384 px per side.")
                    wrapMode: Text.Wrap
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border }
                SliderField {
                    objectName: "upscaleStrength"
                    Layout.fillWidth: true
                    enabled: dlg.interactive
                    label: qsTr("Strength")
                    labelWidth: 56
                    readoutWidth: 55
                    suffix: "%"
                    from: 0
                    to: 100
                    stepSize: 1
                    decimals: 0
                    value: dlg.strength
                    tooltip: qsTr("Lower the strength for a softer result. Higher values add more AI detail.")
                    onPressedChanged: if (pressed) adjust.stop()
                    onEdited: value => {
                        dlg.strength = Math.round(value)
                        if (!pressed) adjust.restart()
                    }
                    onEditingFinished: value => { adjust.stop(); Upscale.setStrength(Math.round(value)) }
                }
                Caption { text: qsTr("Preview area"); color: Theme.textPrimary; font.bold: true }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.maximumHeight: 166
                    Layout.minimumHeight: 50
                    color: "#090d14"
                    radius: Theme.rControl
                    Image {
                        id: overview
                        anchors.fill: parent
                        source: Upscale.overview
                        fillMode: Image.PreserveAspectFit
                        cache: false
                    }
                    MouseArea {
                        id: position
                        objectName: "upscalePosition"
                        anchors.centerIn: overview
                        width: overview.paintedWidth
                        height: overview.paintedHeight
                        enabled: dlg.interactive && (Upscale.region.width < 1 || Upscale.region.height < 1)
                        activeFocusOnTab: enabled
                        cursorShape: Qt.CrossCursor
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Move preview area with the arrow keys")
                        function moveBy(dx,dy) {
                            const r = Upscale.region
                            Upscale.focusAt(r.x + r.width * (0.5 + dx), r.y + r.height * (0.5 + dy))
                        }
                        Keys.onLeftPressed: moveBy(-0.5, 0)
                        Keys.onRightPressed: moveBy(0.5, 0)
                        Keys.onUpPressed: moveBy(0, -0.5)
                        Keys.onDownPressed: moveBy(0, 0.5)
                        onReleased: mouse => Upscale.focusAt(mouse.x / width, mouse.y / height)
                        Rectangle {
                            x: position.width * Upscale.region.x
                            y: position.height * Upscale.region.y
                            width: position.width * Upscale.region.width
                            height: position.height * Upscale.region.height
                            color: "transparent"
                            border.color: position.activeFocus ? "white" : Theme.accent
                            border.width: 2
                        }
                    }
                }
                Caption {
                    Layout.fillWidth: true
                    text: position.enabled ? qsTr("Click the thumbnail to inspect a detail.") :
                          Upscale.region.width === 1 && Upscale.region.height === 1 ? qsTr("Showing the full image.") : ""
                    wrapMode: Text.Wrap
                    font.pixelSize: Theme.fsLabel
                }
                Item { Layout.fillHeight: true; Layout.minimumHeight: 1; Layout.maximumHeight: 24 }
                Caption {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    elide: Text.ElideNone
                    text: Upscale.effect
                }
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: 34
            spacing: 8
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 5
                Caption {
                    Layout.fillWidth: true
                    objectName: "upscaleStatus"
                    Accessible.role: Accessible.StaticText
                    wrapMode: Text.Wrap
                    maximumLineCount: 3
                    color: Upscale.error ? Theme.warning : Theme.textSecondary
                    text: Upscale.error || (Upscale.running
                        ? (Upscale.enlarging ? qsTr("Enlarging image… %1%") : qsTr("Preparing preview… %1%")).arg(Math.floor(100*Upscale.progress))
                        : qsTr("Review fine details before applying. AI can change text and faces."))
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.rightMargin: 14
                    visible: Upscale.running
                    implicitHeight: 3
                    color: Theme.controlBg
                    Rectangle { width: parent.width * Upscale.progress; height: parent.height; color: Theme.accent }
                }
            }
            DlgButton {
                objectName: "upscaleRetry"
                tooltip: qsTr("Recalculate the detail preview with the current settings.")
                label: qsTr("Retry")
                visible: !!Upscale.error && !Upscale.running && !Upscale.ready && Upscale.width > 0
                onClicked: Upscale.preview()
            }
            DlgButton {
                objectName: "upscaleStop"
                tooltip: qsTr("Stop processing and keep the document at its original size.")
                label: qsTr("Stop")
                visible: Upscale.running
                onClicked: Upscale.stop()
            }
            DlgButton {
                id: cancelButton
                objectName: "upscaleCancel"
                label: qsTr("Cancel")
                onClicked: dlg.close()
            }
            DlgButton {
                objectName: "upscaleApply"
                label: qsTr("Apply")
                primary: true
                enabled: Upscale.ready && dlg.available && dlg.strength === Upscale.strength
                tooltip: qsTr("Enlarge the entire document in one undo step.")
                onClicked: Upscale.apply()
            }
        }
    }
}
