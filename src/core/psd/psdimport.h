// Builds an engine document from a PSD or PSB file.
#pragma once
#include <functional>
#include <string>

#include "../document.h"

namespace oma::core {

// Layers is the low-level reader. Document preserves a native file as a Smart Object;
// Contents opens its editable RGB representation; Projection draws its saved appearance.
enum class PsdView { Layers, Document, Contents, Projection };
// Fills state from the file. nextId supplies layer ids. Null error means success.
bool importPsd(const std::string &path, DocumentState &state, double *resolution, const std::function<int()> &nextId, std::string *error, PsdView view = PsdView::Layers,
               const std::vector<uint8_t> *assumedCmyk = nullptr, OriginalPsd *original = nullptr);
// Read the composite written by Export As. No layer stack or document is opened.
bool previewPsd(const std::string &path, int maxW, int maxH, float *dest, int *outW, int *outH);
std::string psdAnimationNotice(const DocumentState &state);
// Translate retained frame and live-shape geometry for a save.
bool translatedLayerGeometry(const PsdLayerSource &source, int dx, int dy, int width, int height,
                             std::map<std::string, std::vector<uint8_t>> &blocks);

// Draws a layer's effects from an lfx2 block (version words and descriptor), over its own shape
// and masks, in the document's light and depth. Null when no effect is on.
StylePtr renderLayerEffects(const DocumentState &state, const Layer &layer, const std::vector<uint8_t> &lfx2);

// Rebuild an unchanged solid vector shape after converting its fill and stroke
// records to another encoding. Fractional boundaries must mix in that encoding.
bool rebuildSolidVectorShape(const DocumentState &state, Layer &layer);

// A fill layer's paint drawn from its record (SoCo, GdFl or PtFl) over the canvas: canvas-sized
// unassociated RGBA. A gradient spans box (the shape over the canvas; null: the layer's masks).
// False when the layer has no fill record, or it cannot be drawn.
bool renderFillFromLayer(const DocumentState &state, const Layer &layer, const float *box, std::vector<float> &rgba);

}  // namespace oma::core
