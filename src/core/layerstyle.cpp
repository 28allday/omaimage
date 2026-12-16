// A layer's style: reads its block, renders each enabled effect, and lists them in the order
// PSD draws them. Bottom up: Drop Shadow, Outer Glow, a Stroke's outer band, the outside of a
// Bevel, then over the layer's pixels Pattern, Gradient and Color Overlay, Satin, Inner Glow,
// Inner Shadow, Bevel, a Stroke's inner band and a Stroke Emboss.
#include "layerstyle.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <new>

#include "psd/descriptor.h"
#include "psd/psdfile.h"
#include "psd/vectormask.h"
#include "style/style_internal.h"

namespace oma::core {

using psd::Descriptor;
using psd::DescriptorValue;
using namespace style;

Rect gradientAlignmentBox(const float *alpha, int width, int height) {
    int x0 = width, y0 = height, x1 = -1, y1 = -1;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (alpha[std::size_t(y) * width + x] >= .5f) {
                x0 = std::min(x0, x); y0 = std::min(y0, y);
                x1 = std::max(x1, x); y1 = std::max(y1, y);
            }
    return x1 >= x0 ? Rect{x0, y0, x1 - x0 + 1, y1 - y0 + 1} : Rect{0, 0, width, height};
}

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Parsed {
    std::shared_ptr<Descriptor> root;
    std::vector<std::shared_ptr<Descriptor>> legacy;
    std::vector<const Descriptor *> kinds[10];
    bool visible = true;
};

int kindOf(const std::string &classId) {
    static const struct { const char *id; Kind kind; } table[] = {
        {"DrSh", Kind::DropShadow}, {"IrSh", Kind::InnerShadow}, {"OrGl", Kind::OuterGlow}, {"IrGl", Kind::InnerGlow},
        {"ebbl", Kind::Bevel}, {"SoFi", Kind::ColourOverlay}, {"GrFl", Kind::GradientOverlay}, {"FrFX", Kind::Stroke},
        {"ChFX", Kind::Satin}, {"patternFill", Kind::PatternOverlay}, {"PtFl", Kind::PatternOverlay}};
    for (const auto &entry : table) if (classId == entry.id) return int(entry.kind);
    return -1;
}

void addEffect(Parsed &parsed, const Descriptor *effect) {
    const int kind = kindOf(effect->classId);
    if (kind < 0 || readNumber(*effect, "enab", 0) == 0 || readNumber(*effect, "present", 1) == 0) return;
    parsed.kinds[kind].push_back(effect);
}

// A full lmfx wins over its lfx2 summary; lfxs is the same format on a group; the older lrFX only
// when there is no newer block.
bool parseStyle(const psd::LayerRecord &record, Parsed &parsed) {
    for (const char *key : {"lmfx", "lfx2", "lfxs"}) {
        const psd::InfoBlock *block = record.find(key);
        if (!block || block->data.size <= 8) continue;
        auto root = psd::parseDescriptor(block->data.data + 8, block->data.size - 8);
        if (!root) continue;
        parsed.root = std::move(root);
        parsed.visible = readNumber(*parsed.root, "masterFXSwitch", 1) != 0;
        for (const auto &item : parsed.root->items) {
            const DescriptorValue &value = item.second;
            if (value.kind == DescriptorValue::Object && value.object) addEffect(parsed, value.object.get());
            else if (value.kind == DescriptorValue::List)
                for (const DescriptorValue &entry : value.list)
                    if (entry.kind == DescriptorValue::Object && entry.object) addEffect(parsed, entry.object.get());
        }
        return true;
    }
    if (const psd::InfoBlock *block = record.find("lrFX")) {
        parsed.legacy = readLegacyEffects(block->data.data, block->data.size);
        for (const auto &effect : parsed.legacy) addEffect(parsed, effect.get());
        return !parsed.legacy.empty();
    }
    return false;
}

// A pattern's offset, kept within reach of any document so the tile arithmetic stays finite.
static double patternPhase(const Descriptor &phase, const char *key) { return clampd(readNumber(phase, key, 0), -1e9, 1e9); }

double lightAngle(const Descriptor &effect, const ReadContext &context) {
    return readNumber(effect, "uglg", 0) != 0 ? context.globalAngle : readNumber(effect, "lagl", 120);
}

ShadowSpec readDropShadow(const Descriptor &effect, const ReadContext &context) {
    ShadowSpec spec;
    // the original limits are 30000 for Distance and 250 for Size.
    const double a = lightAngle(effect, context) * kPi / 180, d = clampd(readNumber(effect, "Dstn", 0), -30000, 30000), s = readNumber(effect, "blur", 0);
    const double p = clampd(readNumber(effect, "Ckmt", 0) / 100, 0, 1);
    spec.offsetX = -std::cos(a) * d;
    spec.offsetY = std::sin(a) * d;
    spec.radius = std::min(s * (1 - p), 1000.0);
    spec.grow = std::min(s * p, 100.0);
    spec.opacity = readNumber(effect, "Opct", 100) / 100;
    spec.noise = clampd(readNumber(effect, "Nose", 0), 0, 100);
    if (!readColour(&effect, "Clr ", context, spec.colour)) spec.colour[0] = spec.colour[1] = spec.colour[2] = 0.f;
    spec.contour = readContour(effect, "TrnS");
    spec.blend = readBlend(effect, "Md  ", Blend::Normal);
    spec.knockout = readNumber(effect, "layerConceals", 1) != 0;
    return spec;
}

InnerShadowSpec readInnerShadow(const Descriptor &effect, const ReadContext &context) {
    InnerShadowSpec spec;
    // the original limits are 30000 for Distance and 250 for Size.
    const double a = lightAngle(effect, context) * kPi / 180, d = clampd(readNumber(effect, "Dstn", 0), -30000, 30000), s = readNumber(effect, "blur", 0);
    const double p = clampd(readNumber(effect, "Ckmt", 0) / 100, 0, 1);
    spec.offsetX = -std::cos(a) * d;
    spec.offsetY = std::sin(a) * d;
    spec.radius = clampd(s * (1 - p), 0, 250);
    spec.grow = clampd(s * p, 1, 250);
    spec.opacity = readNumber(effect, "Opct", 100) / 100;
    spec.noise = clampd(readNumber(effect, "Nose", 0), 0, 100);
    if (!readColour(&effect, "Clr ", context, spec.colour)) spec.colour[0] = spec.colour[1] = spec.colour[2] = 0.f;
    spec.contour = readContour(effect, "TrnS");
    spec.blend = readBlend(effect, "Md  ", Blend::Normal);
    return spec;
}

GlowSpec readGlow(const Descriptor &effect, const ReadContext &context, bool inner, std::deque<Gradient> &gradients) {
    GlowSpec spec;
    const double s = readNumber(effect, "blur", 0), p = clampd(readNumber(effect, "Ckmt", 0) / 100, 0, 1);
    spec.radius = clampd(s * (1 - p), 0, inner ? 250 : 1000);
    spec.grow = clampd(s * p, 0, 250);
    spec.opacity = readNumber(effect, "Opct", 100) / 100;
    spec.technique = effect.enumValue("GlwT") == "PrBL" ? 1 : 0;
    spec.source = inner && effect.enumValue("glwS") == "SrcC" ? 1 : 0;
    spec.range = clampd(readNumber(effect, "Inpr", 50) / 100, 0.01, 1);
    spec.noise = clampd(readNumber(effect, "Nose", 0), 0, 100);
    spec.jitter = clampd(readNumber(effect, "ShdN", 0), 0, 100);
    spec.contour = readContour(effect, "TrnS");
    spec.blend = readBlend(effect, "Md  ", Blend::Normal);
    spec.documentLinear = context.documentLinear;
    if (!readColour(&effect, "Clr ", context, spec.colour)) {
        gradients.push_back(readGradient(effect, context));
        spec.gradient = &gradients.back();
    }
    return spec;
}

SatinSpec readSatin(const Descriptor &effect, const ReadContext &context) {
    SatinSpec spec;
    spec.angle = clampd(readNumber(effect, "lagl", 19), -180, 180);
    spec.distance = clampd(readNumber(effect, "Dstn", 0), 0, 250);
    spec.size = clampd(readNumber(effect, "blur", 0), 0, 250);
    spec.invert = readNumber(effect, "Invr", 1) != 0;
    spec.opacity = readNumber(effect, "Opct", 100) / 100;
    if (!readColour(&effect, "Clr ", context, spec.colour)) spec.colour[0] = spec.colour[1] = spec.colour[2] = 0.f;
    spec.contour = readContour(effect, "MpgS");
    spec.blend = readBlend(effect, "Md  ", Blend::Normal);
    return spec;
}

BevelSpec readBevel(const Descriptor &effect, const ReadContext &context, int strokeSide) {
    BevelSpec spec;
    spec.size = clampd(readNumber(effect, "blur", 0), 0, 250);
    spec.depth = clampd(readNumber(effect, "srgR", 100), 1, 1000);
    const double angle = std::fmod(lightAngle(effect, context), 360);
    spec.angle = angle < 0 ? angle + 360 : angle;
    spec.altitude = readNumber(effect, "uglg", 0) != 0 ? context.globalAltitude : readNumber(effect, "Lald", 30);
    spec.highlight = clampd(readNumber(effect, "hglO", 75) / 100, 0, 1);
    spec.shadow = clampd(readNumber(effect, "sdwO", 75) / 100, 0, 1);
    spec.down = effect.enumValue("bvlD") == "Out ";
    const std::string style = effect.enumValue("bvlS"), technique = effect.enumValue("bvlT");
    spec.style = style == "OtrB" ? kOuterBevel : style == "Embs" ? kEmboss : style == "strokeEmboss" ? kStrokeEmboss : style == "PlEb" ? kPillow : kInnerBevel;
    spec.technique = technique == "PrBL" ? 1 : technique == "Slmt" ? 2 : 0;
    spec.soften = clampd(readNumber(effect, "Sftn", 0), 0, 16);
    spec.highlightBlend = readBlend(effect, "hglM", Blend::Screen);
    spec.shadowBlend = readBlend(effect, "sdwM", Blend::Multiply);
    if (spec.style == kStrokeEmboss) {
        spec.strokePosition = std::max(strokeSide - 1, 0);
        if (!strokeSide) spec.highlight = spec.shadow = 0;
    }
    spec.gloss = readContour(effect, "TrnS");
    if (readNumber(effect, "useShape", 0) != 0) spec.shapeContour = readContour(effect, "MpgS");
    spec.shapeRange = clampd(readNumber(effect, "Inpr", 100) / 100, 0, 1);
    readColour(&effect, "hglC", context, spec.highlightColour);
    readColour(&effect, "sdwC", context, spec.shadowColour);
    return spec;
}

int strokePosition(const Descriptor &effect) {
    const std::string style = effect.enumValue("Styl");
    return style == "InsF" ? 1 : style == "CtrF" ? 2 : 0;
}


std::string patternId(const Descriptor &effect) {
    if (const Descriptor *pattern = effect.child("Ptrn")) {
        const std::string id = pattern->text("Idnt");
        if (!id.empty()) return id;
    }
    return effect.text("Idnt");
}

int gradientStyle(const Descriptor &effect) {
    static const char *const types[] = {"Lnr ", "Rdl ", "Angl", "Rflc", "Dmnd"};
    const std::string type = effect.enumValue("Type");
    for (int i = 0; i < 5; ++i) if (type == types[i]) return i;
    return 0;
}

// The gradient's box in the layer's coordinates: the half-opaque pixels, or the canvas when it is
// not aligned with the layer.
void layOut(const Shape &shape, const ReadContext &context, const Descriptor &effect, GradientFill &fill, Rect alignedBox = {}) {
    fill.style = gradientStyle(effect);
    const Descriptor *offset = effect.child("Ofst");
    fill.offsetX = offset ? readNumber(*offset, "Hrzn", 0) : 0;
    fill.offsetY = offset ? readNumber(*offset, "Vrtc", 0) : 0;
    fill.reverse = readNumber(effect, "Rvrs", 0) != 0;
    if (readNumber(effect, "Algn", 1) != 0 || context.canvasW <= 0) {
        if (alignedBox.empty()) alignedBox = gradientAlignmentBox(shape.alpha, shape.w, shape.h);
        fill.boxX = alignedBox.x; fill.boxY = alignedBox.y;
        fill.boxW = alignedBox.w; fill.boxH = alignedBox.h;
    } else {
        fill.boxX = -shape.x;
        fill.boxY = -shape.y;
        fill.boxW = context.canvasW;
        fill.boxH = context.canvasH;
    }
}

// The layer's stored pattern origin, in image coordinates.
void readOrigin(const psd::LayerRecord &record, ReadContext &context) {
    const psd::InfoBlock *block = record.find("fxrp");
    if (!block || block->data.size != 16) return;
    double values[2];
    for (int i = 0; i < 2; ++i) {
        uint64_t bits = 0;
        for (int b = 0; b < 8; ++b) bits = bits << 8 | block->data.data[i * 8 + b];
        std::memcpy(&values[i], &bits, 8);
        if (!std::isfinite(values[i])) return;
    }
    context.originX = values[0];
    context.originY = values[1];
}

// The gradient's tables for a fill: sampled stops, a noise ramp, or its two ends.
void prepareGradient(const Gradient &gradient, GradientFill &fill, std::vector<float> &table, std::vector<float> &opacity) {
    if (gradient.hasNoise) {
        // A noise gradient's ramp, point-sampled as the stroke's is.
        std::vector<float> ramp(std::size_t(kNoiseGradientTable) * 4);
        buildNoiseGradient(gradient.noise, ramp.data());
        table.resize(std::size_t(kGradientTable) * 3);
        opacity.resize(kOpacityTable);
        for (int k = 0; k < kGradientTable; ++k) {
            const std::size_t at = std::min<std::size_t>(std::size_t(std::lround(double(k) / (kGradientTable - 1) * kNoiseGradientTable)), kNoiseGradientTable - 1);
            for (int c = 0; c < 3; ++c) table[std::size_t(k) * 3 + c] = ramp[at * 4 + c];
        }
        for (int k = 0; k < kOpacityTable; ++k) {
            const std::size_t at = std::min<std::size_t>(std::size_t(std::lround(double(k) / (kOpacityTable - 1) * kNoiseGradientTable)), kNoiseGradientTable - 1);
            opacity[std::size_t(k)] = ramp[at * 4 + 3];
        }
        fill.table = table.data();
        fill.opacity = opacity.data();
    } else if (!gradient.colours.empty()) {
        table.resize(std::size_t(kGradientTable) * 3);
        opacity.resize(kOpacityTable);
        buildGradientTable(gradient.colours, gradient.method, gradient.smoothness, table.data());
        buildOpacityTable(gradient.opacities, gradient.smoothness, opacity.data());
        fill.table = table.data();
        fill.opacity = opacity.data();
    } else {
        for (int c = 0; c < 3; ++c) {
            fill.c1[c] = float(gradient.first[c]);
            fill.c2[c] = float(gradient.last[c]);
        }
    }
}

void append(std::vector<EffectImage> &to, std::vector<EffectImage> &from) {
    for (EffectImage &image : from) to.push_back(std::move(image));
    from.clear();
}

}  // namespace

