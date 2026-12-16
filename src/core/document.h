// The document as an immutable tree. An edit copies the path from the root to
// what changed and shares the rest, so a history entry costs only what it changed.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "adjustment.h"
#include "blend.h"
#include "colour.h"
#include "layerstyle.h"
#include "smartfilters.h"
#include "surface.h"
#include "projection.h"

namespace oma::core {

struct Layer;
struct OriginalPsd;
using LayerPtr = std::shared_ptr<const Layer>;

enum LockBit { kLockAlpha = 1, kLockPixels = 2, kLockPosition = 4, kLockAll = 8 };

// A layer mask. One value per pixel, in the red samples; outside its rect it is `outside`.
struct LayerMask {
    Surface pixels;
    int x = 0, y = 0;
    float outside = 1.f;
    bool disabled = false;
    float density = 1.f;
    bool hidesEffects = false;   // cuts what the style drew; otherwise the style is drawn from the masked shape
    bool fromVector = false;     // a vector mask's render: Dissolve leaves its soft edge alone
    bool derived = false;        // drawn at open from another record (an artboard's bounds): not saved as a mask
    bool linked = true;          // moves with its layer
};
using MaskPtr = std::shared_ptr<const LayerMask>;

struct LayerCompStates;   // comps.h
namespace textlayer { struct TextContent; }   // text/textlayout.h
struct LayerCompList;

// A layer as PSD wrote it. The writer copies its records back: the ones this engine does not
// interpret always, and its channels and mask section while the layer still holds exactly the
// pixels and masks it opened with (Surface tiles shared, the same mask objects).
struct PsdLayerSource {
    struct Block { std::string key; std::vector<uint8_t> data; };
    struct Channel {
        int16_t id = 0;
        std::vector<uint8_t> data;       // compression word and samples
        int64_t width = 0, height = 0;   // original channel geometry, before mask parameters
    };
    std::vector<Block> blocks;           // additional information, in file order
    std::vector<Channel> channels;
    // These belong to the retained channels, even after Open as Layers moves
    // the layer to a document with another depth or container.
    int mode = -1, depth = 0;
    bool big = false;
    int32_t top = 0, left = 0, bottom = 0, right = 0;
    uint8_t flags = 0;
    bool passRecord = false;            // older The reference writer writes "pass" in both group records
    bool refreshedFill = false;         // solid fill pixels were refreshed from the vector mask at open
    std::vector<uint8_t> maskSection, blendingRanges;
    Surface pixels;                      // what it opened as, at (pixelsX, pixelsY)
    // A CMYK or Lab document's layer: its colour planes as stored (C M Y K, or L a b and 0), aligned
    // with pixels. A save writes them back where the pixels are still what they opened as.
    Surface native;
    int pixelsX = 0, pixelsY = 0;
    MaskPtr mask, secondMask;
    // Derived from the retained vector records, in their original coordinates.
    // Used only while the imported paint still shares its original tiles.
    LayerPtr vectorStroke;
    // Paint associated with the derived stroke, separate from the retained
    // channel samples so colour conversion cannot make old channels reusable.
    Surface vectorStrokePaint;
    int vectorStrokeX = 0, vectorStrokeY = 0;
};

// A Smart Object's placement (PSD's SoLd): which source it shows and where. The source's corners
// (top left, top right, bottom right, bottom left) land on quad in the document; nonAffine is
// the reference editor’s perspective quad, the same as quad for an affine placement.
struct SmartPlacement {
    std::string sourceId;        // Idnt: the source in the document's table
    std::string placementId;     // placed: this placement's own id
    double quad[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double nonAffine[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double width = 0, height = 0;   // Sz: the source's size in pixels
    double resolution = 72;
    bool warped = false;         // a warp other than none (or an identity net)
    bool filtered = false;       // Smart Filters (filterFX)
    // The warp drawn (psd/omasowarp.c): a net of warpU x warpV points (x, y pairs, placement
    // space), or a split warp's serialized mesh. Both empty: none, or one not drawn here.
    std::vector<double> warpNet;
    int warpU = 0, warpV = 0;
    std::vector<uint8_t> quilt;
    bool drawableWarp() const { return !warpNet.empty() || !quilt.empty(); }
    SmartFilterStackPtr filters;  // its Smart Filters, when it has them (filtered)
    bool perspective() const;    // nonAffine is not an affine image of the source
};

// A Smart Object's source (PSD's lnk2 / lnkD / lnk3 / lnkE record): an embedded file's bytes, or
// where a linked file is. The record is kept as read and written back unless the source changes.
struct SmartSource {
    std::string block;           // the global block it came in
    std::string kind;            // "liFD" embedded, "liFE" linked, "liFA" alias
    uint32_t version = 0;
    std::string id, name;        // unique id, original file name
    std::string type, creator;   // four characters each
    std::vector<uint8_t> record; // as read, without its length
    std::size_t dataAt = 0, dataSize = 0;   // an embedded file's bytes inside record
    std::string path;            // a linked file's path: resolved where the document opened from
    std::string original, relative;   // a linked file's paths as its record holds them
    std::string drawnPrint;      // a linked file's fingerprint as drawn here; empty: as first seen
    const uint8_t *data() const { return record.data() + dataAt; }
};
using SmartSources = std::vector<std::shared_ptr<const SmartSource>>;

// An artboard (PSD artb): its bounds, which clip its contents, and its background. The group draws
// both from this record, as a derived bottom child and a derived mask (rebuildArtboard); a save
// writes artb from it. descriptor is the block as read (version word and descriptor); null for one
// made here.
struct Artboard {
    Rect rect;
    int background = 3;          // 1 white, 2 black, 3 transparent, 4 colour
    double red = 1, green = 1, blue = 1;   // colour, 0..1 in the document's encoding
    std::string key = "artb";
    std::shared_ptr<const std::vector<uint8_t>> descriptor;
};

struct Layer {
    int id = -1;
    std::string name;
    bool isGroup = false;
    bool passThrough = false;
    bool visible = true;
    double opacity = 1.0;
    double fill = 1.0;
    Blend blend = Blend::Normal;
    bool clipped = false;        // draws inside the alpha of the layer below it
    bool blendClipped = true;    // clipped layers blend with the base before the base blends
    bool interiorAsGroup = false;   // interior effects join the layer before it blends
    bool alphaIsShape = false;   // the pixels are a vector shape's render: their alpha is its soft edge
    bool textGamma = false;      // the reference editor’s type: in an integer document its glyph edges blend in light ^ (1 / 1.45)
    bool maskShown = false;      // the canvas shows this layer's pixel mask alone, in grey
    MaskPtr mask, secondMask;    // a pixel mask and a vector mask multiply
    AdjustmentPtr adjustment;    // an adjustment layer: it changes what is below instead of drawing
    bool isAdjustment = false;   // true even when the operation is unknown
    StylePtr style;              // rendered effects, drawn around the layer
    // The effects as the reference editor’s lfx2 block (version words and descriptor): what the Layer Style
    // dialog edits, style is drawn from and a save writes. Null when the layer has none to edit.
    std::shared_ptr<const std::vector<uint8_t>> effects;
    std::shared_ptr<const LayerCompStates> comps;   // this layer in each layer comp; null when it has none
    // Editable type: its words and settings, which its pixels are drawn from. Null otherwise.
    std::shared_ptr<const textlayer::TextContent> text;
    std::shared_ptr<const SmartPlacement> smart;   // a Smart Object's placement; null for none
    // The effects' reference point (the reference editor’s fxrp): how far the layer has moved since it was
    // made. Patterns in its effects follow it.
    double fxRefX = 0, fxRefY = 0;
    // How far a vector path (the vmsk or vsms record) has moved since it was read, in pixels: a
    // save writes the path moved, and a fill drawn again draws its shape there.
    double pathX = 0, pathY = 0;
    // Where the interior effects may paint, when that is not the pixels' alpha: a gradient or
    // pattern shape's path, which still covers where its paint fades out. Same size and origin
    // as the pixels; empty otherwise.
    std::shared_ptr<const std::vector<float>> effectShape;
    int knockout = 0;            // 1 shallow, 2 deep
    int restrictedChannels = 0;  // bit per RGB channel that keeps the backdrop's value
    bool isBackground = false;   // the deep knockout backdrop
    std::vector<uint8_t> blendRanges;   // Blend If: 8 bytes per channel, grey first, this layer then underlying
    int colorTag = 0;
    int locks = 0;
    int x = 0, y = 0;            // the pixels' origin in image coordinates
    Surface pixels;              // empty for a group
    // Last redraw of a Gradient Fill (on import, psd->pixels). Shared tiles
    // distinguish generated paint from a cache someone has actually painted on.
    std::shared_ptr<const Surface> gradientPixels;
    std::vector<LayerPtr> children;   // top first
    std::shared_ptr<const PsdLayerSource> psd;   // null for a layer this engine made
    bool derived = false;        // drawn from another record (an artboard's background): not saved, not listed
    std::shared_ptr<const Artboard> artboard;   // a group that is an artboard; null otherwise
    LayerPtr frameStroke;   // a PSD frame's independent stroke above the group
    Rect bounds() const { return {x, y, pixels.width(), pixels.height()}; }
};

// A document as PSD wrote it: what the writer copies back around its layers.
struct PsdDocumentSource {
    struct Resource { uint16_t id = 0; std::string name; std::vector<uint8_t> data; };
    bool big = false;
    int depth = 8, mode = 3, channels = 3;
    std::vector<uint8_t> colourModeData, globalMask;
    std::vector<Resource> resources;
    std::vector<PsdLayerSource::Block> globals;   // document-level additional information, minus the layers
};

// A saved channel (the reference editor’s alpha channels, and spot colour channels): a value 0..1 per canvas
// pixel in the red samples of a canvas-sized surface, held as the selection is. Null pixels are
// all 0. White (1) is selected, whichever areas the overlay colour marks.
struct SavedChannel {
    enum Kind { SelectedAreas = 0, MaskedAreas = 1, Spot = 2 };
    int id = 0;
    std::string name;
    std::shared_ptr<const Surface> pixels;
    bool visible = false;
    int kind = MaskedAreas;
    // The overlay colour, or a spot channel's ink, as PSD's colour record holds it: a colour space
    // and four 16-bit components (RGB 0..65535 in the first three for space 0).
    uint16_t colourSpace = 0;
    uint16_t colour[4] = {0xffff, 0, 0, 0};
    int opacity = 50;                 // percent: the overlay's opacity, a spot ink's solidity
    uint32_t psdIdentifier = 0;       // PSD's alpha identifier (resource 1053); 0 when it has none
};
using SavedChannelPtr = std::shared_ptr<const SavedChannel>;

// A ruler guide: a vertical line at x, or a horizontal one at y, in the reference editor’s 1/32 pixel. One
// placed or moved here sits on a whole pixel; one read keeps its fraction until something moves it.
struct Guide {
    int id = 0;
    bool vertical = true;
    int32_t units = 0;           // 1/32 pixel
    int pixel() const { return int((int64_t(units) + 16) >> 5); }   // nearest, halves up
};

// A path in the Paths panel: the reference editor’s path records (paths.h), as its resource holds them. The
// Work Path is the one a pen makes with no path chosen; it saves as resource 1025.
struct DocPath {
    int id = -1;
    std::string name;
    std::vector<uint8_t> records;
    bool work = false;
    bool visible = false;        // shown on the canvas: the Paths panel's eye (not saved)
};
using DocPathPtr = std::shared_ptr<const DocPath>;

// The extra coverage for deleting or repairing an AI object belongs to the
// immutable selection it was created with. Keep one byte per pixel
// inside its bounds, rather than a second floating-point RGBA surface.
struct ObjectClear {
    std::weak_ptr<const Surface> selection;
    Rect bounds;
    std::vector<uint8_t> pixels;
};

struct DocumentState {
    int width = 0, height = 0;
    double xResolution = 72, yResolution = 72;
    std::vector<LayerPtr> layers;     // top first
    std::vector<int> selected;        // layer ids
    std::shared_ptr<const SmartSources> smartSources;   // the Smart Objects' sources; null for none
    std::shared_ptr<const ColourEncoding> encoding = ColourEncoding::linear();
    // The precision the file holds its composite at, in levels per channel above zero: 255 for
    // 8 bits, 32768 for the reference editor’s 16 bits. The composite is rounded to it, as the file's own
    // composite is. 0 keeps full float (a float document, or one converted from CMYK or Lab).
    int compositeLevels = 0;
    std::shared_ptr<const PsdDocumentSource> psd;   // null for a document this engine made
    // Pattern tiles added here (a Pattern Fill or Pattern Overlay chose them from the library), as
    // records of the reference editor’s pattern block; a save adds them to the file's own. Null when none.
    std::shared_ptr<const std::vector<uint8_t>> patterns;
    std::string xmp;             // the document's XMP packet; empty when it has none
    // The interface's colour contract for the document (its JSON), saved as plug-in resource 4997
    // behind its 24-byte marker, as the old engine's working saves carried it. Not an edit.
    std::string colourMetadata;
    // RGB input profile for flat images adopted into linear Rec.709. A working PSD
    // carries it in resource 4998 independently of the profile used by its own pixels.
    std::shared_ptr<const std::vector<uint8_t>> sourceIcc;
    double globalAngle = 120, globalAltitude = 30;   // the layer styles' shared light, in degrees
    std::shared_ptr<const LayerCompList> comps;      // the document's layer comps; null when it has none
    // Ruler guides, and the grid cycles PSD keeps beside them (resource 1032), as read.
    std::vector<Guide> guides;
    std::vector<DocPathPtr> paths;   // the Paths panel, top first
    int selectedPath = -1;           // its selected path's id; -1 none
    uint32_t guideGridH = 576, guideGridV = 576;
    bool guideResource = false;  // the file had resource 1032: a save writes it back, guides or none
    // What is selected, 0..1 per canvas pixel in the red samples of a canvas-sized surface
    // (selection.h). Null when nothing is.
    std::shared_ptr<const Surface> selection;
    std::shared_ptr<const ObjectClear> objectClear;
    // A pixel Clear has already attenuated this selection's edge. AI Fill
    // can replace the missing opacity without attenuating the edge again.
    std::weak_ptr<const Surface> clearedSelection;
    // For alpha locks and visible lower layers the old edge colour can
    // only be read from history. Never pin an undo state in the next one.
    std::weak_ptr<const DocumentState> beforeClear;
    std::vector<SavedChannelPtr> channels;   // saved channels, top first
    // Quick Mask: the selection held as the "Qmask" channel at the top of the list, painted like
    // a channel until it becomes the selection again.
    bool quickMask = false;
    // Pasteboard growth above or left of the document changes the
    // PSD origin. Keep this in history alongside layer positions.
    int artboardOffsetX = 0, artboardOffsetY = 0;
    bool artboardLayoutEdited = false;
};

// Finds a layer and the list that holds it. Null when absent.
const Layer *findLayer(const DocumentState &state, int id);
// Copies the path to the layer and passes the copy to edit. False when absent.
bool editLayer(DocumentState &state, int id, const std::function<void(Layer &)> &edit);
// Removes the layer from the tree and returns it. Null when absent.
LayerPtr detachLayer(DocumentState &state, int id);
// Inserts under parent (-1 = top level) at index (0 = top), clamped.
bool insertLayer(DocumentState &state, LayerPtr layer, int parent, int index);
// The list index path from the top level, or empty when absent.
std::vector<int> layerPath(const DocumentState &state, int id);
bool isDescendant(const Layer &ancestor, int id);
// Moves a layer, its children and the masks that follow it (linked pixel masks, vector masks,
// an artboard's bounds).
void translateLayer(Layer &layer, int dx, int dy);
// Draws an artboard group's derived background child and bounds mask again from its record.
// next gives an id to a background made here (one already present keeps its own).
void rebuildArtboard(Layer &group, const std::function<int()> &next);
// Depth-first, top first.
void forEachLayer(const DocumentState &state, const std::function<void(const Layer &)> &visit);

// A group's children composited alone, unassociated RGBA over rect.
void renderChildren(const Layer &group, const Rect &rect, float *rgba);
std::vector<float> groupStyleShape(const Layer &group, const Rect &rect);

// Draws a layer's effects (Layer::effects) again over its current content. Set by the engine;
// while unset, a document keeps the effects it was given.
using StyleRedraw = StylePtr (*)(const DocumentState &state, const Layer &layer);
void setStyleRedraw(StyleRedraw redraw);
// Draws a fill layer's paint again from its record after it moved (its masks with it); false for
// any other layer. A fill covers the canvas wherever its shape goes.
using FillRedraw = bool (*)(const DocumentState &state, Layer &layer);
void setFillRedraw(FillRedraw redraw);

// What differs between two states, in image coordinates.
Rect changedRect(const DocumentState &before, const DocumentState &after);

struct HistoryEntry {
    std::string name;
    std::shared_ptr<const DocumentState> before;
    uint64_t revision = 0;   // before's revision: undoing back to a saved state is saved again
};

class Document {
public:
    Document(int id, int width, int height, double resolution);

    int id() const { return m_id; }
    const DocumentState &state() const { return *m_state; }
    std::shared_ptr<const DocumentState> snapshot() const { return m_state; }

    // Records one undo step named name, then makes next current. Undo restores
    // what was current. An open action folds its edits into one step.
    void commit(const std::string &name, DocumentState next);
    // Replaces the current state without a history step (selection changes).
    void replaceQuietly(DocumentState next);
    // Puts back a state snapshot() gave, exactly, without a history step.
    void restoreQuietly(std::shared_ptr<const DocumentState> state);
    // A bounded, already-rendered projection for a live preview's Cancel.
    // Capturing never renders; restoring requires this document and exact state.
    class CompositeCheckpoint {
        friend class Document;
        const Document *owner = nullptr;
        std::weak_ptr<const DocumentState> state;
        Surface pixels;
    };
    CompositeCheckpoint checkpointComposite() const;
    // Consumes the checkpoint without changing history or pending repaint dirt.
    bool restoreComposite(CompositeCheckpoint checkpoint);
    // Replaces the state, folding into the previous step when it had this key (the name when
    // none is given) and nothing came between: a slider drag is one undo step. The key names
    // what was changed, so the same change to another layer is a step of its own.
    void commitMerged(const std::string &name, DocumentState next, const std::string &key = {});
    // A new step that the next commitMerged with key folds into (the first digit of a typed value).
    void commitOpen(const std::string &name, DocumentState next, const std::string &key) {
        commit(name, std::move(next));
        m_mergeName = key;
    }
    // Whether commitMerged with key would fold into the last step rather than make one.
    bool mergesInto(const std::string &key) const { return m_actionDepth == 0 && !m_undo.empty() && m_mergeName == key; }

    // A step of its own while an action is open: edit made to the state the action started from
    // (one undo step, folding into the last one with the same key) and to the current state, so
    // cancelling the action keeps it. Without an open action, an ordinary (merged) commit.
    void commitBeside(const std::string &name, const std::function<void(DocumentState &)> &edit, const std::string &key = {});

    bool beginAction(const std::string &name);
    bool endAction(bool cancel);
    bool inAction() const { return m_actionDepth > 0; }
    // Forgets what Redo would bring back (a played action that changed things and was then rolled
    // back: the history it would redo is no longer where it came from).
    void dropRedo() { m_redo.clear(); }
    // The state the open action started from; null when none is open.
    std::shared_ptr<const DocumentState> actionStart() const { return m_actionDepth ? m_actionStart : nullptr; }

    bool undo();
    bool redo();
    int undoCount() const { return int(m_undo.size()); }
    const DocumentState *historyAt(int index) const {
        if (index == undoCount()) return m_state.get();
        return index >= 0 && index < undoCount() ? m_undo[std::size_t(index)].before.get() : nullptr;
    }
    // A single pinned layer per open document. A source survives pruning of old undo states.
    struct BrushSource {
        Surface pixels;
        int layer = -1, x = 0, y = 0, width = 0, height = 0;
        decltype(DocumentState::encoding) encoding;
        std::string name;
        bool matches(const DocumentState &state) const {
            return state.selected.size() == 1 && state.selected.front() == layer &&
                   width == state.width && height == state.height && encoding == state.encoding;
        }
    } brushSource;
    int redoCount() const { return int(m_redo.size()); }
    const std::string &undoName(int index) const { return m_undo[m_undo.size() - 1 - index].name; }
    const std::string &redoName(int index) const { return m_redo[m_redo.size() - 1 - index].name; }
    void limitHistory(int states);

    // Unsaved changes. An action still open (a stroke, the Layer Style dialog) is not part of the
    // document until it ends, so the state it started from answers meanwhile.
    bool dirty() const { return (m_actionDepth ? m_actionStartRevision : m_revision) != m_savedRevision; }
    // Something changed since the open action began (a preview's quiet replacements do not count).
    bool changedInAction() const { return m_actionDepth && m_revision != m_actionStartRevision; }
    void finishMerge() { m_mergeName.clear(); }
    void markSaved() { m_savedRevision = m_revision; finishMerge(); }
    // Never saved at all, as a new image: unsaved until it is, whatever undo does.
    void markNeverSaved() { m_savedRevision = ~uint64_t(0); }
    uint64_t revision() const { return m_revision; }
    // Every change counted, undo and redo too: never goes back, unlike the revision (which undo
    // puts back so a document undone to how it was saved is saved again). The recovery journal's.
    uint64_t changes() const { return m_changes; }

    // The composite, brought up to date. Thread-safe only against itself.
    const Surface &composite();
    uint64_t deviceId() { return m_projection.deviceId(); }
    bool syncDevice() { return m_projection.sync(*m_state, composite()); }
    void invalidate(const Rect &rect);
    void invalidateAll();
    Rect takeDirty();                 // what changed since the last call

    // Layers panel disclosure belongs to this open tab, outside the saved and undoable state.
    std::unordered_set<int> collapsedGroups;
    void setAllGroupsExpanded(bool expanded);

    std::string path;
    bool untitled = true;
    // Opened from a recovery snapshot: unsaved, and its file is not where it saves.
    bool recovered = false;
    // The file as it was read or last saved here (inode:size:mtime) and the colour input it was
    // decoded under; empty when unknown or the file changed while it was read.
    std::string sourceIdentity, openInput;
    // Same-format working Saves can use the opened native bytes while that state is current.
    std::shared_ptr<OriginalPsd> originalPsd;
    // A Smart Object's contents: the parent document (by id) and the source it saves into.
    int smartOwner = -1;
    std::string smartKey;
    // Linked Smart Objects' files, by source id: the fingerprint when first seen (what an opened
    // file draws; a source drawn here carries its own, SmartSource::drawnPrint, so undo brings its
    // status back), the fingerprint the automatic update last acted on (an undone update is not
    // made again for the same file) and the status the Layers panel shows (OMA_SMART_LINK_*).
    std::map<std::string, std::string> linkFingerprint, linkSeen;
    // A linked file as last read by the automatic check: while its size and time stand, its
    // fingerprint is known without reading it again.
    struct LinkStamp { long long size = -1, seconds = 0, nanoseconds = 0; std::string print; };
    std::map<std::string, LinkStamp> linkStamp;
    std::map<std::string, int> linkStatus;
    // A text edit the snapshot caught midway: the layer as it was before (null: the edit added
    // it), by layer id, for the resumed edit's Cancel.
    std::map<int, std::shared_ptr<const Layer>> recoveredEdits;
    // What Deselect last dropped, for Reselect. Not part of the history.
    std::shared_ptr<const Surface> lastSelection;
    // The Channels panel's colour components (bit 0 red, 1 green, 2 blue): hidden ones leave the
    // view, inactive ones are not painted. Views of the document, not part of the history.
    unsigned hiddenComponents = 0, inactiveComponents = 0;
    // Quick Mask Options while it is off: its colour (sRGB) and opacity, and whether the colour
    // marks the selected areas instead of the masked ones.
    double quickMaskColour[4] = {1, 0, 0, 0.5};
    bool quickMaskInverted = false;

private:
    void changed(const DocumentState &before, const DocumentState &after);
    int m_id;
    std::shared_ptr<const DocumentState> m_state;
    std::vector<HistoryEntry> m_undo, m_redo;
    int m_historyLimit = 50;
    int m_actionDepth = 0;
    std::string m_actionName, m_mergeName, m_besideName;
    std::shared_ptr<const DocumentState> m_actionStart;
    std::vector<std::pair<std::shared_ptr<const DocumentState>, uint64_t>> m_nestedStarts;   // one for each action begun inside another
    uint64_t m_revision = 0, m_savedRevision = 0, m_nextRevision = 0, m_actionStartRevision = 0;
    uint64_t m_changes = 0;
    Surface m_composite;
    DocumentProjection m_projection;
    Rect m_stale, m_dirty;
};

// Composites every visible layer into target within rect, Normal mode, linear.
// A design export keeps document-space sampling, including negative origins,
// unlinked masks, patterns and effect anchors. Output starts at (0, 0).
void compositeRegion(const DocumentState &state, int x, int y, Surface &target);
void compositeInto(const DocumentState &state, const Rect &rect, Surface &target);

}  // namespace oma::core
