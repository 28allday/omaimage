#include "../../common/parallel.h"
#include "psdimport.h"
#include "artboardcanvas.h"
#include "psdoriginal.h"
#include "nativecolour.h"
#include "layercolour.h"
#include <mutex>
#include "../../psd/duotone.h"
#include "psd-filter-mask-byte.h"
#include "../comps.h"
#include "../selection.h"

#include <lcms2.h>

#include <algorithm>
#include <unordered_map>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "descriptor.h"
#include "filtereffects.h"
#include "framegeometry.h"
#include "linked.h"
#include "psdfile.h"
#include "vectormask.h"
#include "../sha256.h"
#include "../smartfilters.h"
#include "../smart.h"
#include "../text/textrecord.h"
#include "../text/typeimport.h"

namespace oma::core {

using namespace psd;

namespace nativecolour {
namespace {
std::mutex preferenceLock;
std::string preferencePath;
std::vector<uint8_t> preference;
}
void setAssumedProfile(const char *path) {
    std::vector<uint8_t> bytes;
    if (path && *path) {
        gchar *data = nullptr;
        gsize size = 0;
        if (!g_file_get_contents(path, &data, &size, nullptr)) return;
        bytes.assign(data, data + size);
        g_free(data);
        if (!isCmykProfile(bytes)) return;
        cmsHPROFILE profile = cmsOpenProfileFromMem(bytes.data(), cmsUInt32Number(bytes.size()));
        if (!profile) return;
        cmsCloseProfile(profile);
    }
    std::lock_guard lock(preferenceLock);
    preferencePath = path ? path : "";
    preference = std::move(bytes);
}
std::string assumedProfilePath() { std::lock_guard lock(preferenceLock); return preferencePath; }
std::vector<uint8_t> defaultProfile() { std::lock_guard lock(preferenceLock); return preference; }
}  // namespace nativecolour

namespace {

// The frame geometry reader takes the retained records together because the
// vector-mask knots and the frame descriptor describe the same path.
template<class Find>
std::vector<uint8_t> frameGeometry(Find find) {
    std::vector<uint8_t> bytes;
    for (const char *key : {"frgb", "vsms", "vmsk", "vogk", "vstk"}) {
        const Span data = find(key);
        if (data.empty()) continue;
        bytes.insert(bytes.end(), {'8', 'B', 'I', 'M'});
        bytes.insert(bytes.end(), key, key + 4);
        for (int shift = 24; shift >= 0; shift -= 8) bytes.push_back(uint8_t(data.size >> shift));
        bytes.insert(bytes.end(), data.data, data.data + data.size);
        if (data.size % 2) bytes.push_back(0);
    }
    return bytes;
}

LayerPtr readShapeStroke(int width, int height, double resolution, const LayerRecord &record, bool frame) {
    if ((frame && !record.find("frgb")) || !record.find("vstk")) return nullptr;
    const auto geometry = frameGeometry([&](const char *key) {
        const InfoBlock *block = record.find(key);
        return block ? block->data : Span{};
    });
    auto stroke = std::make_shared<Layer>();
    const auto store = [](const int rect[4], const double colour[3], int y, int rows, const guint8 *coverage, void *user) {
        auto &layer = *static_cast<Layer *>(user);
        if (!y) {
            layer.x = rect[0];
            layer.y = rect[1];
            layer.pixels = Surface(rect[2], rect[3]);
        }
        std::vector<float> rgba;
        for (int row = 0; row < rows; ++row) {
            const guint8 *line = coverage + std::size_t(row) * rect[2];
            for (int x = 0; x < rect[2];) {
                while (x < rect[2] && !line[x]) ++x;
                const int start = x;
                while (x < rect[2] && line[x]) ++x;
                if (start == x) break;
                rgba.resize(std::size_t(x - start) * 4);
                for (int col = start; col < x; ++col) {
                    float *p = rgba.data() + std::size_t(col - start) * 4;
                    std::copy_n(colour, 3, p);
                    p[3] = line[col] / 255.f;
                }
                layer.pixels.write({start, y + row, x - start, 1}, rgba.data());
            }
        }
    };
    return (frame ? oma_core_frame_coverage : oma_core_vector_stroke_coverage)(geometry.data(), geometry.size(), width, height,
                                   resolution, store, stroke.get()) ? stroke : nullptr;
}

LayerPtr readShapeStroke(const PsdFile &file, const LayerRecord &record, bool frame) {
    return readShapeStroke(file.width(), file.height(), file.resolution(), record, frame);
}

// Turns a mode's native numbers into encoded RGB, for modes we do not yet keep natively.
class NativeConverter {
public:
    explicit NativeConverter(const PsdFile &file, const std::vector<uint8_t> *assumed, int intent = INTENT_PERCEPTUAL) : m_mode(file.mode()), m_labScale(file.depth() == 16 ? 256.f : 255.f) {
        if (m_mode != kCMYK && m_mode != kLab) return;
        cmsHPROFILE from = nullptr;
        if (m_mode == kLab) {
            from = cmsCreateLab4Profile(nullptr);
        } else {
            Span icc = file.iccProfile();
            if (icc.empty() && assumed) icc = {assumed->data(), assumed->size()};
            if (!icc.empty()) from = cmsOpenProfileFromMem(icc.data, cmsUInt32Number(icc.size));
            if (from && cmsGetColorSpace(from) != cmsSigCmykData) {
                cmsCloseProfile(from);
                from = nullptr;
            }
        }
        if (!from) return;
        cmsHPROFILE to = cmsCreate_sRGBProfile();
        if (intent < 0) {
            const auto preferred = cmsGetHeaderRenderingIntent(from);
            intent = m_mode == kCMYK && preferred <= INTENT_ABSOLUTE_COLORIMETRIC ? int(preferred) : INTENT_RELATIVE_COLORIMETRIC;
        }
        m_transform = cmsCreateTransform(from, m_mode == kLab ? TYPE_Lab_FLT : TYPE_CMYK_FLT, to, TYPE_RGB_FLT, intent, m_mode == kCMYK && intent == INTENT_RELATIVE_COLORIMETRIC ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0);
        cmsCloseProfile(from);
        cmsCloseProfile(to);
    }
    ~NativeConverter() { if (m_transform) cmsDeleteTransform(m_transform); }
    // channels holds the mode's planes for one pixel, 0..1. Writes encoded RGB.
    void convert(const float *channels, float *rgb) const {
        if (m_mode == kLab) {
            if (m_transform) {
                const cmsCIELab lab{channels[0] * 100.0, channels[1] * m_labScale - 128.0, channels[2] * m_labScale - 128.0};
                const float in[3] = {float(lab.L), float(lab.a), float(lab.b)};
                cmsDoTransform(m_transform, in, rgb, 1);
            } else {
                rgb[0] = rgb[1] = rgb[2] = channels[0];
            }
            return;
        }
        // Stored as 1 - ink.
        if (m_transform) {
            const float in[4] = {(1.f - channels[0]) * 100.f, (1.f - channels[1]) * 100.f, (1.f - channels[2]) * 100.f, (1.f - channels[3]) * 100.f};
            cmsDoTransform(m_transform, in, rgb, 1);
        } else {
            for (int c = 0; c < 3; ++c) rgb[c] = channels[c] * channels[3];
        }
        for (int c = 0; c < 3; ++c) rgb[c] = std::clamp(rgb[c], 0.f, 1.f);
    }
private:
    int m_mode;
    float m_labScale;
    cmsHTRANSFORM m_transform = nullptr;
};

// Assembles planes into RGBA for one colour mode. alpha may be null.
void assemble(const PsdFile &file, const NativeConverter &native, const std::vector<std::vector<float>> &planes,
              const std::vector<float> *alpha, std::size_t count, float *rgba) {
    const int mode = file.mode();
    const int colours = file.colourChannels();
    const uint8_t *table = file.colourModeData().data;
    // Indexed PSDs can mark one palette entry transparent without an alpha
    // channel. Honour the same entry in the preview and the editable layer.
    int transparentIndex = -1;
    if (mode == kIndexed && file.depth() == 8) {
        const ImageResource *r = file.resource(1047);
        if (r && r->data.size >= 2 && r->data.data[0] == 0) transparentIndex = r->data.data[1];
    }
    for (std::size_t i = 0; i < count; ++i) {
        float *out = rgba + i * 4;
        const auto plane = [&](int c) -> float {
            return c < int(planes.size()) && !planes[std::size_t(c)].empty() ? planes[std::size_t(c)][i] : 0.f;
        };
        out[3] = alpha ? (*alpha)[i] : 1.f;
        switch (mode) {
        case kRGB:
            out[0] = plane(0); out[1] = plane(1); out[2] = plane(2);
            break;
        case kIndexed: {
            const int index = std::clamp(int(plane(0) * 255.f + .5f), 0, 255);
            for (int c = 0; c < 3; ++c) out[c] = table[std::size_t(c) * 256 + index] / 255.f;
            if (index == transparentIndex) out[3] = 0.f;
            break;
        }
        case kCMYK: case kLab: {
            float values[4];
            for (int c = 0; c < colours && c < 4; ++c) values[c] = plane(c);
            native.convert(values, out);
            break;
        }
        case kMultichannel:
            out[0] = plane(0);
            out[1] = planes.size() > 1 ? plane(1) : out[0];
            out[2] = planes.size() > 2 ? plane(2) : out[0];
            break;
        default:
            out[0] = out[1] = out[2] = plane(0);
            break;
        }
    }
}

MaskPtr maskFromPlane(std::vector<float> &plane, int x, int y, int width, int height, float outside, bool disabled) {
    auto mask = std::make_shared<LayerMask>();
    mask->x = x;
    mask->y = y;
    mask->outside = outside;
    mask->disabled = disabled;
    if (width > 0 && height > 0) {
        mask->pixels = Surface(width, height);
        std::vector<float> rgba(std::size_t(width) * 4);
        for (int row = 0; row < height; ++row) {
            for (int column = 0; column < width; ++column) {
                const float v = plane[std::size_t(row) * width + column];
                rgba[std::size_t(column) * 4] = rgba[std::size_t(column) * 4 + 1] = rgba[std::size_t(column) * 4 + 2] = v;
                rgba[std::size_t(column) * 4 + 3] = 1.f;
            }
            mask->pixels.write({0, row, width, 1}, rgba.data());
        }
    }
    return mask;
}

MaskPtr readMask(const PsdFile &file, const Channel &channel, const Rect32 &rect, uint8_t outsideByte, bool disabled, double density, double feather, bool *ok) {
    const int64_t w = rect.width(), h = rect.height();
    std::vector<float> plane;
    if (w > 0 && h > 0) {
        // The rect is the file's word; the stored bytes say whether it can be true.
        if (!file.channelCanHold(channel, w, h)) {
            *ok = false;
            return nullptr;
        }
        requirePlaneMemory(w, h);
        plane.resize(std::size_t(w * h));
        if (!file.decodeChannel(channel, w, h, plane.data())) {
            *ok = false;
            return nullptr;
        }
    }
    int x = rect.left, y = rect.top, width = int(std::max<int64_t>(w, 0)), height = int(std::max<int64_t>(h, 0));
    float outside = outsideByte / 255.f;
    applyMaskParameters(plane, x, y, width, height, outside, density, feather);
    if (density < 1.0) outside = 1.f - float(std::clamp(density, 0.0, 1.0)) * (1.f - outside);
    return maskFromPlane(plane, x, y, width, height, outside, disabled);
}

// The colour of a solid fill record, in the document's encoded values.
bool solidFillColour(const LayerRecord &record, int mode, Colour *colour) {
    const InfoBlock *block = record.find("SoCo");
    if (!block || block->data.size < 8) return false;
    auto descriptor = parseDescriptor(block->data.data + 4, block->data.size - 4);
    if (!descriptor) return false;
    const Descriptor *c = descriptor->child("Clr ");
    if (!c) return false;
    if (c->classId == "RGBC") {
        if (c->find("redFloat"))
            *colour = {float(c->number("redFloat")), float(c->number("greenFloat")), float(c->number("blueFloat")), 1.f};
        else
            *colour = {float(c->number("Rd  ") / 255.0), float(c->number("Grn ") / 255.0), float(c->number("Bl  ") / 255.0), 1.f};
        return true;
    }
    if (c->classId == "Grsc") {
        const float v = 1.f - float(c->number("Gry ") / 100.0);
        *colour = {v, v, v, 1.f};
        return true;
    }
    if (mode == kLab || mode == kCMYK) return false;
    return false;
}

bool hasStyleBlock(const LayerRecord &record) {
    return record.find("lmfx") || record.find("lfx2") || record.find("lfxs") || record.find("lrFX");
}

// A one-byte switch in an additional-information block; fallback when it is absent.
bool infoSwitch(const LayerRecord &record, const char *key, bool fallback) {
    const InfoBlock *block = record.find(key);
    return block && block->data.size >= 1 && block->data.data[0] <= 1 ? block->data.data[0] != 0 : fallback;
}

MaskPtr hidingEffects(const MaskPtr &mask, bool hides) {
    if (!mask || mask->hidesEffects == hides) return mask;
    auto copy = std::make_shared<LayerMask>(*mask);
    copy->hidesEffects = hides;
    return copy;
}

// Multiplies coverage over a rect by a mask.
void multiplyByMask(const LayerMask &mask, int x, int y, int width, int height, float *coverage) {
    if (mask.disabled) return;
    const Rect bounds{mask.x, mask.y, mask.pixels.width(), mask.pixels.height()};
    std::vector<float> row(std::size_t(std::max(bounds.w, 0)) * 4);
    for (int iy = y; iy < y + height; ++iy) {
        const Rect part = Rect{x, iy, width, 1}.intersected(bounds);
        if (!part.empty()) mask.pixels.read({part.x - bounds.x, iy - bounds.y, part.w, 1}, row.data());
        for (int ix = x; ix < x + width; ++ix) {
            float value = mask.outside;
            if (!part.empty() && ix >= part.x && ix < part.x + part.w) value = row[std::size_t(ix - part.x) * 4];
            coverage[std::size_t(iy - y) * width + (ix - x)] *= 1.f - mask.density * (1.f - value);
        }
    }
}

// A gradient on a shape is positioned against its vector outline. A pixel mask
// reveals less of that ramp without moving its endpoints.
void fillAlignment(const Layer &layer, int w, int h, float *coverage) {
    const bool vector = (layer.mask && layer.mask->fromVector && !layer.mask->disabled) ||
                        (layer.secondMask && layer.secondMask->fromVector && !layer.secondMask->disabled);
    for (const auto &mask : {layer.mask, layer.secondMask})
        if (mask && (!vector || mask->fromVector)) multiplyByMask(*mask, 0, 0, w, h, coverage);
}

// The shape a style draws from: coverage with every mask that does not hide effects.
void maskStyleShape(const Layer &layer, int x, int y, int width, int height, float *coverage) {
    if (layer.mask && !layer.mask->hidesEffects) multiplyByMask(*layer.mask, x, y, width, height, coverage);
    if (layer.secondMask && !layer.secondMask->hidesEffects) multiplyByMask(*layer.secondMask, x, y, width, height, coverage);
}

FillStrokeMask generatorStrokeMask(const Layer &layer, bool unboundedGradient) {
    if (!unboundedGradient) return {};
    const auto hasSamples = [](const MaskPtr &mask) {
        return mask && !mask->disabled && !mask->hidesEffects && mask->density > 0.f &&
               mask->pixels.width() > 0 && mask->pixels.height() > 0;
    };
    if (!hasSamples(layer.mask) && !hasSamples(layer.secondMask)) return {true, {}};
    return {true, [&layer](const Rect &area, float *coverage) {
        maskStyleShape(layer, area.x, area.y, area.w, area.h, coverage);
    }};
}

// Which masks hide effects, from the layer's two switches. An unlinked pixel mask with no switch
// saved does too. The pixel channel holds the vector's render when the mask came from one.
// vectorSlot: 1 when layer.mask is the vector mask, 2 when secondMask is, 0 when neither.
void readMaskFlags(const LayerRecord &record, int vectorSlot, Layer &layer) {
    const bool pixelHides = infoSwitch(record, "lmgm", record.mask.unlinked), vectorHides = infoSwitch(record, "vmgm", false);
    const auto flag = [&](MaskPtr &mask, bool isVector) {
        mask = hidingEffects(mask, isVector ? vectorHides : pixelHides);
        if (isVector && mask && !mask->fromVector) {
            auto copy = std::make_shared<LayerMask>(*mask);
            copy->fromVector = true;
            mask = copy;
        }
    };
    flag(layer.mask, vectorSlot == 1);
    flag(layer.secondMask, vectorSlot == 2);
    // The pixel mask follows its layer unless the file unlinked it.
    for (MaskPtr *slot : {&layer.mask, &layer.secondMask})
        if (*slot && !(*slot)->fromVector && record.mask.unlinked) {
            auto copy = std::make_shared<LayerMask>(**slot);
            copy->linked = false;
            *slot = copy;
        }
}

// A Smart Object's Smart Filters (SoLd's filterFX), with what the global Filter Effects record keeps
// for its placement: the object's unfiltered render and the shared filter mask. Null without
// filterFX. RGB documents only.
SmartFilterStackPtr readSmartFilters(const PsdFile &file, const LayerRecord &record) {
    const InfoBlock *placed = record.find("SoLd");
    if (!placed) placed = record.find("SoLE");
    if (!placed || placed->data.size <= 12) return nullptr;
    const auto descriptor = parseDescriptor(placed->data.data + 12, placed->data.size - 12);
    const DescriptorValue *fx = descriptor ? descriptor->find("filterFX") : nullptr;
    if (!fx || fx->kind != DescriptorValue::Object || !fx->object) return nullptr;
    auto stack = std::make_shared<SmartFilterStack>();
    stack->edited = smartfilters::restoreMissingNames(*fx->object);
    stack->fx = fx->object;
    // The Filter menu's filters this engine drew, from its own working save.
    if (const InfoBlock *own = record.find("omSF")) smartfilters::readDrawnHereBlock(*stack, own->data.data, own->data.size);
    if (file.mode() != kRGB) return stack;
    const std::string placement = descriptor->text("placed");
    FilterEffects effects;
    bool found = false;
    for (const InfoBlock &block : file.globalInfo())
        if ((!std::strcmp(block.key, "FEid") || !std::strcmp(block.key, "FXid")) && readFilterEffects(block.data, placement, effects)) {
            found = true;
            break;
        }
    if (!found) return stack;
    const Rect32 &c = effects.cacheRect;
    const auto covers = [](const std::vector<float> &plane, const Rect32 &rect) {
        return rect.width() > 0 && rect.height() > 0 && plane.size() == std::size_t(rect.width() * rect.height());
    };
    if (covers(effects.cache[0], c) && covers(effects.cache[1], c) && covers(effects.cache[2], c) &&
        (effects.cache[3].empty() || covers(effects.cache[3], c))) {
        const std::size_t count = std::size_t(c.width() * c.height());
        auto rgba = std::make_shared<std::vector<float>>(count * 4);
        for (std::size_t i = 0; i < count; ++i) {
            for (int k = 0; k < 3; ++k) (*rgba)[i * 4 + std::size_t(k)] = effects.cache[k][i];
            (*rgba)[i * 4 + 3] = effects.cache[3].empty() ? 1.f : effects.cache[3][i];
        }
        stack->unfiltered = std::move(rgba);
        stack->unfilteredRect = {c.left, c.top, int(c.width()), int(c.height())};
    }
    if (effects.hasMask && covers(effects.mask, effects.maskRect)) {
        stack->mask = std::make_shared<std::vector<float>>(std::move(effects.mask));
        stack->maskRect = {effects.maskRect.left, effects.maskRect.top, int(effects.maskRect.width()), int(effects.maskRect.height())};
    }
    if (stack->unfiltered || stack->mask) stack->cacheDepth = effects.depth;
    return stack;
}

LayerRecord fillRecordView(const LayerRecord &storedRecord) {
    // vscg prefixes the ordinary fill descriptor with its four-byte content key.
    // Interpret a view of it without changing the original blocks kept for Save.
    LayerRecord record = storedRecord;
    if (const InfoBlock *content = storedRecord.find("vscg"); content && content->data.size > 8) {
        InfoBlock fill;
        std::memcpy(fill.key, content->data.data, 4);
        fill.key[4] = 0;
        if ((!std::strcmp(fill.key, "SoCo") || !std::strcmp(fill.key, "GdFl") || !std::strcmp(fill.key, "PtFl")) && !record.find(fill.key)) {
            fill.data = {content->data.data + 4, content->data.size - 4};
            record.info.push_back(fill);
        }
    }
    return record;
}

// A solid shape's cached colour is the mixture of its fill and intrinsic stroke.
// Recover that contribution at byte precision where all three channels agree;
// otherwise keep the path-derived coverage. This avoids a second rasterizer's
// edge approximation while preserving the original paint and native channels.
LayerPtr recoverSolidStroke(const LayerRecord &storedRecord, const Layer &layer, const LayerPtr &stroke, int depth) {
    if (!stroke || depth != 8 || storedRecord.rect.width() <= 0 || storedRecord.rect.height() <= 0) return stroke;
    const int width = layer.pixels.width(), height = layer.pixels.height();
    if (width <= 0 || height <= 0 || int64_t(width) * height > 16777216) return stroke;
    const LayerRecord record = fillRecordView(storedRecord);
    Colour fill;
    const InfoBlock *block = record.find("vstk");
    if (!solidFillColour(record, kRGB, &fill) || !block || block->data.size <= 4) return stroke;
    const auto descriptor = parseDescriptor(block->data.data + 4, block->data.size - 4);
    if (!descriptor || !descriptor->boolean("fillEnabled", true)) return stroke;
    const Descriptor *content = descriptor->child("strokeStyleContent");
    const Descriptor *colour = content ? content->child("Clr ") : nullptr;
    if (!colour || colour->classId != "RGBC") return stroke;
    const char *keys[] = {"Rd  ", "Grn ", "Bl  "};
    float ink[3], difference[3], norm = 0.f;
    for (int c = 0; c < 3; ++c) {
        const double value = colour->number(keys[c]);
        if (!std::isfinite(value) || value < 0 || value > 255 || !std::isfinite(fill[c]) || fill[c] < 0 || fill[c] > 1) return stroke;
        fill[c] = std::round(fill[c] * 255.f) / 255.f;
        ink[c] = float(std::round(value) / 255.0);
        difference[c] = ink[c] - fill[c];
        norm += difference[c] * difference[c];
    }
    if (norm < 1.f / (255.f * 255.f)) return stroke;
    auto recovered = std::make_shared<Layer>(*stroke);
    recovered->x = layer.x;
    recovered->y = layer.y;
    recovered->pixels = Surface(width, height);
    std::vector<float> paint(std::size_t(width) * 4), rgba(paint.size());
    for (int y = 0; y < height; ++y) {
        layer.pixels.read({0, y, width, 1}, paint.data());
        stroke->pixels.read({layer.x - stroke->x, layer.y + y - stroke->y, width, 1}, rgba.data());
        for (int x = 0; x < width; ++x) {
            const std::size_t at = std::size_t(x) * 4;
            if (paint[at + 3] <= 0.f) { rgba[at + 3] = 0.f; continue; }
            float fraction = 0.f;
            for (int c = 0; c < 3; ++c) fraction += (paint[at + c] - fill[c]) * difference[c];
            fraction = std::clamp(fraction / norm, 0.f, 1.f);
            float error = 0.f;
            for (int c = 0; c < 3; ++c) error = std::max(error, std::fabs(paint[at + c] - fill[c] - fraction * difference[c]));
            if (error > 1.01f / 255.f) continue;
            std::copy_n(ink, 3, rgba.data() + at);
            rgba[at + 3] = paint[at + 3] * fraction;
        }
        for (int x = 0; x < width;) {
            while (x < width && rgba[std::size_t(x) * 4 + 3] <= 0.f) ++x;
            const int start = x;
            while (x < width && rgba[std::size_t(x) * 4 + 3] > 0.f) ++x;
            if (x > start) recovered->pixels.write({start, y, x - start, 1}, rgba.data() + std::size_t(start) * 4);
        }
    }
    return recovered;
}

bool paintSolidVectorShape(const LayerRecord &record, int width, int height, double resolution,
                           Layer &layer, LayerPtr *strokeImage = nullptr) {
    const InfoBlock *vector = record.find("vmsk");
    if (!vector) vector = record.find("vsms");
    Colour liveColour;
    if (!vector || !solidFillColour(record, kRGB, &liveColour)) return false;
    bool fillEnabled = true;
    if (const InfoBlock *stroke = record.find("vstk"); stroke && stroke->data.size > 4)
        if (auto descriptor = parseDescriptor(stroke->data.data + 4, stroke->data.size - 4)) fillEnabled = descriptor->boolean("fillEnabled", true);
    VectorMask path;
    if (!rasterizeVectorMask(vector->data.data, vector->data.size, width, height, path)) return false;
    const LayerPtr stroke = readShapeStroke(width, height, resolution, record, false);
    Rect area{path.x, path.y, path.width, path.height};
    if (path.disabled || path.outside > 0.f) area = area.united({0, 0, width, height});
    if (stroke) area = area.united(stroke->bounds());
    if (area.w <= 0 || area.h <= 0 || int64_t(area.w) * area.h > 16777216) return false;
    const std::size_t count = std::size_t(area.w) * area.h;
    std::vector<float> rgba(count * 4, 0.f);
    if (stroke) stroke->pixels.read({area.x - stroke->x, area.y - stroke->y, area.w, area.h}, rgba.data());
    for (int y = 0; y < area.h; ++y) for (int x = 0; x < area.w; ++x) {
        const int px = area.x + x - path.x, py = area.y + y - path.y;
        float coverage = path.disabled ? 1.f : path.outside;
        if (!path.disabled && px >= 0 && py >= 0 && px < path.width && py < path.height)
            coverage = path.coverage[std::size_t(py) * path.width + px];
        const std::size_t i = std::size_t(y) * area.w + x;
        float *pixel = rgba.data() + i * 4;
        const float underneath = fillEnabled ? coverage * (1.f - pixel[3]) : 0.f;
        const float alpha = pixel[3] + underneath;
        for (int c = 0; c < 3; ++c) pixel[c] = alpha > 0.f ? (pixel[c] * pixel[3] + liveColour[c] * underneath) / alpha : 0.f;
        pixel[3] = alpha;
    }
    layer.x = area.x;
    layer.y = area.y;
    layer.pixels = Surface(area.w, area.h);
    layer.pixels.write({0, 0, area.w, area.h}, rgba.data());
    layer.alphaIsShape = true;
    if (strokeImage) *strokeImage = stroke;
    return true;
}

// Legacy solid fills use 85 coverage steps. Modern edges can carry every byte.
bool emptyOrCoarseFill(const std::vector<float> &alpha) {
    int first = 0;
    bool varied = false, empty = true;
    for (float sample : alpha) {
        if (sample == 0.f) continue;
        empty = false;
        if (sample == 1.f) continue;
        const int byte = std::lround(sample * 255.f);
        if (byte % 3) return false;
        if (first && first != byte) varied = true;
        first = byte;
    }
    return empty || varied;
}

int fillByteAt(const VectorMask &mask, int x, int y) {
    x -= mask.x;
    y -= mask.y;
    if (x < 0 || x >= mask.width || y < 0 || y >= mask.height) return 0;
    return int(std::lround(mask.coverage[std::size_t(y) * mask.width + x] * 255.f));
}

bool uniformFillArea(const VectorMask &mask, int x, int y, int value) {
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (fillByteAt(mask, x + dx, y + dy) != value) return false;
    return true;
}

// Compare the samples that distinguish these integer offsets.
// A document edge clips both placements.
bool cachedFillMatchesOffset(const VectorMask &mask, const Rect32 &rect, const std::vector<float> &alpha,
                             int width, int height, int dx, int dy) {
    uint64_t separation = 0, distance = 0;
    const int left = std::max(0, mask.x - 1), top = std::max(0, mask.y - 1);
    const int right = std::min(width, mask.x + mask.width + 1);
    const int bottom = std::min(height, mask.y + mask.height + 1);
    for (int y = top; y < bottom; ++y) for (int x = left; x < right; ++x) {
        const int want = fillByteAt(mask, x, y), shifted = fillByteAt(mask, x + dx, y + dy);
        if (want == shifted) continue;
        int saved = 0;
        if (x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom)
            saved = std::lround(alpha[std::size_t(int64_t(y) - rect.top) * rect.width() + (int64_t(x) - rect.left)] * 255.f);
        separation += std::abs(want - shifted);
        distance += std::abs(saved - shifted);
    }
    return 2 * distance < separation;
}

// Widely separated paint and path footprints are unambiguous. For a small
// displacement, use the largest edge disagreement to select nearby placements
// and compare the whole visible edge before replacing the cache.
bool fillFootprintChanged(const VectorMask &mask, const Rect32 &rect, const std::vector<float> &alpha,
                          int width, int height) {
    int peak = 0, edgeX = 0, edgeY = 0, edgeAlpha = 0;
    const auto observe = [&](int x, int y, int saved, int want) {
        const int difference = std::abs(saved - want);
        if (difference > peak) {
            peak = difference;
            edgeX = x;
            edgeY = y;
            edgeAlpha = saved;
        }
    };
    for (int y = std::max(0, rect.top); y < std::min(height, rect.bottom); ++y) {
        const std::size_t row = std::size_t(int64_t(y) - rect.top) * rect.width();
        for (int x = std::max(0, rect.left); x < std::min(width, rect.right); ++x) {
            const int saved = std::lround(alpha[row + std::size_t(int64_t(x) - rect.left)] * 255.f);
            const int want = fillByteAt(mask, x, y);
            if (saved && !want && uniformFillArea(mask, x, y, 0)) return true;
            observe(x, y, saved, want);
        }
    }
    if (mask.x < rect.left || mask.y < rect.top ||
        mask.x + mask.width > rect.right || mask.y + mask.height > rect.bottom) {
        for (int y = mask.y; y < mask.y + mask.height; ++y) for (int x = mask.x; x < mask.x + mask.width; ++x) {
            if (x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom) continue;
            const int want = fillByteAt(mask, x, y);
            if (want == 255 && uniformFillArea(mask, x, y, 255)) return true;
            observe(x, y, 0, want);
        }
    }
    if (peak < 128) return false;
    for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
        const int shifted = fillByteAt(mask, edgeX + dx, edgeY + dy);
        if (2 * std::abs(edgeAlpha - shifted) < peak &&
            cachedFillMatchesOffset(mask, rect, alpha, width, height, dx, dy)) return true;
    }
    return false;
}

// Preserve stored samples outside the canvas when the visible raster grows.
bool extendFillPlanes(Rect32 &rect, const VectorMask &mask, std::vector<float> &alpha,
                      std::vector<std::vector<float>> &planes, const Colour &colour) {
    if (!mask.width || !mask.height) return true;
    const Rect32 next{std::min(rect.top, mask.y), std::min(rect.left, mask.x),
                      std::max(rect.bottom, mask.y + mask.height), std::max(rect.right, mask.x + mask.width)};
    if (next.width() == rect.width() && next.height() == rect.height()) return true;
    // Use the same bounded dense workspace as a shape with no raster.
    if (next.width() > 16777216 / next.height()) return false;
    const auto expand = [&](std::vector<float> &plane, float background) {
        if (plane.empty()) return;
        std::vector<float> enlarged(std::size_t(next.width() * next.height()), background);
        for (int64_t y = 0; y < rect.height(); ++y)
            std::copy_n(plane.data() + y * rect.width(), rect.width(),
                        enlarged.data() + (y + rect.top - next.top) * next.width() + (int64_t(rect.left) - next.left));
        plane.swap(enlarged);
    };
    expand(alpha, 0.f);
    for (int c = 0; c < 3; ++c) expand(planes[c], colour[c]);
    rect = next;
    return true;
}

// Preserve precise cached edges unless there is evidence of a different alignment or
// a byte value that also appears in place of a fully opaque interior sample.
bool refreshSolidFillAlpha(const PsdFile &file, LayerRecord &record, const InfoBlock &vector,
                           std::vector<float> &alpha, std::vector<std::vector<float>> &planes) {
    const auto *alignment = record.find("sn2P");
    if (alignment && alignment->data.size != 4) return false;
    const bool aligned = alignment && std::any_of(alignment->data.data, alignment->data.data + 4,
                                                 [](uint8_t byte) { return byte != 0; });
    Colour colour;
    if (!solidFillColour(record, kRGB, &colour)) return false;
    const auto &rect = record.rect;
    const auto bounds = vectorPathBounds(vector.data.data, vector.data.size, file.width(), file.height());
    if (!bounds) return false;
    const bool contained = bounds->left >= rect.left && bounds->top >= rect.top &&
                           bounds->right <= rect.right && bounds->bottom <= rect.bottom;
    if (!contained) {
        const double w = std::max(0., std::min(double(file.width()), std::ceil(bounds->right) + 1.) -
                                       std::max(0., std::floor(bounds->left) - 1.));
        const double h = std::max(0., std::min(double(file.height()), std::ceil(bounds->bottom) + 1.) -
                                       std::max(0., std::floor(bounds->top) - 1.));
        if (w * h > 16777216) return false;
    }
    const auto render = [&](bool snap, VectorMask &mask) {
        return rasterizeByteSolidFill(vector.data.data, vector.data.size, file.width(), file.height(), *bounds, mask, snap);
    };
    VectorMask drawn;
    if (!render(aligned, drawn)) return false;
    const bool displaced = fillFootprintChanged(drawn, rect, alpha, file.width(), file.height());
    if (!contained && !displaced) return false;
    if (displaced && !extendFillPlanes(record.rect, drawn, alpha, planes, colour)) return false;
    const int left = std::max(0, rect.left), right = std::min(file.width(), rect.right);
    const int top = std::max(0, rect.top), bottom = std::min(file.height(), rect.bottom);
    const auto index = [&](int x, int y) {
        return std::size_t((int64_t(y) - rect.top) * rect.width() + (int64_t(x) - rect.left));
    };
    bool regenerate = displaced || emptyOrCoarseFill(alpha);
    std::bitset<256> damaged;
    if (!regenerate) {
        VectorMask other;
        const bool hasOther = render(!aligned, other);
        uint64_t separation = 0, distanceToOther = 0;
        const int x0 = std::max(left, hasOther ? std::min(drawn.x, other.x) : drawn.x);
        const int y0 = std::max(top, hasOther ? std::min(drawn.y, other.y) : drawn.y);
        const int x1 = std::min(right, std::max(drawn.x + drawn.width, other.x + other.width));
        const int y1 = std::min(bottom, std::max(drawn.y + drawn.height, other.y + other.height));
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            const int want = fillByteAt(drawn, x, y);
            const int stored = std::lround(alpha[index(x, y)] * 255.f);
            if (stored != 255 && want == 255 && uniformFillArea(drawn, x, y, 255)) damaged.set(stored);
            if (!hasOther) continue;
            const int alternate = fillByteAt(other, x, y);
            separation += std::abs(want - alternate);
            // The two curve tolerances can differ even when snapping leaves the
            // path in place. Check agreement along the entire antialiased edge.
            if (alternate != want || (want > 0 && want < 255))
                distanceToOther += std::abs(stored - alternate);
        }
        regenerate = 2 * distanceToOther < separation;
        if (!regenerate && damaged.none()) return false;
    }
    bool changed = displaced;
    for (int y = top; y < bottom; ++y) for (int x = left; x < right; ++x) {
        const std::size_t i = index(x, y);
        const int stored = std::lround(alpha[i] * 255.f);
        if (!regenerate && !damaged[stored]) continue;
        const int want = fillByteAt(drawn, x, y);
        if (!regenerate && 255 - want >= std::abs(stored - want)) continue;
        if (want != stored) changed = true;
        if ((!stored || displaced) && want)
            for (int c = 0; c < 3; ++c) if (!planes[c].empty()) planes[c][i] = colour[c];
        alpha[i] = want / 255.f;
    }
    return changed;
}

