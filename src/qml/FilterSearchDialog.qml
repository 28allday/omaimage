import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// Filter ▸ Search Filters…: type part of a name, Enter opens the first
// match's dialog. The list is the engine's catalogue of every dialog
// filter and adjustment the menus offer.
C.Popup {
    id: dlg
    objectName: "filterSearchDialog"
    modal: true
    dim: false
    padding: 12
    width: 420
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: 80
    closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutside
    property string query: ""
    readonly property var matches: {
        const q = query.trim().toLowerCase()
        const all = Engine.filterCatalog()
        if (q === "") return all
        return all.filter(e => e.title.toLowerCase().indexOf(q) >= 0 || e.group.toLowerCase().indexOf(q) >= 0 || e.op.indexOf(q) >= 0)
    }
    function show() { query = ""; field.text = ""; list.currentIndex = 0; open(); field.forceActiveFocus() }
    function accept() {
        const pick = list.currentIndex >= 0 && list.currentIndex < matches.length ? matches[list.currentIndex] : (matches.length ? matches[0] : null)
        close()
        if (pick) Engine.filterBeginByOp(pick.op)
    }
    background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }
    contentItem: ColumnLayout {
        spacing: 8
        SearchField {
            id: field
            objectName: "filterSearchField"
            Layout.fillWidth: true
            height: Theme.hControl
            placeholder: qsTr("Search filters and adjustments…")
            onTextChanged: { dlg.query = text; list.currentIndex = 0 }
            onAccepted: dlg.accept()
            Keys.onDownPressed: list.currentIndex = Math.min(list.count - 1, list.currentIndex + 1)
            Keys.onUpPressed: list.currentIndex = Math.max(0, list.currentIndex - 1)
            Keys.onReturnPressed: dlg.accept()
            Keys.onEnterPressed: dlg.accept()
        }
        ListView {
            id: list
            objectName: "filterSearchList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(320, count * 26)
            clip: true
            model: dlg.matches
            delegate: Rectangle {
                required property int index
                required property var modelData
                width: list.width; height: 26; radius: Theme.rControl
                color: index === list.currentIndex ? Theme.controlBg : "transparent"
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 8
                    Text { text: modelData.title; color: Theme.textPrimary; font.pixelSize: Theme.fsLabel; Layout.fillWidth: true; elide: Text.ElideRight }
                    Text { text: modelData.group; color: Theme.textMuted; font.pixelSize: Theme.fsLabel }
                }
                MouseArea { anchors.fill: parent; onClicked: { list.currentIndex = index; dlg.accept() } }
            }
        }
        Text {
            visible: list.count === 0
            text: qsTr("Nothing matches.")
            color: Theme.textMuted; font.pixelSize: Theme.fsLabel
        }
    }
}
