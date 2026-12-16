import QtQuick
import QtQuick.Controls as C

// Search input with a leading glyph and a clear affordance that only appears
// once there is something to clear.
Rectangle {
    id: root

    property alias text: input.text
    function focusInput(selectText) {
        input.forceActiveFocus()
        if (selectText === true) input.selectAll()
    }
    property string placeholder: qsTr("Search…")
    property string accessibleName: placeholder
    // Search-as-you-type is the default; set false where a query is expensive
    // and should wait for Return.
    property bool live: true

    // True while the field owns the keyboard — owners use it to stand the
    // editing shortcuts down so typing a name never blades a clip.
    readonly property bool active: input.activeFocus

    signal accepted(string text)
    signal cleared()

    implicitWidth: 200
    implicitHeight: Theme.hControl
    color: Theme.controlBg
    radius: Theme.rControl
    border.width: Theme.hairline
    border.color: input.activeFocus ? Theme.accent : Theme.border

    Behavior on border.color {
        ColorAnimation { duration: Theme.dFast; easing.type: Theme.easing }
    }

    Icon {
        id: glyph
        name: "search"
        size: Theme.szIcon
        color: Theme.textMuted
        anchors.left: parent.left
        anchors.leftMargin: Theme.s2
        anchors.verticalCenter: parent.verticalCenter
    }

    C.TextField {
        id: input
        anchors.left: glyph.right
        anchors.leftMargin: Theme.s2
        anchors.right: clear.visible ? clear.left : parent.right
        anchors.rightMargin: Theme.s2
        anchors.verticalCenter: parent.verticalCenter
        height: parent.height

        placeholderText: root.placeholder
        placeholderTextColor: Theme.textMuted
        color: Theme.textPrimary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        selectionColor: Theme.accent
        selectedTextColor: Theme.accentText
        verticalAlignment: Text.AlignVCenter
        padding: 0
        leftPadding: 0
        clip: true
        background: null

        Accessible.role: Accessible.EditableText
        Accessible.name: root.accessibleName

        onTextChanged: if (root.live) root.accepted(text)
        onAccepted: root.accepted(text)
        Keys.onEscapePressed: {
            if (text !== "") {
                clear()   // an assignment would remove the owner's binding on text
                root.cleared()
            } else {
                focus = false
            }
        }
    }

    IconButton {
        id: clear
        iconName: "x"
        text: qsTr("Clear search")
        visible: input.text !== ""
        implicitWidth: Theme.szIcon + Theme.s1 * 2
        implicitHeight: Theme.szIcon + Theme.s1 * 2
        anchors.right: parent.right
        anchors.rightMargin: Theme.s1
        anchors.verticalCenter: parent.verticalCenter
        onClicked: {
            input.clear()   // an assignment would remove the owner's binding on text
            input.forceActiveFocus()
            root.cleared()
        }
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel("")
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && root.tooltipText !== ""
        text: root.tooltipText
        shortcut: root.tooltipShortcut
    }
}