// Ordinary RGB and grayscale pixels need no full-frame colour planes. Feed
// complete tile rows where practical, bounding scratch even for very wide PSBs.
bool readPixelRows(const PsdFile &file, const NativeConverter &native, int w, int h,
                   const Channel *channels, int colours, bool alpha, Surface &out) {
    requirePlaneMemory(w, h);
    const int rows = std::min({h, kTileSize, std::max(1, (32 << 20) / 16 / w)});
    std::vector<float> band(std::size_t(w) * 4 * rows);
    Surface pixels(w, h);
    const bool ok = file.decodeRows(channels, colours + int(alpha), w, h,
        [&](int y, const std::vector<std::vector<float>> &planes) {
            const int line = y % rows;
            float *rgba = band.data() + std::size_t(line) * w * 4;
            assemble(file, native, planes, alpha ? &planes[colours] : nullptr, w, rgba);
            if (line + 1 == rows || y + 1 == h) pixels.write({0, y - line, w, line + 1}, band.data());
        });
    if (ok) out = std::move(pixels);
    return ok;
}

// Styles, generated fills, native separations and Smart Filter masks can
// need neighbouring pixels or the original planes. Keep their full path.
bool canReadPixelRows(const PsdFile &file, const LayerRecord &record) {
    if ((file.mode() != kRGB && file.mode() != kGrayscale) || hasStyleBlock(record) ||
        record.find("SoLd") || record.find("SoLE") || record.find("vmsk") || record.find("vsms") ||
        record.find("SoCo") || record.find("GdFl") || record.find("PtFl") || record.find("vstk")) return false;
    const int colours = file.colourChannels();
    unsigned seen = 0;
    for (const auto &c : record.channels) {
        if (c.id < -3) return false;
        if (c.id < -1 || c.id >= colours) continue;
        const unsigned bit = 1u << (c.id + 1);
        if (seen & bit) return false;
        seen |= bit;
    }
    return (seen >> 1) == (1u << colours) - 1;
}

