import QtQuick
import QtQuick.Layouts
import "ui"
import Omaimage

// Thumbnail with the viewport outlined; zoom entry and view actions.
Item {
    id: panel
    property Item canvas: null
    implicitHeight: navigatorLayout.implicitHeight + Theme.s3 * 2
    RowLayout {
        id: navigatorLayout
        anchors.fill: parent
        anchors.margins: Theme.s3
        spacing: Theme.s3
        Rectangle {
            Layout.fillWidth: true; Layout.fillHeight: true
            color: Theme.windowBg
            radius: Theme.rControl
            border.width: Theme.hairline; border.color: Theme.border
            NavigatorView {
                anchors.fill: parent; anchors.margins: 3
                canvas: panel.canvas
                frameColor: Theme.accent
            }
            EmptyState {
                visible: !(panel.canvas && panel.canvas.hasImage)
                anchors.centerIn: parent
                description: qsTr("No document")
            }
        }
        ColumnLayout {
            Layout.fillWidth: false
            Layout.preferredWidth: 100
            Layout.maximumWidth: 100
            Layout.fillHeight: true
            spacing: Theme.s2
            Text { text: qsTr("Zoom"); font.family: Theme.fontFamily; font.pixelSize: Theme.fsLabel; color: Theme.textSecondary }
            ValueField {
                Layout.fillWidth: true
                label: qsTr("Zoom")
                enabled: panel.canvas && panel.canvas.hasImage
                from: 1.5625; to: 6400; decimals: 0; suffix: "%"; step: 1
                value: panel.canvas ? panel.canvas.zoom * 100 : 100
                onEdited: (v) => panel.canvas.zoom = v / 100
            }
            Row {
                spacing: Theme.s1
                IconButton { iconName: "maximize"; text: qsTr("Fit on Screen"); shortcut: "Ctrl+0"; flat: false; enabled: panel.canvas && panel.canvas.hasImage; onClicked: panel.canvas.zoomFit() }
                IconButton { iconName: "square"; text: qsTr("100%"); shortcut: "Ctrl+1"; flat: false; enabled: panel.canvas && panel.canvas.hasImage; onClicked: panel.canvas.zoomActual() }
                IconButton { iconName: "locate-fixed"; text: qsTr("Centre the view"); flat: false; enabled: panel.canvas && panel.canvas.hasImage
                    onClicked: panel.canvas.centerOn(panel.canvas.imageWidth / 2, panel.canvas.imageHeight / 2) }
            }
            Item { Layout.fillHeight: true }
        }
    }
}
