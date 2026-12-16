// The paint core's arithmetic: brush tips, where dabs fall along a stroke, and the stroke's
// coverage. The bridge (bridge_paint.inc) applies that coverage to a layer, a mask or Quick Mask.
//
// The model is the reference editor’s. A stroke's coverage starts at nothing. Each dab raises it toward the
// dab's ceiling (the tip's value there times the dab's opacity) by the flow, and never lowers it,
// so opacity caps the stroke however often it crosses itself while flow builds up toward that cap.
// The Airbrush builds without a ceiling.
#pragma once
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "selection.h"

namespace oma::core {

// A parametric tip, as the legacy engine’s generated brushes: a circle, square or diamond whose diameter is the
// brush size along its long axis, optionally with spikes.
struct Tip {
    double diameter = 40;
    double hardness = 1;       // 0 soft .. 1 hard (an antialiased edge)
    double roundness = 1;      // short axis over long axis, 0.01..1
    double angle = 0;          // degrees, counter-clockwise on the canvas
    bool aliased = false;      // the Pencil: a pixel is in or out by its centre
    int shape = 0;             // 0 circle, 1 square, 2 diamond
    int spikes = 2;            // 2..20; more than 2 makes a star
};

// How far an offset from the tip's centre lies, in pixels along the long axis: the tip's edge is
// at diameter / 2 whatever its shape, aspect, angle and spikes.
double tipDistance(const Tip &tip, double dx, double dy);
// the legacy engine’s generated falloff at distance d of radius r: gauss((d / r)^(0.4 / (1 - hardness))), where
// gauss is the legacy engine’s smooth step; nothing beyond r.
double tipFalloff(double hardness, double d, double r);
// The tip's value at an offset from its centre, 0..1, before antialiasing.
double tipValue(const Tip &tip, double dx, double dy);

// One dab centred at (x, y). Each pixel takes the falloff averaged over a pixel's width of distance
// (the legacy engine’s antialiasing); the Pencil's pixels are in or out. A dab smaller than a pixel keeps its
// area as a fainter pixel.
Coverage dab(const Tip &tip, double x, double y);

// A bitmap tip ready to paint: its coverage and, for a colour tip, its colours in linear sRGB.
// Box-reduced copies keep small dabs of a large tip smooth.
class TipImage {
public:
    // mask: width * height coverage bytes; rgb: width * height sRGB byte triples, or null.
    TipImage(int width, int height, const uint8_t *mask, const uint8_t *rgb);
    int width() const { return m_levels.front().w; }
    int height() const { return m_levels.front().h; }
    bool colour() const { return m_colour; }
    // A dab whose larger side is size pixels, turned by angle degrees counter-clockwise, centred
    // at (x, y). For a colour tip, colour receives 3 linear sRGB values per pixel of the result.
    Coverage dab(double size, double angle, double x, double y, bool aliased, std::vector<float> *colour) const;
private:
    struct Level {
        int w = 0, h = 0;
        std::vector<float> a, c;   // coverage; colour premultiplied by it
    };
    std::vector<Level> m_levels;
    bool m_colour = false;
};

// A stroke's coverage over the canvas, held in tiles touched so far.
class StrokeBuffer {
public:
    static constexpr int kTile = 64;
    float at(int x, int y) const;
    float &ref(int x, int y);
    // Raises coverage toward ceiling * dab by flow; with build, adds to it without a ceiling. A
    // colour tip's dab brings colour, 4 values per pixel of its rect: what it adds is mixed into
    // the colour already laid in proportion.
    void deposit(const Coverage &dab, double ceiling, double flow, bool build, int width, int height,
                 const float *colour = nullptr);
    // w values of row y from x on (zero where nothing was laid).
    void readRow(int x, int y, int w, float *out) const;
    // The laid colour along a row, 4 values per pixel (zero where none was laid).
    void readColourRow(int x, int y, int w, float *out) const;
    bool hasColour() const { return !m_colour.empty(); }
    Rect touched() const { return m_touched; }
private:
    std::unordered_map<int64_t, std::vector<float>> m_tiles, m_colour;
    Rect m_touched;
};

// A pointer sample along a stroke.
struct StrokePoint {
    double x = 0, y = 0, pressure = 1;
};

// Places dabs along a stroke: one where it starts, then one each spacing pixels of travel,
// pressure interpolated between samples. spacing(pressure) gives the distance for the dab there.
class DabSpacer {
public:
    void begin(const StrokePoint &at, const std::function<void(const StrokePoint &)> &place);
    void moveTo(const StrokePoint &to, const std::function<double(double pressure)> &spacing,
                const std::function<void(const StrokePoint &)> &place);
private:
    StrokePoint m_last;
    double m_carried = 0;   // travel since the last dab
};

// the reference editor’s brush Smoothing: each sample becomes a weighted average of the recent ones, newest
// heaviest. quality is how many are kept (1..100); factor how far the weight reaches back (3..1000).
class Smoother {
public:
    Smoother(int quality, double factor) : m_quality(quality), m_factor(factor) {}
    StrokePoint add(const StrokePoint &p);
private:
    int m_quality;
    double m_factor;
    std::vector<StrokePoint> m_recent;
};

// A pressure response: a piecewise-linear curve through points (x ascending from 0 to 1).
double curveValue(const std::vector<double> &xy, double pressure);

}  // namespace oma::core
