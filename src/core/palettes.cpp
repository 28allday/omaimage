#include "palettes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace oma::core {

namespace {

constexpr std::size_t kMaxSwatches = 65536;

std::string trimmed(const std::string &s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

bool startsWith(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

// A name as UTF-8: Latin-1 bytes that are not already UTF-8 are taken as Latin-1.
std::string utf8(const std::string &s) {
    bool valid = true;
    for (std::size_t i = 0; i < s.size() && valid;) {
        const unsigned char c = (unsigned char)s[i];
        const int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (extra < 0) valid = false;
        for (int k = 1; k <= extra && valid; ++k)
            if (i + std::size_t(k) >= s.size() || ((unsigned char)s[i + std::size_t(k)] >> 6) != 2) valid = false;
        i += std::size_t(std::max(extra, 0)) + 1;
    }
    if (valid) return s;
    std::string out;
    for (unsigned char c : s) {
        if (c < 0x80) out.push_back(char(c));
        else {
            out.push_back(char(0xc0 | c >> 6));
            out.push_back(char(0x80 | (c & 0x3f)));
        }
    }
    return out;
}

}  // namespace

double swatchValue(double v) {
    if (!std::isfinite(v)) v = 0;
    return std::round(std::clamp(v, 0.0, 1.0) * 255) / 255;
}

bool readGpl(const std::string &bytes, Palette *out) {
    std::istringstream in(bytes);
    std::string line;
    if (!std::getline(in, line) || trimmed(line) != "GIMP Palette") return false;
    Palette p;
    while (std::getline(in, line)) {
        const std::string t = trimmed(line);
        if (t.empty() || t[0] == '#') continue;
        if (startsWith(t, "Name:")) {
            p.name = utf8(trimmed(t.substr(5)));
            continue;
        }
        if (startsWith(t, "Columns:")) {
            p.columns = std::clamp(std::atoi(t.c_str() + 8), 0, 256);
            continue;
        }
        // red green blue [name]
        const char *s = t.c_str();
        char *end = nullptr;
        long v[3];
        bool ok = true;
        for (long &c : v) {
            c = std::strtol(s, &end, 10);
            if (end == s) ok = false;
            s = end;
        }
        if (!ok) return false;
        if (p.swatches.size() >= kMaxSwatches) return false;
        Swatch w;
        for (int k = 0; k < 3; ++k) w.rgb[k] = double(std::clamp(v[k], 0L, 255L)) / 255;
        w.name = utf8(trimmed(s));
        if (w.name.empty()) w.name = "Untitled";
        p.swatches.push_back(std::move(w));
    }
    if (p.name.empty()) p.name = "Untitled";
    *out = std::move(p);
    return true;
}

std::string writeGpl(const Palette &p) {
    std::string out = "GIMP Palette\nName: " + (p.name.empty() ? std::string("Untitled") : p.name) +
                      "\nColumns: " + std::to_string(std::clamp(p.columns, 0, 256)) + "\n#\n";
    for (const Swatch &w : p.swatches) {
        char row[32];
        std::snprintf(row, sizeof row, "%3d %3d %3d\t", int(std::lround(swatchValue(w.rgb[0]) * 255)),
                      int(std::lround(swatchValue(w.rgb[1]) * 255)), int(std::lround(swatchValue(w.rgb[2]) * 255)));
        out += row;
        std::string name = w.name;
        std::replace(name.begin(), name.end(), '\n', ' ');
        std::replace(name.begin(), name.end(), '\r', ' ');
        out += name + "\n";
    }
    return out;
}

std::vector<Palette> stockPalettes() {
    auto swatch = [](int r, int g, int b, const char *name) {
        Swatch w;
        w.rgb[0] = r / 255.0;
        w.rgb[1] = g / 255.0;
        w.rgb[2] = b / 255.0;
        w.name = name;
        return w;
    };
    Palette basic;
    basic.name = "Default";
    basic.columns = 12;
    basic.swatches = {
        swatch(0, 0, 0, "Black"),         swatch(64, 64, 64, "Dark Grey"),    swatch(128, 128, 128, "Grey"),
        swatch(192, 192, 192, "Light Grey"), swatch(255, 255, 255, "White"),   swatch(255, 0, 0, "Red"),
        swatch(255, 128, 0, "Orange"),     swatch(255, 255, 0, "Yellow"),      swatch(128, 255, 0, "Lime"),
        swatch(0, 255, 0, "Green"),        swatch(0, 255, 128, "Spring Green"), swatch(0, 255, 255, "Cyan"),
        swatch(0, 128, 255, "Azure"),      swatch(0, 0, 255, "Blue"),          swatch(128, 0, 255, "Violet"),
        swatch(255, 0, 255, "Magenta"),    swatch(255, 0, 128, "Rose"),        swatch(128, 0, 0, "Maroon"),
        swatch(128, 64, 0, "Brown"),       swatch(128, 128, 0, "Olive"),       swatch(0, 128, 0, "Dark Green"),
        swatch(0, 128, 128, "Teal"),       swatch(0, 0, 128, "Navy"),          swatch(128, 0, 128, "Purple"),
    };
    Palette greys;
    greys.name = "Greys";
    greys.columns = 11;
    for (int i = 0; i <= 10; ++i) {
        const int v = int(std::lround(i * 25.5));
        greys.swatches.push_back(swatch(v, v, v, (std::to_string(i * 10) + "% White").c_str()));
    }
    Palette web;
    web.name = "Web Safe";
    web.columns = 18;
    for (int r = 0; r < 6; ++r)
        for (int g = 0; g < 6; ++g)
            for (int b = 0; b < 6; ++b) {
                char hex[8];
                std::snprintf(hex, sizeof hex, "#%02X%02X%02X", r * 51, g * 51, b * 51);
                web.swatches.push_back(swatch(r * 51, g * 51, b * 51, hex));
            }
    return {basic, greys, web};
}

}  // namespace oma::core
