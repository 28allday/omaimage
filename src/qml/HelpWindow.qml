import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import "ui"

// The manual, in a window of its own so it can stay open beside the work.
// The list on the left searches every word of every topic; the page on the
// right is what the topic says, with the tool's own shortcut as it is bound
// right now. Content comes from HelpBook.qml, which installs with the
// program.
Window {
    id: help
    objectName: "helpWindow"
    // A transient window inherits the editor's shortcut context. Give Help
    // its own so typing here cannot run canvas tools or close a document.
    transientParent: null
    width: 940; height: 680
    minimumWidth: 520; minimumHeight: 380
    color: Theme.windowBg
    title: qsTr("%1 Help").arg(Theme.appName)
    signal closed()

    // Which topic is showing, as an index into HelpBook.allTopics.
    property int topic: 0
    readonly property var current: HelpBook.allTopics[Math.max(0, Math.min(topic, HelpBook.allTopics.length - 1))]

    property var findShortcut: StandardKey.Find
    property string toolShortcut: current.tool >= 0 ? Tools.key(current.tool) : ""
    function searchHelp() { show(); search.focusInput(true) }
    function show() { visible = true; raise(); requestActivate() }
    // Open at the page for a tool, falling back to the first page.
    function showTool(tool) {
        const found = HelpBook.topicForTool(tool)
        search.text = ""
        topic = Math.max(0, found)
        Qt.callLater(revealPage)
        show()
    }
    function showTitle(name) {
        for (let i = 0; i < HelpBook.allTopics.length; ++i)
            if (HelpBook.allTopics[i].title === name) { search.text = ""; topic = i; break }
        Qt.callLater(revealPage)
        show()
    }

    onClosing: (close) => { close.accepted = true; help.closed() }

    // A window of its own needs its own way out: the manual answers Escape
    // and Ctrl+W itself, because the main window's shortcuts only fire
    // while the main window is the active one.
    Shortcut { sequences: [StandardKey.Cancel]; onActivated: help.close() }
    Shortcut { sequences: [StandardKey.Close]; onActivated: help.close() }
    Shortcut { sequences: [help.findShortcut]; onActivated: help.searchHelp() }

    function toolsWithoutPage() {
        const out = []
        for (const e of Tools.list) if (HelpBook.topicForTool(e.tool) < 0) out.push(e.name)
        for (const e of Tools.extra) if (HelpBook.topicForTool(e.tool) < 0) out.push(e.name)
        return out
    }
    function toolsWithoutHint() {
        const out = []
        for (const e of Tools.list) if (e.hint === undefined || e.hint === "") out.push(e.name)
        for (const e of Tools.extra) if (e.hint === undefined || e.hint === "") out.push(e.name)
        return out
    }
    function titleForTool(tool) {
        const i = HelpBook.topicForTool(tool)
        return i < 0 ? "" : HelpBook.allTopics[i].title
    }
    function pageCount() { return HelpBook.allTopics.length }

    readonly property bool filtering: search.text.trim().length > 0
    readonly property var matches: HelpBook.search(search.text)
    readonly property int position: matches.indexOf(topic)
    onMatchesChanged: {
        if (filtering && matches.length) topic = matches[0]
        Qt.callLater(revealPage)
    }
    onTopicChanged: Qt.callLater(revealPage)
    function revealPage() {
        pageScroll.contentItem.contentY = 0
        if (list.currentIndex >= 0) list.positionViewAtIndex(list.currentIndex, ListView.Contain)
    }

    // Headings belong to the unfiltered contents, not the search ranking.
    readonly property var rows: {
        const out = []
        let section = ""
        for (const i of matches) {
            const t = HelpBook.allTopics[i]
            if (!filtering && t.section !== section) { section = t.section; out.push({ heading: section, index: -1 }) }
            out.push({ heading: "", index: i, title: t.title })
        }
        return out
    }

    GridLayout {
        anchors.fill: parent
        columns: 3
        columnSpacing: 0
        rowSpacing: 0

        // ---- the list ----
        Rectangle {
            Layout.rowSpan: 2
            Layout.fillHeight: true
            Layout.preferredWidth: Math.min(270, Math.round(help.width * 0.34))
            Layout.minimumWidth: 164
            color: Theme.panelBg
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.s2
                spacing: Theme.s2
                SearchField {
                    id: search
                    objectName: "helpSearch"
                    tooltip: qsTr("Search titles, instructions and examples. Clear the search to browse every page.")
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    live: false
                    onAccepted: if (help.matches.length) { help.topic = help.matches[0]; help.revealPage() }
                    placeholder: qsTr("Search the manual…")
                }
                C.ScrollView {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    clip: true
                    ListView {
                        id: list
                        objectName: "helpTopicList"
                        model: help.rows
                        currentIndex: help.rows.findIndex(row => row.index === help.topic)
                        keyNavigationEnabled: false
                        boundsBehavior: Flickable.StopAtBounds
                        delegate: Item {
                            required property var modelData
                            width: list.width - Theme.s2
                            height: modelData.heading !== "" ? headingText.implicitHeight + Theme.s3
                                    : Math.max(Theme.hRow + 2, titleText.implicitHeight + Theme.s2)
                            Text {
                                id: headingText
                                visible: parent.modelData.heading !== ""
                                anchors.left: parent.left; anchors.leftMargin: Theme.s1
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom; anchors.bottomMargin: 2
                                text: parent.modelData.heading
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                color: Theme.textMuted
                                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                                font.weight: Theme.wHeading
                            }
                            Rectangle {
                                visible: parent.modelData.heading === ""
                                anchors.fill: parent; anchors.margins: 1
                                radius: Theme.rControl
                                readonly property bool chosen: parent.modelData.index === help.topic
                                color: chosen ? Theme.accent
                                     : rowHover.hovered ? Theme.hovered(Theme.panelBg) : "transparent"
                                Text {
                                    id: titleText
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.s2; anchors.rightMargin: Theme.s2
                                    verticalAlignment: Text.AlignVCenter
                                    text: parent.parent.modelData.title !== undefined ? parent.parent.modelData.title : ""
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    color: parent.chosen ? Theme.accentText : Theme.textSecondary
                                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                                }
                                HoverHandler { id: rowHover }
                                TapHandler { onTapped: help.topic = parent.parent.modelData.index }
                            }
                        }
                    }
                }
            }
        }
        Rectangle { Layout.rowSpan: 2; Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }

        // ---- the page ----
        C.ScrollView {
            id: pageScroll
            objectName: "helpPage"
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.minimumWidth: 0
            contentWidth: availableWidth
            C.ScrollBar.horizontal.policy: C.ScrollBar.AlwaysOff
            clip: true
            background: Item {
                Text {
                    objectName: "helpNoResults"
                    visible: help.matches.length === 0
                    anchors.centerIn: parent
                    width: parent.width - 2 * Theme.s4
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
                    text: qsTr("No matching pages. Try fewer words or clear the search to browse the manual.")
                }
            }
            ColumnLayout {
                id: page
                visible: help.position >= 0
                width: pageScroll.availableWidth
                spacing: Theme.s3

                Item { Layout.preferredHeight: Theme.s2 }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4
                    spacing: Theme.s3
                    Icon {
                        visible: help.current.tool >= 0
                        name: help.current.tool >= 0 ? Tools.icon(help.current.tool) : "info"
                        size: 22
                        color: Theme.accent
                    }
                    Text {
                        objectName: "helpTitle"
                        Layout.fillWidth: true
                        text: help.current.title
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: Theme.textPrimary
                        font.family: Theme.fontFamily; font.pixelSize: Theme.fsTitle
                        font.weight: Theme.wHeading
                    }
                    Rectangle {
                        visible: help.current.tool >= 0 && help.toolShortcut !== ""
                        implicitWidth: keyText.implicitWidth + Theme.s3 * 2
                        implicitHeight: Theme.hControl
                        radius: Theme.rControl
                        color: Theme.controlBg
                        border.width: Theme.hairline; border.color: Theme.border
                        Text {
                            id: keyText
                            anchors.centerIn: parent
                            text: help.toolShortcut
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4
                    text: help.current.summary
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
                }

                // how to use it
                ColumnLayout {
                    visible: help.current.steps.length > 0
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4
                    spacing: Theme.s2
                    Text {
                        text: qsTr("How to use it")
                        color: Theme.textPrimary
                        font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
                        font.weight: Theme.wHeading
                    }
                    Repeater {
                        model: help.current.steps
                        delegate: RowLayout {
                            required property string modelData
                            required property int index
                            Layout.fillWidth: true
                            spacing: Theme.s2
                            Text {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 18
                                text: (index + 1) + "."
                                color: Theme.textMuted
                                font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
                            }
                            Text {
                                Layout.fillWidth: true
                                text: modelData
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                color: Theme.textSecondary
                                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                            }
                        }
                    }
                }

                // a worked example
                Rectangle {
                    visible: help.current.example !== null
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4
                    Layout.preferredHeight: exampleBody.implicitHeight + Theme.s3 * 2
                    radius: Theme.rPanel
                    color: Theme.panelBg
                    border.width: Theme.hairline; border.color: Theme.border
                    ColumnLayout {
                        id: exampleBody
                        anchors.left: parent.left; anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.s3
                        spacing: Theme.s2
                        Text {
                            text: help.current.example ? help.current.example.title : ""
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                            color: Theme.accent
                            font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                            font.weight: Theme.wHeading
                        }
                        Repeater {
                            model: help.current.example ? help.current.example.steps : []
                            delegate: RowLayout {
                                required property string modelData
                                required property int index
                                Layout.fillWidth: true
                                spacing: Theme.s2
                                Text {
                                    Layout.alignment: Qt.AlignTop
                                    Layout.preferredWidth: 18
                                    text: (index + 1) + "."
                                    color: Theme.textMuted
                                    font.family: Theme.monoFamily; font.pixelSize: Theme.fsLabel
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                                }
                            }
                        }
                    }
                }

                // tips
                ColumnLayout {
                    visible: help.current.tips.length > 0
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4
                    spacing: Theme.s2
                    Text {
                        text: qsTr("Worth knowing")
                        color: Theme.textPrimary
                        font.family: Theme.fontFamily; font.pixelSize: Theme.fsBase
                        font.weight: Theme.wHeading
                    }
                    Repeater {
                        model: help.current.tips
                        delegate: RowLayout {
                            required property string modelData
                            Layout.fillWidth: true
                            spacing: Theme.s2
                            Text {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 18
                                text: "•"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                            }
                            Text {
                                Layout.fillWidth: true
                                text: modelData
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                color: Theme.textMuted
                                font.family: Theme.fontFamily; font.pixelSize: Theme.fsControl
                            }
                        }
                    }
                }

                Item { Layout.preferredHeight: Theme.s4 }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.s2
            spacing: Theme.s2
            DlgButton {
                objectName: "helpPrevious"
                label: qsTr("Previous")
                enabled: help.position > 0
                onClicked: help.topic = help.matches[help.position - 1]
            }
            DlgButton {
                objectName: "helpNext"
                label: qsTr("Next")
                enabled: help.position >= 0 && help.position + 1 < help.matches.length
                onClicked: help.topic = help.matches[help.position + 1]
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                horizontalAlignment: Text.AlignHCenter
                text: (help.filtering ? qsTr("Result %1 of %2") : qsTr("Page %1 of %2"))
                        .arg(help.position + 1).arg(help.matches.length)
                color: Theme.textMuted
                font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel
                wrapMode: Text.Wrap
            }
            DlgButton {
                objectName: "helpClose"
                label: qsTr("Close")
                tooltip: qsTr("Close the manual.")
                tooltipShortcut: "Esc"
                onClicked: help.close()
            }
        }
    }
}
