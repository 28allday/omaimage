pragma Singleton
import QtQuick

// What each labelled control does, in one sentence, keyed by the label the
// control already carries. Every labelled control looks its own hint up
// here, so the options bar and the Tool Options dock explain themselves
// without a hint being written out at each of the hundred-odd rows. An
// instance that needs something more specific sets `tooltip` and wins.
QtObject {
    readonly property var table: ({
        // painting
        "Mode": qsTr("How the paint mixes with what is already on the layer."),
        "Opacity": qsTr("How much of the paint lands. Lower values build up over several strokes."),
        "Size": qsTr("The width of the brush, in pixels. The square bracket keys change it as you work."),
        "Hardness": qsTr("How sharp the edge of the brush is. Zero is a soft airbrushed edge."),
        "Spacing": qsTr("How far the brush travels between dabs. Low values give a smoother line and cost more."),
        "Force": qsTr("How hard the brush presses. Low values leave a fainter mark."),
        "Rate": qsTr("How quickly the tool builds up its effect."),
        "Smoothing": qsTr("Steadies a shaky line by letting the stroke lag behind the pointer."),
        "Dynamics": qsTr("Lets pen pressure, speed and tilt drive the brush. Needs a pen for pressure."),
        "Pressure": qsTr("What pen pressure changes: the size of the brush, its opacity, or both."),
        "Min size": qsTr("How small the brush goes at the lightest pressure, as a share of its full size."),
        "Scatter": qsTr("Spreads the dabs about the stroke instead of laying them along it."),
        "Angle jitter": qsTr("Turns the brush a random amount at each dab, for a less mechanical texture."),
        "Curves": qsTr("Shapes how pressure maps to size and opacity, in more detail than one number allows."),
        "Range": qsTr("Which part of the tonal scale the tool works on: shadows, midtones or highlights."),
        "Exposure": qsTr("How strongly each pass lightens or darkens. Low values and several passes look best."),
        "Strength": qsTr("How strongly the tool affects the stroke."),
        "Behaviour": qsTr("What the warp brush does: move pixels, grow them, shrink them or swirl them."),
        "Nib": qsTr("The shape of the calligraphic nib: round, square or diamond."),
        "Aspect": qsTr("How flat the nib is. A flat nib gives thick and thin strokes as the direction changes."),
        "Angle": qsTr("Which way the nib is turned."),
        "Brush size": qsTr("The width of the brush, in pixels. The square bracket keys change it as you work."),
        "Flow": qsTr("How much paint each dab lays down. Low values build up where the strokes overlap."),
        // move, crop, picker, transform
        "Pick layer under pointer": qsTr("The drag takes whichever layer is topmost where you press, not the selected one."),
        "Selected layer only": qsTr("Crops the selected layer alone and leaves the canvas and the other layers as they are."),
        "Allow growing": qsTr("Lets the crop reach past the edge of the image; the canvas grows to fit."),
        "Delete cropped pixels": qsTr("Throws away what lies outside the crop. Off, it is kept beyond the canvas edge and can be brought back."),
        "Sample all layers": qsTr("Picks the colour of the picture as you see it, not only of the selected layer."),
        "Average": qsTr("Picks the average colour of the pixels around the pointer rather than a single pixel."),
        "Keep proportions": qsTr("Keeps the width and height in step, so nothing is stretched."),
        "Show preview": qsTr("Draws the transformed result live while you drag the handles."),
        "Preview opacity": qsTr("How solid the live preview is drawn over the original."),
        "Guides": qsTr("Lines drawn over the transform to help line things up."),
        "Interpolation": qsTr("How new pixels are worked out when the picture is scaled or turned. Smoother methods are slower."),
        "Clipping": qsTr("What happens to the parts that end up outside the layer's edges."),
        // fill, gradient, shape
        "Tolerance": qsTr("Lower this to match fewer colours. Zero matches the sampled colour exactly."),
        "Shape": qsTr("Which shape to draw: rectangle, ellipse, polygon, star or line."),
        "Fill": qsTr("Fill the shape with the foreground colour."),
        "Stroke": qsTr("Outline the shape with the foreground colour."),
        "Sides": qsTr("How many sides the polygon has."),
        "Weight": qsTr("How thick the outline is, in pixels."),
        "Width": qsTr("How wide, in pixels."),
        "Height": qsTr("How tall, in pixels."),
        "Radius": qsTr("How far the effect reaches from where you work."),
        "Inner": qsTr("How deep the points of the star cut in towards its centre."),
        "Iterations": qsTr("How many times the operation is repeated. More is stronger and slower."),
        "Rasterize": qsTr("Turns the editable shape into plain pixels. It cannot be resized cleanly afterwards."),
        "Shape Layer": qsTr("Keeps the shape editable on a layer of its own, so it can be resized later without going soft."),
        // text
        "Text size": qsTr("The size of the type, in pixels."),
        "Leading": qsTr("The space between the lines of a paragraph."),
        "Tracking": qsTr("The space between the letters."),
        "Box": qsTr("The size of the paragraph box the lines wrap inside."),
        "Box width": qsTr("How wide the paragraph box is; the lines wrap to this."),
        "Box height": qsTr("How tall the paragraph box is."),
        "Type": qsTr("Point text uses the line breaks you type. Paragraph text wraps inside a box."),
        // selection
        "Feather": qsTr("Softens the edge of the selection so an edit fades in instead of stopping dead."),
        "Anti-alias": qsTr("Smooths the stepped edge of a selection."),
        "Contiguous": qsTr("Limit matching pixels to the connected region around the click. Turn off to include separate patches."),
        "Sample merged": qsTr("Sample the combined visible layers. Turn off to sample just the active layer."),
        "Select transparent": qsTr("Allow clicks on fully transparent pixels to select transparent areas."),
        "Diagonal neighbours": qsTr("Treat matching pixels that touch only at a corner as connected."),
        "Select and Mask": qsTr("Refine the current selection and choose a selection or layer mask as the result."),
        "Edge radius": qsTr("How far to search around the outline for an edge, in image pixels."),
        "Adaptation": qsTr("How closely the repair blends with the surrounding colours."),
        "Average nearby pixels": qsTr("Sample the average colour around the pointer. Radius sets the size of the sample."),
        "Fit on screen": qsTr("Zoom to fit the entire image in the canvas."),
        "100%": qsTr("Show the picture at actual size."),
        "Length": qsTr("How long, in pixels."),
        "Start": qsTr("Where it begins."),
        "Align": qsTr("Where the selected layers line up against each other."),
        "From Selection": qsTr("Turns the current selection into this shape."),
        "Selection": qsTr("Makes a selection rather than pixels."),
        "Fuzziness": qsTr("How far a colour may be from the sampled ones and still be selected, partly or fully."),
        "Invert range": qsTr("Selects everything except the matched colours."),
        "Sample all visible layers": qsTr("Looks at the picture as you see it rather than at the selected layer alone."),
        "Connect diagonal neighbours": qsTr("Lets the selection spread through pixels that touch only at a corner."),
        "Shift edge": qsTr("Moves the edge of the selection inwards or outwards."),
        "Smooth": qsTr("Rounds off the jagged parts of the selection edge."),
        "Show original": qsTr("Shows the picture without the refinement, to compare."),
        // layers and masks
        "Layer opacity": qsTr("How solid the whole layer is, its layer style effects included."),
        "Layer fill": qsTr("How solid the layer's own pixels are. Its layer style effects keep their own opacity."),
        "Paint on mask": qsTr("Brush strokes go onto the layer mask instead of the layer's pixels."),
        "Mask enabled": qsTr("Switches the mask's effect off and on without deleting it."),
        // brush and pattern editors
        "Diameter": qsTr("The width of the brush tip, in pixels."),
        "Spikes": qsTr("How many points the brush tip has."),
        "Keep ratio": qsTr("Keeps the width and height in step when either is changed."),
        "Flip horizontal": qsTr("Mirrors it left to right."),
        "Flip vertical": qsTr("Mirrors it top to bottom."),
        // preferences
        "Image memory": qsTr("How much RAM to use for image tiles before using scratch storage. Undo and processing can use additional memory."),
        "Cache size": qsTr("Target disk space for reusable Smart Object and RAW images. Open documents can keep files in use."),
        "Allocation": qsTr("Use the automatic image memory budget or choose Custom to set a limit in MiB."),
        "Add scratch folder": qsTr("Choose a writable folder for temporary image tiles. The list sets the order of use."),
        "Clear cache now": qsTr("Remove unused cached images. Close documents first to free more space. Live scratch data stays in place."),
        "Acceleration": qsTr("Choose Automatic for supported GPU processing or CPU only. Restart for interface rendering changes."),
        "Threads": qsTr("Limit how many processor threads the image engine can use."),
        "Local AI Setup": qsTr("Check the included AI tools and install optional models for this user."),
        // colour and view
        "Colours": qsTr("The foreground and background colours. X swaps them, D puts them back to black and white."),
        "Zoom": qsTr("How much the picture is magnified. Drag across the number to change it, or type one."),
        "Rotation Angle": qsTr("How far the view is turned. The picture itself is not rotated."),
        "Mirror": qsTr("Flips the view left to right. The picture itself is not flipped."),
        "Reset View": qsTr("Puts the view straight and unmirrored again."),
        "Straighten Layer": qsTr("Turns the layer until the line you measured lies flat, or upright if that is nearer."),
        // resources and libraries
        "Edit": qsTr("Opens the editor for this, where it can be shaped in detail."),
        "Shapes": qsTr("Opens the shape library, where custom shapes are kept."),
        "Library": qsTr("Which set of presets to use."),
        "Engine": qsTr("Which engine does the work."),
        "Preview": qsTr("Shows the result without committing it."),
        "Preview mask": qsTr("Works out the edge of the subject from your marks and shows the matte."),
        "Paint": qsTr("Paint over what is definitely the subject. Background marks what is not."),
        "Select": qsTr("Turns the result into a selection."),
        "Make": qsTr("Creates it."),
        "Run": qsTr("Starts the operation."),
        "Clear": qsTr("Clears it."),
        "Cancel": qsTr("Leaves everything as it was.")
    })

    // The standard hint for a label, or an empty string when there is none.
    function forLabel(name) {
        if (name === undefined || name === null || name === "") return ""
        const trimmed = String(name).replace(/[:…]+$/, "")
        return table[trimmed] !== undefined ? table[trimmed] : ""
    }
}
