import QtQuick
import QtQuick.Layouts
import "ui"

// One labelled row in the Tool Options dock. Its tooltip is `reason` when
// the row is disabled, else `hint`, else the standard explanation for its
// label (ui/Hints.qml) — so a row is never mute, greyed out or not.
GridLayout {
    id: row
    property string label: ""
    property real labelWidth: 84
    property real minimumFieldWidth: 156
    property string reason: ""
    property string hint: ""
    readonly property string tooltipText: reason !== "" ? reason
                                        : hint !== "" ? hint : Hints.forLabel(label)
    default property alias content: slot.data
    Layout.fillWidth: true
    Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3
    // In a floating panel the label can move above the controls. Let
    // wrapped labels and multi-line instructions determine the row height.
    Layout.preferredHeight: visible ? Math.max(Theme.hControl, implicitHeight) + Theme.s1 : 0
    columns: width < labelWidth + columnSpacing + minimumFieldWidth ? 1 : 2
    columnSpacing: Theme.s2
    rowSpacing: Theme.s1
    Text {
        visible: row.label !== ""
        Layout.preferredWidth: row.columns === 1 ? 0 : row.labelWidth
        Layout.fillWidth: row.columns === 1
        text: row.label
        textFormat: Text.PlainText
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
        color: Theme.textSecondary
        wrapMode: Text.Wrap
    }
    RowLayout { id: slot; Layout.fillWidth: true; spacing: Theme.s2 }
    HoverHandler { id: hover }
    Tip { visible: hover.hovered && row.tooltipText !== ""; text: row.tooltipText }
}
