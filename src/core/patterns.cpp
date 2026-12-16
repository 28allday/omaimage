#include "patterns.h"
#include "sha256.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <random>

namespace oma::core {

namespace {

constexpr uint32_t kPatternMagic = 0x47504154;   // "GPAT"
constexpr int kMaxSide = 10000;

uint32_t be32(const std::string &b, std::size_t at) {
    return uint32_t(uint8_t(b[at])) << 24 | uint32_t(uint8_t(b[at + 1])) << 16 | uint32_t(uint8_t(b[at + 2])) << 8 |
           uint32_t(uint8_t(b[at + 3]));
}
void put32(std::string &out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(char(v >> shift & 0xff));
}

bool validUtf8(const std::string &s) {
    for (std::size_t i = 0; i < s.size();) {
        const uint8_t c = uint8_t(s[i]);
        const int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (extra < 0) return false;
        for (int k = 1; k <= extra; ++k)
            if (i + std::size_t(k) >= s.size() || (uint8_t(s[i + std::size_t(k)]) >> 6) != 2) return false;
        i += std::size_t(extra) + 1;
    }
    return true;
}

}  // namespace

bool Pattern::valid() const {
    return width >= 1 && height >= 1 && width <= kMaxSide && height <= kMaxSide && uint64_t(width) * height <= 64000000 &&
           rgba.size() == std::size_t(width) * height * 4;
}

bool readPat(const std::string &b, Pattern *out) {
    if (b.size() < 24) return false;
    const uint32_t headerSize = be32(b, 0), version = be32(b, 4), width = be32(b, 8), height = be32(b, 12);
    const uint32_t bytes = be32(b, 16), magic = be32(b, 20);
    if (version != 1 || magic != kPatternMagic || headerSize < 24 || headerSize > b.size() || headerSize - 24 > 1024 || bytes < 1 ||
        bytes > 4 || width < 1 || height < 1 || width > uint32_t(kMaxSide) || height > uint32_t(kMaxSide) ||
        uint64_t(width) * height > 64000000)
        return false;
    const std::size_t count = std::size_t(width) * height;
    if (b.size() - headerSize < count * bytes) return false;
    Pattern p;
    std::string name = b.substr(24, headerSize - 24);
    name = name.substr(0, name.find('\0'));
    if (!validUtf8(name)) {
        std::string latin;
        for (char ch : name) {
            const uint8_t c = uint8_t(ch);
            if (c < 0x80) latin.push_back(ch);
            else {
                latin.push_back(char(0xc0 | c >> 6));
                latin.push_back(char(0x80 | (c & 0x3f)));
            }
        }
        name = latin;
    }
    p.name = name.empty() ? "Unnamed" : name;
    p.width = int(width);
    p.height = int(height);
    p.rgba.resize(count * 4);
    const auto *data = reinterpret_cast<const uint8_t *>(b.data() + headerSize);
    for (std::size_t i = 0; i < count; ++i) {
        const uint8_t *s = data + i * bytes;
        uint8_t *d = &p.rgba[i * 4];
        switch (bytes) {
        case 1: d[0] = d[1] = d[2] = s[0]; d[3] = 255; break;
        case 2: d[0] = d[1] = d[2] = s[0]; d[3] = s[1]; break;
        case 3: d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; break;
        default: std::copy_n(s, 4, d); break;
        }
    }
    *out = std::move(p);
    return true;
}

std::string writePat(const Pattern &p) {
    if (!p.valid()) return {};
    const std::string label = (p.name.empty() ? std::string("Unnamed") : p.name.substr(0, 255)) + std::string(1, '\0');
    std::string out;
    put32(out, uint32_t(24 + label.size()));
    put32(out, 1);
    put32(out, uint32_t(p.width));
    put32(out, uint32_t(p.height));
    put32(out, 4);
    put32(out, kPatternMagic);
    out += label;
    out.append(reinterpret_cast<const char *>(p.rgba.data()), p.rgba.size());
    return out;
}

namespace {

Pattern drawn(const char *name, int w, int h, const std::function<void(int, int, std::mt19937 &, uint8_t *)> &paint) {
    Pattern p;
    p.name = name;
    p.width = w;
    p.height = h;
    p.rgba.resize(std::size_t(w) * h * 4);
    std::mt19937 random(0x7a11);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) paint(x, y, random, &p.rgba[(std::size_t(y) * w + x) * 4]);
    return p;
}
void set(uint8_t *d, int r, int g, int b, int a = 255) {
    d[0] = uint8_t(r);
    d[1] = uint8_t(g);
    d[2] = uint8_t(b);
    d[3] = uint8_t(a);
}

}  // namespace

