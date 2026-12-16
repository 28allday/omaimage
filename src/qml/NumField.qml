import QtQuick
import "ui"

// Numeric entry for dialogs. `value` is the number the dialog reads;
// typing updates it on every keystroke (so linked fields follow live),
// Enter forwards to the dialog's OK via enterPressed. Text is set
// imperatively from value — no binding for the user's typing to fight.
Rectangle {
    id: f
    property real value: 0
    property int decimals: 0
    property real minimum: 1
    property real maximum: 1e9
    property string suffix: ""
    signal edited()          // value changed by typing
    signal enterPressed()
    implicitWidth: 84; implicitHeight: Theme.hControl; radius: 2
    color: enabled ? Theme.controlBg : Theme.windowBg
    border.color: input.activeFocus ? Theme.accent : Theme.border

    function fmt(v) { return decimals > 0 ? Number(v).toFixed(decimals) : String(Math.round(v)) }
    function sync() { if (!input.activeFocus) input.text = fmt(value) }
    function focusAndSelect() { input.forceActiveFocus(); input.selectAll() }
    onValueChanged: sync()
    // A unit change alters the decimals after the value: show it in the new form.
    onDecimalsChanged: sync()
    Component.onCompleted: input.text = fmt(value)

    TextInput {
        id: input
        objectName: "numberInput"
        anchors.fill: parent
        anchors.leftMargin: Theme.s2
        anchors.rightMargin: Theme.s2 + (suffixText.visible ? suffixText.width + Theme.s1 : 0)
        verticalAlignment: TextInput.AlignVCenter
        color: f.enabled ? Theme.textSecondary : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsLabel
        clip: true
        selectByMouse: true
        enabled: f.enabled
        // A field whose minimum is negative has to take the minus sign.
        validator: DoubleValidator { bottom: Math.min(0, f.minimum); decimals: f.decimals; notation: DoubleValidator.StandardNotation }
        onTextEdited: {
            const v = parseFloat(text)
            if (!isNaN(v) && v >= f.minimum && v <= f.maximum && v !== f.value) {
                f.value = v; f.edited()
            }
        }
        onActiveFocusChanged: if (!activeFocus) text = f.fmt(f.value)
        Keys.onReturnPressed: f.enterPressed()
        Keys.onEnterPressed: f.enterPressed()
    }
    Text {
        id: suffixText
        visible: f.suffix.length > 0
        anchors.right: parent.right; anchors.rightMargin: Theme.s2
        anchors.verticalCenter: parent.verticalCenter
        text: f.suffix; color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel("")
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && !input.activeFocus && text !== ""
        text: input.contentWidth > input.width ? [input.text + f.suffix, f.tooltipText].filter(Boolean).join("\n") : f.tooltipText
        shortcut: f.tooltipShortcut
    }
}
