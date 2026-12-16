import QtQuick
import "ui"

// Each adjustment is a separate editable layer affecting the composite below.
StyledMenu {
    id: adjustMenu
    title: qsTr("New Adjustment Layer")
    readonly property bool can: Engine.hasImage && Layers.hasSelection && !Layers.filterRowSelected && !Engine.filterActive && !Engine.styleActive
    readonly property var items: [
        { n: qsTr("Brightness/Contrast"), op: "oma:ps-brightness-contrast" },
        { n: qsTr("Levels"), op: "gimp:levels" },
        { n: qsTr("Curves"), op: "gimp:curves" },
        { n: qsTr("Exposure"), op: "oma:ps-exposure" },
        { n: qsTr("Vibrance"), op: "oma:vibrance" },
        { n: qsTr("Hue/Saturation"), op: "oma:ps-hue-saturation" },
        { n: qsTr("Color Balance"), op: "oma:ps-color-balance" },
        { n: qsTr("Black & White"), op: "gegl:mono-mixer" },
        { n: qsTr("Photo Filter"), op: "oma:ps-photo-filter" },
        { n: qsTr("Channel Mixer"), op: "oma:ps-channel-mixer" },
        { n: qsTr("Invert"), op: "gegl:invert-gamma" },
        { n: qsTr("Posterize"), op: "oma:ps-posterize" },
        { n: qsTr("Threshold"), op: "oma:ps-threshold" },
        { n: qsTr("Selective Color"), op: "oma:ps-selective-color" }
    ]
    Repeater {
        model: adjustMenu.items
        SMenuItem {
            required property var modelData
            text: modelData.n + "…"
            enabled: adjustMenu.can
            onTriggered: Engine.adjustmentLayerNew(modelData.op, modelData.n)
        }
    }
}
