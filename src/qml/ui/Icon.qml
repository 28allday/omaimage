import QtQuick

Item {
    id: root

    // Lucide icon name, e.g. "scissors". No path, no extension.
    property string name: ""
    property color color: Theme.textSecondary
    property int size: Theme.szIcon

    implicitWidth: size
    implicitHeight: size

    // Lucide draws on a 24 grid at stroke 2, which would render as a 1.33 px
    // stroke at 16 px. 2.25 on that grid is the 1.5 px the brief asks for.
    readonly property real strokeWidth: 2.25

    readonly property string shape: Icons.shapes[name] !== undefined
                                    ? Icons.shapes[name] : ""

    Image {
        anchors.fill: parent
        visible: root.shape !== ""
        smooth: true
        fillMode: Image.PreserveAspectFit

        // Rasterise at device pixels so strokes stay crisp on a hidpi output.
        sourceSize.width: root.size * Theme.iconPixelRatio
        sourceSize.height: root.size * Theme.iconPixelRatio

        source: root.shape === "" ? "" :
            "data:image/svg+xml;utf8," + encodeURIComponent(
                '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"'
                + ' fill="none" stroke="' + root.color
                + '" stroke-width="' + root.strokeWidth
                + '" stroke-linecap="round" stroke-linejoin="round">'
                + root.shape + '</svg>')
    }
}
