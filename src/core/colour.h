// A document's stored numbers and how they become the interface's working values:
// unassociated linear Rec.709 D65. Pixels stay in the document's own encoding because
// PSD blends there, and because a saved code then comes back exactly.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace oma::core {

class ColourEncoding {
public:
    static std::shared_ptr<const ColourEncoding> linear();
    static std::shared_ptr<const ColourEncoding> srgb();
    // An RGB or grey ICC profile. Null when LCMS cannot use it.
    static std::shared_ptr<const ColourEncoding> fromProfile(const uint8_t *icc, std::size_t size, bool gray);
    // The 256 sRGB ink colours of a PSD Duotone's single stored gray channel.
    static std::shared_ptr<const ColourEncoding> duotone(const uint8_t table[256][3]);
    bool isDuotone() const { return m_kind == Kind::Duotone; }
    ~ColourEncoding();
    bool isLinear() const { return m_kind == Kind::Linear; }
    // Linear light: the working encoding, or a profile whose tone curves are all straight lines.
    bool linearLight() const;
    bool isSrgb() const { return m_kind == Kind::Srgb; }
    const std::vector<uint8_t> &profile() const { return m_profile; }
    // An ICC profile describing this encoding: its own, or one made for linear or sRGB light
    // (sRGB primaries). Empty when one cannot be made.
    std::vector<uint8_t> describingProfile() const;
    // Rewrites RGBA floats to working values in place. Alpha is untouched.
    void toLinear(float *rgba, std::size_t pixels) const;
    // The reverse: working values to the document's encoded values, in place.
    void fromLinear(float *rgba, std::size_t pixels) const;
    // Convert a picker's sRGB swatch to this document's encoded RGB or back.
    void convertSrgbSwatch(double rgb[3], bool toDocument) const;
    // The document's own transfer curve for one channel: an encoded value to light in the document's
    // own primaries, and back. The profile's tone curves; sRGB's when it has none.
    float toLight(float v, int channel) const;
    float fromLight(float v, int channel) const;
private:
    enum class Kind { Linear, Srgb, Profile, Duotone };
    ColourEncoding() = default;
    Kind m_kind = Kind::Linear;
    bool m_gray = false;
    std::vector<uint8_t> m_profile;
    std::vector<float> m_inks;       // 256 linear RGB triples for Duotone documents
    void *m_transform = nullptr;     // cmsHTRANSFORM; LCMS allows use from any thread
    void *m_inverse = nullptr;       // working values to the profile
    void *m_curves[3] = {nullptr, nullptr, nullptr}, *m_reverse[3] = {nullptr, nullptr, nullptr};   // cmsToneCurve
};

}  // namespace oma::core
