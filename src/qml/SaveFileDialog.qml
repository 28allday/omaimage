import QtQuick
import QtQuick.Dialogs

// A save dialog that starts clean each time it opens. The desktop file
// chooser keeps its last answer and offers it again, percent-encoded, as the
// next file name. A new dialog for every request has nothing to carry over.
Item {
    id: root
    property string title
    property var nameFilters: []
    property string defaultSuffix
    property var filterSuffixes: []   // optional, one suffix for each name filter
    property url suggestedFile        // offered once, by the next open()
    property url selectedFile         // the answer, set before accepted()
    property string dialogName
    property var live: null
    signal accepted()
    signal rejected()
    visible: false

    function open() {
        close()
        const suggested = suggestedFile.toString()
        suggestedFile = ""
        live = maker.createObject(root, suggested ? {selectedFile: suggested} : {})
        live.open()
    }
    function close() {
        if (!live) return
        const old = live
        live = null
        old.close()
        old.destroy()
    }
    Component {
        id: maker
        FileDialog {
            id: dialog
            objectName: root.dialogName
            title: root.title
            fileMode: FileDialog.SaveFile
            nameFilters: root.nameFilters
            defaultSuffix: root.filterSuffixes[selectedNameFilter.index] ?? root.defaultSuffix
            onAccepted: {
                if (root.live !== dialog) return
                root.selectedFile = selectedFile
                root.live = null
                root.accepted()
                destroy()
            }
            onRejected: {
                if (root.live !== dialog) return
                root.live = null
                root.rejected()
                destroy()
            }
        }
    }
}
