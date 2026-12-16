import QtQuick
import "ui"

// Layer ▸ Layer Mask, shared by the title-bar menu and the panel's ⋮ menu.
StyledMenu {
    id: maskMenu
    title: qsTr("Layer Mask")
    readonly property bool can: Layers.hasSelection && !Layers.filterRowSelected && !Engine.filterActive
    SMenuItem { text: qsTr("Reveal All"); enabled: maskMenu.can && !Layers.selectedHasMask; onTriggered: Layers.maskAdd(0) }
    SMenuItem { text: qsTr("Hide All"); enabled: maskMenu.can && !Layers.selectedHasMask; onTriggered: Layers.maskAdd(1) }
    SMenuItem { text: qsTr("From Selection"); enabled: maskMenu.can && !Layers.selectedHasMask && Engine.toolStack; onTriggered: Layers.maskAdd(2) }
    SMenuItem { text: qsTr("From Transparency"); enabled: maskMenu.can && !Layers.selectedHasMask; onTriggered: Layers.maskAdd(3) }
    MenuSep {}
    SMenuItem { text: qsTr("Delete"); enabled: maskMenu.can && Layers.selectedHasMask; onTriggered: Layers.maskRemove(false) }
    SMenuItem { text: qsTr("Apply"); enabled: maskMenu.can && Layers.selectedHasMask && !Layers.selectedIsAdjustment && !Layers.selectedIsSmart; onTriggered: Layers.maskRemove(true) }
    MenuSep {}
    SMenuItem {
        text: qsTr("Enable Layer Mask"); checkable: true
        enabled: maskMenu.can && Layers.selectedHasMask
        checked: Layers.selectedMaskApply
        onTriggered: Layers.toggleMaskApply()
    }
    SMenuItem {
        text: qsTr("Show Mask"); checkable: true
        enabled: maskMenu.can && Layers.selectedHasMask
        checked: Layers.selectedMaskShow
        onTriggered: Layers.toggleMaskShow()
    }
}
