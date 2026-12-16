// Layer comps as PSD keeps them. The document lists the comps (image resource 1065: name,
// comment, id and what each captures). Every layer records its own settings in each comp, and in
// the Last Document State (id 0), in a "cmls" entry of its shmd block.
//
// Here a layer's settings are resolved once at open (the file's rows are sparse: each inherits
// the rows before it), and positions are absolute canvas positions. The file stores them relative
// to where the layer was saved, so a save rewrites them against where it is now.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "blend.h"
#include "document.h"
#include "surface.h"

namespace oma::psd { struct Descriptor; }

namespace oma::core {

// What a comp can capture (capturedInfo bits).
enum : uint32_t { kCompVisibility = 1, kCompPosition = 2, kCompAppearance = 4, kCompAll = 7 };

// One layer in one comp.
struct CompState {
    bool visible = true;
    int x = 0, y = 0;                 // the paint's canvas position; a group keeps the file's offset
    double opacity = 1, fill = 1;     // 0..1, byte steps as PSD recalls them
    Blend blend = Blend::Normal;
    bool passThrough = false;
    bool maskHidesEffects = false;    // the pixel mask cuts the finished effects
    std::shared_ptr<const std::vector<uint8_t>> effects;   // an lfx2 block; null for none
    bool hasMask = false;             // the comp records the pixel mask's own state
    bool maskEnabled = true, maskLinked = true;
    int maskX = 0, maskY = 0;         // the pixel mask's canvas position
};
bool sameCompState(const CompState &a, const CompState &b);

struct LayerCompStates {
    std::map<uint32_t, CompState> states;   // comp id -> settings; 0 is the Last Document State
    double fxRefX = 0, fxRefY = 0;           // origFXRefPoint, kept as read
};

struct LayerComp {
    uint32_t id = 0, captured = kCompAll;
    std::string name, comment;
};

struct LayerCompList {
    std::vector<LayerComp> comps;
    int64_t lastApplied = -1;        // the comp last recalled; -1 none
    // The layers' comp settings and pixels at the last comp action: an ordinary edit since then
    // makes the current state the new Last Document State.
    struct Baseline { int id = 0; CompState state; Surface pixels; };
    std::vector<Baseline> baseline;
};

// The layer's settings as a comp captures them now.
CompState captureLayer(const Layer &layer);

// Reads resource 1065's descriptor. False when it does not describe comps.
bool readCompList(const psd::Descriptor &resource, LayerCompList &out);
// Reads a layer's cmls descriptor, resolving positions against where the file put the layer
// (left/top) and its pixel mask. False when damaged.
bool readLayerComps(const psd::Descriptor &cmls, int left, int top, int maskLeft, int maskTop, bool group,
                    LayerCompStates &out);

// The 1065 resource (version word, descriptor).
std::vector<uint8_t> writeCompList(const LayerCompList &list);
// A layer's cmls descriptor (version word, descriptor), positions relative to where the file
// now puts it. lastState is its Last Document State.
std::vector<uint8_t> writeLayerComps(const LayerCompStates &states, uint32_t layerId, int left, int top, int maskLeft, int maskTop,
                                     bool group);

// Whether the document changed since the last comp action.
bool compsPending(const DocumentState &state);
// The current state as the Last Document State, and the new baseline: done before any comp
// action while edits are pending, and before a save.
void settleLastState(DocumentState &state);
// The current settings as the baseline, as a document opens.
void markCompBaseline(DocumentState &state);

// Recalls a comp (restoreLast: the Last Document State) into state. Every layer must have
// settings for it; otherwise nothing changes. False with a reason.
bool applyComp(DocumentState &state, uint32_t id, bool restoreLast, std::string *error);
// A new comp from the current settings; its id in *id.
bool createComp(DocumentState &state, const std::string &name, const std::string &comment, uint32_t captured, uint32_t *id,
                std::string *error);
bool updateComp(DocumentState &state, uint32_t id, std::string *error);
bool editComp(DocumentState &state, uint32_t id, const std::string &name, const std::string &comment, std::string *error);
bool removeComp(DocumentState &state, uint32_t id, std::string *error);

// {comps: [{id, name, comment, captured}], lastApplied, hasLastState}.
std::string compsJson(const DocumentState &state);

}  // namespace oma::core
