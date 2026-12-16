import QtQuick
import QtQuick.Layouts
import "ui"

// Bottom strip: zoom control, document facts, the latest engine message,
// engine version. Nothing here guesses — a fact the engine cannot give
// (autosave, memory) is shown as absent rather than invented.
Rectangle {
    id: bar
    implicitHeight: Theme.hStatusBar
    height: implicitHeight
    color: Theme.panelBg
    property Item canvas: null
    property string message: ""
    property int messageSeverity: 0

    Rectangle {
        anchors.top: parent.top
        width: parent.width; height: Theme.hairline
        color: Theme.border
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s3
        anchors.rightMargin: Theme.s3
        spacing: Theme.s3

        ValueField {
            Layout.preferredWidth: 76
            label: qsTr("Zoom")
            enabled: bar.canvas && bar.canvas.hasImage
            from: 1.5625; to: 6400; decimals: 0; suffix: "%"; step: 1
            value: bar.canvas ? bar.canvas.zoom * 100 : 100
            onEdited: (v) => bar.canvas.zoom = v / 100
        }
        ToolButton {
            text: qsTr("Fit"); shortcut: "Ctrl+0"
            enabled: bar.canvas && bar.canvas.hasImage
            onClicked: bar.canvas.zoomFit()
        }
        ToolButton {
            text: "100%"; shortcut: "Ctrl+1"
            enabled: bar.canvas && bar.canvas.hasImage
            onClicked: bar.canvas.zoomActual()
        }
        // view rotation / mirror readout; click puts the view straight
        Text {
            id: viewReadout
            readonly property bool turned: bar.canvas && bar.canvas.hasImage
                                           && (bar.canvas.viewRotation !== 0 || bar.canvas.viewMirror)
            visible: turned
            text: (bar.canvas && bar.canvas.viewMirror ? "⇋ " : "↻ ")
                  + (bar.canvas ? (Math.round(bar.canvas.viewRotation * 10) / 10) : 0) + "°"
            font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
            color: readoutHover.hovered ? Theme.textPrimary : Theme.accent
            HoverHandler { id: readoutHover }
            TapHandler { onTapped: bar.canvas.resetView() }
            Tip { visible: readoutHover.hovered; text: qsTr("View rotated — click to reset"); shortcut: "Ctrl+Alt+0" }
        }
        Rectangle { Layout.preferredWidth: Theme.hairline; Layout.preferredHeight: 14; color: Theme.border }
        Text {
            visible: Engine.hasImage
            text: Engine.docWidth + " × " + Engine.docHeight
                  + (Engine.docResolution > 0 ? "  (" + Math.round(Engine.docResolution) + " ppi)" : "")
            font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
            color: Theme.textSecondary
        }
        Rectangle { // Quick Mask pill: the selection is a red channel right now
            objectName: "quickMaskPill"
            visible: Engine.hasImage && Engine.quickMask
            implicitWidth: quickMaskLabel.implicitWidth + Theme.s3
            implicitHeight: 18; radius: 9
            color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.18)
            border.width: Theme.hairline; border.color: Theme.danger
            Text {
                id: quickMaskLabel
                anchors.centerIn: parent
                text: qsTr("Quick Mask")
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                color: Theme.danger
            }
        }
        Text {
            id: messageText
            Layout.fillWidth: true
            text: bar.message
            textFormat: Text.PlainText
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            color: bar.messageSeverity === 2 ? Theme.danger
                 : bar.messageSeverity === 1 ? Theme.warning : Theme.textMuted
            elide: Text.ElideMiddle
            HoverHandler { id: messageHover }
            Tip { visible: messageHover.hovered && messageText.truncated; text: messageText.text }
        }
        Text {
            Layout.maximumWidth: 220
            elide: Text.ElideRight
            text: Colour.error.length ? qsTr("Colour configuration needs attention")
                  : Colour.view + (Colour.exposure !== 0 ? " · " + Colour.exposure.toFixed(2) + " EV" : "")
            color: Colour.error.length ? Theme.warning : Theme.textSecondary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            HoverHandler { id: colourHover }
            Tip { visible: colourHover.hovered; text: Colour.error.length ? Colour.error : Colour.configName + " · " + Colour.display + " · " + qsTr("View ▸ Colour Management") }
        }
        Row {
            spacing: Theme.s2
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 8; height: 8; radius: 4
                color: Engine.busy ? Theme.warning : Theme.success
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: Engine.busy ? qsTr("Working") : qsTr("Ready")
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                color: Theme.textSecondary
            }
        }
    }
}
