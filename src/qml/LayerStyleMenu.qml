import QtQuick
import "ui"

// Layer ▸ Layer Style, shared by the title-bar menu, the panel's ⋮ menu
// and the panel's fx button. Each entry opens the Layer Style dialog on
// that effect (turning it on).
StyledMenu {
    id: styleMenu
    title: qsTr("Layer Style")
    readonly property bool can: Engine.hasImage && Layers.hasSelection && !Layers.selectedIsAdjustment && !Engine.filterActive && !Engine.styleActive
    SMenuItem {
        text: qsTr("Blend If…")
        enabled: styleMenu.can
        onTriggered: Engine.styleBegin(10)
    }
    MenuSep {}
    Repeater {
        model: [3, 2, 4, 5, 8, 6, 7, 9, 1, 0]   // the reference editor’s order
        SMenuItem {
            required property int modelData
            text: Engine.styleNames[modelData] + "…"
            enabled: styleMenu.can
            onTriggered: Engine.styleBegin(modelData)
        }
    }
    MenuSep {}
    StyledMenu {
        title: qsTr("Preset")
        Repeater {
            model: Engine.stylePresetNames
            SMenuItem {
                required property int index
                required property string modelData
                text: modelData
                enabled: styleMenu.can
                onTriggered: Engine.styleApplyPreset(index)
            }
        }
        MenuSep {}
        Repeater {
            model: Engine.userStylePresetNames
            SMenuItem {
                required property int index
                required property string modelData
                text: modelData
                enabled: styleMenu.can
                onTriggered: Engine.styleApplyUserPreset(index)
            }
        }
        SMenuItem {
            text: qsTr("Save Style Preset…")
            enabled: styleMenu.can && Layers.selectedStyleCount > 0
            onTriggered: Engine.requestDialog("save-preset")
        }
    }
    SMenuItem { text: qsTr("Copy Layer Style"); enabled: styleMenu.can && Layers.selectedStyleCount > 0; onTriggered: Engine.styleCopy() }
    SMenuItem { text: qsTr("Paste Layer Style"); enabled: styleMenu.can && Engine.styleCanPaste; onTriggered: Engine.stylePaste() }
    SMenuItem { text: qsTr("Clear Layer Style"); enabled: styleMenu.can && Layers.selectedStyleCount > 0; onTriggered: Engine.styleClear() }
    MenuSep {}
    SMenuItem { text: qsTr("Global Light…"); enabled: Engine.hasImage && !Engine.filterActive && !Engine.styleActive; onTriggered: Engine.requestDialog("global-light") }
}
