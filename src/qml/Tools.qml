pragma Singleton
import QtQuick

// The tool table: ids mirror OmaTool in the bridge, the grid order is the
// ToolGrid's, and every cell carries its own shortcut and tooltip. A cell
// with tool -1 is a documented gap — it draws disabled and its tooltip
// says why, per the brief.
QtObject {
    readonly property int toolBrush:    0
    readonly property int toolEraser:   1
    readonly property int toolPicker:   2
    readonly property int toolPencil:   3
    readonly property int toolAirbrush: 4
    readonly property int toolSmudge:   5
    readonly property int toolClone:    6
    readonly property int toolRectSelect: 7   // tool-stack only
    readonly property int toolMove:       8   // tool-stack only
    readonly property int toolEllipseSelect: 9 // tool-stack only
    readonly property int toolLasso:        10 // tool-stack only
    readonly property int toolCrop:         11 // tool-stack only
    readonly property int toolTransform:    12 // tool-stack only (Ctrl+T)
    readonly property int toolScale:        13 // tool-stack only
    readonly property int toolRotate:       14 // tool-stack only
    readonly property int toolPerspective:  15 // tool-stack only
    readonly property int toolBucket:       16 // bridge click tool, both paths
    readonly property int toolGradient:     17 // bridge drag tool, both paths
    readonly property int toolText:         18 // bridge click tool, both paths
    readonly property int toolShape:        19 // bridge drag tool, both paths
    readonly property int toolPen:          20 // bridge click/drag tool, both paths
    readonly property int toolRotateView:   21 // view-only: the canvas turns, the engine never hears
    readonly property int toolInk:          27 // ink nib, direct path
    readonly property int toolHandle:       28 // handle transform, tool-stack only
    readonly property int toolPClone:       29 // perspective clone, tool-stack only
    readonly property int toolWarp:         30 // warp transform, tool-stack only
    readonly property int toolHeal:     22
    readonly property int toolDodge:    23
    readonly property int toolConvolve: 24
    readonly property int toolMeasure:  25 // view-only: a ruler line, readouts in the options bar
    readonly property int toolFgSelect: 26 // tool-stack only: outline → paint → preview → Select
    readonly property int toolHand: 31
    readonly property int toolZoom: 32
    readonly property int toolWand: 33
    readonly property int toolQuickSelect: 34
    readonly property int toolObjectSelect: 35
    readonly property int toolRemove: 36
    readonly property int toolMagnetic: 37
    readonly property int toolPatch: 38
    readonly property int toolAwareMove: 39
    readonly property int toolExtend: 40
    readonly property int toolHistoryBrush: 41
    readonly property int toolPatternStamp: 42
    readonly property int toolSponge: 43
    readonly property int toolBackgroundEraser: 44
    readonly property int toolMagicEraser: 45
    readonly property int toolRedEye: 46
    readonly property int toolRow: 47
    readonly property int toolColumn: 48
    readonly property int none: -1

    readonly property string stackReason: qsTr("Needs the tool stack (OMA_TOOL_STACK=1)")
    readonly property string plannedReason: qsTr("Not in this build yet")

    // Grid order: selection and navigation, transform, paint and retouch,
    // fill and content. Four columns, six rows.
    readonly property var list: [
        { tool: 31, icon: "hand", name: qsTr("Hand"), key: "H",
          hint: qsTr("Drag to pan the canvas; Space temporarily pans with any tool") },
        { tool: 32, icon: "zoom-in", name: qsTr("Zoom"), key: "Z",
          hint: qsTr("Click to zoom in at the pointer; Alt-click zooms out") },
        { tool: 8,  icon: "move",           name: qsTr("Move"),               key: "V", stackOnly: true,
          hint: qsTr("Drags the selected layer, or the pixels inside a selection; Shift keeps it straight") },
        { tool: 7,  icon: "square-dashed",  name: qsTr("Rectangle Select"),   key: "M", stackOnly: true, group: [47,48],
          hint: qsTr("Drag a rectangle; Shift adds to the selection, Alt takes away, Ctrl+D drops it") },
        { tool: 9,  icon: "circle-dashed",  name: qsTr("Ellipse Select"),     key: "Shift+M", stackOnly: true,
          hint: qsTr("Drag an ellipse. Choose Fixed Ratio with equal values for a circle.") },
        { tool: 10, icon: "lasso",          name: qsTr("Lasso"),              key: "L", stackOnly: true, group: [37],
          hint: qsTr("Drag an outline; Enter commits, Esc cancels") },
        { tool: 33, icon: "wand", name: qsTr("Magic Wand"), key: "W", group: [34,35],
          hint: qsTr("Click matching colours; Shift adds, Alt subtracts, Shift+Alt intersects. Turn Contiguous off to select matching colours everywhere") },
        { tool: 11, icon: "crop",           name: qsTr("Crop"),               key: "C", stackOnly: true,
          hint: qsTr("Drag; Enter commits, Esc cancels") },
        { tool: 12, icon: "maximize-2",     name: qsTr("Free Transform"),     key: "Ctrl+T", stackOnly: true,
          hint: qsTr("Drag a corner to scale, just outside one to rotate; Enter applies, Esc cancels"),
          group: [13, 14, 15] },
        { tool: 2,  icon: "pipette",        name: qsTr("Color Picker"),       key: "I",
          hint: qsTr("Click to take a colour from the picture; Alt-click does the same while painting") },
        { tool: 21, icon: "rotate-3d",      name: qsTr("Rotate View"),        key: "R",
          hint: qsTr("Drag turns the view, not the pixels; Shift snaps to 15°, Esc cancels the drag. The wheel zooms, Ctrl+0 fits") },
        { tool: 0,  icon: "paintbrush",     name: qsTr("Paintbrush"),         key: "B",
          hint: qsTr("A soft-edged stroke in the foreground colour; the bracket keys resize it"),
          group: [3,41] },
        { tool: 3,  icon: "pencil",         name: qsTr("Pencil"),             key: "Shift+B",
          hint: qsTr("A hard edge with no blending, for pixel work") },
        { tool: 4,  icon: "spray-can",      name: qsTr("Airbrush"),
          hint: qsTr("Colour builds up while you hold still; Rate sets how fast") },
        { tool: 27, icon: "pen",            name: qsTr("Ink"),                key: "K",
          hint: qsTr("A calligraphic nib: pick its shape, aspect and angle in Tool Options") },
        { tool: 1,  icon: "eraser",         name: qsTr("Eraser"),             key: "E", group: [44,45],
          hint: qsTr("Takes paint away; a layer mask is usually the better way to hide something") },
        { tool: 6,  icon: "stamp",          name: qsTr("Clone"),              key: "S", group: [42],
          hint: qsTr("Alt-click sets the source") },
        { tool: 5,  icon: "hand",           name: qsTr("Smudge"),
          hint: qsTr("Pushes colour about as though the paint were still wet") },
        { tool: 29, icon: "scan-line",      name: qsTr("Perspective Clone"), stackOnly: true,
          hint: qsTr("Drag the grid onto a plane, switch Mode to Paint in Tool Options, Ctrl-click the source, then paint: the clone follows the perspective") },
        { tool: 22, icon: "bandage",        name: qsTr("Heal"),               key: "J", group: [36,38,39,40,46],
          hint: qsTr("Alt-click sets the source; paint blends it in") },
        { tool: 23, icon: "contrast",       name: qsTr("Dodge / Burn"),       key: "O", group: [43],
          hint: qsTr("Lightens or darkens; pick the range in Tool Options") },
        { tool: 16, icon: "paint-bucket",   name: qsTr("Bucket Fill"),        key: "Shift+G",
          hint: qsTr("Click fills; Ctrl-click uses the background colour") },
        { tool: 17, icon: "blend",          name: qsTr("Gradient"),           key: "G",
          hint: qsTr("Drag start to end, foreground to background") },
        { tool: 18, icon: "type",           name: qsTr("Text"),               key: "T",
          hint: qsTr("Click to add text; click existing text to edit. Enter adds a line, Ctrl+Enter commits, Escape cancels") },
        { tool: 19, icon: "shapes",         name: qsTr("Shape"),              key: "U",
          hint: qsTr("Choose a shape in Tool Options, then drag to draw; Shift constrains its proportions or angle") },
        { tool: 20, icon: "pen-tool",       name: qsTr("Pen"),                key: "P",
          hint: qsTr("Click adds a corner, drag pulls a curve; click the first point or press Enter to finish") },
        { tool: 25, icon: "ruler",          name: qsTr("Measure"),            key: "Shift+I",
          hint: qsTr("Drag a line to read its length and angle; Shift constrains to 45°") },
        { tool: 24, icon: "droplet",        name: qsTr("Blur / Sharpen"),
          hint: qsTr("Softens or sharpens under the brush") },
        { tool: 26, icon: "lasso-select",   name: qsTr("Foreground Select"), stackOnly: true,
          hint: qsTr("Outline the subject, Enter; paint over it; Preview; Select") }
    ]

    // Sub-tools reachable through a group cell but not on the grid.
    readonly property var extra: [
        { tool: 41, icon: "rotate-ccw", name: qsTr("History Brush"),
          hint: qsTr("Choose a source in Tool Options and paint earlier pixels back onto this layer.") },
        { tool: 42, icon: "stamp", name: qsTr("Pattern Stamp"),
          hint: qsTr("Choose a tile in Patterns and paint a repeating texture.") },
        { tool: 43, icon: "droplet", name: qsTr("Sponge"),
          hint: qsTr("Brush to reduce or increase colour saturation. Opacity controls strength.") },
        { tool: 44, icon: "eraser", name: qsTr("Background Eraser"),
          hint: qsTr("Start on a background colour and drag to erase matching pixels under the brush.") },
        { tool: 45, icon: "wand", name: qsTr("Magic Eraser"),
          hint: qsTr("Click to erase similar colours. Turn off Contiguous to reach disconnected areas.") },
        { tool: 46, icon: "eye", name: qsTr("Red Eye"), key: "Shift+J",
          hint: qsTr("Set the pupil diameter and click the red pupil. Opacity controls the correction.") },
        { tool: 47, icon: "square-dashed", name: qsTr("Single Row Marquee"),
          hint: qsTr("Click for one horizontal row. Shift adds, Alt subtracts and Shift+Alt intersects.") },
        { tool: 48, icon: "square-dashed", name: qsTr("Single Column Marquee"),
          hint: qsTr("Click for one vertical column. Shift adds, Alt subtracts and Shift+Alt intersects.") },
        { tool: 37, icon: "lasso-select", name: qsTr("Magnetic Lasso"), stackOnly: true,
          hint: qsTr("Trace near an edge to snap the selection to it. Click to place points and press Enter to close, or drag freehand.") },
        { tool: 38, icon: "bandage", name: qsTr("Patch"), stackOnly: true, key: "Shift+J",
          hint: qsTr("Outline the area to repair, then drag from inside it to clean texture. Esc cancels the drag.") },
        { tool: 39, icon: "move", name: qsTr("Content-Aware Move"), stackOnly: true, key: "Shift+J",
          hint: qsTr("Outline a subject and drag it to a new position. The original area fills with surrounding texture.") },
        { tool: 40, icon: "move-diagonal", name: qsTr("Content-Aware Extend"), stackOnly: true, key: "Shift+J",
          hint: qsTr("Outline a subject and drag to blend a copy into a new position. The original stays in place.") },
        { tool: 36, icon: "eraser", name: qsTr("Remove"), key: "Shift+J",
          hint: qsTr("Paint over a distraction to repair it on a new layer. Turn on AI Fill for LaMa or leave it off for nearby texture. A selection limits the stroke.") },
        { tool: 34, icon: "paintbrush", name: qsTr("Quick Selection"), key: "Shift+W",
          hint: qsTr("Brush inside the subject to grow a selection along colour edges. Alt paints areas to remove; Esc cancels a stroke") },
        { tool: 35, icon: "scan", name: qsTr("Object Selection"), key: "Shift+W",
          hint: qsTr("Drag a rectangle around the subject. Shift adds and Alt subtracts. For SAM prompts and multiple areas, choose Select → Object.") },
        { tool: 13, icon: "scaling",   name: qsTr("Scale"),       stackOnly: true,
          hint: qsTr("Drag a corner to resize; Shift toggles Keep Proportions, Alt scales around the centre") },
        { tool: 14, icon: "rotate-cw", name: qsTr("Rotate"),      stackOnly: true,
          hint: qsTr("Drag to turn the layer; Shift snaps to 15°") },
        { tool: 15, icon: "scan",      name: qsTr("Perspective"), stackOnly: true,
          hint: qsTr("Drag each corner where you want it, so the layer can lean into the distance") },
        { tool: 30, icon: "move-diagonal", name: qsTr("Warp"), stackOnly: true,
          hint: qsTr("Drag to push pixels around; Enter applies, Esc cancels. The behaviour, size and strength are in Tool Options") },
        { tool: 28, icon: "move-3d",   name: qsTr("Handle Transform"), stackOnly: true,
          hint: qsTr("Click to place up to four handles, then drag one: one moves, two scale and rotate, three shear, four warp the perspective") }
    ]

    function entry(t) {
        for (const e of list) if (e.tool === t) return e
        for (const e of extra) if (e.tool === t) return e
        return list.find(e => e.tool === toolBrush)
    }
    function name(t) { return entry(t).name }
    function icon(t) { return entry(t).icon }
    // Give tools sharing a dock button distinct silhouettes on the canvas.
    function cursorIcon(t, alt) {
        if (alt) {
            if (t === toolZoom) return "zoom-out"
            if (t === toolClone || t === toolHeal) return "locate-fixed"
            if (isPaint(t) || t === toolBucket || t === toolGradient || t === toolShape ||
                    t === toolMeasure || t === toolText || t === toolRotateView) return "pipette"
        }
        switch (t) {
        case toolQuickSelect: return "brush"
        case toolObjectSelect: return "square-dashed-mouse-pointer"
        case toolMagnetic: return "magnet"
        case toolPatch: return "square-pen"
        case toolExtend: return "expand"
        case toolPatternStamp: return "grid-2x2"
        case toolSponge: return "waves"
        case toolMagicEraser: return "wand-sparkles"
        case toolRow: return "rows-2"
        case toolColumn: return "columns-2"
        default: return icon(t)
        }
    }
    function key(t) { const e = entry(t); return e.key !== undefined ? (Engine.shortcutsRevision, Engine.shortcutFor(e.key)) : "" }

    // The default library gradient can have the same name as the direct mode.
    function gradientSources(libraryName) {
        const direct = qsTr("Foreground to Background")
        const library = libraryName.trim()
        return [direct, library && library !== direct ? library : qsTr("From Gradients panel")]
    }
    // Why a cell cannot be picked right now, "" when it can.
    function blocked(e, stackOn) {
        if (e.tool < 0) return e.reason !== undefined ? e.reason : plannedReason
        if (e.stackOnly && !stackOn) return stackReason
        return ""
    }
    function isPaint(t) { return (t >= toolHistoryBrush && t <= toolBackgroundEraser) || (t >= 0 && t < 7 && t !== toolPicker) || t === toolHeal || t === toolDodge || t === toolConvolve || t === toolInk || t === toolPClone }
}