bool readLayer(const PsdFile &file, const NativeConverter &native, const StyleContext &style, const LayerRecord &storedRecord, Layer &layer,
               Surface *nativePlanes = nullptr, SmartFilterStackPtr *smartFilters = nullptr, uint8_t *refreshedFill = nullptr) {
    LayerRecord record = fillRecordView(storedRecord);
    int64_t w = record.rect.width(), h = record.rect.height();
    bool ok = true;
    const int colours = file.colourChannels();
    std::vector<std::vector<float>> planes(static_cast<std::size_t>(colours));
    std::vector<float> alpha;
    bool hasAlpha = false, hasMaskChannel = false;
    const bool streamed = w > 0 && h > 0 && w <= 300000 && h <= 300000 && canReadPixelRows(file, record);
    Channel ordered[4]{};
    // Use a channel with an unrecognised ID for a missing colour channel.
    std::vector<bool> present(static_cast<std::size_t>(colours), false);
    for (const Channel &channel : record.channels)
        if (channel.id >= 0 && channel.id < colours) present[std::size_t(channel.id)] = true;
    const auto kindOf = [&](const Channel &channel) {
        if (channel.id >= -3) return int(channel.id);
        for (int c = 0; c < colours; ++c)
            if (!present[std::size_t(c)]) {
                present[std::size_t(c)] = true;
                return c;
            }
        return int(channel.id);
    };
    for (const Channel &stored : record.channels) {
        Channel channel = stored;
        channel.id = int16_t(kindOf(stored));
        if (channel.id == -2) {
            // With a pixel mask too, this channel is the vector mask's render: drawn from the path below.
            if (record.mask.present && !(record.mask.hasReal && (record.find("vmsk") || record.find("vsms")))) {
                // the reference editor’s render of a vector mask takes the vector's parameters.
                const bool rendered = record.mask.fromRendering;
                layer.mask = readMask(file, channel, record.mask.rect, record.mask.outside, record.mask.disabled,
                                      rendered ? record.mask.vectorDensity : record.mask.userDensity,
                                      rendered ? record.mask.vectorFeather : record.mask.userFeather, &ok);
                if (!ok) return false;
                hasMaskChannel = true;
            }
            continue;
        }
        if (channel.id == -3) {
            if (record.mask.hasReal) {
                layer.secondMask = readMask(file, channel, record.mask.realRect, record.mask.realOutside, record.mask.realDisabled,
                                            record.mask.userDensity, record.mask.userFeather, &ok);
                if (!ok) return false;
            }
            continue;
        }
        if (w <= 0 || h <= 0) continue;
        std::vector<float> *target = nullptr;
        if (channel.id == -1) {
            target = &alpha;
            hasAlpha = true;
        } else if (channel.id >= 0 && channel.id < colours) {
            target = &planes[std::size_t(channel.id)];
        }
        if (!target) continue;      // spot channels carry no layer colour
        if (streamed) {
            ordered[channel.id < 0 ? colours : channel.id] = channel;
            continue;
        }
        if (!file.channelCanHold(channel, w, h)) return false;
        requirePlaneMemory(w, h);
        target->resize(std::size_t(w * h));
        if (!file.decodeChannel(channel, w, h, target->data())) return false;
    }
    // A fill's saved pixels can include both the path and the shape stroke.
    const InfoBlock *vector = record.find("vmsk");
    if (!vector) vector = record.find("vsms");
    // A shape keeps its stroke in those pixels too, reaching past its path.
    // A shape origin record alone (vogk) does not make one: a raster layer keeps it with its vector mask.
    const bool isFill = record.find("SoCo") || record.find("GdFl") || record.find("PtFl") || record.find("vstk");
    // Its stroke record can say the shape has no fill at all.
    bool fillEnabled = true;
    if (const InfoBlock *stroke = record.find("vstk"); stroke && stroke->data.size > 4)
        if (auto descriptor = parseDescriptor(stroke->data.data + 4, stroke->data.size - 4)) fillEnabled = descriptor->boolean("fillEnabled", true);
    const bool softVector = record.mask.vectorDensity < 1.0 || record.mask.vectorFeather > 0.0;
    const bool hasPixels = w > 0 && h > 0;
    // The reference editor can save a live shape with no raster. Rebuild paint and stroke
    // together, then leave its pixel mask for composition as with a cached shape.
    if (!hasPixels && vector && !softVector && file.mode() == kRGB &&
        paintSolidVectorShape(record, file.width(), file.height(), file.resolution(), layer)) {
        const int width = layer.pixels.width(), height = layer.pixels.height();
        std::vector<float> rgba(std::size_t(width) * height * 4), shape(std::size_t(width) * height);
        layer.pixels.read({0, 0, width, height}, rgba.data());
        for (std::size_t i = 0; i < shape.size(); ++i) shape[i] = rgba[i * 4 + 3];
        readMaskFlags(record, 0, layer);
        maskStyleShape(layer, layer.x, layer.y, width, height, shape.data());
        layer.style = renderLayerStyle(record, shape.data(), layer.x, layer.y, width, height, style);
        return true;
    }
    const bool paintFill = (record.find("SoCo") || record.find("GdFl") || record.find("PtFl")) && fillEnabled && (!hasPixels || softVector);
    // The stored mask channel is the vector's own render only when flagged so with no pixel mask
    // beside it; otherwise the vector is drawn from its path, into whichever slot is free.
    const bool storedIsVector = vector && hasMaskChannel && record.mask.fromRendering && !record.mask.hasReal;
    if (file.mode() == kRGB && file.depth() == 8 && hasAlpha && vector && !softVector &&
        !storedIsVector && !record.mask.hasReal && !record.find("vstk")) {
        if (refreshSolidFillAlpha(file, record, *vector, alpha, planes) && refreshedFill) *refreshedFill = 1;
        if (record.rect.left != storedRecord.rect.left) layer.x = record.rect.left;
        if (record.rect.top != storedRecord.rect.top) layer.y = record.rect.top;
        w = record.rect.width();
        h = record.rect.height();
    }
    // Cached PSD fill pixels include the vector edge in their transparency.
    // Older PSD/PSB files can additionally store the rendered path in channel -2.
    // Keeping both as live coverage applies the antialiasing twice.
    if (storedIsVector && isFill && hasPixels && hasAlpha && !paintFill && !softVector)
        layer.mask.reset();
    MaskPtr *vectorSlot = storedIsVector && layer.mask ? &layer.mask : nullptr;
    // That render is switched off by the vector record's own flag, not the pixel mask's.
    if (storedIsVector && layer.mask && vector->data.size >= 8 && (vector->data.data[7] & 4) && !layer.mask->disabled) {
        auto off = std::make_shared<LayerMask>(*layer.mask);
        off->disabled = true;
        layer.mask = std::move(off);
    }
    if (vector && !storedIsVector && (!isFill || paintFill)) {
        VectorMask drawn;
        if (rasterizeVectorMask(vector->data.data, vector->data.size, file.width(), file.height(), drawn)) {
            int x = drawn.x, y = drawn.y, width = drawn.width, height = drawn.height;
            applyMaskParameters(drawn.coverage, x, y, width, height, drawn.outside, record.mask.vectorDensity, record.mask.vectorFeather);
            float outside = drawn.outside;
            if (record.mask.vectorDensity < 1.0) outside = 1.f - float(record.mask.vectorDensity) * (1.f - outside);
            vectorSlot = !layer.mask ? &layer.mask : !layer.secondMask ? &layer.secondMask : nullptr;
            if (vectorSlot) *vectorSlot = maskFromPlane(drawn.coverage, x, y, width, height, outside, drawn.disabled);
        }
    }
    readMaskFlags(record, vectorSlot == &layer.mask ? 1 : vectorSlot == &layer.secondMask ? 2 : 0, layer);
    // A shape keeps its own soft edge in its saved pixels.
    layer.alphaIsShape = isFill && vector && hasPixels && !paintFill;
    // Type blends its glyph edges in the reference editor’s text gamma, unless it was saved with substitute
    // fonts: then PSD composites the cached glyphs as plain pixels.
    if (const InfoBlock *type = record.find("TySh"); type && type->data.size > 56) {
        const uint8_t *d = type->data.data;
        bool substitutes = false;
        if (d[50] == 0 && d[51] == 50)
            if (auto text = parseDescriptor(d + 56, type->data.size - 56)) substitutes = text->boolean("substitutesUsed", false);
        layer.textGamma = !substitutes;
    }
    if (streamed) return readPixelRows(file, native, int(w), int(h), ordered, colours, hasAlpha, layer.pixels);
    Colour fill;
    std::vector<float> painted;
    bool solid = false;
    if (paintFill && !(solid = solidFillColour(record, file.mode(), &fill))) {
        // Position the fill before the pixel mask cuts its visible area.
        std::vector<float> box(std::size_t(file.width()) * file.height(), 1.f);
        fillAlignment(layer, file.width(), file.height(), box.data());
        if (!renderFillLayer(record, box.data(), file.width(), file.height(), style, painted)) painted.clear();
    }
    if (solid || !painted.empty()) {
        layer.x = 0;
        layer.y = 0;
        layer.pixels = Surface(file.width(), file.height());
        if (solid) layer.pixels.fill({0, 0, file.width(), file.height()}, fill);
        else layer.pixels.write({0, 0, file.width(), file.height()}, painted.data());
        // Its style draws from the same shape: the paint's own coverage, and the masks. A gradient
        // or pattern with a path follows the path, as a shape with saved paint does (below).
        std::vector<float> shape(std::size_t(file.width()) * file.height(), 1.f);
        const bool followsPath = !solid && vector && (record.find("GdFl") || record.find("PtFl"));
        if (!solid && !followsPath) for (std::size_t p = 0; p < shape.size(); ++p) shape[p] = painted[p * 4 + 3];
        StyleContext paintContext = style;
        if (record.find("GdFl") && vector) {
            std::vector<float> alignment(std::size_t(file.width()) * file.height(), 1.f);
            fillAlignment(layer, file.width(), file.height(), alignment.data());
            paintContext.gradientOverlayBox = gradientAlignmentBox(alignment.data(), file.width(), file.height());
        }
        maskStyleShape(layer, 0, 0, file.width(), file.height(), shape.data());
        if (followsPath) layer.effectShape = std::make_shared<const std::vector<float>>(shape);
        layer.style = renderLayerStyle(record, shape.data(), 0, 0, file.width(), file.height(), paintContext,
                                      generatorStrokeMask(layer, record.find("GdFl") && !vector));
        return true;
    }
    layer.pixels = Surface(int(std::max<int64_t>(w, 0)), int(std::max<int64_t>(h, 0)));
    if (w > 0 && h > 0) {
        const std::size_t count = std::size_t(w * h);
        std::vector<float> rgba(count * 4);
        assemble(file, native, planes, hasAlpha ? &alpha : nullptr, count, rgba.data());
        if (!hasAlpha) for (std::size_t i = 0; i < count; ++i) rgba[i * 4 + 3] = 1.f;
        // CMYK and Lab keep their own planes too, for a save to write back unchanged.
        if (nativePlanes && (file.mode() == kCMYK || file.mode() == kLab)) {
            std::vector<float> stored(count * 4, 0.f);
            for (std::size_t i = 0; i < count; ++i)
                for (int c = 0; c < 4 && c < int(planes.size()); ++c) stored[i * 4 + std::size_t(c)] = planes[std::size_t(c)].empty() ? 0.f : planes[std::size_t(c)][i];
            *nativePlanes = Surface(int(w), int(h));
            nativePlanes->write({0, 0, int(w), int(h)}, stored.data());
        }
        if (SmartFilterStackPtr read = smartFilters ? readSmartFilters(file, record) : nullptr) {
            auto stack = std::make_shared<SmartFilterStack>(*read);
            stack->filtered = Surface(int(w), int(h));
            stack->filtered.write({0, 0, int(w), int(h)}, rgba.data());
            stack->filteredX = record.rect.left;
            stack->filteredY = record.rect.top;
            // The mask drawn, as PSD composites it.
            if (stack->unfiltered && stack->mask && smartfilters::stackEnabled(*stack) && smartfilters::maskEnabled(*stack)) {
                const bool white = smartfilters::maskExtendsWhite(*stack);
                const Rect &c = stack->unfilteredRect, &m = stack->maskRect;
                const Rect32 &r = record.rect;
                for (int64_t y = r.top; y < r.bottom; ++y)
                    for (int64_t x = r.left; x < r.right; ++x) {
                        float *f = rgba.data() + ((y - r.top) * w + (x - r.left)) * 4;
                        float u[4] = {0, 0, 0, 0};
                        if (x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h)
                            for (int k = 0; k < 4; ++k) u[k] = (*stack->unfiltered)[(std::size_t(y - c.y) * c.w + std::size_t(x - c.x)) * 4 + std::size_t(k)];
                        float t = white ? 1.f : 0.f;
                        if (x >= m.x && x < m.x + m.w && y >= m.y && y < m.y + m.h) t = (*stack->mask)[std::size_t(y - m.y) * m.w + std::size_t(x - m.x)];
                        if (file.depth() == 8) {
                            oma_psd_filter_mask_byte(u, f, t, f);
                            continue;
                        }
                        const float a = u[3] * (1.f - t) + f[3] * t;
                        for (int k = 0; k < 3; ++k) f[k] = a > 0.f ? (u[k] * u[3] * (1.f - t) + f[k] * f[3] * t) / a : 0.f;
                        f[3] = a;
                    }
                alpha.resize(count);
                for (std::size_t i = 0; i < count; ++i) alpha[i] = rgba[i * 4 + 3];
                hasAlpha = true;
            }
            *smartFilters = std::move(stack);
        }
        layer.pixels.write({0, 0, int(w), int(h)}, rgba.data());
        if (!hasAlpha) alpha.assign(count, 1.f);
        // A gradient or pattern shape's effects follow its path, not its paint: a gradient
        // fading to transparent inside the shape is still all shape.
        std::vector<float> styleShape;
        if ((record.find("GdFl") || record.find("PtFl")) && vector) {
            VectorMask drawn;
            if (rasterizeVectorMask(vector->data.data, vector->data.size, file.width(), file.height(), drawn)) {
                int vx = drawn.x, vy = drawn.y, vw = drawn.width, vh = drawn.height;
                applyMaskParameters(drawn.coverage, vx, vy, vw, vh, drawn.outside, record.mask.vectorDensity, record.mask.vectorFeather);
                styleShape.assign(count, drawn.outside);
                for (int64_t row = 0; row < h; ++row)
                    for (int64_t col = 0; col < w; ++col) {
                        const int64_t cx = record.rect.left + col - vx, cy = record.rect.top + row - vy;
                        if (cx >= 0 && cy >= 0 && cx < vw && cy < vh) styleShape[std::size_t(row * w + col)] = drawn.coverage[std::size_t(cy * vw + cx)];
                    }
            }
        }
        std::vector<float> &shape = styleShape.empty() ? alpha : styleShape;
        StyleContext paintContext = style;
        paintContext.textGamma = layer.textGamma;
        if (!isFill && (layer.mask || layer.secondMask) && hasStyleBlock(record))
            paintContext.gradientOverlayBox = gradientAlignmentBox(alpha.data(), int(w), int(h));
        // The raster mask clips the overlay without moving its endpoints on the path.
        if (record.find("GdFl") && vector) paintContext.gradientOverlayBox = gradientAlignmentBox(shape.data(), int(w), int(h));
        maskStyleShape(layer, record.rect.left, record.rect.top, int(w), int(h), shape.data());
        if (!styleShape.empty()) layer.effectShape = std::make_shared<const std::vector<float>>(styleShape);
        layer.style = renderLayerStyle(record, shape.data(), record.rect.left, record.rect.top, int(w), int(h), paintContext,
                                      generatorStrokeMask(layer, record.find("GdFl") && !vector));
    }
    return true;
}

