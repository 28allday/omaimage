// An adjustment layer's settings as the adjustment dialogs edit them. The layer keeps the reference editor’s
// own record (its key and data, and Brightness/Contrast's CgEd descriptor); an editor reads it into
// named settings (the interface's names: "exposure", "reds-cyan", "greens-hue"...) and writes it
// back.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "params.h"

namespace oma::core::filters {

struct AdjustmentRecord {
    std::string key;                 // levl, curv, brit, hue2, ...
    std::vector<uint8_t> data;
    std::vector<uint8_t> generator;  // CgEd (version and descriptor), for brit; empty otherwise
};

class AdjustmentEditor {
public:
    virtual ~AdjustmentEditor() = default;
    const std::vector<Param> &params() const { return m_params; }
    virtual double get(int index) const = 0;
    virtual void set(int index, double value) = 0;
    virtual AdjustmentRecord record() const = 0;
    // the reference editor’s integer grid for a setting (Levels and Color Balance): codes minimum..maximum,
    // each worth 1 / divisor. False for settings without one.
    virtual bool codeGrid(int index, int *minimum, int *maximum, int *divisor) const {
        (void) index; (void) minimum; (void) maximum; (void) divisor;
        return false;
    }
    // The channel the settings are on (the legacy engine’s histogram channel: 0 value, 1-3 red, green, blue).
    virtual int channel() const { return 0; }
protected:
    std::vector<Param> m_params;
};

// Curves: points per channel (0 composite, 1-3 red, green, blue), 0..255 integers as PSD
// stores them; the dialog sees them on 0..1. Or, drawn with the pencil, a map per channel: its 256
// output levels (the reference editor’s arbitrary map), which the record keeps as such.
class CurvesEditor final : public AdjustmentEditor {
public:
    explicit CurvesEditor(const AdjustmentRecord &record);
    bool valid() const { return m_valid; }
    double get(int index) const override;
    void set(int index, double value) override;
    AdjustmentRecord record() const override;
    int channel() const override { return m_channel; }
    int count() const { return m_mapped ? 0 : int(m_points[std::size_t(m_channel)].size()); }
    bool mapped() const { return m_mapped; }
    // Pencil on: each channel's curve becomes its map. Off: each map becomes points along it.
    void setMapped(bool on);
    // A pencil stroke from (x1, y1) to (x2, y2), 0..1: the map's levels under it; false off the pencil.
    bool draw(double x1, double y1, double x2, double y2);
    bool point(int i, double *x, double *y) const;
    int add(double x, double y);                 // its index, or -1
    bool move(int i, double x, double y);
    bool remove(int i);
    bool replace(const double *xy, int n);
    int closest(double x, double y, double reach) const;
    double map(double x) const;                  // the current channel's curve
private:
    AdjustmentRecord m_base;
    bool m_valid = false;
    int m_channel = 0;
    std::vector<std::pair<int, int>> m_points[4];   // (input, output), sorted by input
    bool m_mapped = false;
    std::array<std::array<uint8_t, 256>, 4> m_map{};
    double curveOf(int channel, double x) const;   // a channel's points curve, through the model
};

// An editor for the record, null when its kind has no settings edited this way (Levels and Curves
// have their own editors; Invert has none).
std::unique_ptr<AdjustmentEditor> editAdjustment(const AdjustmentRecord &record);

// A new adjustment layer's record for an operation the menus name (oma:ps-hue-saturation,
// gimp:levels...): the reference editor’s defaults. False when there is no PSD adjustment for it.
bool defaultAdjustment(const std::string &op, AdjustmentRecord *record);

// The operation name the dialogs know for a record's key ("" when none).
const char *adjustmentOp(const std::string &key);

// A readable name for the record's kind ("Hue/Saturation").
const char *adjustmentTitle(const std::string &key);

}  // namespace oma::core::filters
