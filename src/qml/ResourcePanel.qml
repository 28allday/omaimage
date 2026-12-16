pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Dialogs
import QtQuick.Layouts
import "ui"

// One library panel — Brushes, Patterns or Gradients — as a grid of
// thumbnails over a ResourceModel. The current pick wears the accent
// ring; a click selects it in the engine's user context. Gradients are
// strips, so their tiles run wider.
Item {
    id: panel
    required property var model          // BrushLib / PatternLib / GradientLib
    readonly property int kind: model ? model.kind : 0
    readonly property int tileW: Math.round((kind === 2 ? 96 : 48) * (model ? model.tileScale : 1))
    readonly property int tileH: Math.round((kind === 2 ? 32 : 48) * (model ? model.tileScale : 1))
    implicitHeight: grid.cellHeight + 2 * Theme.s1 + currentStrip.height
    property int rev: 0                  // bumps the thumbnail URLs after a data change

    Connections {
        target: panel.model
        function onChanged() { panel.rev++ }
    }

    // Import a brush / pattern / gradient file (drop, or the + button)
    function importUrl(url) {
        const i = model.importFile(url)
        if (i >= 0) Engine.notify(0, kind === 0 ? qsTr("Brush imported: %1") : kind === 1 ? qsTr("Pattern imported: %1") : qsTr("Gradient imported: %1"), model.currentName)
        return i
    }
    function editBrush(index,copy=false) {
        if (!model.beginBrush(index,copy))
            Engine.notify(2,model.draftError.length>0 ? model.draftError : qsTr("Choose a brush to edit."),"")
    }
    FileDialog {
        id: importDialog
        title: kind === 0 ? qsTr("Import Brush") : kind === 1 ? qsTr("Import Pattern") : qsTr("Import Gradient")
        fileMode: FileDialog.OpenFiles
        nameFilters: kind === 0 ? [qsTr("Brushes (*.gbr *.gih *.vbr *.abr *.jbr)"), qsTr("All files (*)")]
                   : kind === 1 ? [qsTr("Patterns and images (*.pat *.png *.jpg *.jpeg *.webp *.tif *.tiff *.bmp)"), qsTr("All files (*)")]
                                : [qsTr("Gradients (*.ggr *.svg)"), qsTr("All files (*)")]
        onAccepted: { for (const u of selectedFiles) panel.importUrl(u) }
    }
    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: (drop) => {
            if (!drop.hasUrls) return
            for (const u of drop.urls) panel.importUrl(u)
            drop.accept(Qt.CopyAction)
        }
        Rectangle {
            anchors.fill: parent
            visible: parent.containsDrag
            color: Theme.selectionFill
            border.width: Theme.selectionRing
            border.color: Theme.dropValid
            z: 20
        }
    }

    GridView {
        id: grid
        objectName: "resGrid" + panel.kind
        anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
        anchors.bottom: currentStrip.top
        anchors.margins: Theme.s2
        anchors.topMargin: Theme.s1
        anchors.bottomMargin: Theme.s1
        clip: true
        model: panel.model
        cellWidth: panel.tileW + Theme.s1
        cellHeight: panel.tileH + Theme.s1
        boundsBehavior: Flickable.StopAtBounds
        C.ScrollBar.vertical: ScrollBar {}

        delegate: Item {
            id: tile
            required property int index
            required property string name
            required property int libIndex
            required property bool current
            required property bool favourite
            required property string tags
            objectName: "resTile" + panel.kind + "_" + libIndex
            width: grid.cellWidth; height: grid.cellHeight

            Rectangle {
                id: well
                anchors.fill: parent
                anchors.margins: 1
                radius: Theme.rControl
                // brushes render black on white, so their tile is light;
                // patterns and gradients carry their own colour
                color: panel.kind === 0 ? "#E6E9EF" : Theme.controlBg
                border.width: tile.current ? 2 : Theme.hairline
                border.color: tile.current ? Theme.accent : (hover.hovered ? Theme.borderStrong : Theme.border)

                Image {
                    anchors.centerIn: parent
                    // a gradient strip fills its well; a tip or tile shows at
                    // its own size (the provider renders at 2x)
                    width: panel.kind === 2 ? parent.width - 8 : Math.min(sourceSize.width / 2, parent.width - 6)
                    height: panel.kind === 2 ? parent.height - 8 : Math.min(sourceSize.height / 2, parent.height - 6)
                    fillMode: panel.kind === 2 ? Image.Stretch : Image.PreserveAspectFit
                    smooth: true
                    cache: false
                    source: "image://reslib/" + panel.kind + "/" + tile.libIndex + "?" + panel.rev + "-" + Colour.revision
                }
            }
            HoverHandler { id: hover }
            // the favourite star: always shown when set, on hover otherwise
            Text {
                objectName: tile.favourite ? "resFavourite" + panel.kind + "_" + tile.libIndex : ""
                visible: tile.favourite || hover.hovered
                anchors.top: parent.top; anchors.right: parent.right; anchors.margins: 3
                text: tile.favourite ? "★" : "☆"
                color: tile.favourite ? Theme.accent : Theme.textMuted
                font.pixelSize: 11
                z: 5
                TapHandler { onTapped: panel.model.setFavourite(tile.libIndex, !tile.favourite) }
                HoverHandler { id: starHover }
                Tip {
                    visible: starHover.hovered
                    text: tile.favourite ? qsTr("A favourite. Click to remove the star.")
                                         : qsTr("Click to make this a favourite, so it comes to the top.")
                }
            }
            TapHandler {
                acceptedButtons: Qt.RightButton
                onTapped: { tileMenu.libIndex = tile.libIndex; tileMenu.favourite = tile.favourite; tileMenu.tags = tile.tags; tileMenu.popup() }
            }
            TapHandler {
                onTapped: panel.model.select(tile.libIndex)
                onDoubleTapped: {
                    if (panel.kind === 0) panel.editBrush(tile.libIndex)
                    else if (panel.kind === 1) {
                        if (!panel.model.editPattern(tile.libIndex)) Engine.notify(2,panel.model.draftError,"")
                    }
                    else if (panel.kind === 2) panel.model.beginGradient(tile.libIndex)
                }
            }
            Tip { visible: hover.hovered; text: tile.tags.length ? tile.name + " · " + tile.tags : tile.name }
            Accessible.role: Accessible.Button
            Accessible.name: tile.name
        }
    }

    // the current pick by name, so a wide grid still reads
    Rectangle {
        id: currentStrip
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        // Keep the action buttons still when switching between resources.
        // Only a resize should change the space reserved for the name.
        readonly property bool stacked: width < stripButtons.implicitWidth + Theme.s1 + 2 * Theme.s2
                                               + (panel.kind === 2 ? 144 : 84)
        height: Theme.hControl + (stacked ? Theme.hRow : 0)
        color: Theme.panelBg
        Rectangle { anchors.top: parent.top; width: parent.width; height: Theme.hairline; color: Theme.border }
        Row {
            id: stripButtons
            anchors.right: parent.right; anchors.bottom: parent.bottom
            anchors.rightMargin: Theme.s1
            IconButton {
                objectName: "resNewBrush"
                visible: panel.kind === 0
                iconName: "file-plus"
                text: qsTr("New brush…")
                onClicked: panel.model.beginBrush(-1)
            }
            IconButton {
                objectName: panel.kind === 0 ? "resBitmapBrush" : ""
                visible: panel.kind === 0
                iconName: "image"
                text: qsTr("Create brush from image or selection…")
                enabled: Engine.hasImage && !Engine.quickMask
                onClicked: {
                    if (!panel.model.beginBitmapBrush(Engine.hasSelection()))
                        Engine.notify(2,panel.model.draftError,"")
                }
            }
            IconButton {
                objectName: "resNewPipeBrush";visible: panel.kind===0;iconName: "layers"
                text: qsTr("New multi-tip brush from the selected tip…")
                enabled: panel.kind===0 && (panel.rev,panel.model.currentEditable())
                onClicked: {if(!panel.model.newPipeBrush())Engine.notify(2,panel.model.draftError,"")}
            }
            IconButton {
                objectName: "resEditBrush"
                visible: panel.kind === 0
                iconName: "pencil"
                text: qsTr("Edit brush… (built-in tips save as copies)")
                enabled: panel.kind === 0 && (panel.rev, panel.model.currentEditable())
                onClicked: panel.editBrush(panel.model.currentIndex)
            }
            IconButton {
                objectName: "resCopyBrush"
                visible: panel.kind === 0
                iconName: "copy"
                text: qsTr("Duplicate brush…")
                enabled: panel.kind === 0 && (panel.rev, panel.model.currentEditable())
                onClicked: panel.editBrush(panel.model.currentIndex, true)
            }
            IconButton {
                objectName: panel.kind === 2 ? "resNewGradient" : ""
                visible: panel.kind === 2
                iconName: "file-plus"
                text: qsTr("New gradient…")
                enabled: panel.kind === 2
                onClicked: panel.model.beginGradient(-1)
            }
            IconButton {
                objectName: panel.kind === 2 ? "resEditGradient" : ""
                visible: panel.kind === 2
                iconName: "pencil"
                text: qsTr("Edit gradient… (built-in gradients save as copies)")
                enabled: panel.kind === 2 && (panel.rev, panel.model.currentEditable())
                onClicked: panel.model.beginGradient(panel.model.currentIndex)
            }
            IconButton {
                objectName: panel.kind === 2 ? "resCopyGradient" : ""
                visible: panel.kind === 2
                iconName: "copy"
                text: qsTr("Duplicate gradient…")
                enabled: panel.kind === 2 && (panel.rev, panel.model.currentEditable())
                onClicked: panel.model.beginGradient(panel.model.currentIndex, true)
            }
            IconButton {
                objectName: panel.kind === 1 ? "resNewPattern" : ""
                visible: panel.kind === 1
                iconName: "file-plus"
                text: qsTr("New pattern from image or selection…")
                enabled: Engine.hasImage && !Engine.quickMask
                onClicked: {
                    if (!panel.model.beginPattern(Engine.hasSelection()))
                        Engine.notify(2, panel.model.draftError, "")
                }
            }
            IconButton {
                objectName: panel.kind === 1 ? "resEditPattern" : ""
                visible: panel.kind === 1
                iconName: "pencil"
                text: qsTr("Edit pattern… (built-ins and imported images save as copies)")
                enabled: panel.kind === 1 && (panel.rev,panel.model.currentEditable())
                onClicked: {
                    if (!panel.model.editPattern(panel.model.currentIndex)) Engine.notify(2,panel.model.draftError,"")
                }
            }
            IconButton {
                objectName: panel.kind === 1 ? "resCopyPattern" : ""
                visible: panel.kind === 1
                iconName: "copy"
                text: qsTr("Duplicate pattern…")
                enabled: panel.kind === 1 && (panel.rev,panel.model.currentEditable())
                onClicked: {
                    if (!panel.model.editPattern(panel.model.currentIndex,true)) Engine.notify(2,panel.model.draftError,"")
                }
            }
            IconButton {
                objectName: "resImport" + panel.kind
                iconName: "plus"
                text: panel.kind === 0 ? qsTr("Import brushes…") : panel.kind === 1 ? qsTr("Import patterns or images…") : qsTr("Import gradients…")
                onClicked: importDialog.open()
            }
            IconButton {
                objectName: "resDelete" + panel.kind
                iconName: "trash-2"
                text: qsTr("Delete this custom library entry")
                enabled: panel.model ? (panel.model.currentIndex, panel.model.currentDeletable()) : false
                onClicked: panel.model.deleteCurrent()
            }
        }
        Text {
            id: currentName
            anchors.left: parent.left; anchors.right: currentStrip.stacked ? parent.right : stripButtons.left
            anchors.top: parent.top
            height: currentStrip.stacked ? Theme.hRow : Theme.hControl
            anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
            verticalAlignment: Text.AlignVCenter
            text: panel.model && panel.model.count > 0
                  ? (panel.model.currentName !== "" ? panel.model.currentName : qsTr("Nothing selected"))
                  : qsTr("No %1 loaded").arg(panel.kind === 0 ? qsTr("brushes") : panel.kind === 1 ? qsTr("patterns") : qsTr("gradients"))
            color: Theme.textSecondary
            font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
            textFormat: Text.PlainText
            elide: Text.ElideRight
            HoverHandler { id: nameHover }
            Tip { visible: nameHover.hovered && currentName.truncated; text: currentName.text }
        }
    }

    StyledMenu {
        id: tileMenu
        property int libIndex: -1
        property bool favourite: false
        property string tags: ""
        SMenuItem { text: qsTr("Favourite"); checkable: true; checked: tileMenu.favourite; onTriggered: panel.model.setFavourite(tileMenu.libIndex, !tileMenu.favourite) }
        SMenuItem { text: qsTr("Tags…"); onTriggered: { tagsField.text = tileMenu.tags; tagsPopup.open() } }
        MenuSep {}
        SMenuItem { text: qsTr("Favourites only"); checkable: true; checked: panel.model.onlyFavourites; onTriggered: panel.model.onlyFavourites = !panel.model.onlyFavourites }
        StyledMenu {
            title: qsTr("Tile size")
            SMenuItem { text: qsTr("Small"); checkable: true; checked: panel.model.tileScale === 1; onTriggered: panel.model.tileScale = 1 }
            SMenuItem { text: qsTr("Medium"); checkable: true; checked: panel.model.tileScale === 1.5; onTriggered: panel.model.tileScale = 1.5 }
            SMenuItem { text: qsTr("Large"); checkable: true; checked: panel.model.tileScale === 2; onTriggered: panel.model.tileScale = 2 }
        }
    }
    C.Popup {
        id: tagsPopup
        parent: C.Overlay.overlay
        modal: true; padding: 12
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 3) : 0
        background: Rectangle { color: Theme.panelBg; radius: 4; border.color: Theme.windowBg }
        contentItem: ColumnLayout {
            spacing: 8
            Text { text: qsTr("Tags, separated by commas"); color: Theme.textSecondary; font.pixelSize: Theme.fsLabel }
            SearchField { id: tagsField; Layout.preferredWidth: 260; height: Theme.hControl; placeholder: qsTr("soft, portrait, favourite brush"); live: false
                onAccepted: { panel.model.setTags(tileMenu.libIndex, tagsField.text); tagsPopup.close() } }
            RowLayout { Item { Layout.fillWidth: true }
                DlgButton { label: qsTr("Cancel"); onClicked: tagsPopup.close() }
                DlgButton { label: qsTr("Save"); primary: true; onClicked: { panel.model.setTags(tileMenu.libIndex, tagsField.text); tagsPopup.close() } } }
        }
    }
}
