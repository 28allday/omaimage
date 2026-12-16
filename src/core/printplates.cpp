#include "printplates.h"
#include "psd/nativecolour.h"
#include "selection.h"
#include <lcms2.h>
#include <algorithm>
#include <cmath>

namespace oma::core::printing {
Profile profileOf(const DocumentState &state) {
    if (!state.psd || state.psd->mode != CMYK) return {};
    for (const auto &r : state.psd->resources)
        if (r.id == 1039 && !r.data.empty()) return r.data;
    if (const auto *assumed = nativecolour::assumption(state)) return *assumed;
    return {};
}

namespace {
struct Convert {
    int mode, depth;
    float labSpan;
    cmsHTRANSFORM forward = nullptr, reverse = nullptr;
    bool ok = false;
    Convert(int model, const Profile &profile, int bits) : mode(model), depth(bits), labSpan(bits == 16 ? 256.f : 255.f) {
        if ((mode != CMYK && mode != Lab) || (depth != 8 && depth != 16)) return;
        if (mode == CMYK && profile.empty()) {
            ok = true;
            return;
        }
        if (profile.size() > 64 * 1024 * 1024) return;
        cmsHPROFILE native = mode == Lab ? cmsCreateLab4Profile(nullptr)
                                         : cmsOpenProfileFromMem(profile.data(), cmsUInt32Number(profile.size()));
        if (!native) return;
        const auto format = mode == Lab ? TYPE_Lab_FLT : TYPE_CMYK_FLT;
        cmsHPROFILE rgb = cmsCreate_sRGBProfile();
        if (rgb && cmsGetColorSpace(native) == (mode == Lab ? cmsSigLabData : cmsSigCmykData)) {
            forward = cmsCreateTransform(rgb, TYPE_RGB_FLT, native, format, INTENT_PERCEPTUAL, 0);
            reverse = cmsCreateTransform(native, format, rgb, TYPE_RGB_FLT, INTENT_PERCEPTUAL, 0);
            ok = forward && reverse;
        }
        if (rgb) cmsCloseProfile(rgb);
        cmsCloseProfile(native);
    }
    Convert(const Convert &) = delete;
    ~Convert() {
        if (forward) cmsDeleteTransform(forward);
        if (reverse) cmsDeleteTransform(reverse);
    }
    float quantize(float sample) const {
        const float levels = depth == 8 ? 255.f : 32768.f;
        return std::round(std::clamp(sample, 0.f, 1.f) * levels) / levels;
    }
    void encode(const float *rgb, float *p) const {
        if (!forward) {
            p[3] = std::clamp(std::max({rgb[0], rgb[1], rgb[2]}), 0.f, 1.f);
            for (int c = 0; c < 3; ++c)
                p[c] = p[3] > 0 ? rgb[c] / p[3] : 1.f;
        } else {
            float v[4]{};
            cmsDoTransform(forward, rgb, v, 1);
            if (mode == Lab) {
                p[0] = v[0] / 100.f;
                p[1] = (v[1] + 128.f) / labSpan;
                p[2] = (v[2] + 128.f) / labSpan;
                p[3] = 0;
            } else
                for (int c = 0; c < 4; ++c)
                    p[c] = 1.f - v[c] / 100.f;
        }
        for (int c = 0; c < 4; ++c)
            p[c] = quantize(p[c]);
    }
    void decode(const float *p, float *rgb) const {
        if (!reverse) {
            for (int c = 0; c < 3; ++c)
                rgb[c] = p[c] * p[3];
            return;
        }
        float v[4]{};
        if (mode == Lab) {
            v[0] = 100.f * p[0];
            v[1] = p[1] * labSpan - 128.f;
            v[2] = p[2] * labSpan - 128.f;
        } else
            for (int c = 0; c < 4; ++c)
                v[c] = (1.f - p[c]) * 100.f;
        cmsDoTransform(reverse, v, rgb, 1);
        if (mode == CMYK)
            for (int c = 0; c < 3; ++c)
                rgb[c] = std::clamp(rgb[c], 0.f, 1.f);
    }
};

bool failure(std::string &error, const std::string &message) {
    error = message;
    return false;
}
bool fits(const DocumentState &s) {
    return s.width > 0 && s.height > 0 && s.width <= 100000 && s.height <= 100000 &&
           std::size_t(s.width) * s.height <= 64000000 && !s.quickMask;
}
const Layer *singlePlate(const DocumentState &state, int mode, const Profile &profile) {
    if (!state.psd || state.psd->mode != mode || profileOf(state) != profile || state.layers.size() != 1) return nullptr;
    const Layer &l = *state.layers.front();
    if (!l.psd || l.psd->native.width() != state.width || l.psd->native.height() != state.height ||
        l.psd->pixels.width() != state.width || l.psd->pixels.height() != state.height || l.psd->pixelsX || l.psd->pixelsY ||
        l.bounds() != Rect{0, 0, state.width, state.height} || !l.visible || l.isGroup || l.isAdjustment || l.clipped ||
        l.mask || l.secondMask || l.style || l.effects || l.blend != Blend::Normal || l.fill != 1 || l.opacity != 1 ||
        l.knockout || l.restrictedChannels || !l.blendRanges.empty())
        return nullptr;
    return &l;
}
bool sameRGB(const float *a, const float *b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

bool render(const DocumentState &state, const Profile &profile, Convert &converter, Surface &plates, Surface *appearance,
            std::string &error, const Tick &tick) {
    if (!fits(state)) return failure(error, "Exit Quick Mask and use a document up to 64 megapixels.");
    if (!converter.ok) return failure(error, "The colour profile cannot convert to and from this print mode.");
    const Layer *single = singlePlate(state, converter.mode, profile);
    const auto w = state.width, h = state.height;
    Surface composite(w, h);
    if (!single) compositeInto(state, {0, 0, w, h}, composite);
    const auto srgb = ColourEncoding::srgb();
    std::vector<float> rgb(std::size_t(w) * 4), native(rgb.size()), old(rgb.size()), saved(rgb.size());
    plates = Surface(w, h);
    if (appearance) *appearance = Surface(w, h);
    for (int y = 0; y < h; ++y) {
        if (tick && (y % 32) == 0 && !tick(double(y) / h)) return failure(error, "Cancelled.");
        if (single) {
            single->pixels.read({0, y, w, 1}, rgb.data());
            single->psd->pixels.read({0, y, w, 1}, old.data());
            single->psd->native.read({0, y, w, 1}, saved.data());
        } else
            composite.read({0, y, w, 1}, rgb.data());
        for (int x = 0; x < w; ++x) {
            auto *px = rgb.data() + 4 * x, *dst = native.data() + 4 * x;
            if (single && px[3] >= 1 && sameRGB(px, old.data() + 4 * x)) {
                std::copy_n(saved.data() + 4 * x, 4, dst);
                if (converter.mode == Lab && state.psd->depth != converter.depth)
                    for (int c = 1; c < 3; ++c)
                        dst[c] *= (state.psd->depth == 16 ? 256.f : 255.f) / converter.labSpan;
                if (state.psd->depth != converter.depth)
                    for (int c = 0; c < 4; ++c)
                        dst[c] = converter.quantize(dst[c]);
            } else {
                state.encoding->toLinear(px, 1);
                const float alpha = std::clamp(px[3], 0.f, 1.f);
                for (int c = 0; c < 3; ++c)
                    px[c] = std::clamp(px[c] * alpha + 1 - alpha, 0.f, 1.f);
                srgb->fromLinear(px, 1);
                converter.encode(px, dst);
            }
            if (appearance) {
                converter.decode(dst, px);
                px[3] = 1;
            }
        }
        plates.write({0, y, w, 1}, native.data());
        if (appearance) appearance->write({0, y, w, 1}, rgb.data());
    }
    return !tick || tick(1) || failure(error, "Cancelled.");
}
} // namespace

bool copyForPrint(const DocumentState &source, int id, Model mode, const Profile &profile, int depth, DocumentState &out,
                  std::string &error, const Tick &tick) {
    error.clear();
    if (source.channels.size() > 52) return failure(error, "The document has too many saved channels for a print copy.");
    if (mode == Lab && !profile.empty()) return failure(error, "Lab uses the D50 reference white.");
    auto base = std::make_shared<Layer>();
    auto planes = std::make_shared<PsdLayerSource>();
    Convert convert(mode, profile, depth);
    if (!render(source, profile, convert, planes->native, &base->pixels, error, tick)) return false;
    planes->mode = mode;
    planes->depth = depth;
    planes->pixels = base->pixels;
    planes->right = source.width;
    planes->bottom = source.height;
    base->id = id;
    base->psd = planes;
    base->name = mode == Lab ? "Lab print" : "CMYK print";
    auto psd = std::make_shared<PsdDocumentSource>();
    psd->mode = mode;
    psd->depth = depth;
    psd->channels = (mode == Lab ? 3 : 4) + int(source.channels.size());
    if (!profile.empty()) psd->resources.push_back({1039, "", profile});
    DocumentState next;
    next.width = source.width;
    next.height = source.height;
    next.xResolution = source.xResolution;
    next.yResolution = source.yResolution;
    next.psd = psd;
    next.layers = {base};
    next.selected = {id};
    next.encoding = ColourEncoding::srgb();
    next.selection = source.selection;
    next.channels = source.channels;
    out = std::move(next);
    return true;
}

bool setPlate(DocumentState &state, int id, int channel, double value, std::string &error, const Tick &tick) {
    error.clear();
    if (!fits(state) || !state.psd || (state.psd->mode != CMYK && state.psd->mode != Lab))
        return failure(error, "Create a CMYK or Lab print copy first.");
    const int mode = state.psd->mode;
    const bool chroma = mode == Lab && channel > 0;
    if (channel < 0 || channel >= (mode == CMYK ? 4 : 3) || !std::isfinite(value) || value < (chroma ? -128. : 0.) ||
        value > (chroma ? 127. : 100.))
        return failure(error, "Check the plate and its value.");
    const auto *l = findLayer(state, id);
    if (!l || !l->visible || l->isGroup || l->smart || l->text || l->alphaIsShape || l->isAdjustment || l->derived ||
        l->locks || l->effects || l->style || l->bounds().empty() || l->mask || l->secondMask)
        return failure(error, "Choose an unlocked, visible pixel layer without masks or effects.");
    const int w = l->pixels.width(), h = l->pixels.height();
    if (std::size_t(w) * h > 64000000) return failure(error, "The layer exceeds 64 megapixels.");
    Convert transform(mode, profileOf(state), state.psd->depth);
    if (!transform.ok) return failure(error, "The print profile is unavailable.");
    const auto *saved = l->psd.get();
    const bool keep = saved && saved->mode == mode && saved->depth == state.psd->depth && saved->native.width() == w &&
                      saved->native.height() == h && saved->pixels.width() == w && saved->pixels.height() == h;
    auto record = saved ? std::make_shared<PsdLayerSource>(*saved) : std::make_shared<PsdLayerSource>();
    record->mode = mode;
    record->depth = state.psd->depth;
    record->native = Surface(w, h);
    record->pixels = Surface(w, h);
    record->pixelsX = record->left = l->x;
    record->pixelsY = record->top = l->y;
    record->right = l->x + w;
    record->bottom = l->y + h;
    record->channels.clear();
    const auto srgb = ColourEncoding::srgb();
    const float target = transform.quantize(mode == CMYK ? 1.f - float(value) / 100.f
                                            : chroma     ? float(value + 128) / transform.labSpan
                                                         : float(value) / 100.f);
    std::vector<float> current(std::size_t(w) * 4), old(current.size()), plates(current.size());
    bool changed = false;
    for (int y = 0; y < h; ++y) {
        if (tick && y % 32 == 0 && !tick(double(y) / h)) return failure(error, "Cancelled.");
        l->pixels.read({0, y, w, 1}, current.data());
        if (keep) {
            saved->pixels.read({0, y, w, 1}, old.data());
            saved->native.read({0, y, w, 1}, plates.data());
        }
        const auto selection = readSelection(state.selection, {l->x, l->y + y, w, 1});
        for (int x = 0; x < w; ++x) {
            auto *px = current.data() + 4 * x, *p = plates.data() + 4 * x;
            if (!keep || !sameRGB(px, old.data() + 4 * x)) {
                float rgb[4] = {px[0], px[1], px[2], px[3]};
                state.encoding->toLinear(rgb, 1);
                srgb->fromLinear(rgb, 1);
                transform.encode(rgb, p);
            }
            const float alpha = state.selection ? selection.at(l->x + x, l->y + y) : 1.f;
            if (alpha <= 0) continue;
            const float next = transform.quantize(p[channel] + alpha * (target - p[channel]));
            if (next == p[channel]) continue;
            p[channel] = next;
            changed = true;
            transform.decode(p, px);
            if (!state.encoding->isSrgb()) {
                srgb->toLinear(px, 1);
                state.encoding->fromLinear(px, 1);
            }
        }
        record->native.write({0, y, w, 1}, plates.data());
        record->pixels.write({0, y, w, 1}, current.data());
    }
    if (!changed) return failure(error, "The selected samples already have this value or are outside this layer.");
    if (tick && !tick(1)) return failure(error, "Cancelled.");
    editLayer(state, id, [&](Layer &layer) {
        layer.pixels = record->pixels;
        layer.psd = record;
    });
    return true;
}

bool spot(DocumentState &state, int id, const Ink &ink, bool replaceCoverage, std::string &error) {
    error.clear();
    if (ink.name == "Cyan" || ink.name == "Magenta" || ink.name == "Yellow" || ink.name == "Black" ||
        ink.name == "All" || ink.name == "None")
        return failure(error, "Choose a spot name distinct from the process inks, All and None.");
    if (!fits(state) || ink.name.empty() || ink.name.size() > 240 || ink.solidity < 0 || ink.solidity > 100 ||
        std::any_of(ink.name.begin(), ink.name.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
        std::any_of(ink.colour.begin(), ink.colour.end(), [](double v) { return !std::isfinite(v) || v < 0 || v > 1; }))
        return failure(error, "Check the spot ink name, colour and solidity.");
    const auto found =
        std::find_if(state.channels.begin(), state.channels.end(), [&](const auto &c) { return c->id == id; });
    const bool create = found == state.channels.end();
    if (create && state.channels.size() >= 51)
        return failure(error, "The document already has the maximum number of saved plates.");
    if (!create && (*found)->kind != SavedChannel::Spot) return failure(error, "Choose a spot plate.");
    if (std::any_of(state.channels.begin(), state.channels.end(),
                    [&](const auto &c) { return c->id != id && c->name == ink.name; }))
        return failure(error, "Another channel already uses that name.");
    auto next = create ? std::make_shared<SavedChannel>() : std::make_shared<SavedChannel>(**found);
    next->id = id;
    next->kind = SavedChannel::Spot;
    next->name = ink.name;
    next->opacity = ink.solidity;
    next->colourSpace = 0;
    for (int c = 0; c < 3; ++c)
        next->colour[c] = uint16_t(std::lround(65535 * ink.colour[c]));
    next->colour[3] = 0;
    next->visible = true;
    if (create || replaceCoverage) {
        if (!state.selection) return failure(error, "Select the area to print with this ink first.");
        // Spot channels store paper white as 1, full ink as 0. Solidity
        // affects only the on-screen preview, never the actual separation.
        auto plate = readSelection(state.selection, {0, 0, state.width, state.height});
        for (auto &value : plate.values)
            value = 1.f - std::clamp(value, 0.f, 1.f);
        next->pixels = makeSelection(state.width, state.height, plate);
    }
    if (create)
        state.channels.push_back(next);
    else
        *found = next;
    return true;
}

bool separate(const DocumentState &source, const Profile &outputProfile, Page &page, std::string &error, const Tick &tick) {
    error.clear();
    Page next;
    next.w = source.width;
    next.h = source.height;
    next.dpiX = source.xResolution;
    next.dpiY = source.yResolution;
    next.profile = outputProfile;
    Convert convert(CMYK, outputProfile, 16);
    if (!render(source, outputProfile, convert, next.plates, nullptr, error, tick)) return false;
    for (const auto &channel : source.channels)
        if (channel->kind == SavedChannel::Spot) next.spots.push_back(channel);
    page = std::move(next);
    return true;
}
} // namespace oma::core::printing
