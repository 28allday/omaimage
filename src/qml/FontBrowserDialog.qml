import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs as D
import "ui"

C.Popup {
    id: dlg
    objectName: "fontBrowserDialog"
    modal: true; focus: true; dim: false; padding: 16
    width: Math.min(1060, parent ? parent.width - 32 : 1060)
    height: Math.min(650, parent ? parent.height - 48 : 650)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.max(16, Math.round((parent.height - height) / 2)) : 24
    closePolicy: FontLib.busy ? C.Popup.NoAutoClose : C.Popup.CloseOnEscape
    property int repairDocument: -1
    property bool replacedAny: false
    property var suggestion: ({})
    readonly property bool repairing: repairDocument >= 0
    readonly property bool installed: face.source === "System" || face.source === "User"
    readonly property var missingNames: {
        const names = []
        for (const entry of FontLib.missing) if (!names.includes(entry.font)) names.push(entry.font)
        return names
    }
    readonly property string requiredFont: missingNames[missing.currentIndex] || ""
    readonly property string affectedLayers: FontLib.missing.filter(f => f.font === requiredFont).map(f => f.layerName).join(", ")
    readonly property bool canReplace: !FontLib.busy && installed && requiredFont !== ""
        && (!repairing || repairDocument === FontLib.missingPrompt)
    readonly property bool previewingSuggestion: installed && face.name === suggestion.name
    property string query: ""
    property bool favouritesOnly: false
    property string filter: "All fonts"
    readonly property var face: FontLib.selected
    readonly property var faces: {
        const family = face.family || ""
        if (face.source === "Preview") return FontLib.staged.filter(f => f.family === family)
        const entry = FontLib.families.find(f => f.family === family)
        return entry ? entry.faces : []
    }
    readonly property var matches: {
        const q = query.trim().toLowerCase()
        const revision = FontLib.revision
        const all = FontLib.families.filter(f => {
            if (q && f.family.toLowerCase().indexOf(q) < 0 && !f.faces.some(s => s.style.toLowerCase().indexOf(q) >= 0)) return false
            if ((favouritesOnly || filter === "Favourites") && !f.favourite) return false
            if (filter === "User fonts" && f.sources.indexOf("User") < 0) return false
            if (filter === "System fonts" && f.sources.indexOf("System") < 0) return false
            if (filter === "Disabled" && f.sources.indexOf("Disabled") < 0) return false
            if (filter.startsWith("Collection: ") && !FontLib.inCollection(f.family, filter.slice(12))) return false
            return true
        })
        return all.filter(f => f.favourite).concat(all.filter(f => !f.favourite))
    }
    function show() {
        if (visible) return
        open()
        FontLib.open()
        suggestion = FontLib.suggestedReplacement(requiredFont)
        specimen.cursorPosition = 0
        field.focusInput()
    }
    function showRepair(document) {
        if (visible || document < 0 || document !== FontLib.missingPrompt) return
        repairDocument = document
        replacedAny = false
        field.text = ""
        sourceFilter.currentIndex = 0
        filter = "All fonts"
        missing.currentIndex = 0
        FontLib.prepareReplacement()
        previewSuggestion()
        open()
        specimen.cursorPosition = 0
        field.focusInput()
    }
    function previewSuggestion() {
        suggestion = FontLib.suggestedReplacement(requiredFont)
        FontLib.select(suggestion)
    }
    function replaceFont() {
        if (!canReplace || !FontLib.replaceMissing(requiredFont)) return
        if (FontLib.missing.length > 0) {
            missing.currentIndex = 0
            if (repairing) replacedAny = true
            previewSuggestion()
        }
    }
    Connections {
        target: FontLib
        function onChanged() {
            if (dlg.repairing && dlg.repairDocument !== FontLib.missingPrompt) dlg.close()
        }
        function onRefreshed() {
            if (dlg.visible) dlg.suggestion = FontLib.suggestedReplacement(dlg.requiredFont)
        }
    }
    onClosed: {
        if (repairing && repairDocument === FontLib.missingPrompt) FontLib.dismissMissing(repairDocument)
        repairDocument = -1
    }
    function chooseFamily(row) {
        const source = filter === "User fonts" ? "User" : filter === "System fonts" ? "System" : filter === "Disabled" ? "Disabled" : ""
        const available = row.faces.filter(f => !source || f.source === source)
        const active = available.filter(f => f.source !== "Disabled")
        const choices = active.length ? active : available
        FontLib.select(choices.find(f => f.style === "Regular") || choices[0])
    }
    background: Rectangle { color: Theme.panelBg; radius: 6; border.color: Theme.borderStrong }
    component Button: C.Button {
        implicitHeight: Theme.hControl
        verticalPadding: 0
        implicitWidth: contentItem.implicitWidth + 20
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
        opacity: enabled ? 1 : Theme.disabledOpacity
        contentItem: Text { text: parent.text; font: parent.font; color: parent.highlighted ? Theme.windowBg : Theme.textPrimary; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
        background: Rectangle { radius: 3; color: parent.highlighted ? Theme.accent : parent.hovered ? Theme.panelRaised : Theme.controlBg; border.color: parent.visualFocus ? Theme.accent : Theme.border }
    }
    component Field: EntryField {
        color: Theme.textPrimary; placeholderTextColor: Theme.textMuted
        font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
        selectByMouse: true
        background: Rectangle { color: Theme.controlBg; radius: 3; border.color: parent.activeFocus ? Theme.accent : Theme.border }
    }
    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            ColumnLayout {
                spacing: 3; Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true; elide: Text.ElideMiddle; textFormat: Text.PlainText
                    text: dlg.repairing ? qsTr("Missing Fonts · %1").arg(Engine.docTitle(Engine.currentDoc)) : qsTr("Font Manager")
                    font.family: Theme.fontFamily; font.pixelSize: 19; font.weight: Font.DemiBold; color: Theme.textPrimary
                }
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap; font.pixelSize: 12; color: Theme.textSecondary
                    text: dlg.repairing ? (dlg.replacedAny ? qsTr("Choose a replacement for the next font or skip the remaining fonts.")
                                           : dlg.suggestion.name ? qsTr("Use the suggested font or choose another family and style to keep your text editable.")
                                                                 : qsTr("Choose an installed family and style to keep your text editable."))
                                        : qsTr("Your system fonts, with one shared user library for OmaFont and other apps.")
                }
            }
            Button { objectName: "fontRefresh"; text: qsTr("Refresh"); enabled: !FontLib.busy; onClicked: FontLib.refresh() }
            Button { objectName: "fontAddFiles"; text: qsTr("Add fonts…"); enabled: !FontLib.busy && !FontLib.staged.length; onClicked: files.open() }
            Button { objectName: "fontAddFolder"; text: qsTr("Add folder…"); enabled: !FontLib.busy && !FontLib.staged.length; onClicked: folder.open() }
        }
        RowLayout {
            visible: FontLib.missing.length > 0; Layout.fillWidth: true; spacing: 12
            Text {
                text: dlg.missingNames.length > 1 ? qsTr("Missing fonts (%1)").arg(dlg.missingNames.length) : qsTr("Missing font")
                color: Theme.accent; font.pixelSize: Theme.fsControl
            }
            ComboField {
                id: missing; objectName: "fontMissingList"
                Layout.preferredWidth: 300
                enabled: !FontLib.busy
                Accessible.name: qsTr("Missing font")
                model: dlg.missingNames
                onActivated: dlg.previewSuggestion()
            }
            Text {
                objectName: "fontMissingLayers"
                Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight
                text: qsTr("Affected layers · %1").arg(dlg.affectedLayers)
                color: Theme.textSecondary; font.pixelSize: Theme.fsControl
            }
            Button {
                objectName: "fontSuggest"
                text: qsTr("Suggest Font")
                visible: !!dlg.suggestion.name && !dlg.previewingSuggestion
                enabled: !FontLib.busy && dlg.requiredFont !== ""
                onClicked: FontLib.select(dlg.suggestion)
            }
        }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 14
            ColumnLayout {
                Layout.minimumWidth: 300; Layout.maximumWidth: 300; Layout.fillHeight: true; spacing: 8
                SearchField {
                    id: field; objectName: "fontSearchField"
                    Layout.fillWidth: true; Layout.preferredHeight: Theme.hControl
                    placeholder: qsTr("Search families or styles…")
                    onTextChanged: dlg.query = text
                }
                ComboField {
                    id: sourceFilter; objectName: "fontSourceFilter"; Layout.fillWidth: true
                    model: ["All fonts", "Favourites", "System fonts", "User fonts", "Disabled"].concat(FontLib.collections.map(c => "Collection: " + c))
                    onActivated: i => dlg.filter = model[i]
                }
                ListView {
                    id: list; objectName: "fontList"
                    Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                    model: dlg.matches; currentIndex: -1
                    C.ScrollBar.vertical: ScrollBar {}
                    delegate: C.ItemDelegate {
                        required property int index
                        required property var modelData
                        objectName: "fontFamily-" + modelData.family
                        width: list.width; height: 49
                        verticalPadding: 5
                        enabled: !FontLib.busy
                        contentItem: RowLayout {
                            ColumnLayout {
                                Layout.fillWidth: true; spacing: 2
                                Text { Layout.fillWidth: true; text: modelData.family; textFormat: Text.PlainText; color: Theme.textPrimary; font.pixelSize: 14; elide: Text.ElideRight }
                                Text {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    text: (modelData.faces.length === 1 ? qsTr("1 style") : qsTr("%1 styles").arg(modelData.faces.length))
                                        + " · " + modelData.sources.join(", ")
                                    color: Theme.textMuted; font.pixelSize: 11
                                }
                            }
                            Button { text: modelData.favourite ? "★" : "☆"; implicitWidth: 30; Accessible.name: qsTr("Favourite ") + modelData.family; onClicked: FontLib.favourite(modelData.family, !modelData.favourite) }
                        }
                        background: Rectangle { radius: 3; color: dlg.face.family === modelData.family ? Theme.controlBg : parent.hovered ? Theme.panelRaised : "transparent" }
                        onClicked: dlg.chooseFamily(modelData)
                        onDoubleClicked: { dlg.chooseFamily(modelData); if (!dlg.repairing && dlg.installed) Engine.textFont = dlg.face.name }
                    }
                }
                Text { text: list.count + qsTr(" families"); color: Theme.textMuted; font.pixelSize: 11 }
                RowLayout {
                    visible: !dlg.repairing
                    Field { id: collectionName; objectName: "fontCollectionName"; Layout.fillWidth: true; placeholderText: qsTr("New collection"); onAccepted: if (FontLib.addCollection(text)) text = "" }
                    Button { text: "+"; Accessible.name: qsTr("Create collection"); onClicked: if (FontLib.addCollection(collectionName.text)) collectionName.text = "" }
                }
                Button { visible: !dlg.repairing && dlg.filter.startsWith("Collection: "); text: qsTr("Delete this collection"); onClicked: { FontLib.removeCollection(dlg.filter.slice(12)); dlg.filter = "All fonts" } }
            }
            Rectangle { Layout.fillHeight: true; implicitWidth: 1; color: Theme.border }
            ColumnLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        visible: dlg.previewingSuggestion && dlg.requiredFont !== ""
                        text: qsTr("Suggested"); color: Theme.accent; font.pixelSize: Theme.fsControl
                    }
                    Text { Layout.fillWidth: true; text: dlg.face.family || qsTr("Choose a font family"); textFormat: Text.PlainText; font.pixelSize: 20; color: Theme.textPrimary; elide: Text.ElideRight }
                    ComboField {
                        objectName: "fontStyle"; Layout.preferredWidth: 200; enabled: !FontLib.busy && dlg.faces.length > 0
                        model: dlg.faces.map(f => (f.style || "Regular") + (f.source === "Disabled" ? " · Disabled" : ""))
                        currentIndex: dlg.faces.findIndex(f => f.path === dlg.face.path && f.index === dlg.face.index)
                        onActivated: i => FontLib.select(dlg.faces[i])
                    }
                }
                Rectangle {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 110
                    color: Theme.windowBg; radius: 4; border.color: Theme.border; clip: true
                    Image {
                        objectName: "fontSpecimenImage"; anchors.fill: parent; cache: false; asynchronous: false
                        sourceSize.width: Math.round(width); sourceSize.height: Math.round(height)
                        source: "image://fontpreview/current?" + FontLib.revision
                    }
                    Text { anchors.centerIn: parent; visible: !dlg.face.family; text: qsTr("Select a family to preview its styles"); color: Theme.textMuted; font.pixelSize: 14 }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Field {
                        id: specimen; objectName: "fontSpecimenText"; Layout.fillWidth: true
                        text: FontLib.specimen; placeholderText: qsTr("Type preview text…")
                        onTextEdited: FontLib.specimen = text
                    }
                    ValueField { objectName: "fontSpecimenSize"; Layout.preferredWidth: 96; label: qsTr("Preview size"); from: 8; to: 144; value: FontLib.specimenSize; suffix: "px"; onEdited: v => FontLib.specimenSize = v }
                }
                Text { Layout.fillWidth: true; text: (dlg.face.source || "") + (dlg.face.path ? " · " + dlg.face.path : ""); color: Theme.textMuted; font.pixelSize: 11; elide: Text.ElideMiddle }
                RowLayout {
                    Layout.fillWidth: true
                    visible: !dlg.repairing
                    ComboField { id: collections; Layout.fillWidth: true; model: FontLib.collections; displayText: count ? currentText : qsTr("Create a collection to organise fonts") }
                    Button {
                        text: { const revision = FontLib.revision; return FontLib.inCollection(dlg.face.family || "", collections.currentText) ? qsTr("Remove from collection") : qsTr("Add to collection") }
                        enabled: !!dlg.face.family && collections.count > 0
                        onClicked: FontLib.collect(dlg.face.family, collections.currentText, !FontLib.inCollection(dlg.face.family, collections.currentText))
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: !dlg.repairing
                    Button { objectName: "fontDisable"; text: dlg.face.source === "Disabled" ? qsTr("Enable font") : qsTr("Disable font"); enabled: !FontLib.busy && (dlg.face.source === "User" || dlg.face.source === "Disabled"); onClicked: FontLib.changeFile(dlg.face.source === "Disabled" ? "enable" : "disable") }
                    Button { objectName: "fontRemove"; text: qsTr("Remove…"); enabled: !FontLib.busy && dlg.face.source === "User"; onClicked: removeDialog.open() }
                    Item { Layout.fillWidth: true }
                    Button { objectName: "fontUse"; text: qsTr("Use font"); highlighted: dlg.requiredFont === ""; enabled: !FontLib.busy && dlg.installed; onClicked: Engine.textFont = dlg.face.name }
                }
                ColumnLayout {
                    visible: FontLib.staged.length > 0; Layout.fillWidth: true
                    Text { text: qsTr("Ready to install · ") + FontLib.staged.length + qsTr(" faces"); color: Theme.accent; font.pixelSize: 12 }
                    RowLayout {
                        ComboField { objectName: "fontStagedFaces"; Layout.fillWidth: true; model: FontLib.staged.map(f => f.family + " " + f.style); onActivated: i => FontLib.select(FontLib.staged[i]) }
                        Button { objectName: "fontCancelInstall"; text: qsTr("Cancel"); enabled: !FontLib.busy; onClicked: FontLib.cancelStage() }
                        Button { objectName: "fontInstall"; text: qsTr("Install for all apps"); highlighted: true; enabled: !FontLib.busy; onClicked: FontLib.install() }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text {
                objectName: "fontStatus"; Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textSecondary; font.pixelSize: 12
                text: FontLib.busy ? qsTr("Working…") : FontLib.status || (dlg.requiredFont !== ""
                    ? qsTr("All affected layers stay editable. Line breaks may change. You can undo each replacement.")
                    : qsTr("System fonts are read-only. Drop font files, a folder or a ZIP here to preview an installation."))
            }
            Button {
                objectName: "fontClose"; enabled: !FontLib.busy; onClicked: dlg.close()
                text: !dlg.repairing ? qsTr("Close") : dlg.replacedAny ? qsTr("Skip Remaining") : qsTr("Keep Appearance")
            }
            Button {
                objectName: "fontReplaceMissing"; visible: FontLib.missing.length > 0
                text: qsTr("Use Replacement Font")
                highlighted: true; enabled: dlg.canReplace; onClicked: dlg.replaceFont()
            }
        }
    }
    DropArea { parent: dlg.background; anchors.fill: parent; onDropped: drop => { if (drop.hasUrls) { FontLib.stage(drop.urls); drop.acceptProposedAction() } } }
    D.FileDialog { id: files; title: qsTr("Preview fonts before installing"); fileMode: D.FileDialog.OpenFiles; nameFilters: [qsTr("Fonts and archives (*.ttf *.otf *.ttc *.otc *.zip)"), qsTr("All files (*)")]; onAccepted: FontLib.stage(selectedFiles) }
    D.FolderDialog { id: folder; title: qsTr("Choose a folder of fonts"); onAccepted: FontLib.stage([selectedFolder]) }
    C.Dialog {
        id: removeDialog; modal: true; title: qsTr("Remove font from all apps?")
        width: 430; x: Math.max(0, (dlg.width - width) / 2); y: 160
        background: Rectangle { color: Theme.panelBg; border.color: Theme.borderStrong; radius: 4 }
        contentItem: ColumnLayout {
            Text { Layout.fillWidth: true; text: qsTr("Remove ") + (dlg.face.family || "") + " " + (dlg.face.style || "") + qsTr(" from your shared user library? This removes the whole font file, including any other styles it contains."); wrapMode: Text.WordWrap; color: Theme.textPrimary }
            Text { Layout.fillWidth: true; text: dlg.face.path || ""; wrapMode: Text.WrapAnywhere; color: Theme.textSecondary; font.pixelSize: 11 }
            RowLayout { Layout.alignment: Qt.AlignRight; Button { text: qsTr("Cancel"); onClicked: removeDialog.close() } Button { objectName: "fontConfirmRemove"; text: qsTr("Remove font"); onClicked: { FontLib.changeFile("remove"); removeDialog.close() } } }
        }
    }
}
