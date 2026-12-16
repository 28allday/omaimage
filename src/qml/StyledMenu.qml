import QtQuick
import QtQuick.Controls.Basic as C
import "ui"

// Dropdown menu in the Oma chrome; entries are SMenuItems (declared items
// do not pick up a Menu's delegate, so the delegate here only styles
// submenu titles).
C.Menu {
    id: m
    // Fit the label and shortcut together. Recent files and user presets
    // can be arbitrarily long, so keep an upper bound on the popup.
    implicitWidth: {
        let widest = 236
        for (let i = 0; i < count; ++i) {
            const row = itemAt(i)
            if (row) widest = Math.max(widest, row.implicitWidth)
        }
        const window = parent && parent.Window.window
        return Math.min(480, widest + leftPadding + rightPadding,
                        window ? window.width - 2 * Theme.s1 : 480)
    }
    // Separators are shorter than commands. Count their actual heights so
    // the initial view of a tall menu ends on a complete row.
    implicitHeight: {
        const window = parent && parent.Window.window
        const natural = implicitContentHeight + topPadding + bottomPadding
        if (!window || natural <= window.height - 2 * Theme.s1) return natural
        let used = topPadding + bottomPadding
        for (let i = 0; i < count; ++i) {
            const row = itemAt(i)
            if (!row) continue
            if (used + row.implicitHeight > window.height - 2 * Theme.s1) break
            used += row.implicitHeight
        }
        return used
    }
    contentItem: ListView {
        implicitHeight: contentHeight
        model: m.contentModel
        currentIndex: m.currentIndex
        clip: true
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        C.ScrollBar.vertical: ScrollBar {
            policy: m.contentItem.interactive ? C.ScrollBar.AlwaysOn : C.ScrollBar.AlwaysOff
        }
    }
    delegate: SMenuItem {}
    background: Rectangle {
        color: Theme.panelRaised
        border.width: Theme.hairline
        border.color: Theme.border
        radius: Theme.rMenu
    }
    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.dFast; easing.type: Theme.easing }
    }
}
