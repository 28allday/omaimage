import QtQuick
import QtQuick.Window
import Omaimage 1.0
import "ui"

// A second window on the active document: a reference view for another
// monitor. It follows whichever tab is active, keeps its own zoom and pan,
// and takes no tool input (drag pans, the wheel zooms).
Window {
    id: refWin
    width: 800; height: 600
    minimumWidth: 240; minimumHeight: 180
    color: Theme.windowBg
    title: (Engine.docCount > 0 ? Engine.docTitle(Engine.currentDoc) + " — " : "") + qsTr("Reference view")
    signal closed()

    CanvasView {
        id: view
        objectName: "referenceWindowCanvas"
        anchors.fill: parent
        reference: true
        pasteboard: Theme.pasteboard
        pathColor: Theme.accent
        checkerSize: Engine.prefCheckerSize
        checkerTone: Engine.prefCheckerTone
        Component.onCompleted: reloadImage()
        Connections {
            target: Engine
            function onImageChanged() { view.reloadImage() }
            function onImageResized() { view.reloadImage() }
            function onDirtyRegion(x, y, w, h) { view.updateRegion(x, y, w, h) }
        }
    }
    Text {
        anchors.left: parent.left; anchors.bottom: parent.bottom; anchors.margins: 8
        text: qsTr("Follows the active document · drag pans · wheel zooms")
        color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
    }
    onClosing: (close) => { close.accepted = true; refWin.closed() }
}
