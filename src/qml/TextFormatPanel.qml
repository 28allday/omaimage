import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// Shared scrolling and recovery for the two text-format panels. Fields keep
// their original textPanel keys so earlier recovery capsules still work.
Flickable {
    id: panel
    default property alias controls: fields.data
    property string heading: Engine.textLayerSelected ? qsTr("Selected text layer") : qsTr("Defaults for new text")
    readonly property bool canFormat: !Engine.busy && !Engine.filterActive && !Engine.styleActive
    contentHeight: column.implicitHeight + Theme.s2 * 2
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    C.ScrollBar.vertical: ScrollBar {}

    property Item revealTarget: null
    function ensureInputVisible() {
        const control=revealTarget
        if (!control || !visible || height <= 0) return
        const y=control.mapToItem(column,0,0).y + column.y
        if (y < contentY) contentY=y
        else if (y + control.height > contentY + height)
            contentY=Math.min(y + control.height - height, Math.max(0,contentHeight-height))
    }
    function revealInput(key) {
        const name=key.split("/")[0]
        function find(item) {
            if (item.objectName === name) return item
            for (const child of item.children) { const match=find(child); if (match) return match }
            return null
        }
        revealTarget=find(fields)
        Qt.callLater(ensureInputVisible)
    }
    // A restored dock can be revealed before its layout receives its final
    // height. Keep the requested field visible as that layout settles.
    onContentHeightChanged: Qt.callLater(ensureInputVisible)
    onHeightChanged: Qt.callLater(ensureInputVisible)
    onVisibleChanged: { if (visible) Qt.callLater(ensureInputVisible); else revealTarget=null }
    onMovementStarted: revealTarget=null

    // Explicit content parent: the default property above belongs to fields.
    property Item layout: ColumnLayout {
        id: column
        parent: panel.contentItem
        width: panel.width
        y: Theme.s2
        spacing: Theme.s1
        Text {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
            text: panel.heading
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            color: Theme.textMuted
        }
        ColumnLayout {
            id: fields
            Layout.fillWidth: true
            spacing: 0
            enabled: panel.canFormat
        }
    }
}
