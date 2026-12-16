import QtQuick
import QtQuick.Controls.Basic as C

// A single-line editor should scroll its own value without resizing the
// surrounding form. The Basic style adds extra space on the left by default.
C.TextField {
    id: field
    implicitWidth: 140
    implicitHeight: Theme.hControl
    padding: 0
    leftPadding: Theme.s2
    rightPadding: Theme.s2
    verticalAlignment: TextInput.AlignVCenter
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsControl
    clip: true

    // Keep the full path or name available at rest without moving the
    // caret or exposing the contents of a masked input.
    Tooltip {
        visible: field.hovered && !field.activeFocus && field.echoMode === TextInput.Normal
                 && field.contentWidth > field.width - field.leftPadding - field.rightPadding
        text: field.displayText
    }
}
