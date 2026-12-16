import QtQuick
import QtQuick.Layouts
import "ui"

// The running operation: text, bar and Cancel. Appears after a short delay
// so quick operations never flash it. The engine only lets pointer events
// through inside the Cancel button while an operation runs, so the button
// publishes where it is.
Rectangle {
    id: card
    objectName: "progressCard"
    readonly property bool wanted: Engine.progressActive && !(opening && Raw.busy)
    readonly property bool opening: Documents.loadingStage.length > 0
    readonly property int seconds: Documents.loadingSeconds
    property bool shown: false
    visible: wanted && shown
    width: Math.max(0, Math.min(opening ? 420 : 340, parent ? parent.width - 32 : 420))
    height: column.implicitHeight + 2 * column.anchors.margins
    radius: Theme.rPanel
    color: Theme.panelBg
    border.color: Theme.borderStrong

    Timer { id: delay; interval: card.opening ? 150 : 250; repeat: false; onTriggered: card.shown = true }
    onWantedChanged: { if (wanted) delay.restart(); else { delay.stop(); shown = false } }

    function publishRect() {
        if (!visible || !cancelButton.visible) { Engine.setProgressCancelRect(0, 0, 0, 0); return }
        const p = cancelButton.mapToItem(null, 0, 0)
        Engine.setProgressCancelRect(p.x, p.y, cancelButton.width, cancelButton.height)
    }
    onVisibleChanged: publishRect()
    onXChanged: publishRect()
    onYChanged: publishRect()
    onWidthChanged: publishRect()
    onHeightChanged: publishRect()

    ColumnLayout {
        id: column
        anchors.fill: parent
        anchors.margins: card.opening ? 16 : 12
        spacing: card.opening ? 12 : 8
        RowLayout {
            Layout.fillWidth: true
            Text {
                id: title
                objectName: "progressTitle"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: Engine.progressStopping && !card.opening ? qsTr("Stopping…")
                    : Engine.progressText !== "" ? Engine.progressText : qsTr("Working…")
                textFormat: Text.PlainText; elide: Text.ElideMiddle
                color: Theme.textPrimary; font.family: Theme.fontFamily
                font.pixelSize: card.opening ? Theme.fsHeading : Theme.fsLabel
                font.weight: card.opening ? Font.DemiBold : Font.Normal
            }
            Text {
                objectName: "progressAmount"
                text: card.opening
                    ? Math.floor(card.seconds / 60) + ":" + (card.seconds % 60).toString().padStart(2, "0")
                    : Math.round(Math.max(0, Math.min(1, Engine.progressValue)) * 100) + "%"
                color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
            }
        }
        Rectangle {
            id: track
            Layout.fillWidth: true; height: 4; radius: 2; color: Theme.controlBg
            Accessible.role: Accessible.ProgressBar
            Accessible.name: title.text
            Accessible.description: detail.text
            Rectangle {
                visible: !card.opening
                width: parent.width * Math.max(0, Math.min(1, Engine.progressValue))
                height: parent.height; radius: 2; color: Theme.accent
            }
            Rectangle {
                id: pulse
                objectName: "openProgressPulse"
                visible: card.opening
                width: track.width * 0.3; height: track.height
                radius: 2; color: Theme.accent
                SequentialAnimation on x {
                    running: card.visible && card.opening
                    loops: Animation.Infinite
                    NumberAnimation { from: 0; to: track.width - pulse.width; duration: 800; easing.type: Easing.InOutSine }
                    NumberAnimation { from: track.width - pulse.width; to: 0; duration: 800; easing.type: Easing.InOutSine }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text {
                id: detail
                objectName: "progressDetail"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                text: card.opening ? (Engine.progressStopping ? qsTr("Finishing the current step…") : Documents.loadingStage)
                    : Engine.progressCancellable ? qsTr("Escape also cancels") : qsTr("This step cannot be stopped")
                color: card.opening ? Theme.textSecondary : Theme.textMuted
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            }
            DlgButton {
                id: cancelButton
                objectName: "progressCancelButton"
                visible: Engine.progressCancellable
                enabled: !Engine.progressStopping
                label: Engine.progressStopping ? qsTr("Stopping…") : qsTr("Cancel")
                onClicked: Engine.progressCancel()
                onVisibleChanged: card.publishRect()
                onXChanged: card.publishRect()
                onYChanged: card.publishRect()
                onWidthChanged: card.publishRect()
                onHeightChanged: card.publishRect()
            }
        }
    }
}