std::vector<Pattern> stockPatterns() {
    return {
        drawn("Checkerboard", 32, 32, [](int x, int y, std::mt19937 &, uint8_t *d) {
            const int v = ((x / 16) + (y / 16)) % 2 ? 204 : 255;
            set(d, v, v, v);
        }),
        drawn("Stripes", 16, 16, [](int x, int y, std::mt19937 &, uint8_t *d) {
            ((x + y) % 16) < 8 ? set(d, 40, 40, 40) : set(d, 230, 230, 230);
        }),
        drawn("Dots", 24, 24, [](int x, int y, std::mt19937 &, uint8_t *d) {
            const double r = std::hypot(x + 0.5 - 12, y + 0.5 - 12);
            const int a = int(std::lround(std::clamp(5.5 - r, 0.0, 1.0) * 255));
            set(d, 30, 30, 30, a);
        }),
        drawn("Bricks", 64, 32, [](int x, int y, std::mt19937 &random, uint8_t *d) {
            const int row = y / 16, shift = row % 2 ? 16 : 0;
            const bool mortar = y % 16 < 2 || (x + shift) % 32 < 2;
            const int jitter = std::uniform_int_distribution<int>(-12, 12)(random);
            mortar ? set(d, 196 + jitter / 3, 190 + jitter / 3, 178 + jitter / 3) : set(d, 150 + jitter, 62 + jitter / 2, 44 + jitter / 2);
        }),
        drawn("Weave", 32, 32, [](int x, int y, std::mt19937 &, uint8_t *d) {
            const bool across = ((x / 8) + (y / 8)) % 2 == 0;
            const int edge = across ? std::min(y % 8, 7 - y % 8) : std::min(x % 8, 7 - x % 8);
            const int v = 120 + edge * 18;
            across ? set(d, v, v - 20, v - 50) : set(d, v - 30, v - 40, v - 60);
        }),
        drawn("Paper", 128, 128, [](int, int, std::mt19937 &random, uint8_t *d) {
            const int v = 236 + std::uniform_int_distribution<int>(-8, 8)(random);
            set(d, v, v - 2, v - 8);
        }),
        drawn("Grid", 32, 32, [](int x, int y, std::mt19937 &, uint8_t *d) {
            x % 32 == 0 || y % 32 == 0 ? set(d, 120, 160, 210) : set(d, 0, 0, 0, 0);
        }),
    };
}

std::string patternIdentifier(const Pattern &pattern) {
    std::string bytes = pattern.name;
    bytes.push_back('\0');
    bytes.append(reinterpret_cast<const char *>(&pattern.width), sizeof pattern.width);
    bytes.append(reinterpret_cast<const char *>(&pattern.height), sizeof pattern.height);
    bytes.append(pattern.rgba.begin(), pattern.rgba.end());
    const std::string hex = sha256Hex(bytes.data(), bytes.size());
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20, 12);
}

std::vector<uint8_t> patternRecord(const Pattern &pattern, const std::string &identifier) {
    std::vector<uint8_t> r;
    auto u8 = [&](uint32_t v) { r.push_back(uint8_t(v)); };
    auto u16 = [&](uint32_t v) { u8(v >> 8); u8(v); };
    auto u32 = [&](uint32_t v) { u16(v >> 16); u16(v); };
    const int w = pattern.width, h = pattern.height;
    if (!pattern.valid() || w > 8192 || h > 8192) return {};
    // The name in UTF-16, ending in a zero.
    std::vector<uint16_t> name;
    for (std::size_t i = 0; i < pattern.name.size();) {
        uint32_t c = uint8_t(pattern.name[i]);
        const int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= extra == 3 ? 0x07 : extra == 2 ? 0x0f : extra == 1 ? 0x1f : 0x7f;
        for (int k = 1; k <= extra && i + k < pattern.name.size(); ++k) c = c << 6 | (uint8_t(pattern.name[i + k]) & 0x3f);
        i += 1 + extra;
        if (c >= 0x10000) {
            c -= 0x10000;
            name.push_back(uint16_t(0xd800 + (c >> 10)));
            name.push_back(uint16_t(0xdc00 + (c & 0x3ff)));
        } else {
            name.push_back(uint16_t(c));
        }
    }
    name.push_back(0);
    u32(1);   // version
    u32(3);   // RGB
    u16(uint32_t(h));
    u16(uint32_t(w));
    u32(uint32_t(name.size()));
    for (uint16_t c : name) u16(c);
    u8(uint32_t(std::min<std::size_t>(identifier.size(), 255)));
    r.insert(r.end(), identifier.begin(), identifier.begin() + std::min<std::size_t>(identifier.size(), 255));
    // The planes: red, green, blue, no user mask, then transparency.
    const std::size_t vmal = r.size();
    u32(3);   // virtual memory array list version
    u32(0);   // its length, filled in below
    u32(0); u32(0); u32(uint32_t(h)); u32(uint32_t(w));
    u32(3);   // channels
    for (int c = 0; c < 5; ++c) {
        const int source = c < 3 ? c : c == 4 ? 3 : -1;
        if (source < 0) {
            u32(0);
            continue;
        }
        u32(1);
        u32(uint32_t(23 + std::size_t(w) * h));
        u32(8);
        u32(0); u32(0); u32(uint32_t(h)); u32(uint32_t(w));
        u16(8);
        u8(0);   // raw
        for (std::size_t i = 0; i < std::size_t(w) * h; ++i) r.push_back(pattern.rgba[i * 4 + std::size_t(source)]);
    }
    const uint32_t length = uint32_t(r.size() - vmal - 8);
    for (int k = 0; k < 4; ++k) r[vmal + 4 + std::size_t(k)] = uint8_t(length >> (24 - 8 * k));
    std::vector<uint8_t> framed;
    const uint32_t size = uint32_t(r.size());
    for (int k = 0; k < 4; ++k) framed.push_back(uint8_t(size >> (24 - 8 * k)));
    framed.insert(framed.end(), r.begin(), r.end());
    while (framed.size() % 4) framed.push_back(0);
    return framed;
}

}  // namespace oma::core