static OmaPsdDuotoneRender duotoneAppearance(const OmaPsdDuotoneSpec &inks, const OmaPsdDuotoneAlt *alt,
                                             const OmaPsdDuotoneRgb &srgb) {
    OmaPsdDuotoneRender best;
    oma_psd_duotone_prepare(&inks, alt, &srgb, OMA_PSD_DUOTONE_DOT_GAIN, &best);
    if (!alt || alt->entries != 256 || alt->count != inks.count) return best;
    // PSD stores its appearance in whole Lab codes, but its ink curves have more
    // precision. Match its working dot gain to that table before rendering the curves.
    const auto residual = [&](const OmaPsdDuotoneRender &candidate) {
        double sum = 0;
        for (int g = 4; g < 256; g += 8) {
            double lab[3];
            oma_psd_duotone_lab(&candidate, g / 255.0, lab);
            const double dl = lab[0] - alt->table[g][0] * (100.0 / 255);
            const double da = lab[1] - (int(alt->table[g][1]) - 128);
            const double db = lab[2] - (int(alt->table[g][2]) - 128);
            sum += dl * dl + da * da + db * db;
        }
        return sum;
    };
    double error = residual(best);
    for (const double gain : {.05, .10, .15, .25, .30, .35, .40}) {
        OmaPsdDuotoneRender candidate;
        oma_psd_duotone_prepare(&inks, alt, &srgb, gain, &candidate);
        const double trial = residual(candidate);
        if (trial < error) { best = candidate; error = trial; }
    }
    return best;
}

std::shared_ptr<const ColourEncoding> documentEncoding(const PsdFile &file) {
    const Span icc = file.iccProfile();
    const int mode = file.mode();
    if (mode == kDuotone && file.depth() == 8) {
        const Span data = file.colourModeData();
        OmaPsdDuotoneSpec inks;
        if (oma_psd_duotone_parse(data.data, data.size, &inks)) {
            OmaPsdDuotoneAlt alt;
            const ImageResource *resource = file.resource(OMA_PSD_DUOTONE_RESOURCE_ALT);
            const bool haveAlt = resource && oma_psd_duotone_alt_parse(resource->data.data, resource->data.size, &alt);
            OmaPsdDuotoneRgb srgb;
            uint8_t table[256][3];
            oma_psd_duotone_rgb_srgb(&srgb);
            const auto render = duotoneAppearance(inks, haveAlt ? &alt : nullptr, srgb);
            oma_psd_duotone_lut8(&render, &srgb, table);
            return ColourEncoding::duotone(table);
        }
    }
    if (mode == kRGB && !icc.empty())
        if (auto encoding = ColourEncoding::fromProfile(icc.data, icc.size, false)) return encoding;
    if ((mode == kGrayscale || mode == kDuotone) && !icc.empty())
        if (auto encoding = ColourEncoding::fromProfile(icc.data, icc.size, true)) return encoding;
    if (file.depth() == 32 && mode != kCMYK && mode != kLab) return ColourEncoding::linear();
    return ColourEncoding::srgb();
}

// An artboard is a group with a background and a rectangular mask for its bounds, both drawn from
// its record (rebuildArtboard).
void applyArtboard(const LayerRecord &record, Layer &group, const std::function<int()> &nextId) {
    const InfoBlock *block = nullptr;
    for (const char *key : {"artb", "artd", "abdd"})
        if (!block) block = record.find(key);
    if (!block || block->data.size <= 4) return;
    auto descriptor = parseDescriptor(block->data.data + 4, block->data.size - 4);
    if (!descriptor) return;
    const Descriptor *rect = descriptor->child("artboardRect");
    if (!rect) return;
    const int left = int(std::lround(rect->number("Left"))), top = int(std::lround(rect->number("Top ")));
    const int right = int(std::lround(rect->number("Rght"))), bottom = int(std::lround(rect->number("Btom")));
    const int width = right - left, height = bottom - top;
    if (width <= 0 || height <= 0 || width > 300000 || height > 300000) return;
    auto board = std::make_shared<Artboard>();
    board->rect = {left, top, width, height};
    board->background = std::clamp(int(descriptor->number("artboardBackgroundType", 3)), 1, 4);
    if (const Descriptor *c = descriptor->child("Clr "); c && c->classId == "RGBC") {
        board->red = c->number("Rd  ") / 255.0;
        board->green = c->number("Grn ") / 255.0;
        board->blue = c->number("Bl  ") / 255.0;
    }
    board->key = std::string(block->key, 4);
    board->descriptor = std::make_shared<const std::vector<uint8_t>>(block->data.data, block->data.data + block->data.size);
    group.artboard = std::move(board);
    rebuildArtboard(group, nextId);
}

}  // namespace

// A layer's own settings in each layer comp, from the cmls entry of its shmd block.
void readLayerCompRecord(const LayerRecord &record, Layer &layer) {
    const InfoBlock *meta = record.find("shmd");
    if (!meta || meta->data.size < 4) return;
    const uint8_t *p = meta->data.data, *end = p + meta->data.size;
    const auto be32 = [](const uint8_t *q) { return uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3]; };
    const uint32_t count = be32(p);
    p += 4;
    for (uint32_t i = 0; i < count && end - p >= 16; ++i) {
        const uint32_t length = be32(p + 12);
        const uint8_t *data = p + 16;
        if (length > uint32_t(end - data)) return;
        if (!std::memcmp(p + 4, "cmls", 4) && length > 4) {
            auto d = parseDescriptor(data + 4, length - 4);
            int maskLeft = 0, maskTop = 0;
            for (const MaskPtr &m : {layer.mask, layer.secondMask})
                if (m && !m->fromVector && !m->derived) {
                    maskLeft = m->x;
                    maskTop = m->y;
                }
            auto states = std::make_shared<LayerCompStates>();
            if (d && readLayerComps(*d, layer.isGroup ? 0 : layer.x, layer.isGroup ? 0 : layer.y, maskLeft, maskTop, layer.isGroup, *states))
                layer.comps = std::move(states);
            return;
        }
        p = data + length;
    }
}

static std::vector<std::string> channelNames(const PsdFile &file) {
    std::vector<std::string> names;
    if (const ImageResource *r = file.resource(1045)) {
        for (std::size_t at = 0; at + 4 <= r->data.size;) {
            const uint8_t *p = r->data.data + at;
            const uint32_t units = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
            if (units > (r->data.size - at - 4) / 2) break;
            names.push_back(utf16Name(r->data.data + at + 4, units));
            at += 4 + std::size_t(units) * 2;
        }
    } else if (const ImageResource *r = file.resource(1006)) {
        for (std::size_t at = 0; at < r->data.size;) {
            const std::size_t length = std::min<std::size_t>(r->data.data[at], r->data.size - at - 1);
            names.emplace_back(reinterpret_cast<const char *>(r->data.data + at + 1), length);
            at += 1 + length;
        }
    }
    return names;
}

static bool mergedTransparency(const PsdFile &file, const std::vector<std::string> &names) {
    const int extra = file.channelCount() - file.colourChannels();
    if (extra <= 0 || file.mode() == kMultichannel) return false;
    if (file.mergedHasAlpha()) return true;
    const ImageResource *ids = file.resource(1053);
    if (ids && ids->data.size == std::size_t(extra) * 4) return !std::memcmp(ids->data.data, "\0\0\0\0", 4);
    return (file.mode() == kLab || file.mode() == kCMYK) && names.size() == std::size_t(extra) && names.front() == "Transparency";
}

