// A text layer's words and settings, and their layout and pixels. The layout is GIMP's
// (app/text/gimptextlayout.c, gimptextlayout-render.c and gimptextlayer.c; Copyright (C)
// 2002-2004 Sven Neumann; GPL-3 or later) with this project's PSD placement, leading,
// kerning and Smooth coverage (omatextraster.c and its parts).
#pragma once
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../surface.h"

namespace oma::core::textlayer {

enum Justify { Left = 0, Right = 1, Centre = 2, Fill = 3 };

// PSD Warp Text (omatextwarp.c): its style (OmaTextWarpStyle; 0 none), bend and
// distortions, whether it is turned 90 degrees, the unwarped bounds PSD built it over, and
// this engine's box for the same words as they came in: an edit moves the bounds by the change in
// that box.
struct TextWarp {
    int style = 0;
    double bend = 0, hdist = 0, vdist = 0;
    bool vertical = false;
    double bounds[4] = {0, 0, 0, 0};
    bool hasReference = false;
    double reference[4] = {0, 0, 0, 0};
};

// PSD type on a path (omatextwarp.c): the path in text space (four points, eight numbers,
// per Bezier segment), the stretch of it the words run along (TextOnPathTRange), whether they are
// flipped across it, their alignment to it, upright glyphs down it, and its effect (0 rainbow,
// 1 skew, 2 3D ribbon, 3 stair step, 4 gravity).
struct TextPath {
    std::vector<double> points;
    bool closed = false;
    double t0 = 0, t1 = 0;
    bool flip = false;
    int align = 0;
    bool vertical = false;
    int effect = 0;
};

struct TextContent {
    std::string text;            // the words, when there is no markup
    std::string styleLink;       // named whole-layer style, empty for independent formatting
    std::string markup;          // Pango markup in <markup>…</markup>: per-run styling; empty for plain text
    std::string font;            // the catalogue name of the layer's face
    double size = 48;            // pixels
    double colour[3] = {0, 0, 0};   // the document's encoded values, 0..1
    int justify = Left;
    double indent = 0, lineSpacing = 0, letterSpacing = 0;   // pixels
    bool boxFixed = false;       // a paragraph frame: lines wrap at its width
    double boxWidth = 0, boxHeight = 0;
    bool antialias = true;
    std::string language;
    // 1: the reference editor’s placement, leading, decorations and Smooth coverage (new text, and type
    // from PSD files). 0: the legacy engine’s plain layout.
    int layoutVersion = 1;
    int compositionVersion = 1;  // 1: glyph edges blend as the reference editor’s type does
    // The type's own transform (Image Size, rotation, flips keep it live): x' = c00 x + c01 y,
    // y' = c10 x + c11 y, in the order c00, c01, c10, c11. Used with an "affine2:" frame origin.
    double transform[4] = {1, 0, 0, 1};
    // Where the type sits: "point2:x,y,bx,by" (point type's anchor x,y while the layer was at
    // bx,by), "affine2:…" (the same for transformed type: a point's anchor, a paragraph's frame
    // origin), "frame2:…" (a fractional paragraph origin), or "x,y" (integer frame offset).
    std::string frameOrigin;
    std::shared_ptr<const TextWarp> warp;   // warped type; null for none
    bool vertical = false;       // the reference editor’s vertical type: upright columns, anchored at the text origin
    std::shared_ptr<const TextPath> path;   // type on a path, anchored at the text origin; null for none
    std::string framePadding;    // "l,t,r,b": cache margins around a paragraph frame
    std::string opticalPairs;    // the reference editor’s Optical kerning values (omatextraster.c)
    double firstBaseline = -2;   // -2 none, -1 the reference editor’s default ascender, else the frame's
    int glyphWidths = 0;         // 0 the context's own, 1 rounded, 2 fractional
    // The document's superscript size and position, subscript size and position and small
    // capital size, as fractions of the run's size (the reference editor’s text table keys 3 to 7).
    double proportions[5] = {.583, .333, .583, .333, .7};
    // The PSD type record the layer came with (TySh) still describes this text exactly:
    // a save may write it back. Any edit clears it.
    bool sourceRecord = false;

