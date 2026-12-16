import QtQuick
import QtQuick.Controls.Basic as C
import "ui"

// Honour a panel's minimum useful height even in a short split or floating
// window. Panels with their own scrolling need no extra scroll range.
Flickable {
    id: viewport
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentWidth: width
    readonly property Item activePanel: contentItem.visibleChildren[0] || null
    contentHeight: Math.max(height, activePanel ? activePanel.implicitHeight : 0)
    interactive: contentHeight > height
    onActivePanelChanged: contentY = 0
    C.ScrollBar.vertical: ScrollBar {}

    // Tab can reach a control below the visible part of a short panel.
    function revealFocus() {
        const win = Window.window
        const field = win && win.activeFocusItem
        if (!field || !activePanel) return
        let ancestor = field
        while (ancestor && ancestor !== activePanel) ancestor = ancestor.parent
        if (!ancestor) return
        // Properties and Tool Options have their own scrolling forms.
        // Reveal from the innermost form out to the panel's viewport.
        for (let view = field.parent; view; view = view.parent) {
            if (view instanceof Flickable && view.contentHeight > view.height && view.height > 0) {
                const y = field.mapToItem(view.contentItem, 0, 0).y
                if (y < view.contentY) view.contentY = Math.max(view.originY, y)
                else if (y + field.height > view.contentY + view.height)
                    view.contentY = Math.min(view.originY + view.contentHeight - view.height,
                                             y + field.height - view.height)
            }
            if (view === viewport) break
        }
    }
    Connections {
        target: viewport.Window.window
        enabled: viewport.visible && !!viewport.activePanel
        function onActiveFocusItemChanged() { Qt.callLater(viewport.revealFocus) }
    }
}
