import QtQuick
import QtQuick.Controls as C

// Numeric field with horizontal drag-scrubbing — the Inspector's Position,
// Scale and Rotation boxes. Dragging is how these are actually used in an
// edit; typing is the precise fallback, so both must work and neither may
// fight the other: a press that never travels becomes a text edit, a press
// that travels becomes a scrub.
Rectangle {
    id: root

    property alias inputItem: input
    property real value: 0
    property real from: -999999
    property real to: 999999
    // Value change per pixel dragged. Fine drag (Shift) divides this by ten.
    property real step: 1.0
    property int decimals: 1
    property string suffix: ""
    property string label: ""
    property bool editable: true

    signal edited(real value)
    signal editingFinished()

    implicitWidth: 72
    implicitHeight: Theme.hControl
    color: Theme.controlBg
    radius: Theme.rControl
    border.width: Theme.hairline
    border.color: input.activeFocus ? Theme.accent
                : scrub.scrubbing ? Theme.borderStrong
                : scrub.containsMouse ? Theme.borderStrong : Theme.border
    opacity: enabled ? 1.0 : Theme.disabledOpacity

    Accessible.role: Accessible.SpinBox
    Accessible.name: label
    Accessible.description: display()

    function display() {
        return value.toFixed(decimals) + (suffix ? " " + suffix.trim() : "")
    }

    function commit(v) {
        if (!Number.isFinite(v)) return
        const clamped = Math.max(from, Math.min(to, v))
        // The caller owns value. Assigning it here would remove its QML
        // binding, leaving the readout stale after a slider or model change.
        if (clamped !== value)
            edited(clamped)
    }

    C.TextField {
        id: input
        objectName: "valueInput"
        Accessible.name: root.Accessible.name
        anchors.fill: parent
        anchors.leftMargin: Theme.s1
        anchors.rightMargin: Theme.s1
        readOnly: !root.editable

        text: root.display()
        color: Theme.textPrimary
        font.family: Theme.monoFamily
        font.pixelSize: Theme.fsControl
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        selectionColor: Theme.accent
        selectedTextColor: Theme.accentText
        padding: 0
        leftPadding: 0
        clip: true
        background: null
        validator: DoubleValidator {
            bottom: root.from; top: root.to; decimals: root.decimals
            notation: DoubleValidator.StandardNotation
            locale: "C" // matches the decimal point used by display()/toFixed()
        }
        property bool cancelEdit: false
        property bool hasEdit: false
        onTextEdited: hasEdit = true

        function stepBy(delta) {
            const base = acceptableInput ? Number(text) : root.value
            root.commit(base + delta)
            text = root.value.toFixed(root.decimals)
            hasEdit = false
            selectAll()
        }

        onActiveFocusChanged: {
            // Entering the field swaps the formatted display for a raw,
            // fully-selected number so the whole value is replaceable.
            if (activeFocus) {
                cancelEdit = false
                hasEdit = false
                text = root.value.toFixed(root.decimals)
                selectAll()
            } else {
                if (hasEdit && !cancelEdit && acceptableInput)
                    root.commit(Number(text))
                root.editingFinished()
                cancelEdit = false
                text = Qt.binding(() => root.display())
            }
        }
        onAccepted: focus = false
        Keys.onEscapePressed: {
            cancelEdit = true
            focus = false
        }
        Keys.onUpPressed: if (root.editable) stepBy(root.step)
        Keys.onDownPressed: if (root.editable) stepBy(-root.step)
    }

    // Sits above the field and swallows the press only while the field is not
    // being typed into; once it has focus, this steps aside so selection,
    // caret placement and drag-select all behave normally.
    MouseArea {
        id: scrub
        anchors.fill: parent
        enabled: root.editable && !input.activeFocus
        hoverEnabled: true
        cursorShape: scrubbing ? Qt.SizeHorCursor
                   : containsMouse ? Qt.SizeHorCursor : Qt.ArrowCursor

        property bool scrubbing: false
        property real startX: 0
        property real startValue: 0

        onPressed: function (mouse) {
            startX = mouse.x
            startValue = root.value
            scrubbing = false
        }

        onPositionChanged: function (mouse) {
            if (!pressed) return
            const dx = mouse.x - startX
            if (!scrubbing) {
                if (Math.abs(dx) < Theme.dragThreshold) return
                scrubbing = true
            }
            const fine = (mouse.modifiers & Qt.ShiftModifier) !== 0
            root.commit(startValue + dx * root.step * (fine ? 0.1 : 1.0))
        }

        onCanceled: {
            if (scrubbing) root.editingFinished()
            scrubbing = false
        }
        onReleased: {
            // A press that never travelled is a request to type, not to scrub.
            if (!scrubbing)
                input.forceActiveFocus()
            else
                root.editingFinished()
            scrubbing = false
        }
    }

    // Hover help. An explicit `tooltip` wins; otherwise the standard
    // explanation for this control's own label (ui/Hints.qml), so a
    // labelled control is never mute.
    property string tooltip: ""
    property string tooltipShortcut: ""
    readonly property string tooltipText: tooltip !== "" ? tooltip : Hints.forLabel(root.label)
    HoverHandler { id: tipHover }
    Tooltip {
        visible: tipHover.hovered && !input.activeFocus && text !== ""
        text: input.contentWidth > input.width ? [root.display(), root.tooltipText].filter(Boolean).join("\n") : root.tooltipText
        shortcut: root.tooltipShortcut
    }
}
