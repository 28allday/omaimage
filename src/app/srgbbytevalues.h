// Exact results from a fixed OCIO input processor for encoded 8-bit RGB.
#pragma once

#include <OpenColorIO/OpenColorIO.h>
#include <array>
#include <cmath>
#include <memory>

class SrgbByteValues {
public:
    static std::shared_ptr<const SrgbByteValues> from(const OCIO_NAMESPACE::ConstCPUProcessorRcPtr &cpu) {
        if (!cpu || cpu->isDynamic() || cpu->hasChannelCrosstalk()) return {};
        auto table = std::shared_ptr<SrgbByteValues>(new SrgbByteValues);
        for (int code = 0; code < 256; ++code) {
            const float value = float(code) / 255.f;
            table->encoded[code] = value;
            for (int c = 0; c < 3; ++c) table->linear[3 * code + c] = value;
        }
        OCIO_NAMESPACE::PackedImageDesc image(table->linear.data(), 256, 1, 3);
        cpu->apply(image);
        return table;
    }

    bool apply(float *rgba, int count) const {
        // Confirm the whole input before writing. Edits, HDR and other
        // precisions can pass non-byte values through the same processor.
        const float *input = rgba;
        for (int i = 0; i < count; ++i, input += 4) {
            for (int c = 0; c < 3; ++c) {
                const float value = input[c];
                if (!(value >= 0.f && value <= 1.f) || std::signbit(value) ||
                    encoded[codeOf(value)] != value) return false;
            }
        }
        for (int i = 0; i < count; ++i, rgba += 4) {
            for (int c = 0; c < 3; ++c) {
                float &value = rgba[c];
                value = linear[3 * codeOf(value) + c];
            }
        }
        return true;
    }

private:
    SrgbByteValues() = default;
    static int codeOf(float value) { return int(value * 255.f + .5f); }
    std::array<float, 256> encoded;
    std::array<float, 256 * 3> linear;
};