bool previewPsd(const std::string &path, int maxW, int maxH, float *dest, int *outW, int *outH) try {
    if (!dest || maxW < 1 || maxH < 1) return false;
    const auto file = PsdFile::open(path, nullptr);
    if (!file || !file->mergedCanHold()) return false;
    const int w = file->width(), h = file->height(), colours = file->colourChannels();
    const bool alpha = mergedTransparency(*file, channelNames(*file));
    const double scale = std::min({1., double(maxW) / w, double(maxH) / h});
    const int ow = std::max(1, int(std::lround(w * scale))), oh = std::max(1, int(std::lround(h * scale)));
    // Decode in rows, even for a large document. Only the sampled pixels need
    // the matte removed and the file's colour conversion applied.
    NativeConverter native(*file, nullptr);
    const int count = colours + int(alpha);
    std::vector<std::vector<float>> row(count, std::vector<float>(ow));
    int next = 0;
    const bool ok = file->decodeRows(nullptr, count, w, h, [&](int y, const auto &planes) {
        if (next == oh || y != int((next + .5) * h / oh)) return;
        for (int x = 0; x < ow; ++x) {
            const int sx = int((x + .5) * w / ow);
            const float a = alpha ? planes[colours][sx] : 1.f;
            if (alpha) row[colours][x] = a;
            for (int c = 0; c < colours; ++c) {
                const float white = file->mode() == kLab && c ? (file->depth() == 16 ? 32768.f / 65535.f : 128.f / 255.f) : 1.f;
                float value = a > 0 ? (planes[c][sx] - (1 - a) * white) / a : 0.f;
                row[c][x] = file->depth() == 32 ? value : std::clamp(value, 0.f, 1.f);
            }
        }
        assemble(*file, native, row, alpha ? &row[colours] : nullptr, ow, dest + std::size_t(next) * ow * 4);
        ++next;
    });
    if (!ok || next != oh) return false;
    documentEncoding(*file)->toLinear(dest, std::size_t(ow) * oh);
    if (outW) *outW = ow;
    if (outH) *outH = oh;
    return true;
} catch (const std::exception &) {
    return false;
}

// The merged image's channels past its colours and transparency: saved selections and spot
// colours, described by the alpha names (1045, else 1006), display records (1077, else 1007) and
// identifiers (1053). Every extra channel has an entry in each, the transparency included.
static bool readSavedChannels(const PsdFile &file, int colours, DocumentState &state, const std::function<int()> &nextId,
                       std::string *error) {
    const int extra = file.channelCount() - colours;
    if (extra <= 0) return true;
    auto u16 = [](const uint8_t *d) { return uint16_t(d[0] << 8 | d[1]); };
    auto u32 = [](const uint8_t *d) { return uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | d[3]; };
    const auto names = channelNames(file);
    // A layered document may carry only a placeholder composite. If its
    // only extra plane is composite alpha, there is no saved selection to
    // decode. Flat images have already required a valid merged image.
    if (extra == 1 && mergedTransparency(file, names)) return true;
    struct Display { uint16_t space, colour[4]; int opacity, kind; };
    std::vector<Display> displays;
    if (const ImageResource *r = file.resource(1077); r && r->data.size >= 4) {
        for (std::size_t at = 4; at + 13 <= r->data.size; at += 13) {
            const uint8_t *d = r->data.data + at;
            displays.push_back({u16(d), {u16(d + 2), u16(d + 4), u16(d + 6), u16(d + 8)}, u16(d + 10), d[12]});
        }
    } else if (const ImageResource *r = file.resource(1007)) {
        for (std::size_t at = 0; at + 14 <= r->data.size; at += 14) {
            const uint8_t *d = r->data.data + at;
            displays.push_back({u16(d), {u16(d + 2), u16(d + 4), u16(d + 6), u16(d + 8)}, u16(d + 10), d[12]});
        }
    }
    std::vector<uint32_t> identifiers;
    if (const ImageResource *r = file.resource(1053))
        for (std::size_t at = 0; at + 4 <= r->data.size; at += 4) identifiers.push_back(u32(r->data.data + at));
    if (!file.mergedCanHold()) {
        if (error) *error = "a saved channel is damaged";
        return false;
    }
    requirePlaneMemory(state.width, state.height);
    const std::size_t count = std::size_t(state.width) * state.height;
    std::vector<float> plane(count);
    const bool multi = file.mode() == kMultichannel;
    // Multichannel files can describe every plate, including the three now used as RGB.
    const auto first = [&](std::size_t count) -> std::size_t { return multi && count == std::size_t(file.channelCount()) ? colours : 0; };
    for (int i = 0; i < extra; ++i) {
        const auto nameAt = first(names.size()) + i, displayAt = first(displays.size()) + i, idAt = first(identifiers.size()) + i;
        const bool transparency = !multi && ((i == 0 && mergedTransparency(file, names)) ||
                                  (identifiers.size() == std::size_t(extra) && identifiers[idAt] == 0));
        if (transparency) continue;
        if (!file.decodeMerged(colours + i, plane.data())) {
            if (error) *error = "a saved channel is damaged";
            return false;
        }
        auto channel = std::make_shared<SavedChannel>();
        channel->id = nextId();
        channel->name = nameAt < names.size() && !names[nameAt].empty() ? names[nameAt] : "Alpha " + std::to_string(i + 1);
        if (multi) channel->kind = SavedChannel::Spot;
        if (displayAt < displays.size()) {
            const Display &d = displays[displayAt];
            channel->colourSpace = d.space;
            std::copy(std::begin(d.colour), std::end(d.colour), channel->colour);
            channel->opacity = std::clamp(d.opacity, 0, 100);
            channel->kind = d.kind <= 2 ? d.kind : int(SavedChannel::MaskedAreas);
        }
        if (idAt < identifiers.size()) channel->psdIdentifier = identifiers[idAt];
        Coverage values(Rect{0, 0, state.width, state.height});
        for (std::size_t k = 0; k < count; ++k) values.values[k] = std::clamp(plane[k], 0.f, 1.f);
        channel->pixels = makeSelection(state.width, state.height, values);
        state.channels.push_back(std::move(channel));
    }
    return true;
}

std::string psdAnimationNotice(const DocumentState &state) {
    if (!state.psd) return {};
    bool timeline = false;
    uint32_t frames = 0;
    for (const auto &r : state.psd->resources) {
        if (r.id == 1075) timeline = true;
        if (r.id != 4000 || r.data.size() < 4 || std::memcmp(r.data.data(), "mani", 4)) continue;
        constexpr char key[] = "FrInVlLs";
        const auto tag = std::search(r.data.begin() + 4, r.data.end(), key, key + 8);
        if (r.data.end() - tag >= 12)
            frames = uint32_t(tag[8]) << 24 | uint32_t(tag[9]) << 16 | uint32_t(tag[10]) << 8 | tag[11];
    }
    unsigned videos = 0;
    forEachLayer(state, [&](const Layer &layer) {
        if (layer.psd && !layer.isGroup && std::any_of(layer.psd->blocks.begin(), layer.psd->blocks.end(),
                [](const PsdLayerSource::Block &b) { return b.key == "PxSc"; })) ++videos;
    });
    if (!timeline && frames < 2 && !videos) return {};
    std::string kind;
    if (timeline) kind = "a Video Timeline";
    else if (frames >= 2) kind = "a " + std::to_string(frames) + "-frame animation";
    if (videos) {
        if (!kind.empty()) kind += " and ";
        kind += std::to_string(videos) + (videos == 1 ? " video layer" : " video layers");
    }
    return "This layered document has " + kind + ". OmaImage shows and edits the current " +
           (timeline || videos ? "time" : "frame") + ". Saving as PSD keeps the animation.";
}

bool translatedLayerGeometry(const PsdLayerSource &source, int dx, int dy, int width, int height,
                             std::map<std::string, std::vector<uint8_t>> &blocks) {
    if (std::none_of(source.blocks.begin(), source.blocks.end(), [](const auto &b) { return b.key == "frgb" || b.key == "vogk"; })) return true;
    const auto geometry = frameGeometry([&](const char *key) {
        for (const auto &b : source.blocks) if (b.key == key) return Span{b.data.data(), b.data.size()};
        return Span{};
    });
    GBytes *moved = oma_core_frame_translate(geometry.data(), geometry.size(), dx, dy, width, height);
    if (!moved) return false;
    gsize size;
    const auto *bytes = static_cast<const uint8_t *>(g_bytes_get_data(moved, &size));
    std::size_t offset = 0;
    while (offset + 12 <= size) {
        const uint8_t *p = bytes + offset;
        const std::size_t length = uint32_t(p[8]) << 24 | uint32_t(p[9]) << 16 | uint32_t(p[10]) << 8 | p[11];
        if (length > size - offset - 12) break;
        blocks[std::string(reinterpret_cast<const char *>(p + 4), 4)] = {p + 12, p + 12 + length};
        offset += 12 + length + length % 2;
    }
    g_bytes_unref(moved);
    return offset == size;
}

// A CMYK or Lab layer stack cannot in general be composited in RGB. Use the reference editor’s
// merged image for its appearance, and keep the complete input file as editable contents.
static const SmartSource *plainEmbeddedPlacement(const DocumentState &state) {
    if (state.layers.size() != 1 || !state.smartSources) return nullptr;
    const Layer &l = *state.layers.front();
    if (!l.smart || l.isGroup || !l.visible || l.opacity != 1 || l.fill != 1 || l.blend != Blend::Normal ||
        l.clipped || l.mask || l.secondMask || l.effects || l.smart->filtered || l.knockout ||
        l.restrictedChannels || !l.blendRanges.empty()) return nullptr;
    for (const auto &s : *state.smartSources)
        if (s && s->kind == "liFD" && s->dataSize && s->id == l.smart->sourceId) return s.get();
    return nullptr;
}

static bool nativeAppearance(const PsdFile &file, const std::vector<uint8_t> *assumed,
                             Surface &surface, Surface *nativePlanes = nullptr) {
    const int w = file.width(), h = file.height(), colours = file.colourChannels();
    const auto *version = file.resource(1057);
    // A file without a real merged image can contain a PSD compatibility message.
    // In that case the converted layers are the only drawable representation.
    if (!version || version->data.size < 5 || !version->data.data[4] || !file.mergedCanHold()) return false;
    requirePlaneMemory(w, h);
    const std::size_t count = std::size_t(w) * h;
    const bool alpha = mergedTransparency(file, channelNames(file));
    std::vector<std::vector<float>> planes(colours + int(alpha), std::vector<float>(count));
    for (int c = 0; c < int(planes.size()); ++c)
        if (!file.decodeMerged(c, planes[c].data())) return false;
    NativeConverter converter(file, assumed, -1);
    surface = Surface(w, h);
    if (nativePlanes) *nativePlanes = Surface(w, h);
    std::vector<float> row(std::size_t(w) * 4), nativeRow(nativePlanes ? row.size() : 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            const float a = alpha ? planes[colours][i] : 1.f;
            float straight[4]{};
            for (int c = 0; c < colours; ++c) {
                const float white = file.mode() == kLab && c ? 128.f / (file.depth() == 16 ? 256.f : 255.f) : 1.f;
                straight[c] = a > 0 ? white + (planes[c][i] - white) / a : white;
                if (file.mode() == kCMYK) straight[c] = std::clamp(straight[c], 0.f, 1.f);
            }
            if (nativePlanes) std::copy_n(straight, 4, nativeRow.data() + 4 * x);
            converter.convert(straight, row.data() + 4 * x);
            row[4 * x + 3] = a;
        }
        surface.write({0, y, w, 1}, row.data());
        if (nativePlanes) nativePlanes->write({0, y, w, 1}, nativeRow.data());
    }
    return true;
}

// Public exports omit the working projection marker. Recover it only for
// an identity placement of the same native document whose process channels
// and alpha agree with the embedded source at the file's precision. An edited
// layer cache remains authoritative, even if the merged image is stale.
static bool matchesNativeProjection(const PsdFile &file, const DocumentState &state, const SmartSource &src) {
    const auto &layer = *state.layers.front();
    const int w = file.width(), h = file.height();
    const double quad[8] = {0, 0, double(w), 0, double(w), double(h), 0, double(h)};
    if (layer.style || layer.smart->warped || !layer.psd || layer.x || layer.y ||
        layer.pixels.width() != w || layer.pixels.height() != h ||
        layer.psd->native.width() != w || layer.psd->native.height() != h ||
        layer.smart->width != w || layer.smart->height != h ||
        !std::equal(quad, quad + 8, layer.smart->quad) || !std::equal(quad, quad + 8, layer.smart->nonAffine))
        return false;
    if (src.type != "8BPS") return false;
    const auto path = smart::nativeSourcePath(src.data(), src.dataSize);
    if (path.empty()) return false;
    {
        const auto child = PsdFile::open(path, nullptr);
        if (!child || child->mode() != file.mode() || child->depth() != file.depth() ||
            child->width() != w || child->height() != h) return false;
        const auto a = file.iccProfile(), b = child->iccProfile();
        if (a.size != b.size || (a.size && std::memcmp(a.data, b.data, a.size))) return false;
    }
    const auto decoded = smart::decode(src, nullptr, false, nativecolour::assumption(state));
    if (!decoded || decoded->nativePlanes.width() != w || decoded->nativePlanes.height() != h) return false;
    const int colours = file.colourChannels();
    const float levels = file.depth() == 16 ? 65535.f : 255.f;
    const auto code = [levels](float v) { return std::round(std::clamp(v, 0.f, 1.f) * levels); };
    std::vector<float> ink(std::size_t(w) * 4), saved(ink.size()), pixels(ink.size());
    for (int y = 0; y < h; ++y) {
        decoded->nativePlanes.read({0, y, w, 1}, ink.data());
        layer.psd->native.read({0, y, w, 1}, saved.data());
        layer.pixels.read({0, y, w, 1}, pixels.data());
        const float *rgba = decoded->rgba.data() + std::size_t(y) * w * 4;
        for (int i = 0; i < w * 4; i += 4) {
            if (code(rgba[i + 3]) != code(pixels[i + 3])) return false;
            for (int c = 0; c < colours; ++c)
                if (code(ink[i + c]) != code(saved[i + c])) return false;
        }
    }
    return true;
}

