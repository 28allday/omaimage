import QtQuick
import QtCore
import "WorkspaceLayout.js" as Layout

QtObject {
    id: presets
    objectName: "workspacePresets"
    required property var shell
    property url storageFile: ""
    property var custom: []
    property string error: ""
    signal loadWarning(string message)
    readonly property var builtins: {
        const basic = Layout.base(), photography = Layout.base(), painting = Layout.base(), typography = Layout.base()
        photography.rightWidth = 340
        photography.panels.properties = 1
        photography.panels.colourShare = 0.28
        painting.rightWidth = 360
        painting.twoColumns = true
        painting.rulersVisible = false
        painting.panels.colour = 1
        painting.panels.properties = 2
        painting.panels.colourShare = 0.30
        painting.panels.propertiesShare = 0.36
        typography.rightWidth = 360
        typography.panels.colour = 4
        typography.panels.colourShare = 0.40
        typography.panels.propertiesShare = 0.24
        // Keep the original key so existing installations retain their selection.
        return [{id:"essentials", name:qsTr("Basic"), layout:basic},
            {id:"photography", name:qsTr("Photography"), layout:photography},
            {id:"painting", name:qsTr("Painting"), layout:painting},
            {id:"typography", name:qsTr("Typography"), layout:typography}]
    }
    readonly property var entries: builtins.concat(custom)
    property string selectedId: "essentials"
    readonly property string activeId: selectedId === "" ? "" : (entry(selectedId) ? selectedId : "essentials")
    readonly property string activeName: entry(activeId) ? entry(activeId).name : qsTr("Custom layout")
    property QtObject settings: Settings {
        objectName: "workspacePresetSettings"
        location: presets.storageFile
        category: "workspace-presets"
    }
    Component.onCompleted: reload()

    function entry(id) { return entries.find(row => row.id === id) || null }
    function named(name) { const key = Layout.name(name).toLowerCase(); return entries.find(row => row.name.toLowerCase() === key) || null }
    function isCustom(id) { return custom.some(row => row.id === id) }
    function nameError(value, exceptId) {
        const name = Layout.name(value)
        if (!Layout.validName(name)) return qsTr("Use a name of 1–48 characters on one line.")
        const match = named(name)
        if (match && match.id !== exceptId) return qsTr("A workspace with that name already exists.")
        return ""
    }
    function reload() {
        error = ""
        selectedId = settings.value("active", "essentials")
        const saved = settings.value("saved", "")
        let rows = []
        try {
            if (saved) {
                const data = JSON.parse(saved)
                if (data.version !== 1 || !Array.isArray(data.custom) || data.custom.length > 64) throw new Error("Invalid workspaces")
                const ids = new Set(), names = new Set(builtins.map(row => row.name.toLowerCase()))
                // Basic was a valid custom name before the built-in was renamed.
                // Keep its ID and layout, including when a suffixed name exists.
                const reserved = new Set(data.custom.map(row => Layout.name(row?.name).toLowerCase()))
                for (const row of data.custom) {
                    if (!row || typeof row.id !== "string" || !/^user-[a-z0-9-]+$/.test(row.id)
                        || typeof row.name !== "string" || !Layout.validName(row.name) || row.name !== row.name.trim()
                        || ids.has(row.id) || !Layout.valid(row.layout)) {
                        error = qsTr("Some saved workspaces could not be loaded.")
                        continue
                    }
                    let name = row.name
                    if (name.toLowerCase() === builtins[0].name.toLowerCase()) {
                        name = qsTr("%1 (saved)").arg(row.name)
                        for (let n = 2; reserved.has(name.toLowerCase()) || names.has(name.toLowerCase()); ++n)
                            name = qsTr("%1 (saved %2)").arg(row.name).arg(n)
                    }
                    if (names.has(name.toLowerCase())) {
                        error = qsTr("Some saved workspaces could not be loaded.")
                        continue
                    }
                    ids.add(row.id); names.add(name.toLowerCase())
                    rows.push({id:row.id, name:name, layout:Layout.copy(row.layout)})
                }
            }
        } catch (e) { error = qsTr("Saved workspaces could not be read.") }
        custom = rows
        if (error) loadWarning(error)
        // Loading the names must not overwrite the user's last live layout.
    }
    function syncActive() { settings.setValue("active", selectedId); settings.sync() }
    function persist() {
        settings.setValue("saved", JSON.stringify({version:1, custom:custom}))
        syncActive()
    }
    function select(id) {
        const row = entry(id)
        if (!row || !Layout.valid(row.layout)) { error = qsTr("This workspace is unavailable."); return false }
        if (!shell.applyWorkspaceLayout(Layout.copy(row.layout))) return false
        selectedId = id; syncActive(); error = ""
        return true
    }
    function resetCurrent() { return activeId !== "" && select(activeId) }
    function save(value, replace) {
        const name = Layout.name(value), match = named(name)
        if (match && !isCustom(match.id)) { error = qsTr("Choose a different name for your own workspace."); return false }
        error = nameError(name, replace && match ? match.id : "")
        if (error) return false
        if (!match && custom.length >= 64) { error = qsTr("Remove a saved workspace before adding another."); return false }
        const layout = shell.captureWorkspaceLayout()
        if (!Layout.valid(layout)) { error = qsTr("The current layout could not be saved."); return false }
        let id = match ? match.id : "user-" + Date.now().toString(36) + "-" + Math.random().toString(36).slice(2,10)
        const row = {id:id, name:name, layout:Layout.copy(layout)}
        custom = match ? custom.map(old => old.id === id ? row : old) : custom.concat([row])
        selectedId = id; persist(); error = ""
        return true
    }
    function rename(id, value) {
        if (!isCustom(id)) return false
        const name = Layout.name(value)
        error = nameError(name, id)
        if (error) return false
        custom = custom.map(row => row.id === id ? {id:id, name:name, layout:row.layout} : row)
        persist(); error = ""; return true
    }
    function remove(id) {
        if (!isCustom(id)) return false
        custom = custom.filter(row => row.id !== id)
        if (selectedId === id) selectedId = ""
        persist(); error = ""; return true
    }
    function markEssentials() { selectedId = "essentials"; syncActive() }
}
