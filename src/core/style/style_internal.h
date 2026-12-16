// What the layer style kernels share: the pure shape, float planes over image coordinates,
// PSD contours, the triangle blur its styles measure from, and its distance metrics.
// Everything here works on the document's encoded values.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../layerstyle.h"
#include "../psd/descriptor.h"
#include "../psd/psdfile.h"

namespace oma::core::style {

// Not a number counts as below the range: a setting read from a damaged file must not pass
// through unbounded and become an index.
inline float clampf(float v, float low, float high) { return !(v >= low) ? low : v > high ? high : v; }
inline double clampd(double v, double low, double high) { return !(v >= low) ? low : v > high ? high : v; }

// The layer's pure shape in image coordinates. Nothing covers anything outside its rect.
struct Shape {
    const float *alpha = nullptr;
    int x = 0, y = 0, w = 0, h = 0;
    float at(int ix, int iy) const {
        if (ix < x || iy < y || ix >= x + w || iy >= y + h) return 0.f;
        return clampf(alpha[std::size_t(iy - y) * w + (ix - x)], 0.f, 1.f);
    }
};

// One float per pixel over a rect of image coordinates.
struct Plane {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<float> v;
    Plane() = default;
    Plane(int x_, int y_, int w_, int h_, float value = 0.f)
        : x(x_), y(y_), w(w_), h(h_), v(std::size_t(w_) * h_, value) {}
    std::size_t size() const { return v.size(); }
    float *row(int iy) { return v.data() + std::size_t(iy - y) * w; }
    const float *row(int iy) const { return v.data() + std::size_t(iy - y) * w; }
    float at(int ix, int iy) const { return v[std::size_t(iy - y) * w + (ix - x)]; }
};

// The shape over its rect grown by margin on every side.
Plane shapePlane(const Shape &shape, int margin);

// A PSD contour as a table over 0..1: natural cubic spline pieces between corner points,
// flat past the ends. Empty when Linear.
class Contour {
public:
    struct Point { double x, y; bool smooth; };
    Contour() = default;
    explicit Contour(const std::vector<Point> &points);
    bool linear() const { return m_table.empty(); }
    float at(float v) const;
private:
    std::vector<float> m_table;
};

// One axis of the triangle blur: weights max(0, S - |k|), normalised; nothing beyond the plane.
void trianglePass(const float *in, float *out, int w, int h, double S, bool vertical);
// Both axes, in place. scratch holds a second w*h plane.
void triangleBlur(std::vector<float> &plane, std::vector<float> &scratch, int w, int h, double S);

// The distance in from the edge of Inner Glow and Outer Glow's Spread: a 5x5 chamfer (steps 1,
// sqrt 2, sqrt 5) from every pixel that is not fully opaque, each seeded at its own alpha, capped.
void glowChamfer(const float *alpha, float *d, int w, int h, float cap);
// The same metric propagated from the values already in d (0 or more at seeds).
void chamferFrom(float *d, int w, int h);
// The exact Euclidean distance to the nearest seed, between pixel centres.
void euclidean(float *d, const uint8_t *seed, int w, int h);

// the reference editor’s Noise: one fixed signed byte field over the canvas, the same in every document.
uint32_t noiseRow(int y);
int noiseAt(uint32_t row, int x);
float noiseAmount(double percent);

// The gradient of a style, in the order and units PSD stores it.
struct ColourStop { double pos, mid, c[3]; int order; };
struct OpacityStop { double pos, mid, value; };
// kLab: a Classic gradient in a Lab document, interpolated in Lab; its stops hold L/100, (a+128)/255, (b+128)/255.
enum GradientMethod { kClassic, kPerceptual, kLinear, kSmooth, kLab };
// Lab (D50) and encoded sRGB, by the transform a Lab document's pixels take at open.
void labToSrgb(const double lab[3], double rgb[3]);
void srgbToLab(const double rgb[3], double lab[3]);
constexpr int kGradientTable = 1024;
constexpr int kOpacityTable = 4097;   // every PSD stop position, 0..4096
constexpr int kNoiseGradientTable = 4096;

struct NoiseGradient {
    uint32_t seed = 0;
    double roughness = 0, minimum[4] = {}, maximum[4] = {};
    bool hsb = false, lab = false, restricted = false, transparency = false;
};

struct Gradient {
    std::vector<ColourStop> colours;
    std::vector<OpacityStop> opacities;
    int method = kClassic;
    double smoothness = 1;
    bool hasNoise = false;
    NoiseGradient noise;
    double first[3] = {0, 0, 0}, last[3] = {1, 1, 1};
};

// Colours as gamma values along the gradient, kGradientTable rows of three.
void buildGradientTable(const std::vector<ColourStop> &stops, int method, double smoothness, float *table);
void buildOpacityTable(const std::vector<OpacityStop> &stops, double smoothness, float *table);
void buildNoiseGradient(const NoiseGradient &noise, float *rgba);   // kNoiseGradientTable rows of four

// A gradient laid over a box in the layer's own coordinates, as Gradient Overlay and a
// gradient-filled Stroke draw it.
struct GradientFill {
    int style = 0;           // 0 linear, 1 radial, 2 angle, 3 reflected, 4 diamond
    double angle = 90, scale = 100, offsetX = 0, offsetY = 0;
    bool reverse = false;
    double boxX = 0, boxY = 0, boxW = 0, boxH = 0;
    // For a shape-aligned overlay the path bounds are in document coordinates.
    bool vectorOverlay = false;
    int layerX = 0, layerY = 0;
    float c1[4] = {0, 0, 0, 1}, c2[4] = {1, 1, 1, 1};
    const float *table = nullptr, *opacity = nullptr;
    double position(double px, double py) const;
    void at(double px, double py, float out[4]) const;
};

// A gradient glow's colour and opacity along the gradient, as PSD draws them.
struct GlowGradient {
    std::vector<float> colour, opacity, reach, lut;
    bool plain = false, opacityAveraged = false, clearTail = false;
    float shift = 0;
    GlowGradient(const Gradient &gradient, double radius, double range);
    float at(float x, float tie, float *colourOut) const;
    float reachAt(float glow, float jitter) const;
};

// Effect settings, read once from the descriptor.
enum class Kind { DropShadow, OuterGlow, Stroke, Bevel, InnerShadow, InnerGlow, ColourOverlay, GradientOverlay, Satin, PatternOverlay };

struct Paint {
    float colour[3] = {0, 0, 0};
    bool hasColour = false;
    Gradient gradient;
    bool hasGradient = false;
};

struct PatternTile {
    int w = 0, h = 0;
    std::vector<float> rgba;   // the document's encoded values, straight alpha
};

// A Pattern Fill layer saved without pixels, over a width x height canvas from the document's
// origin: unassociated RGBA in the document's encoding (style_patternfill.cpp).
bool paintPatternFill(const PatternTile &tile, double scalePercent, double angle, double phaseX, double phaseY,
                      bool documentLinear, int width, int height, float *rgba);

struct ReadContext {
    double globalAngle = 120, globalAltitude = 30;
    bool documentLinear = false;
    const psd::PsdFile *file = nullptr;
    int mode = -1;                                       // the document's colour mode; -1 unknown
    const std::vector<psd::InfoBlock> *globals = nullptr;   // where pattern tiles are kept
    int canvasW = 0, canvasH = 0;
    double originX = 0, originY = 0;   // the layer's stored pattern origin, in image coordinates
    double fill = 1;
    int depth = 8;
};

// A colour field as encoded values. False when the field is absent or unknown.
bool readColour(const psd::Descriptor *effect, const char *key, const ReadContext &context, float rgb[3]);
Gradient readGradient(const psd::Descriptor &effect, const ReadContext &context);
Contour readContour(const psd::Descriptor &effect, const char *key);
Blend readBlend(const psd::Descriptor &effect, const char *key, Blend fallback);
double readNumber(const psd::Descriptor &d, const char *key, double fallback);   // booleans too
// The document's pattern with this id, as tile samples. False when absent or unreadable.
bool readPatternTile(const std::vector<psd::InfoBlock> *globals, const std::string &id, bool documentLinear, PatternTile &tile);
// A gamma value as a 32-bit document stores it, when there is one.
float toDocument(float gamma, bool documentLinear);
// The legacy lrFX block as descriptors of the same keys lfx2 uses.
std::vector<std::shared_ptr<psd::Descriptor>> readLegacyEffects(const uint8_t *data, std::size_t size);

// An image of colour and coverage, trimmed to what it covers. Empty when it covers nothing.
EffectImage imageFromCoverage(const Plane &coverage, const float rgb[3], Blend blend, float opacity, bool exterior);
EffectImage imageFromPixels(int x, int y, int w, int h, const float *rgba, Blend blend, float opacity, bool exterior,
                            const float *knockout = nullptr);
inline bool isEmpty(const EffectImage &image) { return image.image.width() <= 0 || image.image.height() <= 0; }

// What is left of an exterior effect under the layer once its content goes over it at Fill:
// (1 - a) / (1 - Fill a), so that source-over supplies the remaining (1 - Fill a).
inline float concealment(float a, double fill) {
    const double denominator = 1.0 - fill * a;
    return denominator > 0 ? float(clampd((1.0 - a) / denominator, 0.0, 1.0)) : 0.f;
}

// A stroke's band and the paint it puts down, which a Drop Shadow is cut by.
struct StrokeMask {
    Plane band, paint;
    bool present() const { return !band.v.empty(); }
};

// The kernels. Each appends its images in draw order.
struct ShadowSpec {
    double offsetX = 0, offsetY = 0, radius = 0, grow = 0, opacity = 1, noise = 0;
    float colour[3] = {0, 0, 0};
    Contour contour;
    Blend blend = Blend::Normal;
    bool knockout = true;
};
// A Drop Shadow's coverage: over a rect in image coordinates, opacity included.
Plane dropShadowCoverage(const Shape &shape, const ShadowSpec &spec, bool byteArithmetic);
void cutShadow(Plane &coverage, const Shape &shape, double fill, const StrokeMask *stroke);
void drawDropShadows(const Shape &shape, const std::vector<ShadowSpec> &shadows, double fill, bool byteArithmetic, const StrokeMask *stroke, std::vector<EffectImage> &out);

struct InnerShadowSpec {
    double offsetX = 0, offsetY = 0, radius = 0, grow = 0, opacity = 1, noise = 0;
    float colour[3] = {0, 0, 0};
    Contour contour;
    Blend blend = Blend::Normal;
};
void drawInnerShadow(const Shape &shape, const InnerShadowSpec &spec, std::vector<EffectImage> &out);

struct GlowSpec {
    double radius = 0, grow = 0, range = .5, opacity = 1, noise = 0, jitter = 0;
    int technique = 0;       // 0 Softer, 1 Precise
    int source = 0;          // 0 Edge, 1 Center
    float colour[3] = {1, 1, 1};
    const Gradient *gradient = nullptr;
    Contour contour;
    Blend blend = Blend::Normal;
    bool documentLinear = false;
};
void drawInnerGlow(const Shape &shape, const GlowSpec &spec, std::vector<EffectImage> &out);
void drawOuterGlow(const Shape &shape, const GlowSpec &spec, double fill, std::vector<EffectImage> &out);

struct SatinSpec {
    double angle = 19, distance = 11, size = 14, opacity = 1;
    bool invert = true;
    float colour[3] = {0, 0, 0};
    Contour contour;
    Blend blend = Blend::Normal;
};
void drawSatin(const Shape &shape, const SatinSpec &spec, std::vector<EffectImage> &out);

enum BevelStyle { kInnerBevel, kOuterBevel, kEmboss, kPillow, kStrokeEmboss };
struct BevelSpec {
    double size = 5, depth = 100, angle = 120, altitude = 30, highlight = .75, shadow = .75, soften = 0, shapeRange = 1;
    bool down = false;
    int style = kInnerBevel, technique = 0, strokePosition = 1;
    float highlightColour[3] = {1, 1, 1}, shadowColour[3] = {0, 0, 0};
    Blend highlightBlend = Blend::Screen, shadowBlend = Blend::Multiply;
    Contour gloss, shapeContour;
};
struct BevelImages {
    std::vector<EffectImage> outside, inside;
    Plane strokeShadow, strokeHighlight;   // a Stroke Emboss's light on the band beyond the layer
};
void drawBevel(const Shape &shape, const BevelSpec &spec, double fill, BevelImages &out);
// A Stroke Emboss lights the stroke's own pixels beyond the layer: its colours, its coverage as it is.
void lightStrokeBand(EffectImage &band, const BevelImages &emboss, const BevelSpec &spec);

struct StrokeBand { double size = 3; int position = 0; float colour[3] = {0, 0, 0}; double opacity = 1; };
struct StrokeOccluder { double size, side, opacity; };
struct StrokeSpec {
    std::vector<StrokeBand> bands;      // top first; only the first can take the paint below
    std::vector<StrokeOccluder> occluders;
    bool overprint = false;
    Blend blend = Blend::Normal;
    // Fill Type: Gradient
    const Gradient *gradient = nullptr;
    GradientFill fill;
    bool align = true, noisy = false;
    int layerX = 0, layerY = 0;
    // Fill Type: Pattern
    const PatternTile *pattern = nullptr;
    double patternScale = 100, patternAngle = 0, patternPhaseX = 0, patternPhaseY = 0;
    bool documentLinear = false;
};
struct StrokeImages { std::vector<EffectImage> outside, inside; };
// mask, when not null, receives the band and paint a Drop Shadow is cut by.
void drawStroke(const Shape &shape, const StrokeSpec &spec, double fill, StrokeImages &out, StrokeMask *mask,
                const FillStrokeMask &fillStrokeMask, EffectImage *textBand = nullptr);

void drawColourOverlay(const Shape &shape, const float rgb[3], double opacity, Blend blend, std::vector<EffectImage> &out);
void drawGradientOverlay(const Shape &shape, const GradientFill &fill, bool documentLinear, double opacity, Blend blend, std::vector<EffectImage> &out);
struct PatternSpec {
    const PatternTile *tile = nullptr;
    double scale = 100, angle = 0, phaseX = 0, phaseY = 0;
    double opacity = 1;
    Blend blend = Blend::Normal;
    double minScale = 10, maxScale = 400;   // Pattern Overlay's range; a Pattern Fill layer allows 1-1000
};
void drawPatternOverlay(const Shape &shape, const PatternSpec &spec, std::vector<EffectImage> &out);

}  // namespace oma::core::style