static void presentNative(const PsdFile &file, const std::string &path, DocumentState &state,
                          const std::function<int()> &nextId, PsdView view, Span bytes, OriginalPsd *original) {
    if (view == PsdView::Layers || (file.mode() != kCMYK && file.mode() != kLab)) return;
    // Our working documents already have their editable tree, including any newly added layers.
    for (const auto &g : state.psd->globals)
        if (g.key == "omNC" && g.data == nativecolour::signature) return;
    if (const auto *source = view == PsdView::Document ? plainEmbeddedPlacement(state) : nullptr) {
        if (matchesNativeProjection(file, state, *source)) {
            const auto &layer = *state.layers.front();
            auto shown = std::make_shared<Layer>(layer);
            auto saved = std::make_shared<PsdLayerSource>(*layer.psd);
            saved->blocks.push_back({"omNS", nativecolour::signature});
            shown->psd = std::move(saved);
            state.layers.front() = std::move(shown);
        }
        return;
    }

    const std::string model = file.mode() == kLab ? "Lab" : "CMYK";
    auto appearance = std::make_shared<Layer>();
    appearance->id = nextId();
    appearance->name = "PSD " + model + " appearance";
    // Document placements are drawn once by the Smart Object renderer. For contents,
    // or the fallback when the saved projection is unavailable, use the layer stack.
    if (view != PsdView::Document && !nativeAppearance(file, nativecolour::assumption(state), appearance->pixels)) {
        appearance->pixels = Surface(state.width, state.height);
        compositeInto(state, {0, 0, state.width, state.height}, appearance->pixels);
        // Without a trusted merged image a single plain layer still supplies
        // exact native separations. Align its bounds with the canvas before
        // handing them to the Smart Object renderer. RGB cannot recover K.
        if (view == PsdView::Projection && state.layers.size() == 1) {
            const auto &l = *state.layers.front();
            if (l.psd && l.visible && !l.isGroup && !l.isAdjustment && !l.smart && !l.text &&
                !l.mask && !l.secondMask && !l.effects && !l.style && !l.knockout && !l.clipped &&
                !l.restrictedChannels && l.blendRanges.empty() && l.blend == Blend::Normal &&
                l.opacity == 1 && l.fill == 1 && l.psd->native.width() > 0 &&
                l.psd->native.width() == l.pixels.width() && l.psd->native.height() == l.pixels.height()) {
                auto saved = std::make_shared<PsdLayerSource>();
                const Rect area = l.bounds().intersected({0, 0, state.width, state.height});
                if (!l.x && !l.y && l.pixels.width() == state.width && l.pixels.height() == state.height) {
                    saved->native = l.psd->native;
                } else if (!area.empty()) {
                    saved->native = Surface(state.width, state.height);
                    std::vector<float> row(std::size_t(area.w) * 4);
                    for (int y = area.y; y < area.y + area.h; ++y) {
                        l.psd->native.read({area.x - l.x, y - l.y, area.w, 1}, row.data());
                        saved->native.write({area.x, y, area.w, 1}, row.data());
                    }
                }
                appearance->psd = std::move(saved);
                state.psd.reset();  // a projection, as in the merged-image path
            }
        }
    }
    if (view == PsdView::Projection) {
        state.layers = {appearance};
    } else {
        const auto source = embeddedSource(newSmartId(), std::filesystem::path(path).filename().string(), "8BPS",
                                           bytes.data, bytes.size);
        if (original && view == PsdView::Document)
            original->bytes = std::shared_ptr<const uint8_t>(source, source->data());
        auto smart = std::make_shared<Layer>();
        smart->id = nextId();
        smart->pixels = appearance->pixels;
        auto placement = std::make_shared<SmartPlacement>();
        placement->sourceId = source->id;
        placement->placementId = newSmartId();
        placement->width = state.width;
        placement->height = state.height;
        placement->resolution = file.resolution();
        const double w = state.width, h = state.height;
        const double quad[8] = {0, 0, w, 0, w, h, 0, h};
        std::copy_n(quad, 8, placement->quad);
        std::copy_n(quad, 8, placement->nonAffine);
        smart->smart = placement;
        auto saved = std::make_shared<PsdLayerSource>();
        saved->flags = 8;
        saved->blocks.push_back({"SoLd", placementBlock(*placement)});
        smart->psd = saved;
        if (view == PsdView::Document) {
            smart->name = model + " document";
            // On working-file reopen, redraw this placement from the embedded source:
            // the public native channels cannot store an edited floating-point projection exactly.
            saved->blocks.push_back({"omNS", nativecolour::signature});
            state.smartSources = std::make_shared<SmartSources>(SmartSources{source});
            state.layers = {smart};
        } else {
            auto group = std::make_shared<Layer>();
            group->id = nextId();
            group->name = model + " layers — RGB approximations";
            group->isGroup = true;
            group->visible = false;
            group->children = std::move(state.layers);
            smart->name = "Original " + model + " source";
            smart->visible = false;
            saved->blocks.push_back({"omNO", nativecolour::signature});
            group->children.push_back(smart);
            auto table = state.smartSources ? std::make_shared<SmartSources>(*state.smartSources) : std::make_shared<SmartSources>();
            table->push_back(source);
            state.smartSources = table;
            state.layers = {appearance, group};
            // Subsequent contents edits are RGB float; the hidden original alone remains native.
            state.psd.reset();
            state.compositeLevels = 0;
        }
    }
    state.selected = {state.layers.front()->id};
}

