import QtQuick
import "ui"

StyledMenu {
    id: smartMenu
    title: qsTr("Smart Objects")
    readonly property bool can: Engine.hasImage && Layers.selectedIsSmart && !Layers.filterRowSelected && !Documents.active && !Engine.busy && !Engine.filterActive && !Engine.styleActive
    SMenuItem { text: qsTr("Convert to Smart Object"); enabled: Engine.hasImage && Layers.hasSelection && !Layers.filterRowSelected && !Documents.active && !Engine.busy && !Engine.filterActive && !Engine.styleActive; onTriggered: Engine.smartConvert() }
    SMenuItem { text: qsTr("Edit Contents"); enabled: smartMenu.can; onTriggered: Engine.smartEditContents() }
    SMenuItem { text: qsTr("New Smart Object via Copy"); enabled: smartMenu.can && Layers.selectedSmartLink.length === 0; onTriggered: Engine.smartNewCopy() }
    SMenuItem { text: qsTr("Replace Contents…"); enabled: smartMenu.can; onTriggered: Engine.smartChooseSource(2) }
    SMenuItem { objectName: "smartRelinkMenuItem"; text: qsTr("Relink to File…"); enabled: smartMenu.can && Layers.selectedSmartLink.length > 0; onTriggered: Engine.smartChooseSource(3) }
    SMenuItem { text: qsTr("Update Modified Content"); enabled: smartMenu.can && Layers.selectedSmartLink.length > 0; onTriggered: Engine.smartRefresh() }
    SMenuItem { text: qsTr("Update All Modified Content"); enabled: Engine.hasImage && !Documents.active && !Engine.busy && !Engine.filterActive && !Engine.styleActive; onTriggered: Engine.smartRefreshAll() }
    SMenuItem { text: qsTr("Embed Linked"); enabled: smartMenu.can && Layers.selectedSmartLink.length > 0; onTriggered: Engine.smartEmbed() }
    MenuSep {}
    SMenuItem { text: qsTr("Rasterize"); enabled: smartMenu.can; onTriggered: Engine.smartRasterize() }
}