StylePtr renderLayerStyle(const psd::LayerRecord &record, const float *alpha, int x, int y, int width, int height,
                          const StyleContext &styleContext, const FillStrokeMask &fillStrokeMask) {
    if (!alpha || width <= 0 || height <= 0) return nullptr;
    try {
        Parsed parsed;
        if (!parseStyle(record, parsed) || !parsed.visible) return nullptr;
        std::size_t effectCount = 0;
        for (const auto &list : parsed.kinds) effectCount += list.size();
        if (!effectCount) return nullptr;

        ReadContext context;
        context.globalAngle = styleContext.globalAngle;
        context.globalAltitude = styleContext.globalAltitude;
        context.documentLinear = styleContext.depth == 32;
        context.file = styleContext.file;
        context.depth = styleContext.depth;
        context.canvasW = styleContext.file ? styleContext.file->width() : styleContext.canvasW;
        context.canvasH = styleContext.file ? styleContext.file->height() : styleContext.canvasH;
        context.mode = styleContext.file ? styleContext.file->mode() : styleContext.mode;
        context.globals = styleContext.file ? &styleContext.file->globalInfo() : styleContext.globals;
        if (const psd::InfoBlock *fill = record.find("iOpa"); fill && fill->data.size >= 1) context.fill = fill->data.data[0] / 255.0;
        readOrigin(record, context);

        const Shape shape{alpha, x, y, width, height};
        const auto list = [&](Kind kind) -> const std::vector<const Descriptor *> & { return parsed.kinds[int(kind)]; };
        auto rendered = std::make_shared<RenderedStyle>();
        std::deque<Gradient> gradients;
        std::deque<PatternTile> tiles;

        // Strokes first: a Drop Shadow is cut by the band of the top stroke that knocks.
        StrokeImages strokes;
        StrokeMask strokeMask;
        const auto &strokeList = list(Kind::Stroke);
        const auto readStroke = [&](const Descriptor &effect, StrokeSpec &spec) {
            StrokeBand band;
            band.size = clampd(readNumber(effect, "Sz  ", 3), 0, 250);
            band.position = strokePosition(effect);
            band.opacity = clampd(readNumber(effect, "Opct", 100) / 100, 0, 1);
            const std::string paint = effect.enumValue("PntT");
            spec.blend = readBlend(effect, "Md  ", Blend::Normal);
            spec.overprint = readNumber(effect, "overprint", 0) != 0;
            spec.documentLinear = context.documentLinear;
            spec.layerX = x;
            spec.layerY = y;
            if (paint == "GrFl") {
                gradients.push_back(readGradient(effect, context));
                Gradient &gradient = gradients.back();
                spec.gradient = &gradient;
                spec.noisy = gradient.hasNoise;
                layOut(shape, context, effect, spec.fill);
                spec.fill.angle = clampd(readNumber(effect, "Angl", 90), -360, 360);
                spec.fill.scale = clampd(readNumber(effect, "Scl ", 100), 1, 1000);
                spec.align = readNumber(effect, "Algn", 1) != 0;
                rendered->canvasAligned |= !spec.align;
                // A stroke's gradient spans its band too: its outer part grows the box.
                int grow = int(std::lround(band.position == 0 ? band.size : band.position == 2 ? band.size / 2 : 0));
                if (spec.align) {
                    if (spec.noisy) grow = std::max(1, grow);
                    spec.fill.boxX -= grow;
                    spec.fill.boxY -= grow;
                    spec.fill.boxW += 2 * grow;
                    spec.fill.boxH += 2 * grow;
                } else if (spec.noisy) {
                    spec.fill.boxX -= grow;
                    spec.fill.boxY -= grow;
                    spec.fill.boxW += 2 * grow;
                    spec.fill.boxH += 2 * grow;
                }
                for (int c = 0; c < 3; ++c) band.colour[c] = toDocument(float(gradient.first[c]), context.documentLinear);
            } else if (paint == "Ptrn") {
                tiles.emplace_back();
                if (readPatternTile(context.globals, patternId(effect), context.documentLinear, tiles.back())) spec.pattern = &tiles.back();
                const bool linked = readNumber(effect, "Lnkd", 1) != 0;
                rendered->canvasAligned |= !linked;
                const Descriptor *phase = effect.child("phase");
                spec.patternScale = clampd(readNumber(effect, "Scl ", 100), 1, 1000);
                spec.patternAngle = clampd(readNumber(effect, "Angl", 0), -360, 360);
                spec.patternPhaseX = (phase ? patternPhase(*phase, "Hrzn") : 0) + (linked ? context.originX : 0);
                spec.patternPhaseY = (phase ? patternPhase(*phase, "Vrtc") : 0) + (linked ? context.originY : 0);
            } else {
                readColour(&effect, "Clr ", context, band.colour);
            }
            spec.bands.insert(spec.bands.begin(), band);
        };
        const auto knocks = [](const StrokeSpec &spec) {
            if (spec.overprint) return false;
            for (const StrokeBand &band : spec.bands) if (band.position != 1) return true;
            return false;
        };
        if (!strokeList.empty()) {
            bool mixed = false;
            const Blend first = readBlend(*strokeList[0], "Md  ", Blend::Normal);
            for (const Descriptor *effect : strokeList) if (readBlend(*effect, "Md  ", Blend::Normal) != first) mixed = true;
            if (strokeList.size() > 1)
                for (const Descriptor *effect : strokeList) if (effect->enumValue("PntT") != "SClr" && !effect->enumValue("PntT").empty()) mixed = true;
            if (mixed) {
                // Each keeps its mode, measured from the same shape, and is occluded by those above.
                std::vector<StrokeOccluder> higher;
                std::vector<StrokeImages> each(strokeList.size());
                for (std::size_t i = 0; i < strokeList.size(); ++i) {
                    StrokeSpec spec;
                    readStroke(*strokeList[i], spec);
                    spec.occluders = higher;
                    StrokeMask *mask = !strokeMask.present() && knocks(spec) && readNumber(*strokeList[i], "Opct", 100) >= 0 ? &strokeMask : nullptr;
                    drawStroke(shape, spec, context.fill, each[i], mask, fillStrokeMask);
                    if (readNumber(*strokeList[i], "overprint", 0) == 0)
                        higher.push_back({clampd(readNumber(*strokeList[i], "Sz  ", 3), 0, 250), double(strokePosition(*strokeList[i])), readNumber(*strokeList[i], "Opct", 100) > 0 ? 1.0 : 0.0});
                }
                // The top of the list is drawn last.
                for (auto it = each.rbegin(); it != each.rend(); ++it) {
                    append(strokes.outside, it->outside);
                    append(strokes.inside, it->inside);
                }
            } else {
                // Repeats fold into one drawing, every band measured from the shape, top first.
                StrokeSpec spec;
                for (auto it = strokeList.rbegin(); it != strokeList.rend(); ++it) readStroke(**it, spec);
                EffectImage *textBand = nullptr;
                if (effectCount == 1 && styleContext.textGamma && !context.documentLinear && !spec.overprint &&
                    spec.blend == Blend::Normal && spec.bands.front().position == 2)
                    textBand = &rendered->centeredTextStroke.emplace();
                drawStroke(shape, spec, context.fill, strokes, knocks(spec) ? &strokeMask : nullptr, fillStrokeMask, textBand);
            }
        }
        const int strokeSide = strokeList.empty() ? 0 : 1 + strokePosition(*strokeList[0]);

        std::vector<EffectImage> &effects = rendered->effects;

        // Exterior, bottom first.
        if (!list(Kind::DropShadow).empty()) {
            std::vector<ShadowSpec> shadows;
            for (const Descriptor *effect : list(Kind::DropShadow)) shadows.push_back(readDropShadow(*effect, context));
            const bool coversItself = !std::strncmp(record.blendKey, "norm", 4) || !std::strncmp(record.blendKey, "diss", 4);
            drawDropShadows(shape, shadows, coversItself ? context.fill : 0.0, styleContext.depth == 8, strokeMask.present() ? &strokeMask : nullptr, effects);
        }
        for (auto it = list(Kind::OuterGlow).rbegin(); it != list(Kind::OuterGlow).rend(); ++it)
            drawOuterGlow(shape, readGlow(**it, context, false, gradients), context.fill, effects);

        BevelImages bevels, strokeEmboss;
        for (auto it = list(Kind::Bevel).rbegin(); it != list(Kind::Bevel).rend(); ++it) {
            BevelSpec spec = readBevel(**it, context, strokeSide);
            if (spec.style == kStrokeEmboss) {
                drawBevel(shape, spec, context.fill, strokeEmboss);
                for (EffectImage &band : strokes.outside) lightStrokeBand(band, strokeEmboss, spec);
            } else {
                drawBevel(shape, spec, context.fill, bevels);
            }
        }
        append(effects, strokes.outside);
        append(effects, bevels.outside);

        // Interior, bottom first; a repeated effect's top of list is drawn last.
        for (auto it = list(Kind::PatternOverlay).rbegin(); it != list(Kind::PatternOverlay).rend(); ++it) {
            const Descriptor &effect = **it;
            tiles.emplace_back();
            if (!readPatternTile(context.globals, patternId(effect), context.documentLinear, tiles.back())) continue;
            PatternSpec spec;
            spec.tile = &tiles.back();
            spec.scale = readNumber(effect, "Scl ", 100);
            spec.angle = clampd(readNumber(effect, "Angl", 0), -360, 360);
            const bool linked = readNumber(effect, "Algn", 1) != 0;
            rendered->canvasAligned |= !linked;
            const Descriptor *phase = effect.child("phase");
            spec.phaseX = (phase ? patternPhase(*phase, "Hrzn") : 0) + (linked ? context.originX : 0);
            spec.phaseY = (phase ? patternPhase(*phase, "Vrtc") : 0) + (linked ? context.originY : 0);
            spec.opacity = readNumber(effect, "Opct", 100) / 100;
            spec.blend = readBlend(effect, "Md  ", Blend::Normal);
            drawPatternOverlay(shape, spec, effects);
        }
        for (auto it = list(Kind::GradientOverlay).rbegin(); it != list(Kind::GradientOverlay).rend(); ++it) {
            const Descriptor &effect = **it;
            rendered->canvasAligned |= readNumber(effect, "Algn", 1) == 0;
            const Gradient gradient = readGradient(effect, context);
            GradientFill fill;
            layOut(shape, context, effect, fill, styleContext.gradientOverlayBox);
            if (fill.style == 0 && readNumber(effect, "Algn", 1) != 0 &&
                (record.find("SoCo") || record.find("GdFl") || record.find("PtFl"))) {
                const auto *path = record.find("vmsk");
                if (!path) path = record.find("vsms");
                if (path) {
                    const auto box = psd::quantizedVectorPathBounds(path->data.data, path->data.size, context.canvasW, context.canvasH);
                    if (box) {
                        fill.boxX = box->left;
                        fill.boxY = box->top;
                        fill.boxW = box->right - box->left;
                        fill.boxH = box->bottom - box->top;
                        fill.layerX = shape.x; fill.layerY = shape.y; fill.vectorOverlay = true;
                    }
                }
            }
            fill.angle = clampd(readNumber(effect, "Angl", 90), -180, 180);
            fill.scale = clampd(readNumber(effect, "Scl ", 100), 10, 150);
            fill.offsetX = clampd(fill.offsetX, -100, 100);
            fill.offsetY = clampd(fill.offsetY, -100, 100);
            std::vector<float> table, opacity;
            prepareGradient(gradient, fill, table, opacity);
            drawGradientOverlay(shape, fill, context.documentLinear, readNumber(effect, "Opct", 100) / 100, readBlend(effect, "Md  ", Blend::Normal), effects);
        }
        for (auto it = list(Kind::ColourOverlay).rbegin(); it != list(Kind::ColourOverlay).rend(); ++it) {
            float rgb[3] = {0, 0, 0};
            readColour(*it, "Clr ", context, rgb);
            drawColourOverlay(shape, rgb, readNumber(**it, "Opct", 100) / 100, readBlend(**it, "Md  ", Blend::Normal), effects);
        }
        for (auto it = list(Kind::Satin).rbegin(); it != list(Kind::Satin).rend(); ++it) drawSatin(shape, readSatin(**it, context), effects);
        for (auto it = list(Kind::InnerGlow).rbegin(); it != list(Kind::InnerGlow).rend(); ++it)
            drawInnerGlow(shape, readGlow(**it, context, true, gradients), effects);
        for (auto it = list(Kind::InnerShadow).rbegin(); it != list(Kind::InnerShadow).rend(); ++it) drawInnerShadow(shape, readInnerShadow(**it, context), effects);
        for (auto *bands : {&bevels.inside, &strokes.inside, &strokeEmboss.inside})
            for (EffectImage &effect : *bands) effect.aboveVectorStroke = true;
        append(effects, bevels.inside);
        for (EffectImage &stroke : strokes.inside)
            stroke.blendsStrokeWithBackdrop = stroke.blend != Blend::Normal && stroke.blend != Blend::Dissolve;
        append(effects, strokes.inside);
        append(effects, strokeEmboss.inside);

        // Nothing at zero opacity draws, unless it still takes away the paint it covers.
        effects.erase(std::remove_if(effects.begin(), effects.end(), [](const EffectImage &e) { return e.opacity <= 0.f && e.knockout.width() <= 0; }), effects.end());
        if (effects.empty()) return nullptr;
        return rendered;
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}

int psdNoiseByte(int x, int y) { return uint8_t(noiseAt(noiseRow(y), x)); }

bool renderFillLayer(const psd::LayerRecord &record, const float *box, int width, int height, const StyleContext &styleContext, std::vector<float> &rgba) {
    if (width <= 0 || height <= 0) return false;
    try {
        ReadContext context;
        context.documentLinear = styleContext.depth == 32;
        context.file = styleContext.file;
        context.mode = styleContext.file ? styleContext.file->mode() : styleContext.mode;
        context.globals = styleContext.file ? &styleContext.file->globalInfo() : styleContext.globals;
        context.depth = styleContext.depth;
        context.canvasW = width;
        context.canvasH = height;
        readOrigin(record, context);
        const std::vector<float> ones(std::size_t(width) * height, 1.f);
        const Shape whole{ones.data(), 0, 0, width, height}, bounds{box ? box : ones.data(), 0, 0, width, height};
        std::vector<EffectImage> images;
        for (const char *key : {"GdFl", "PtFl"}) {
            const psd::InfoBlock *block = record.find(key);
            if (!block || block->data.size <= 4) continue;
            const auto descriptor = psd::parseDescriptor(block->data.data + 4, block->data.size - 4);
            if (!descriptor) return false;
            const Descriptor &d = *descriptor;
            if (key[0] == 'G') {
                const Gradient gradient = readGradient(d, context);
                GradientFill fill;
                layOut(bounds, context, d, fill);
                fill.angle = clampd(readNumber(d, "Angl", 90), -360, 360);
                fill.scale = clampd(readNumber(d, "Scl ", 100), 10, 1000);
                std::vector<float> table, opacity;
                prepareGradient(gradient, fill, table, opacity);
                drawGradientOverlay(whole, fill, context.documentLinear, 1, Blend::Normal, images);
            } else {
                // Encoded bytes: the fill is built as PSD builds it, then put in the document's encoding.
                PatternTile tile;
                if (!readPatternTile(context.globals, patternId(d), false, tile)) return false;
                const Descriptor *phase = d.child("phase");
                rgba.assign(std::size_t(width) * height * 4, 0.f);
                return paintPatternFill(tile, clampd(readNumber(d, "Scl ", 100), 1, 1000), clampd(readNumber(d, "Angl", 0), -360, 360),
                                        phase ? patternPhase(*phase, "Hrzn") : 0, phase ? patternPhase(*phase, "Vrtc") : 0,
                                        context.documentLinear, width, height, rgba.data());
            }
            rgba.assign(std::size_t(width) * height * 4, 0.f);
            if (images.empty()) return true;
            const EffectImage &image = images.front();
            for (int y = 0; y < image.image.height(); ++y)
                image.image.read({0, y, image.image.width(), 1}, rgba.data() + (std::size_t(y + image.y) * width + image.x) * 4);
            return true;
        }
        return false;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

}  // namespace oma::core