static bool importPsdFile(const std::string &path, DocumentState &state, double *resolution, const std::function<int()> &nextId, std::string *error, PsdView view, const std::vector<uint8_t> *assumption, OriginalPsd *original) {
    int targetLayer = -1;   // the layer the file had targeted (resource 1024)
    auto file = PsdFile::open(path, error);
    if (!file) return false;
    state.width = file->width();
    state.height = file->height();
    state.encoding = documentEncoding(*file);
    // CMYK and Lab are converted at open, so their composite is not the file's own.
    if (file->mode() != kCMYK && file->mode() != kLab && file->depth() <= 16)
        state.compositeLevels = file->depth() == 16 ? 32768 : 255;
    if (resolution) *resolution = file->resolution();
    const bool working = std::any_of(file->globalInfo().begin(), file->globalInfo().end(), [](const auto &g) {
        return !std::strncmp(g.key, "omNC", 4) && g.data.size == nativecolour::signature.size() &&
               std::equal(nativecolour::signature.begin(), nativecolour::signature.end(), g.data.data);
    });
    const auto settings = nativeSaveSettings(*file);
    std::vector<uint8_t> assumed;
    if (file->mode() == kCMYK && file->iccProfile().empty()) {
        for (const auto &block : file->globalInfo())
            if (!std::strncmp(block.key, "omCP", 4)) {
                std::vector<uint8_t> bytes(block.data.data, block.data.data + block.data.size);
                if (nativecolour::isCmykProfile(bytes)) assumed = std::move(bytes);
            }
        if (settings.pinnedCmyk) assumed = settings.profile;
        else if (assumed.empty() && !working) assumed = assumption ? *assumption : nativecolour::defaultProfile();
    }
    // An embedded original's projection does not need the entire editable tree.
    // Working PSDs, on the other hand, must be rendered from their live layers.
    if (view == PsdView::Projection && !working && (file->mode() == kCMYK || file->mode() == kLab)) {
        auto layer = std::make_shared<Layer>();
        auto saved = std::make_shared<PsdLayerSource>();
        if (nativeAppearance(*file, &assumed, layer->pixels, &saved->native)) {
            layer->id = nextId();
            layer->psd = saved;
            state.layers = {layer};
            state.selected = {layer->id};
            return true;
        }
    }
    const NativeConverter native(*file, &assumed);

    auto records = file->takeLayers();
    std::vector<std::shared_ptr<Layer>> layers(records.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
        const LayerRecord &record = records[i];
        auto layer = std::make_shared<Layer>();
        layer->id = nextId();
        layer->name = record.name;
        layer->visible = !record.hidden();
        if (const auto *label = record.find("lclr"); label && label->data.size >= 2) {
            const unsigned code = unsigned(label->data.data[0]) << 8 | label->data.data[1];
            layer->colorTag = layerColourFromPsd(code);
            if (!code)
                if (const auto *brown = record.find("omCL"); brown && brown->data.size == 4 && !std::memcmp(brown->data.data, "Br01", 4))
                    layer->colorTag = 5;
        }
        layer->opacity = record.opacity / 255.0;
        // PSD has one opacity byte. Working PSDs can retain the exact edit as
        // well; disregard it if another editor changed the public byte.
        if (const auto *b = record.find("omOp"); b && b->data.size == 12 && !std::memcmp(b->data.data, "Op01", 4)) {
            uint64_t bits = 0;
            for (int j = 4; j < 12; ++j) bits = bits << 8 | b->data.data[j];
            double value;
            std::memcpy(&value, &bits, sizeof value);
            if (value >= 0 && value <= 1 && std::lround(value * 255) == record.opacity) layer->opacity = value;
        }
        layer->clipped = record.clipping != 0;
        layer->x = record.rect.left;
        layer->y = record.rect.top;
        layer->blend = blendFromKey(record.blendKey);
        if (const InfoBlock *fill = record.find("iOpa"); fill && fill->data.size >= 1) layer->fill = fill->data.data[0] / 255.0;
        if (const InfoBlock *clbl = record.find("clbl"); clbl && clbl->data.size >= 1) layer->blendClipped = clbl->data.data[0] != 0;
        layer->interiorAsGroup = infoSwitch(record, "infx", false);
        if (const InfoBlock *knockout = record.find("knko"); knockout && knockout->data.size >= 1 && knockout->data.data[0] <= 2)
            layer->knockout = knockout->data.data[0];
        if (const InfoBlock *restriction = record.find("brst"))
            for (std::size_t b = 0; b + 4 <= restriction->data.size; b += 4) {
                const uint8_t *d = restriction->data.data + b;
                const uint32_t channel = uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | d[3];
                if (channel < (file->mode() == kCMYK ? 4u : 3u)) layer->restrictedChannels |= 1 << channel;
            }
        // Eight bytes per channel; the default passes everything, so keep nothing then.
        if (record.blendingRanges.size >= 8 && record.blendingRanges.size % 8 == 0) {
            bool passesAll = true;
            for (std::size_t b = 0; b + 3 < std::min<std::size_t>(record.blendingRanges.size, 32); b += 4) {
                const uint8_t *r = record.blendingRanges.data + b;
                passesAll = passesAll && r[0] == 0 && r[1] == 0 && r[2] == 255 && r[3] == 255;
            }
            if (!passesAll) layer->blendRanges.assign(record.blendingRanges.data, record.blendingRanges.data + record.blendingRanges.size);
        }
        // The file's bottom layer with no transparency is the Background.
        if (i == 0) {
            bool hasTransparency = record.channels.empty();
            for (const Channel &channel : record.channels) hasTransparency = hasTransparency || channel.id == -1;
            layer->isBackground = !hasTransparency;
        }
        // Locks: transparency, pixels, position, all. the reference editor’s Background has its transparency
        // and position locked without saying so.
        if (const InfoBlock *protection = record.find("lspf"); protection && protection->data.size >= 4) {
            const uint8_t *d = protection->data.data;
            const uint32_t flags = uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | d[3];
            if (flags & 1) layer->locks |= kLockAlpha;
            if (flags & 2) layer->locks |= kLockPixels;
            if (flags & 4) layer->locks |= kLockPosition;
            if (flags & 0x80000000u) layer->locks |= kLockAll;
        }
        if (record.flags & 1) layer->locks |= kLockAlpha;   // transparency protected
        if (layer->isBackground) layer->locks |= kLockAlpha | kLockPosition;
        for (const InfoBlock &block : record.info) {
            if (!isAdjustmentKey(block.key)) continue;
            AdjustmentContext context;
            context.depth = file->depth();
            context.gray = file->mode() == kGrayscale || file->mode() == kDuotone;
            context.icc = file->iccProfile().data;
            context.iccSize = file->iccProfile().size;
            // Since CS3, Brightness/Contrast keeps its amounts here and leaves its own record at zero.
            if (const InfoBlock *generator = record.find("CgEd")) {
                context.contentGenerator = generator->data.data;
                context.contentGeneratorSize = generator->data.size;
            }
            layer->isAdjustment = true;
            layer->adjustment = makeAdjustment(block.key, block.data.data, block.data.size, context);
            break;
        }
        layers[i] = std::move(layer);
    }

    StyleContext styleContext;
    styleContext.file = file.get();
    styleContext.depth = file->depth();
    if (const ImageResource *angle = file->resource(1037); angle && angle->data.size >= 4) {
        const uint8_t *d = angle->data.data;
        styleContext.globalAngle = int32_t(uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | d[3]);
    }
    if (const ImageResource *altitude = file->resource(1049); altitude && altitude->data.size >= 4) {
        const uint8_t *d = altitude->data.data;
        styleContext.globalAltitude = int32_t(uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | d[3]);
    }

    // Layers decode on several threads: each is independent, and the file is mapped.
    std::atomic<std::size_t> next{0};
    std::atomic<bool> damaged{false}, starved{false};
    std::vector<Surface> natives(records.size());
    std::vector<SmartFilterStackPtr> stacks(records.size());
    std::vector<uint8_t> refreshedFills(records.size(), 0);
    // Nothing thrown may leave a decoding thread: a layer that cannot be read, or held, is damage.
    const auto read = [&](const LayerRecord &record, std::size_t i) {
        try {
            return readLayer(*file, native, styleContext, record, *layers[i], &natives[i], &stacks[i], &refreshedFills[i]);
        } catch (const std::bad_alloc &) {
            starved = true;
            return false;
        } catch (const std::exception &) {
            return false;
        }
    };
    auto worker = [&] {
        for (std::size_t i; (i = next.fetch_add(1)) < records.size() && !damaged;) {
            if (records[i].section == Section::Divider) continue;
            LayerRecord &record = records[i];
            if (read(record, i)) continue;
            // Some writers store only the on-canvas samples under an off-canvas layer rectangle.
            // Preserve normal off-canvas paint whenever the original planes decode.
            const Rect32 clipped{std::max(record.rect.top, 0), std::max(record.rect.left, 0),
                                 std::min(record.rect.bottom, state.height), std::min(record.rect.right, state.width)};
            if (clipped.width() > 0 && clipped.height() > 0 &&
                (clipped.width() != record.rect.width() || clipped.height() != record.rect.height())) {
                record.rect = clipped;
                layers[i]->x = clipped.left;
                layers[i]->y = clipped.top;
                if (read(record, i)) continue;
            }
            damaged = true;
        }
    };
    // Limit concurrent temporary buffers separately from resident image tiles.
    // Include the mask area, which can be larger than the layer it covers.
    const auto budget = std::min<std::size_t>({planeMemoryLimit(), tileBudget(), 512u << 20});
    std::size_t largest = 1;
    for (const auto &r : records) {
        if (r.section == Section::Divider) continue;
        auto account = [&](const Rect32 &rect, bool banded) {
            if (rect.width() <= 0 || rect.height() <= 0) return;
            const auto pixels = uint64_t(rect.width()) * uint64_t(rect.height());
            const auto full = std::min<uint64_t>(pixels, budget) * 40;
            largest = std::max<std::size_t>(largest, banded ? std::min<uint64_t>(full, 32u << 20) : full);
        };
        account(r.rect, r.rect.width() <= 300000 && r.rect.height() <= 300000 && canReadPixelRows(*file, r));
        if (r.find("SoCo") || r.find("GdFl") || r.find("PtFl") || r.find("vstk"))
            account({0, 0, file->height(), file->width()}, false);
        if (r.mask.present) account(r.mask.rect, false);
        if (r.mask.hasReal) account(r.mask.realRect, false);
    }
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    oma::runWorkers(std::max<std::size_t>(1, std::min<std::size_t>({threads, records.size(), budget / largest})), worker);
    if (damaged) {
        if (error) *error = starved ? "the file needs more memory than is available" : "a layer's pixels are damaged";
        return false;
    }

    // Files list layers bottom first; a divider opens a group, its folder record closes it.
    std::vector<std::vector<LayerPtr>> open;
    open.emplace_back();
    for (std::size_t i = 0; i < records.size(); ++i) {
        const LayerRecord &record = records[i];
        if (record.section == Section::Divider) {
            open.emplace_back();
            continue;
        }
        auto &layer = layers[i];
        if (record.section == Section::OpenFolder || record.section == Section::ClosedFolder) {
            layer->isGroup = true;
            layer->pixels = Surface();
            layer->x = layer->y = 0;
            const char *key = record.sectionKey[0] ? record.sectionKey : record.blendKey;
            layer->passThrough = !std::strncmp(key, "pass", 4);
            layer->blend = layer->passThrough ? Blend::Normal : blendFromKey(key);
            if (open.size() > 1) {
                std::vector<LayerPtr> children = std::move(open.back());
                open.pop_back();
                std::reverse(children.begin(), children.end());
                layer->children = std::move(children);
            }
            applyArtboard(record, *layer, nextId);
            layer->frameStroke = readShapeStroke(*file, record, true);
            // A group's style draws from its finished children. Files list children first, so
            // any group inside this one already has its own.
            if (hasStyleBlock(record)) {
                // Content past the canvas edge is still the group's shape there: no stroke
                // along the edge. Effects reach at most this far in from beyond it.
                const int reach = 512;
                Rect content{0, 0, file->width(), file->height()};
                const std::function<void(const Layer &)> extend = [&](const Layer &l) {
                    if (l.isGroup) for (const auto &child : l.children) extend(*child);
                    else if (l.visible) content = content.united(l.bounds());
                };
                extend(*layer);
                const Rect area = content.intersected({-reach, -reach, file->width() + 2 * reach, file->height() + 2 * reach});
                std::vector<float> shape = groupStyleShape(*layer, area);
                maskStyleShape(*layer, area.x, area.y, area.w, area.h, shape.data());
                layer->style = renderLayerStyle(record, shape.data(), area.x, area.y, area.w, area.h, styleContext);
            }
        }
        open.back().push_back(layer);
    }
    // A divider nobody closed: its layers join the level below.
    while (open.size() > 1) {
        std::vector<LayerPtr> rest = std::move(open.back());
        open.pop_back();
        open.back().insert(open.back().end(), rest.begin(), rest.end());
    }
    std::reverse(open[0].begin(), open[0].end());
    state.layers = std::move(open[0]);
    if (const ImageResource *r = file->resource(1024)) {
        if (r->data.size != 2 || std::count_if(file->resources().begin(), file->resources().end(),
            [](const auto &item) { return item.id == 1024; }) != 1) {
            if (error) *error = "The PSD active-layer record is malformed or ambiguous.";
            return false;
        }
        const std::size_t at = std::size_t(r->data.data[0]) << 8 | r->data.data[1];
        if (at < records.size() && layers[at] && records[at].section != Section::Divider) targetLayer = layers[at]->id;
    }

    // What a writer copies back: every record as it came, and each layer's channels with the
    // pixels and masks they opened as.
    for (std::size_t i = 0; i < records.size(); ++i) {
        const LayerRecord &record = records[i];
        if (!layers[i] || record.section == Section::Divider) continue;
        auto source = std::make_shared<PsdLayerSource>();
        source->mode = file->mode();
        source->depth = file->depth();
        source->big = file->isBig();
        for (const InfoBlock &block : record.info)
            source->blocks.push_back({std::string(block.key, 4), std::vector<uint8_t>(block.data.data, block.data.data + block.data.size)});
        for (const Channel &channel : record.channels) {
            const auto &bounds = channel.id == -2 ? record.mask.rect : channel.id == -3 ? record.mask.realRect : record.rect;
            source->channels.push_back({channel.id, std::vector<uint8_t>(channel.data.data, channel.data.data + channel.data.size),
                                        bounds.width(), bounds.height()});
        }
        source->top = record.rect.top;
        source->left = record.rect.left;
        source->bottom = record.rect.bottom;
        source->right = record.rect.right;
        source->flags = record.flags;
        source->passRecord = !std::memcmp(record.blendKey, "pass", 4);
        source->refreshedFill = refreshedFills[i] != 0;
        source->maskSection.assign(record.maskData.data, record.maskData.data + record.maskData.size);
        source->blendingRanges.assign(record.blendingRanges.data, record.blendingRanges.data + record.blendingRanges.size);
        // PSD stores the full stack in lmfx when a kind has several instances.
        const InfoBlock *effects = record.find("lmfx");
        if (!effects) effects = record.find("lfx2");
        if (!effects) effects = record.find("lfxs");
        if (effects)
            layers[i]->effects = std::make_shared<const std::vector<uint8_t>>(effects->data.data, effects->data.data + effects->data.size);
        readLayerCompRecord(record, *layers[i]);
        if (const InfoBlock *ref = record.find("fxrp"); ref && ref->data.size == 16) {
            double values[2];
            for (int k = 0; k < 2; ++k) {
                uint64_t bits = 0;
                for (int b = 0; b < 8; ++b) bits = bits << 8 | ref->data.data[k * 8 + b];
                std::memcpy(&values[k], &bits, 8);
            }
            if (std::isfinite(values[0]) && std::isfinite(values[1])) {
                layers[i]->fxRefX = values[0];
                layers[i]->fxRefY = values[1];
            }
        }
        // Our own text record: the layer's editable text, while its pixels are the ones it was
        // saved with.
        if (const InfoBlock *own = record.find("omTx"); own && !layers[i]->isGroup) {
            const std::string data(reinterpret_cast<const char *>(own->data.data), own->data.size);
            const auto field = [&](const char *key) {
                const std::string k = std::string("\n") + key + "=";
                const std::size_t at = data.rfind(k);
                if (at == std::string::npos) return std::string();
                const std::size_t end = data.find('\n', at + k.size());
                return data.substr(at + k.size(), end == std::string::npos ? std::string::npos : end - at - k.size());
            };
            std::vector<textlayer::StoredChannel> stored;
            for (const Channel &channel : record.channels) stored.push_back({channel.id, channel.data.data, channel.data.size});
            textlayer::TextContent text;
            if (field("channels") == textlayer::channelsDigest(stored) && textlayer::decodeText(data, &text)) {
                const InfoBlock *type = record.find("TySh");
                const std::string typeDigest = type ? sha256Hex(type->data.data, type->data.size) : std::string();
                text.sourceRecord = type && field("tysh") == typeDigest;
                layers[i]->text = std::make_shared<const textlayer::TextContent>(std::move(text));
                // The pixels go back into the raster the text had.
                int rx = 0, ry = 0, rw = 0, rh = 0;
                Layer &l = *layers[i];
                const bool emptyLayer = l.pixels.width() == 0 || l.pixels.height() == 0;
                if (std::sscanf(field("raster").c_str(), "%d,%d,%d,%d", &rx, &ry, &rw, &rh) == 4 && rw > 0 && rh > 0 &&
                    rw <= 100000 && rh <= 100000 && (rx != l.x || ry != l.y || rw != l.pixels.width() || rh != l.pixels.height()) &&
                    (emptyLayer || (l.x >= rx && l.y >= ry && l.x + l.pixels.width() <= rx + rw && l.y + l.pixels.height() <= ry + rh))) {
                    Surface padded(rw, rh);
                    const int w = l.pixels.width(), h = l.pixels.height();
                    std::vector<float> row(std::size_t(std::max(w, 0)) * 4);
                    for (int r = 0; r < h; ++r) {
                        l.pixels.read({0, r, w, 1}, row.data());
                        padded.write({l.x - rx, l.y - ry + r, w, 1}, row.data());
                    }
                    l.pixels = std::move(padded);
                    l.x = rx;
                    l.y = ry;
                }
            }
        }
        // the reference editor’s type as editable text, its saved pixels kept in the layout's raster.
        if (const InfoBlock *type = record.find("TySh"); type && !layers[i]->text && !layers[i]->isGroup) {
            const InfoBlock *table = nullptr;
            for (const InfoBlock &block : file->globalInfo())
                if (!std::memcmp(block.key, "Txt2", 4)) table = &block;
            textlayer::ImportedType imported;
            if (textlayer::importType(type->data.data, type->data.size, table ? table->data.data : nullptr, table ? table->data.size : 0,
                                      file->resolution(), file->resolution(), layers[i]->pixels, layers[i]->x, layers[i]->y, &imported)) {
                // In a 32-bit document PSD takes an outline's colour through a gamma its fill
                // colour does not get: the text holds the colour drawn.
                if (file->depth() == 32) imported.text.markup = textlayer::outlineColoursFromDeepRecord(imported.text.markup);
                layers[i]->text = std::make_shared<const textlayer::TextContent>(std::move(imported.text));
                layers[i]->pixels = std::move(imported.pixels);
                layers[i]->x = imported.x;
                layers[i]->y = imported.y;
            }
        }
        // A Smart Object's placement: which source it shows, and where.
        for (const char *key : {"SoLd", "SoLE"})
            if (const InfoBlock *placed = record.find(key); placed && !layers[i]->smart && !layers[i]->isGroup)
                layers[i]->smart = readPlacement(placed->data.data, placed->data.size);
        // Its Smart Filters, the pixels shown when they were read kept to recognise a redraw.
        if (layers[i]->smart && stacks[i]) {
            auto stack = std::make_shared<SmartFilterStack>(*stacks[i]);
            stack->shown = layers[i]->pixels;
            stack->folder = std::filesystem::path(path).parent_path().string();
            // A Displace whose map is not found keeps the reference editor’s saved pixels: said in the open trace.
            if (std::getenv("OMA_OPEN_TRACE"))
                for (const auto &e : smartfilters::entries(*stack))
                    if (e.classId == "Dspl" && !e.renderable)
                        std::fprintf(stderr, "open:         displace map: %s: not found: saved pixels kept\n", e.name.c_str());
            auto placement = std::make_shared<SmartPlacement>(*layers[i]->smart);
            placement->filters = std::move(stack);
            layers[i]->smart = std::move(placement);
        }
        source->pixels = layers[i]->pixels;
        // Its own planes, while they still line up with the pixels (type's raster is padded).
        if (natives[i].width() == layers[i]->pixels.width() && natives[i].height() == layers[i]->pixels.height()) source->native = natives[i];
        if (file->mode() == kRGB && !layers[i]->isGroup && layers[i]->alphaIsShape)
            source->vectorStroke = readShapeStroke(*file, record, false);
        source->vectorStroke = recoverSolidStroke(record, *layers[i], source->vectorStroke, file->depth());
        if (source->vectorStroke) {
            source->vectorStrokePaint = layers[i]->pixels;
            source->vectorStrokeX = layers[i]->x;
            source->vectorStrokeY = layers[i]->y;
        }
        source->pixelsX = layers[i]->x;
        source->pixelsY = layers[i]->y;
        source->mask = layers[i]->mask;
        source->secondMask = layers[i]->secondMask;
        layers[i]->psd = std::move(source);
    }
    auto document = std::make_shared<PsdDocumentSource>();
    document->big = file->isBig();
    document->depth = file->depth();
    document->mode = file->mode();
    document->channels = file->channelCount();
    document->colourModeData.assign(file->colourModeData().data, file->colourModeData().data + file->colourModeData().size);
    for (const ImageResource &resource : file->resources()) {
        if (settings.original && &resource == &file->resources().back()) continue; // working settings, not native document data
        document->resources.push_back({resource.id, resource.name, std::vector<uint8_t>(resource.data.data, resource.data.data + resource.data.size)});
    }
    static const char *const layerContainers[] = {"Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn"};
    for (const InfoBlock &block : file->globalInfo()) {
        bool container = false;
        for (const char *key : layerContainers) container = container || !std::strncmp(block.key, key, 4);
        if (!container) document->globals.push_back({std::string(block.key, 4), std::vector<uint8_t>(block.data.data, block.data.data + block.data.size)});
    }
    // The Smart Objects' sources, embedded and linked.
    {
        auto sources = std::make_shared<SmartSources>();
        for (const InfoBlock &block : file->globalInfo())
            for (const char *key : {"lnk2", "lnkD", "lnk3", "lnkE"})
                if (!std::strncmp(block.key, key, 4)) readSmartSources(key, block.data.data, block.data.size, *sources);
        // Linked files are found from where this document is now.
        for (auto &source : *sources)
            if (source->kind == "liFE") {
                auto found = std::make_shared<SmartSource>(*source);
                found->path = resolveLink(*source, path);
                source = std::move(found);
            }
        if (!sources->empty()) state.smartSources = std::move(sources);
    }
    if (!assumed.empty() && std::none_of(document->globals.begin(), document->globals.end(), [](const auto &b) {
            return b.key == "omCP" && nativecolour::isCmykProfile(b.data);
        })) document->globals.push_back({"omCP", std::move(assumed)});
    state.psd = std::move(document);
    state.globalAngle = styleContext.globalAngle;
    // Guides (resource 1032): version 1, the grid cycles, then each guide's place in 1/32 pixel
    // and its direction (0 vertical, 1 horizontal).
    if (const ImageResource *r = file->resource(1032); r && r->data.size >= 16) {
        const uint8_t *g = r->data.data;
        const auto u32 = [&](std::size_t at) { return uint32_t(g[at]) << 24 | uint32_t(g[at + 1]) << 16 | uint32_t(g[at + 2]) << 8 | g[at + 3]; };
        const uint32_t count = u32(12);
        if (u32(0) == 1 && count <= (r->data.size - 16) / 5) {
            state.guideResource = true;
            state.guideGridV = u32(4);
            state.guideGridH = u32(8);
            for (uint32_t i = 0; i < count; ++i) {
                const std::size_t at = 16 + std::size_t(i) * 5;
                if (g[at + 4] > 1) continue;
                state.guides.push_back({nextId(), g[at + 4] == 0, int32_t(u32(at))});
            }
        }
    }
    // OmaImage's colour contract (plug-in resource 4997, behind its marker).
    if (const ImageResource *r = file->resource(4997); r && r->data.size > 24) {
        char marker[24] = {};
        std::snprintf(marker, sizeof marker, "%s", "OmaImage-colour-v1");
        const uint8_t *payload = r->data.data + 24;
        const std::size_t size = r->data.size - 24;
        if (!std::memcmp(r->data.data, marker, 24) && payload[size - 1] == 0) state.colourMetadata.assign(reinterpret_cast<const char *>(payload), size - 1);
    }
    for (const ImageResource &r : file->resources()) {
        static constexpr char marker[24] = "OmaImage-source-icc-v1";
        if (r.id != 4998 || r.data.size <= sizeof marker || std::memcmp(r.data.data, marker, sizeof marker)) continue;
        const uint8_t *icc = r.data.data + sizeof marker;
        cmsHPROFILE profile = cmsOpenProfileFromMem(icc, cmsUInt32Number(r.data.size - sizeof marker));
        if (profile && cmsGetColorSpace(profile) == cmsSigRgbData)
            state.sourceIcc = std::make_shared<const std::vector<uint8_t>>(icc, r.data.data + r.data.size);
        if (profile) cmsCloseProfile(profile);
    }
    // Paths: the Work Path (1025) and saved paths (2000-2997), in the file's order.
    for (const ImageResource &r : file->resources()) {
        if (r.id != 1025 && (r.id < 2000 || r.id > 2997)) continue;
        if (r.data.size % 26) continue;
        auto p = std::make_shared<DocPath>();
        p->id = nextId();
        p->work = r.id == 1025;
        p->visible = true;   // shown, as a path read from SVG is; the panel's eye hides it
        p->name = p->work ? "Work Path" : r.name;
        p->records.assign(r.data.data, r.data.data + r.data.size);
        state.paths.push_back(std::move(p));
    }
    // Layer comps: the document's list; each layer read its own settings above.
    if (const ImageResource *r = file->resource(1065); r && r->data.size > 4)
        if (auto d = parseDescriptor(r->data.data + 4, r->data.size - 4)) {
            auto list = std::make_shared<LayerCompList>();
            if (readCompList(*d, *list)) {
                state.comps = list;
                markCompBaseline(state);
            }
        }
    state.globalAltitude = styleContext.globalAltitude;
    if (const ImageResource *xmp = file->resource(1060); xmp && xmp->data.size)
        state.xmp.assign(reinterpret_cast<const char *>(xmp->data.data), xmp->data.size);

    // No layers: the merged image is the document.
    if (state.layers.empty()) {
        const int colours = std::min(file->colourChannels(), file->channelCount());
        if (!file->mergedCanHold()) {
            if (error) *error = "the merged image is damaged";
            return false;
        }
        const bool hasAlpha = file->mode() != kMultichannel && file->channelCount() > colours && file->mergedHasAlpha();
        auto layer = std::make_shared<Layer>();
        layer->id = nextId();
        layer->name = "Background";
        if (file->mode() == kMultichannel) layer->name = "Multichannel composite";
        else if (!hasAlpha) layer->locks = kLockAlpha | kLockPosition;   // the reference editor’s Background
        if (!readPixelRows(*file, native, state.width, state.height, nullptr, colours, hasAlpha, layer->pixels)) {
            if (error) *error = "the merged image is damaged";
            return false;
        }
        state.layers = {layer};
    }
    state.selected = {state.layers.front()->id};
    if (targetLayer >= 0 && findLayer(state, targetLayer)) state.selected = {targetLayer};
    // A stale 1024 does not override explicit 1069 membership. Make the
    // active layer first while retaining the other members in file order.
    if (const ImageResource *r = file->resource(1069); r && r->data.size >= 2) {
        const auto *data = r->data.data;
        const std::size_t count = std::size_t(data[0]) << 8 | data[1];
        if (r->data.size == 2 + 4 * count) {
            const auto idAt = [](const uint8_t *p) {
                return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
            };
            std::unordered_map<uint32_t, int> ids;
            forEachLayer(state, [&](const Layer &l) {
                if (!l.psd || l.derived) return;
                for (const auto &b : l.psd->blocks)
                    if (b.key == "lyid" && b.data.size() == 4) {
                        const auto [it, unique] = ids.emplace(idAt(b.data.data()), l.id);
                        if (!unique) it->second = -1;
                        break;
                    }
            });
            std::vector<int> selected;
            for (std::size_t i = 0; i < count; ++i) {
                const auto it = ids.find(idAt(data + 2 + 4 * i));
                if (it == ids.end() || it->second < 0) continue;
                selected.push_back(it->second);
                ids.erase(it);
            }
            const auto active = std::find(selected.begin(), selected.end(), targetLayer);
            if (active != selected.end()) std::rotate(selected.begin(), active, active + 1);
            if (!count || !selected.empty()) state.selected = std::move(selected);
        }
    }
    if (!readSavedChannels(*file, std::min(file->colourChannels(), file->channelCount()), state, nextId, error)) return false;
    if (view == PsdView::Document) boards::restore(state);
    // Older working PSBs with short tag lengths must be re-encoded so The reference editor can read them.
    if (view != PsdView::Document || !preservesNativeMode(file->mode()) || file->hasLegacyPsbLengths()) original = nullptr;
    if (original) {
        original->colourMetadata = state.colourMetadata;
        if (state.smartSources && std::any_of(state.smartSources->begin(), state.smartSources->end(),
                [](const auto &s) { return s && s->kind == "liFE"; })) {
            std::error_code ec;
            original->linkedDirectory = std::filesystem::absolute(path, ec).parent_path().lexically_normal().string();
        }
    }
    const Span bytes = settings.original ? Span{settings.original->data(), settings.original->size()} : file->bytes();
    if (settings.original) state.colourMetadata = settings.metadata;
    presentNative(*file, path, state, nextId, view, bytes, original);
    if (original) {
        // The native wrapper already owns an immutable copy of the whole input.
        // Flat modes and files with existing placements need the parent bytes.
        if (!original->bytes) {
            auto owned = settings.original ? settings.original : std::make_shared<std::vector<uint8_t>>(bytes.data, bytes.data + bytes.size);
            original->bytes = std::shared_ptr<const uint8_t>(owned, owned->data());
        }
        original->size = bytes.size;
    }
    return true;
}

