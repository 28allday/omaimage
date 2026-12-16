pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C
import "ui"

// Keep all four workspaces reachable, even when the application menus and
// window buttons leave too little space for a single row.
Row {
    id: bar
    objectName: "titleWorkspaces"
    required property var workspaces
    required property real availableWidth
    Accessible.role: Accessible.PageTabList
    Accessible.name: qsTr("Workspaces")

    // Measure the heavier face for every state so a click never moves a tab.
    FontMetrics {
        id: normal
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        font.weight: Theme.wHeading
        font.letterSpacing: 0.4
    }
    FontMetrics {
        id: small
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsLabel
        font.weight: Theme.wHeading
    }
    function labelWidth(metrics, name) {
        return Math.ceil(metrics.advanceWidth(name.toUpperCase()))
    }
    function total(metrics) {
        return workspaces.builtins.reduce((sum, entry) => sum + labelWidth(metrics, entry.name), 0)
    }
    readonly property int sides: 2 * workspaces.builtins.length
    readonly property int normalWidth: total(normal)
    readonly property int smallWidth: total(small)
    readonly property bool stacked: availableWidth < smallWidth + sides * Theme.s1
    readonly property bool compact: !stacked && availableWidth < normalWidth + sides * Theme.s2
    readonly property int inset: stacked ? Theme.s3 :
        Math.min(Theme.s3, Math.floor((availableWidth - (compact ? smallWidth : normalWidth)) / sides))

    function activate(index) {
        const tab = tabs.itemAt((index + tabs.count) % tabs.count) as C.AbstractButton
        if (!tab) return
        tab.forceActiveFocus(Qt.TabFocusReason)
        tab.click()
    }
    Repeater {
        id: tabs
        model: bar.workspaces.builtins
        delegate: C.AbstractButton {
            id: tab
            required property var modelData
            required property int index
            objectName: "workspaceTab-" + modelData.id
            text: modelData.name
            height: bar.height
            width: bar.labelWidth(bar.compact ? small : normal, text) + 2 * bar.inset
            padding: 0
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            // Only a successful layout switch changes the selection. Clicking
            // the active tab must not reset the user's panel adjustments.
            checkable: false
            checked: bar.workspaces.activeId === modelData.id
            onClicked: if (!checked) bar.workspaces.select(modelData.id)
            Keys.onPressed: event => {
                if (event.modifiers !== Qt.NoModifier) return
                switch (event.key) {
                case Qt.Key_Left: bar.activate(index - 1); break
                case Qt.Key_Right: bar.activate(index + 1); break
                case Qt.Key_Home: bar.activate(0); break
                case Qt.Key_End: bar.activate(tabs.count - 1); break
                case Qt.Key_Return: case Qt.Key_Enter: click(); break
                default: return
                }
                event.accepted = true
            }
            Accessible.role: Accessible.PageTab
            Accessible.name: text
            Accessible.selected: checked
            Accessible.onPressAction: click()
            Accessible.onToggleAction: click()
            contentItem: Text {
                text: tab.text.toUpperCase()
                textFormat: Text.PlainText
                font.family: Theme.fontFamily
                font.pixelSize: bar.compact ? Theme.fsLabel : Theme.fsControl
                font.weight: tab.checked ? Theme.wHeading : Theme.wNormal
                font.letterSpacing: bar.compact ? 0 : 0.4
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                color: tab.checked ? Theme.accent : tab.hovered ? Theme.textPrimary : Theme.textSecondary
            }
            background: Rectangle {
                color: tab.hovered && !tab.checked ? Theme.hovered(Theme.panelBg) : "transparent"
                border.width: tab.visualFocus ? Theme.focusRing : 0
                border.color: Theme.accent
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: Theme.activeUnderline
                    color: Theme.accent
                    visible: tab.checked
                }
            }
            Tooltip { visible: tab.hovered; text: qsTr("Switch to the %1 workspace").arg(tab.text) }
        }
    }
}
