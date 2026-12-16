import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Layouts
import QtQuick.Dialogs
import "ui"

C.Popup {
    id: dlg
    objectName: "localAiSetup"
    modal: true
    focus: true
    dim: true
    closePolicy: C.Popup.CloseOnEscape
    padding: 20
    width: Math.min(660, parent ? parent.width - 24 : 660)
    height: Math.min(samPage && (AiSetup.busy || installed) ? 254 : 492,
                     parent ? parent.height - 24 : 492)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    background: Rectangle {
        color: Theme.panelBg
        radius: 8
        border.color: Theme.borderStrong
    }

    property bool welcome: false
    property bool samPage: false
    property bool startingModel: false
    property bool statusDismissed: false
    property url folder: ""
    readonly property bool fromFolder: folder.toString().length > 0
    readonly property bool missing: AiSetup.sam.state === "missing"
    readonly property bool installed: AiSetup.sam.state === "installed"
    readonly property bool pending: Assist.models.some(m => m.pending)
    readonly property string device: cpu.checked ? "CPU" : AiSetup.sam.backend || ""
    readonly property int space: (cpu.checked ? AiSetup.sam.cpuSpace : AiSetup.sam.space) || 0

    function show(firstRun, samOnly = false) {
        welcome = firstRun
        samPage = samOnly || AiSetup.busy
        if (!AiSetup.busy) {
            folder = ""
            cpu.checked = false
            AiSetup.refresh()
        }
        if (!samPage) refreshModels()
        open()
        done.forceActiveFocus()
    }
    function refreshModels() {
        if (!Assist.running && !Assist.searching) Assist.discover()
    }
    Connections {
        target: Assist
        function onCatalogChanged() {
            if (!Assist.searching) dlg.startingModel = false
        }
    }
    Connections {
        target: AiSetup
        function onChanged() { dlg.statusDismissed = false }
        function onCompleted(success) {
            if (success && dlg.visible && dlg.samPage) {
                dlg.samPage = false
                dlg.refreshModels()
                done.forceActiveFocus()
            }
        }
    }
    onClosed: token.text = ""
    onFolderChanged: statusDismissed = true
    onSamPageChanged: {
        token.text = ""
        scroll.contentItem.contentY = 0
    }
    FolderDialog {
        id: localFiles
        title: qsTr("Choose the folder containing the SAM 3 model files")
        onAccepted: {
            token.text = ""
            dlg.folder = selectedFolder
        }
    }
    Timer {
        interval: 4000
        repeat: true
        running: dlg.visible && !dlg.samPage && dlg.pending
        onTriggered: dlg.refreshModels()
    }
    component Caption: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fsControl
        color: Theme.textSecondary
    }
    component Heading: Caption {
        font.weight: Theme.wHeading
        color: Theme.textPrimary
    }
    component Rule: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.border
    }
    contentItem: ColumnLayout {
        Component.onCompleted: parent.Accessible.name = Qt.binding(function() { return setupTitle.text })
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            Heading {
                id: setupTitle
                font.pixelSize: Theme.fsTitle + 2
                text: dlg.samPage ? qsTr("Set Up SAM 3") : qsTr("Local AI Setup")
            }
            DlgButton {
                objectName: "samBack"
                tooltip: qsTr("Return to the list of included and optional AI tools.")
                visible: dlg.samPage
                label: qsTr("All AI Tools")
                onClicked: { dlg.samPage = false; dlg.refreshModels() }
            }
            DlgButton {
                objectName: "setupRefresh"
                tooltip: qsTr("Check this computer for installed models and available downloads.")
                visible: !dlg.samPage
                label: qsTr("Refresh")
                enabled: !AiSetup.busy && !AiSetup.inspecting && !Assist.searching && !Assist.running
                onClicked: { AiSetup.refresh(); dlg.refreshModels() }
            }
        }
        C.ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth
            C.ScrollBar.horizontal.policy: C.ScrollBar.AlwaysOff
            ColumnLayout {
                width: scroll.availableWidth - 12
                spacing: 13
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: !dlg.samPage
                    spacing: 13
                    Caption {
                        text: dlg.welcome
                            ? qsTr("OmaImage is ready. Choose any extra tools now or come back later from Help → Local AI Setup.")
                            : qsTr("Choose which models to install on this computer. Your images stay local.")
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: included.implicitHeight + 24
                        color: Theme.panelRaised
                        radius: 5
                        ColumnLayout {
                            id: included
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 4
                            Heading {
                                color: AiSetup.bundled ? Theme.success : Theme.warning
                                text: AiSetup.bundled ? qsTr("Included · Ready offline") : qsTr("Some built-in AI files are missing")
                            }
                            Caption {
                                text: AiSetup.bundled
                                    ? qsTr("Subject, sky, people and object selection, AI Fill, AI Upscale and AI Extend with LaMa.")
                                    : qsTr("Reinstall OmaImage to restore the built-in models.")
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Heading { text: qsTr("SAM 3 · Select by description") }
                            Caption {
                                text: AiSetup.inspecting ? qsTr("Checking this computer…")
                                    : dlg.installed ? qsTr("Installed. Use text, clicks or boxes in Select → Object.")
                                    : dlg.missing ? qsTr("Requires model access approval. The model is 3.44 GB plus its runtime.")
                                    : AiSetup.sam.state === "incomplete" ? qsTr("Incomplete installation. Check the model folder before trying again.")
                                    : qsTr("Could not check SAM 3.")
                            }
                        }
                        DlgButton {
                            objectName: "setupSam"
                            tooltip: dlg.installed ? qsTr("Check the installed SAM 3 files without downloading the model.")
                                      : qsTr("Review access, storage and runtime requirements before installing SAM 3.")
                            visible: dlg.missing || dlg.installed
                            enabled: !AiSetup.busy
                            label: dlg.installed ? qsTr("Verify") : qsTr("Set Up SAM 3…")
                            onClicked: {
                                if (dlg.installed) AiSetup.verify()
                                else dlg.samPage = true
                            }
                        }
                    }
                    Rule {}
                    Heading { text: qsTr("Image generation") }
                    Caption {
                        visible: text.length > 0
                        text: dlg.startingModel ? qsTr("Starting setup in the model manager…")
                            : dlg.pending ? qsTr("Your model is being installed. You can keep editing during the download.")
                            : Assist.catalogMessage || (!Assist.models.length
                              ? (Assist.searching ? qsTr("Finding compatible models…") : qsTr("No compatible image models found."))
                              : Assist.models.every(m => m.installed)
                                ? qsTr("Choose File → Generate Image to try an installed model.")
                                : qsTr("The model manager installs the model and its runtime. It may ask for permission to install system packages."))
                    }
                    Repeater {
                        model: Assist.models
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 12
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 3
                                Heading { text: modelData.name }
                                Caption {
                                    color: modelData.failed ? Theme.warning : Theme.textSecondary
                                    text: modelData.failed ? qsTr("Installation failed. Check disk space and the model manager, then retry.")
                                          : (modelData.edit ? qsTr("Generate, edit and extend") : qsTr("Generate images"))
                                            + " · GPU"
                                }
                            }
                            Heading {
                                Layout.fillWidth: false
                                visible: modelData.installed || !!modelData.pending
                                color: modelData.installed ? Theme.success : Theme.accent
                                text: modelData.installed ? qsTr("Installed")
                                    : modelData.percent === undefined ? qsTr("Installing…")
                                    : qsTr("Installing · %1%").arg(modelData.percent)
                            }
                            DlgButton {
                                objectName: "setupInstall-" + modelData.id
                                tooltip: qsTr("Request this model from the model manager. Refresh to check progress.")
                                visible: !modelData.installed && !modelData.pending
                                enabled: !Assist.searching && !Assist.running && !dlg.pending
                                label: modelData.failed ? qsTr("Retry") : modelData.gib ? qsTr("Install %1 GiB").arg(modelData.gib) : qsTr("Install")
                                onClicked: {
                                    dlg.startingModel = true
                                    Assist.discover(modelData.id)
                                }
                            }
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: dlg.samPage
                    spacing: 13
                    Caption {
                        text: AiSetup.inspecting ? qsTr("Checking this computer…")
                            : dlg.installed ? qsTr("SAM 3 is installed. Use text, clicks or boxes in Select → Object.")
                            : AiSetup.sam.state === "incomplete" ? qsTr("Check your existing SAM 3 model folder. Setup leaves existing files in place.")
                            : AiSetup.busy ? qsTr("You can keep editing while setup runs. Leave OmaImage open until it finishes.")
                            : dlg.fromFolder ? qsTr("OmaImage will check and copy the model files. Setup may still need to download the runtime.")
                            : qsTr("Use your own account at huggingface.co. Once installed, SAM 3 works offline.")
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 13
                        visible: dlg.missing && !AiSetup.busy
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            visible: !dlg.fromFolder
                            ColumnLayout {
                                Layout.fillWidth: true
                                Heading { text: qsTr("1. Request access") }
                                Caption { text: qsTr("Sign in on the model page, review and accept the terms, then request access. Return here once approved.") }
                            }
                            DlgButton {
                                objectName: "samAccess"
                                tooltip: qsTr("Open the SAM 3 model page to review the terms and request access.")
                                label: qsTr("Open SAM 3 Page")
                                onClicked: Qt.openUrlExternally("https://huggingface.co/facebook/sam3")
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            visible: !dlg.fromFolder
                            ColumnLayout {
                                Layout.fillWidth: true
                                Heading { text: qsTr("2. Connect your account") }
                                Caption {
                                    text: AiSetup.sam.saved
                                        ? qsTr("Leave the field blank to use your saved login, or paste another read token for this installation.")
                                        : qsTr("Create a read token for facebook/sam3 and paste it below. OmaImage only uses it for this installation.")
                                }
                            }
                            DlgButton {
                                objectName: "samCreateToken"
                                tooltip: qsTr("Open huggingface.co token settings. Use a read token from the account with approved access.")
                                label: qsTr("Create Read Token")
                                onClicked: Qt.openUrlExternally("https://huggingface.co/settings/tokens/new?tokenType=fineGrained&displayName=OmaImage%20SAM%203&repos=model%3Afacebook%2Fsam3&repoPermissions=repo.content.read")
                            }
                        }
                        EntryField {
                            id: token
                            objectName: "samToken"
                            Layout.fillWidth: true
                            visible: !dlg.fromFolder
                            echoMode: TextInput.Password
                            passwordMaskDelay: 0
                            inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                            maximumLength: 4096
                            onTextEdited: dlg.statusDismissed = true
                            placeholderText: AiSetup.sam.saved ? qsTr("Use saved login") : qsTr("Paste a read token")
                            Accessible.name: qsTr("Model access token")
                            color: Theme.textPrimary
                            placeholderTextColor: Theme.textSecondary
                            background: Rectangle {
                                color: Theme.controlBg
                                radius: Theme.rControl
                                border.color: token.activeFocus ? Theme.accent : Theme.borderStrong
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Caption {
                                id: sourceName
                                text: dlg.fromFolder ? decodeURIComponent(dlg.folder.toString().replace(/^file:\/\//, "")) : qsTr("Already have the model files?")
                                elide: Text.ElideMiddle
                                wrapMode: Text.NoWrap
                                HoverHandler { id: hoverSource }
                                Tooltip {
                                    visible: hoverSource.hovered && sourceName.truncated
                                    text: sourceName.text
                                }
                            }
                            DlgButton {
                                objectName: "samLocal"
                                tooltip: qsTr("Choose a folder containing the approved SAM 3 model files. The runtime may still need a download.")
                                label: dlg.fromFolder ? qsTr("Change Folder…") : qsTr("Choose Folder…")
                                onClicked: localFiles.open()
                            }
                            DlgButton {
                                visible: dlg.fromFolder
                                label: qsTr("Use Download")
                                tooltip: qsTr("Switch from local model files to a download from huggingface.co.")
                                onClicked: dlg.folder = ""
                            }
                        }
                        Rule {}
                        RowLayout {
                            Layout.fillWidth: true
                            Heading { text: qsTr("Runtime · %1").arg(dlg.device) }
                            Toggle {
                                id: cpu
                                objectName: "samUseCpu"
                                visible: AiSetup.sam.backend !== "CPU"
                                label: qsTr("Use CPU only")
                                tooltip: qsTr("Install the smaller CPU runtime. Selection may be slower.")
                            }
                        }
                        Caption {
                            color: !AiSetup.sam.uv || AiSetup.sam.free < dlg.space ? Theme.warning : Theme.textSecondary
                            text: !AiSetup.sam.uv ? qsTr("SAM 3 requires uv. Install the Arch package uv, then refresh setup.")
                                : (dlg.fromFolder ? "" : qsTr("3.44 GB model download plus runtime. "))
                                  + qsTr("Allow about %1 GiB plus cache. %2 GiB free.").arg(dlg.space).arg(AiSetup.sam.free || 0)
                        }
                    }
                }
            }
        }
        Caption {
            objectName: "setupStatus"
            visible: text.length > 0 && !dlg.statusDismissed
            color: AiSetup.problem ? Theme.warning : AiSetup.busy ? Theme.textPrimary : Theme.success
            text: AiSetup.stopping ? qsTr("Stopping…") : AiSetup.problem || AiSetup.message
        }
        C.ProgressBar { visible: AiSetup.busy; indeterminate: visible; Layout.fillWidth: true }
        Rule {}
        RowLayout {
            Layout.fillWidth: true
            DlgButton {
                objectName: "samStop"
                tooltip: qsTr("Stop this SAM 3 setup operation.")
                visible: AiSetup.busy
                enabled: !AiSetup.stopping
                label: qsTr("Stop")
                onClicked: AiSetup.cancel()
            }
            Item { Layout.fillWidth: true }
            DlgButton {
                id: done
                objectName: "setupContinue"
                tooltip: AiSetup.busy ? qsTr("Keep setup running while you work. Reopen Help → Local AI Setup to check progress.")
                          : qsTr("Return to the editor. You can install optional models later from Help → Local AI Setup.")
                label: AiSetup.busy ? qsTr("Hide") : dlg.welcome ? qsTr("Continue to Editor") : qsTr("Done")
                primary: !dlg.samPage || !dlg.missing
                onClicked: dlg.close()
            }
            DlgButton {
                objectName: "samInstall"
                tooltip: !AiSetup.sam.uv ? qsTr("SAM 3 setup needs uv. Install it and reopen Local AI Setup.")
                          : dlg.fromFolder ? qsTr("Check the model files in this folder and install the runtime for your account.")
                          : qsTr("Download SAM 3 for this user. Use an approved login or read token.")
                visible: dlg.samPage && dlg.missing && !AiSetup.busy
                enabled: !!AiSetup.sam.uv && (dlg.fromFolder || !!AiSetup.sam.saved || token.text.trim().length > 0)
                label: dlg.fromFolder ? qsTr("Install from Folder") : qsTr("Download and Install")
                primary: true
                onClicked: {
                    AiSetup.install(token.text, dlg.folder, cpu.checked)
                    token.text = ""
                }
            }
        }
    }
}