// A file is not trusted to be sound: whatever its contents make the reader throw (a size no
// machine can hold, most of all) is a file that does not open, never the end of the program.
bool importPsd(const std::string &path, DocumentState &state, double *resolution, const std::function<int()> &nextId, std::string *error, PsdView view, const std::vector<uint8_t> *assumption, OriginalPsd *original) {
    try {
        return importPsdFile(path, state, resolution, nextId, error, view, assumption, original);
    } catch (const std::bad_alloc &) {
        if (error) *error = "the file needs more memory than is available";
    } catch (const std::exception &) {
        if (error) *error = "the file is damaged";
    }
    return false;
}

// The document's light, depth, canvas and mode, and its pattern tiles as the file held them (in
// globals, which must outlive the context).
StyleContext documentStyleContext(const DocumentState &state, std::vector<InfoBlock> &globals) {
    StyleContext context;
    context.globalAngle = state.globalAngle;
    context.globalAltitude = state.globalAltitude;
    context.depth = state.compositeLevels == 255 ? 8 : state.compositeLevels == 32768 ? 16 : 32;
    context.canvasW = state.width;
    context.canvasH = state.height;
    context.mode = state.psd ? state.psd->mode : kRGB;
    globals.clear();
    if (state.psd)
        for (const auto &g : state.psd->globals) {
            InfoBlock b;
            std::memcpy(b.key, g.key.c_str(), std::min<std::size_t>(g.key.size(), 4));
            b.key[4] = 0;
            b.data = Span{g.data.data(), g.data.size()};
            globals.push_back(b);
        }
    // And the tiles added here.
    if (state.patterns && !state.patterns->empty()) {
        InfoBlock b;
        std::memcpy(b.key, "Patt", 5);
        b.data = Span{state.patterns->data(), state.patterns->size()};
        globals.push_back(b);
    }
    context.globals = &globals;
    return context;
}

// The effects' reference point as an fxrp block's bytes.
void originBytes(const Layer &layer, uint8_t ref[16]) {
    for (int k = 0; k < 2; ++k) {
        const double v = k ? layer.fxRefY : layer.fxRefX;
        uint64_t bits;
        std::memcpy(&bits, &v, 8);
        for (int b = 0; b < 8; ++b) ref[k * 8 + b] = uint8_t(bits >> (56 - 8 * b));
    }
}

bool rebuildSolidVectorShape(const DocumentState &state, Layer &layer) {
    if (!layer.psd || !layer.psd->vectorStroke || !layer.alphaIsShape || layer.isGroup) return false;
    LayerRecord record;
    std::vector<std::vector<uint8_t>> moved;
    for (const auto &b : layer.psd->blocks) {
        InfoBlock block;
        std::memcpy(block.key, b.key.c_str(), 5);
        block.data = {b.data.data(), b.data.size()};
        if ((b.key == "vmsk" || b.key == "vsms") && (layer.pathX || layer.pathY)) {
            moved.push_back(translatedVectorMask(b.data.data(), b.data.size(), layer.pathX, layer.pathY, state.width, state.height));
            block.data = {moved.back().data(), moved.back().size()};
        }
        record.info.push_back(block);
    }
    LayerPtr stroke;
    if (!paintSolidVectorShape(fillRecordView(record), state.width, state.height, state.xResolution, layer, &stroke)) return false;
    auto source = std::make_shared<PsdLayerSource>(*layer.psd);
    source->vectorStroke = std::move(stroke);
    source->vectorStrokePaint = layer.pixels;
    source->vectorStrokeX = layer.x;
    source->vectorStrokeY = layer.y;
    layer.psd = std::move(source);
    return true;
}

bool renderFillFromLayer(const DocumentState &state, const Layer &layer, const float *box, std::vector<float> &rgba) {
    if (!layer.psd || state.width <= 0 || state.height <= 0) return false;
    const int w = state.width, h = state.height;
    LayerRecord record;
    for (const auto &b : layer.psd->blocks)
        if (b.key == "SoCo" || b.key == "GdFl" || b.key == "PtFl") {
            InfoBlock block;
            std::memcpy(block.key, b.key.c_str(), 5);
            block.data = Span{b.data.data(), b.data.size()};
            record.info.push_back(block);
        }
    uint8_t ref[16];
    originBytes(layer, ref);
    InfoBlock origin;
    std::memcpy(origin.key, "fxrp", 5);
    origin.data = Span{ref, 16};
    record.info.push_back(origin);
    Colour solid;
    if (solidFillColour(record, state.psd ? state.psd->mode : kRGB, &solid)) {
        rgba.resize(std::size_t(w) * h * 4);
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            rgba[i] = solid[0], rgba[i + 1] = solid[1], rgba[i + 2] = solid[2], rgba[i + 3] = 1.f;
        }
        return true;
    }
    // A caller editing a path can supply its new outline before the mask is installed.
    std::vector<float> shape;
    if (!box) {
        shape.assign(std::size_t(w) * h, 1.f);
        fillAlignment(layer, w, h, shape.data());
        box = shape.data();
    }
    std::vector<InfoBlock> globals;
    const StyleContext context = documentStyleContext(state, globals);
    return renderFillLayer(record, box, w, h, context, rgba);
}

StylePtr renderLayerEffects(const DocumentState &state, const Layer &layer, const std::vector<uint8_t> &lfx2) {
    bool gradient = false, vector = false, isFill = false;
    if (layer.psd) for (const auto &tag : layer.psd->blocks) {
        gradient |= tag.key == "GdFl";
        vector |= tag.key == "vmsk" || tag.key == "vsms";
        isFill |= tag.key == "GdFl" || tag.key == "PtFl" || tag.key == "SoCo" || tag.key == "vstk";
    }
    const auto fillStrokeMask = generatorStrokeMask(layer, gradient && !vector);
    LayerRecord record;
    InfoBlock block;
    std::memcpy(block.key, "lfx2", 5);
    block.data = Span{lfx2.data(), lfx2.size()};
    record.info.push_back(block);
    const uint8_t fill[4] = {uint8_t(std::lround(std::clamp(layer.fill, 0.0, 1.0) * 255)), 0, 0, 0};
    InfoBlock opacity;
    std::memcpy(opacity.key, "iOpa", 5);
    opacity.data = Span{fill, 4};
    record.info.push_back(opacity);
    std::vector<std::vector<uint8_t>> movedPaths;
    if (isFill && vector) {
        for (const auto &tag : layer.psd->blocks) {
            const bool path = tag.key == "vmsk" || tag.key == "vsms";
            if (!path && tag.key != "SoCo" && tag.key != "GdFl" && tag.key != "PtFl") continue;
            InfoBlock retained;
            std::memcpy(retained.key, tag.key.c_str(), 4);
            retained.data = Span{tag.data.data(), tag.data.size()};
            if (path && (layer.pathX || layer.pathY)) {
                movedPaths.push_back(translatedVectorMask(tag.data.data(), tag.data.size(), layer.pathX, layer.pathY, state.width, state.height));
                retained.data = Span{movedPaths.back().data(), movedPaths.back().size()};
            }
            record.info.push_back(retained);
        }
    }
    // The effects' reference point, and the layer's blend mode.
    uint8_t ref[16];
    originBytes(layer, ref);
    InfoBlock origin;
    std::memcpy(origin.key, "fxrp", 5);
    origin.data = Span{ref, 16};
    record.info.push_back(origin);
    // The reference writer writes norm in a Pass Through group's record (its section block says pass).
    std::memcpy(record.blendKey, layer.isGroup && layer.passThrough ? "norm" : keyFromBlend(layer.blend), 4);
    std::vector<InfoBlock> globals;
    StyleContext context = documentStyleContext(state, globals);
    context.textGamma = layer.textGamma;
    if (gradient && vector) {
        if (layer.alphaIsShape) {
            for (const auto &tag : layer.psd->blocks) {
                if (tag.key != "vmsk" && tag.key != "vsms") continue;
                const auto moved = psd::translatedVectorMask(tag.data.data(), tag.data.size(), layer.pathX, layer.pathY, state.width, state.height);
                VectorMask drawn;
                if (rasterizeVectorMask(moved.data(), moved.size(), state.width, state.height, drawn) && !drawn.coverage.empty()) {
                    Rect box = gradientAlignmentBox(drawn.coverage.data(), drawn.width, drawn.height);
                    box.x += drawn.x - layer.x;
                    box.y += drawn.y - layer.y;
                    context.gradientOverlayBox = box;
                }
                break;
            }
        } else {
            std::vector<float> alignment(std::size_t(state.width) * state.height, 1.f);
            fillAlignment(layer, state.width, state.height, alignment.data());
            context.gradientOverlayBox = gradientAlignmentBox(alignment.data(), state.width, state.height);
            context.gradientOverlayBox.x -= layer.x;
            context.gradientOverlayBox.y -= layer.y;
        }
    }
    // The shape: the layer's own alpha (or its path, for a gradient or pattern shape), or a
    // group's children composited alone, as far past the canvas as the importer reaches.
    Rect area = layer.bounds();
    std::vector<float> shape;
    if (layer.isGroup) {
        const int reach = 512;
        Rect content{0, 0, state.width, state.height};
        const std::function<void(const Layer &)> extend = [&](const Layer &l) {
            if (l.isGroup) for (const auto &child : l.children) extend(*child);
            else if (l.visible) content = content.united(l.bounds());
        };
        extend(layer);
        area = content.intersected({-reach, -reach, state.width + 2 * reach, state.height + 2 * reach});
        if (area.empty()) return nullptr;
        shape = groupStyleShape(layer, area);
    } else {
        if (area.empty()) return nullptr;
        // A path shape is kept with its masks already in it.
        if (layer.effectShape && layer.effectShape->size() == std::size_t(area.w) * area.h) {
            shape = *layer.effectShape;
            return renderLayerStyle(record, shape.data(), area.x, area.y, area.w, area.h, context, fillStrokeMask);
        } else {
            std::vector<float> rgba(std::size_t(area.w) * area.h * 4);
            layer.pixels.read({0, 0, area.w, area.h}, rgba.data());
            shape.resize(std::size_t(area.w) * area.h);
            for (std::size_t p = 0; p < shape.size(); ++p) shape[p] = rgba[p * 4 + 3];
            if (!isFill && (layer.mask || layer.secondMask))
                context.gradientOverlayBox = gradientAlignmentBox(shape.data(), area.w, area.h);
        }
    }
    maskStyleShape(layer, area.x, area.y, area.w, area.h, shape.data());
    return renderLayerStyle(record, shape.data(), area.x, area.y, area.w, area.h, context, fillStrokeMask);
}

}  // namespace oma::core