    // The words without markup.
    std::string plain() const;
    // the original proportions, which every document has unless something else set them.
    bool usualProportions() const;
    // Transformed type: drawn through transform about its anchor.
    bool affine() const { return frameOrigin.rfind("affine2:", 0) == 0; }
    bool positionedFrame() const { return boxFixed && frameOrigin.rfind("frame2:", 0) == 0; }
    void setFramePosition(double x, double y, int layerX, int layerY);
    // Vertical type and type on a path anchor at their text origin, not a baseline.
    bool originAnchored() const { return vertical || path; }
};
using TextPtr = std::shared_ptr<const TextContent>;

struct TextRaster {
    Surface pixels;              // straight RGBA, the document's encoding
    int x = 0, y = 0;            // the layout's offset inside the pixels
};

// The layout drawn at this resolution (pixels per inch): pixels sized to the ink and the
// logical frame. False, with a reason, when it cannot be laid out (markup that does not parse,
// a size too big to draw).
bool renderText(const TextContent &text, double xres, double yres, TextRaster *out, std::string *error);

// The layout without drawing it: its raster extents (the layout's offset inside them, and their
// size) and, for point and transformed text, its anchor from the layout's offset (for transformed
// text through its transform: a paragraph's is its frame origin) and the anchor's phase. The
// anchor in the layer's pixels is (x + anchorX + phaseX, y + baseline + phaseY).
struct TextMeasure {
    int x = 0, y = 0, width = 0, height = 0;
    double anchorX = 0, baseline = 0, phaseX = 0, phaseY = 0;
};
bool measureText(const TextContent &text, double xres, double yres, TextMeasure *out, std::string *error);

// The laid-out text for the type record writer: use gets the PangoLayout and its measurement.
bool withLayout(const TextContent &text, double xres, double yres, const std::function<bool(void *layout, const TextMeasure &)> &use);

// The caret before UTF-8 byte index as a line in the layer's pixels (x0, y0, x1, y1): across
// a vertical column, through a transform.
bool caretLine(const TextContent &text, double xres, double yres, int index, double line[4]);

// The caret before UTF-8 byte index: its top and height, in the layer's pixels.
bool caretAt(const TextContent &text, double xres, double yres, int index, double *x, double *y, double *height);

// The markup with every run sized in points given its pixel size at this resolution instead, so
// a change of resolution alone leaves the type as it is. baseFont: the layer's face (a Pango
// description) that runs inherit.
std::string absoluteSizes(const std::string &markup, double yres, const std::string &baseFont);

// Warped text's reference box: this engine's layout of the words as they are now.
bool seedWarpReference(TextContent &text, double xres, double yres);
// The bounds the warp is built over now, in text space (the TySh trailer); false without a warp.
bool warpBounds(const TextContent &text, double xres, double yres, double bounds[4]);

// Puts redrawn text where it was: point and transformed type keep their anchor (seeded from
// before when after has none), a paragraph its frame. x, y: the layer's origin, moved in place.
// False when after cannot be laid out.
bool keepPlace(const TextContent *before, TextContent &after, double xres, double yres, int *x, int *y);

// The text through an affine change of the document (a: x' = a0 x + a1 y + a2, y' = a3 x + a4 y
// + a5) as transformed type: its matrix composed, its anchor moved. x, y: the layer's origin, moved
// in place. False when this text cannot stay type through it.
bool transformType(TextContent &text, const double a[6], double xres, double yres, int *x, int *y);

// Some run has an outline, or glyphs with no fill (the reference editor’s StrokeFlag and FillFlag).
bool outlinedType(const TextContent &text);

// The markup with each run's colour passed through map (straight RGBA, the document's values).
std::string mapColours(const std::string &markup, const std::function<void(float *rgba)> &map);
// The markup with each outline's colour alone passed through map.
std::string mapOutlineColours(const std::string &markup, const std::function<void(float *rgba)> &map);
// A 32-bit PSD file's type record says an outline's colour in an 8-bit gamma 2.2 encoding,
// where the document's values are linear: the markup from such a record, and for one.
std::string outlineColoursFromDeepRecord(const std::string &markup);
std::string outlineColoursToDeepRecord(const std::string &markup);

// Escapes text for markup.
std::string escapeMarkup(const std::string &text);

}  // namespace oma::core::textlayer
