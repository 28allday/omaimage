// A layer's style, rendered. Each effect becomes an image of its colour and coverage,
// and the compositor draws those in order around the layer.
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "blend.h"
#include "surface.h"

namespace oma::psd { struct LayerRecord; struct InfoBlock; class PsdFile; }

namespace oma::core {

struct EffectImage {
    Surface image;          // unassociated colour in the document's encoding, coverage in alpha
    int x = 0, y = 0;       // the image's origin in image coordinates
    Blend blend = Blend::Normal;
    float opacity = 1.f;
    // Exterior effects (Drop Shadow, Outer Glow) draw behind the layer, onto what is beneath it.
    // Interior ones draw over the layer's pixels; the image's coverage already stops at the shape.
    bool exterior = false;
    // A Stroke's inner band below 100% opacity: the share of the layer's pixels it takes away, in
    // alpha, over the same rect as image. Empty when that is just the image's own coverage.
    Surface knockout;
    bool hdrAddition = false;   // a 32-bit Linear Dodge glow keeps the sum above white
    bool shadowCutByShape = false;   // the shadow already excludes the layer's full paint coverage
    bool concealedByShape = false; // coverage includes the shape/continuous-Fill concealment
    bool aboveVectorStroke = false; // follows the shape's intrinsic border
    float solidStrokeOpacity = -1.f; // solid band opacity before antialiasing, shared by both sides of a centered Stroke
    bool blendsStrokeWithBackdrop = false; // the style Stroke blends with paint beneath its layer
    bool outsidePaintStroke = false; // outside the paint silhouette, including on partial pixels
    // A single 8-bit black Multiply shadow before the paint conceals it. The rectangle
    // is relative to the effect's origin so the samples follow a moved layer.
    std::shared_ptr<const std::vector<uint8_t>> byteShadow;
    Rect byteShadowRect;
    bool shadowKnockout = false;
};

struct RenderedStyle {
    std::vector<EffectImage> effects;    // draw order, first drawn first
    // A single centered Stroke on type: its paint and the whole band it replaces.
    // Type blends its glyphs with the backdrop before this band is composited.
    std::optional<EffectImage> centeredTextStroke;
    bool canvasAligned = false;          // moving the layer changes these effects' samples
};
using StylePtr = std::shared_ptr<const RenderedStyle>;

struct StyleContext {
    const psd::PsdFile *file = nullptr;
    double globalAngle = 120, globalAltitude = 30;   // degrees, from image resources 1037 and 1049
    int depth = 8;
    // Without the file: the canvas, the colour mode (-1 unknown) and the document-level blocks
    // holding pattern tiles. The file's own win when it is given.
    int canvasW = 0, canvasH = 0, mode = -1;
    const std::vector<psd::InfoBlock> *globals = nullptr;
    // A masked paint layer aligns its Gradient Overlay to its paint before masking.
    // Layer-local; when empty the renderer measures the supplied shape.
    Rect gradientOverlayBox;
    bool textGamma = false;
};

// Half-opaque bounds in layer coordinates, or the whole layer when no pixel reaches half opacity.
Rect gradientAlignmentBox(const float *alpha, int width, int height);

// An unbounded gradient has no edge unless a mask changes its coverage. The optional
// sampler multiplies unit coverage by those masks, including outside the canvas.
struct FillStrokeMask {
    bool unbounded = false;
    std::function<void(const Rect &, float *)> sample;
};

// Renders the style in a record's lfx2, lmfx or lfxs block over the layer's shape: alpha is
// width*height coverage at (x, y), before Fill and opacity, with every mask in it that does not
// hide effects. Null when there is no enabled effect. Safe to call from several threads.
StylePtr renderLayerStyle(const psd::LayerRecord &record, const float *alpha, int x, int y, int width, int height,
                          const StyleContext &context, const FillStrokeMask &fillStrokeMask = {});

// A Gradient Fill or Pattern Fill layer's paint over the canvas, from its GdFl or PtFl block:
// width*height unassociated RGBA. box is the layer's shape over the canvas, which an aligned
// gradient spans (null: the canvas). False when the record has neither block, or it is unreadable.
bool renderFillLayer(const psd::LayerRecord &record, const float *box, int width, int height, const StyleContext &context,
                     std::vector<float> &rgba);

// the reference editor’s fixed noise field over the canvas, as an unsigned byte: Dissolve shows a pixel
// whose coverage, in levels, is at least this.
int psdNoiseByte(int x, int y);

}  // namespace oma::core
