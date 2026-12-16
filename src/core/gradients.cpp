#include "gradients.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <regex>
#include <sstream>

namespace oma::core {

namespace {

constexpr double kEpsilon = 1e-10;

double linearFactor(double middle, double pos) {
    if (pos <= middle) return middle < kEpsilon ? 0.0 : 0.5 * pos / middle;
    pos -= middle;
    middle = 1.0 - middle;
    return middle < kEpsilon ? 1.0 : 0.5 + 0.5 * pos / middle;
}
double factorFor(int blend, double middle, double pos) {
    switch (blend) {
    case BlendCurved:
        if (middle < kEpsilon) return 1.0;
        if (1.0 - middle < kEpsilon) return 0.0;
        return std::exp(-M_LN2 * std::log(pos) / std::log(middle));
    case BlendSine: return (std::sin(-M_PI / 2.0 + M_PI * linearFactor(middle, pos)) + 1.0) / 2.0;
    case BlendSphereIncreasing: {
        const double p = linearFactor(middle, pos) - 1.0;
        return std::sqrt(1.0 - p * p);
    }
    case BlendSphereDecreasing: {
        const double p = linearFactor(middle, pos);
        return 1.0 - std::sqrt(1.0 - p * p);
    }
    case BlendStep: return pos >= middle ? 1.0 : 0.0;
    default: return linearFactor(middle, pos);
    }
}

void toHsv(const double *rgb, double *hsv) {
    const double mx = std::max({rgb[0], rgb[1], rgb[2]}), mn = std::min({rgb[0], rgb[1], rgb[2]}), d = mx - mn;
    hsv[2] = mx;
    hsv[1] = mx > 0 ? d / mx : 0;
    if (d <= 0) {
        hsv[0] = 0;
        return;
    }
    double h;
    if (mx == rgb[0]) h = (rgb[1] - rgb[2]) / d + (rgb[1] < rgb[2] ? 6 : 0);
    else if (mx == rgb[1]) h = (rgb[2] - rgb[0]) / d + 2;
    else h = (rgb[0] - rgb[1]) / d + 4;
    hsv[0] = h / 6;
}
void fromHsv(const double *hsv, double *rgb) {
    const double h = (hsv[0] - std::floor(hsv[0])) * 6, s = hsv[1], v = hsv[2];
    const int i = int(h) % 6;
    const double f = h - std::floor(h), p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    const double table[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    for (int k = 0; k < 3; ++k) rgb[k] = table[i][k];
}

std::string number(double v) {
    char buffer[64];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, v);
    return std::string(buffer, r.ptr);
}

bool readNumber(const char *&p, const char *end, double *out) {
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    const auto r = std::from_chars(p, end, *out);
    if (r.ec != std::errc() || !std::isfinite(*out)) return false;
    p = r.ptr;
    return true;
}

// The segment holding pos.
std::size_t segmentAt(const Gradient &g, double pos) {
    for (std::size_t i = 0; i < g.segments.size(); ++i)
        if (pos <= g.segments[i].right) return i;
    return g.segments.size() - 1;
}

// Squeezes a segment into new_l .. new_r, its midpoint keeping its place within it.
void compress(GradientSegment &s, double newLeft, double newRight) {
    const double length = s.right - s.left;
    const double relative = length > kEpsilon ? (s.middle - s.left) / length : 0.5;
    s.left = newLeft;
    s.right = newRight;
    s.middle = newLeft + (newRight - newLeft) * relative;
}

}  // namespace

bool Gradient::valid() const {
    if (segments.empty() || segments.size() > 512) return false;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const GradientSegment &s = segments[i];
        if (!(s.left <= s.middle && s.middle <= s.right) || s.blend < 0 || s.blend > 5 || s.colouring < 0 || s.colouring > 2 ||
            s.leftSource < 0 || s.leftSource > 4 || s.rightSource < 0 || s.rightSource > 4)
            return false;
        if (i && std::fabs(segments[i - 1].right - s.left) > 1e-9) return false;
    }
    return std::fabs(segments.front().left) < 1e-9 && std::fabs(segments.back().right - 1) < 1e-9;
}

Gradient newGradient(const std::string &name) {
    Gradient g;
    g.name = name;
    g.segments.push_back(GradientSegment{});
    return g;
}

void segmentColour(const GradientSegment &s, bool right, const double *fg, const double *bg, double rgba[4]) {
    const int source = right ? s.rightSource : s.leftSource;
    const double *fixed = right ? s.rightColour : s.leftColour;
    static const double black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
    switch (source) {
    case SourceForeground:
    case SourceForegroundTransparent:
        for (int k = 0; k < 3; ++k) rgba[k] = (fg ? fg : black)[k];
        rgba[3] = source == SourceForeground ? 1 : 0;
        break;
    case SourceBackground:
    case SourceBackgroundTransparent:
        for (int k = 0; k < 3; ++k) rgba[k] = (bg ? bg : white)[k];
        rgba[3] = source == SourceBackground ? 1 : 0;
        break;
    default:
        for (int k = 0; k < 4; ++k) rgba[k] = fixed[k];
        break;
    }
}

void gradientColour(const Gradient &g, double pos, const double *fg, const double *bg, double rgba[4]) {
    if (g.segments.empty()) {
        rgba[0] = rgba[1] = rgba[2] = 0;
        rgba[3] = 0;
        return;
    }
    pos = std::clamp(std::isfinite(pos) ? pos : 0.0, 0.0, 1.0);
    const GradientSegment &s = g.segments[segmentAt(g, pos)];
    const double length = s.right - s.left;
    double middle, at;
    if (length < kEpsilon) {
        middle = at = 0.5;
    } else {
        middle = (s.middle - s.left) / length;
        at = (pos - s.left) / length;
    }
    const double factor = factorFor(s.blend, middle, at);
    double a[4], b[4];
    segmentColour(s, false, fg, bg, a);
    segmentColour(s, true, fg, bg, b);
    if (s.colouring == ColouringRgb) {
        for (int k = 0; k < 3; ++k) rgba[k] = a[k] + (b[k] - a[k]) * factor;
    } else {
        double ha[3], hb[3];
        toHsv(a, ha);
        toHsv(b, hb);
        ha[1] += (hb[1] - ha[1]) * factor;
        ha[2] += (hb[2] - ha[2]) * factor;
        if (s.colouring == ColouringHsvCcw) {
            if (ha[0] < hb[0]) ha[0] += (hb[0] - ha[0]) * factor;
            else {
                ha[0] += (1.0 - (ha[0] - hb[0])) * factor;
                if (ha[0] > 1.0) ha[0] -= 1.0;
            }
        } else {
            if (hb[0] < ha[0]) ha[0] -= (ha[0] - hb[0]) * factor;
            else {
                ha[0] -= (1.0 - (hb[0] - ha[0])) * factor;
                if (ha[0] < 0.0) ha[0] += 1.0;
            }
        }
        fromHsv(ha, rgba);
    }
    rgba[3] = a[3] + (b[3] - a[3]) * factor;
}

bool readGgr(const std::string &bytes, Gradient *out) {
    std::istringstream in(bytes);
    std::string line;
    if (!std::getline(in, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != "GIMP Gradient") return false;
    Gradient g;
    if (!std::getline(in, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("Name: ", 0) == 0) {
        g.name = line.substr(6);
        while (!g.name.empty() && (g.name.back() == ' ' || g.name.back() == '\t')) g.name.pop_back();
        if (!std::getline(in, line)) return false;
    }
    const int count = std::atoi(line.c_str());
    if (count < 1 || count > 512) return false;
    for (int i = 0; i < count; ++i) {
        if (!std::getline(in, line)) return false;
        GradientSegment s;
        const char *p = line.c_str(), *end = p + line.size();
        double v[11];
        for (double &x : v)
            if (!readNumber(p, end, &x)) return false;
        s.left = v[0];
        s.middle = v[1];
        s.right = v[2];
        std::copy_n(v + 3, 4, s.leftColour);
        std::copy_n(v + 7, 4, s.rightColour);
        int ints[4] = {0, 0, 0, 0}, n = 0;
        std::istringstream rest(std::string(p, end));
        while (n < 4 && rest >> ints[n]) ++n;
        if (n != 2 && n != 4) return false;
        if (ints[0] < 0 || ints[0] > 5 || ints[1] < 0 || ints[1] > 2) return false;
        s.blend = ints[0];
        s.colouring = ints[1];
        if (n == 4) {
            if (ints[2] < 0 || ints[2] > 4 || ints[3] < 0 || ints[3] > 4) return false;
            s.leftSource = ints[2];
            s.rightSource = ints[3];
        }
        g.segments.push_back(s);
    }
    if (g.name.empty()) g.name = "Unnamed";
    *out = std::move(g);
    return true;
}

std::string writeGgr(const Gradient &g) {
    if (g.segments.empty()) return {};
    std::string out = "GIMP Gradient\nName: " + g.name.substr(0, 255) + "\n" + std::to_string(g.segments.size()) + "\n";
    for (const GradientSegment &s : g.segments) {
        out += number(s.left) + " " + number(s.middle) + " " + number(s.right);
        for (double c : s.leftColour) out += " " + number(c);
        for (double c : s.rightColour) out += " " + number(c);
        out += " " + std::to_string(s.blend) + " " + std::to_string(s.colouring) + " " + std::to_string(s.leftSource) + " " +
               std::to_string(s.rightSource) + "\n";
    }
    return out;
}

namespace {

// A CSS colour: #rgb, #rrggbb, rgb(r, g, b) or a few names.
bool cssColour(std::string text, double *rgb) {
    text.erase(0, text.find_first_not_of(" \t"));
    text.erase(text.find_last_not_of(" \t") + 1);
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (text.size() == 4 && text[0] == '#') text = std::string("#") + text[1] + text[1] + text[2] + text[2] + text[3] + text[3];
    if (text.size() == 7 && text[0] == '#') {
        // Anything but six hexadecimal digits is not a colour (and must not throw: the file is anyone's).
        int digits[6];
        for (int k = 0; k < 6; ++k) {
            const char c = text[std::size_t(1 + k)];
            digits[k] = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digits[k] < 0) return false;
        }
        for (int k = 0; k < 3; ++k) rgb[k] = (digits[2 * k] * 16 + digits[2 * k + 1]) / 255.0;
        return true;
    }
    std::smatch m;
    if (text.size() <= 96 && std::regex_match(text, m, std::regex(R"(rgb\(\s*([0-9.]+)(%?)\s*,\s*([0-9.]+)(%?)\s*,\s*([0-9.]+)(%?)\s*\))"))) {
        double parsed[3];
        for (int k = 0; k < 3; ++k) {
            // The pattern lets "." and "1.2.3" through; the number must be the whole of it.
            const std::string digits = m[std::size_t(1 + 2 * k)].str();
            char *end = nullptr;
            const double v = std::strtod(digits.c_str(), &end);
            if (end != digits.c_str() + digits.size() || !std::isfinite(v)) return false;
            parsed[k] = std::clamp(m[std::size_t(2 + 2 * k)].str().empty() ? v / 255 : v / 100, 0.0, 1.0);
        }
        std::copy_n(parsed, 3, rgb);
        return true;
    }
    static const std::pair<const char *, int> names[] = {{"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000},
                                                          {"green", 0x008000}, {"blue", 0x0000ff}, {"yellow", 0xffff00},
                                                          {"gray", 0x808080}, {"grey", 0x808080}, {"orange", 0xffa500}};
    for (const auto &[name, value] : names)
        if (text == name) {
            rgb[0] = (value >> 16 & 255) / 255.0;
            rgb[1] = (value >> 8 & 255) / 255.0;
            rgb[2] = (value & 255) / 255.0;
            return true;
        }
    return false;
}

std::string attribute(const std::string &tag, const std::string &name) {
    std::smatch m;
    if (std::regex_search(tag, m, std::regex("(^|[\\s])" + name + R"(\s*=\s*["']([^"']*)["'])"))) return m[2].str();
    return {};
}
std::string styleValue(const std::string &style, const std::string &name) {
    std::smatch m;
    if (std::regex_search(style, m, std::regex("(^|;)\\s*" + name + R"(\s*:\s*([^;]+))"))) return m[2].str();
    return {};
}

// A number from the file: zero when it is not one.
double svgNumber(const std::string &text) {
    char *end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    return end != text.c_str() && std::isfinite(v) ? v : 0;
}

// An opening or closing tag of one of the names, found by walking the text: a pattern over a
// whole file recurses once per character it crosses, which a large or unclosed one turns into
// the end of the stack.
struct SvgTag {
    std::size_t at = 0, end = 0;   // its '<', and one past its '>'
    std::string name, attributes;  // attributes: an opening tag's, without a closing slash
    bool selfClosing = false;
};
bool nextSvgTag(const std::string &text, std::size_t from, std::initializer_list<const char *> names, bool closing, SvgTag &tag) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    for (std::size_t at = text.find('<', from); at != std::string::npos; at = text.find('<', at + 1)) {
        std::size_t i = at + 1;
        while (i < text.size() && space(text[i])) ++i;
        if (closing) {
            if (i >= text.size() || text[i] != '/') continue;
            ++i;
            while (i < text.size() && space(text[i])) ++i;
        }
        for (const char *name : names) {
            const std::size_t length = std::strlen(name);
            if (text.compare(i, length, name) || (i + length < text.size() && word(text[i + length]))) continue;
            const std::size_t close = text.find('>', i + length);
            if (close == std::string::npos) return false;
            tag.at = at;
            tag.end = close + 1;
            tag.name = name;
            tag.attributes.clear();
            tag.selfClosing = false;
            if (closing) {
                // Only spaces may stand between the name and the '>'.
                if (!std::all_of(text.begin() + std::ptrdiff_t(i + length), text.begin() + std::ptrdiff_t(close), space)) break;
                return true;
            }
            tag.selfClosing = close > i + length && text[close - 1] == '/';
            // No real tag is this long; its attributes go through patterns, which must stay short.
            if (close - (i + length) <= 4096) tag.attributes.assign(text, i + length, close - (i + length) - (tag.selfClosing ? 1 : 0));
            return true;
        }
    }
    return false;
}

}  // namespace

std::vector<Gradient> readSvgGradients(const std::string &bytes, const std::string &stem) {
    std::vector<Gradient> out;
    SvgTag open, close, stopTag;
    for (std::size_t from = 0; nextSvgTag(bytes, from, {"linearGradient", "radialGradient"}, false, open); from = open.end) {
        // One written closed has no stops of its own (it borrows another's).
        if (open.selfClosing || !nextSvgTag(bytes, open.end, {open.name.c_str()}, true, close)) continue;
        struct Stop {
            double offset, rgba[4];
        };
        std::vector<Stop> stops;
        const std::string body = bytes.substr(open.end, close.at - open.end);
        open.end = close.end;
        for (std::size_t at = 0; nextSvgTag(body, at, {"stop"}, false, stopTag); at = stopTag.end) {
            const std::string tag = " " + stopTag.attributes, style = attribute(tag, "style");
            Stop stop{0, {0, 0, 0, 1}};
            const std::string offset = attribute(tag, "offset");
            if (!offset.empty()) stop.offset = offset.back() == '%' ? svgNumber(offset) / 100 : svgNumber(offset);
            stop.offset = std::clamp(stop.offset, stops.empty() ? 0.0 : stops.back().offset, 1.0);
            std::string colour = styleValue(style, "stop-color");
            if (colour.empty()) colour = attribute(tag, "stop-color");
            if (!colour.empty() && !cssColour(colour, stop.rgba)) continue;
            std::string opacity = styleValue(style, "stop-opacity");
            if (opacity.empty()) opacity = attribute(tag, "stop-opacity");
            if (!opacity.empty()) {
                char *end = nullptr;
                const double v = std::strtod(opacity.c_str(), &end);
                if (end != opacity.c_str() && std::isfinite(v)) stop.rgba[3] = std::clamp(v, 0.0, 1.0);
            }
            stops.push_back(stop);
        }
        if (stops.empty()) continue;
        Gradient g;
        g.name = attribute(" " + open.attributes, "id");
        if (g.name.empty()) g.name = stem + "-" + std::to_string(out.size() + 1);
        // Flat before the first stop and after the last; a segment between each pair.
        if (stops.front().offset > 0) stops.insert(stops.begin(), Stop{0, {stops.front().rgba[0], stops.front().rgba[1], stops.front().rgba[2], stops.front().rgba[3]}});
        if (stops.back().offset < 1) stops.push_back(Stop{1, {stops.back().rgba[0], stops.back().rgba[1], stops.back().rgba[2], stops.back().rgba[3]}});
        if (stops.size() == 1) stops.push_back(Stop{1, {stops[0].rgba[0], stops[0].rgba[1], stops[0].rgba[2], stops[0].rgba[3]}});
        for (std::size_t i = 0; i + 1 < stops.size() && g.segments.size() < 512; ++i) {
            if (stops[i + 1].offset <= stops[i].offset && i + 2 < stops.size()) continue;
            GradientSegment seg;
            seg.left = g.segments.empty() ? 0 : g.segments.back().right;
            seg.right = i + 2 == stops.size() ? 1 : stops[i + 1].offset;
            seg.middle = (seg.left + seg.right) / 2;
            std::copy_n(stops[i].rgba, 4, seg.leftColour);
            std::copy_n(stops[i + 1].rgba, 4, seg.rightColour);
            g.segments.push_back(seg);
        }
        if (!g.segments.empty() && g.valid()) out.push_back(std::move(g));
    }
    return out;
}

bool gradientMoveStop(Gradient &g, int stop, double position) {
    if (stop < 1 || stop >= int(g.segments.size()) || !std::isfinite(position)) return false;
    GradientSegment &left = g.segments[std::size_t(stop) - 1], &right = g.segments[std::size_t(stop)];
    if (right.right - left.left < 4e-6) return false;
    position = std::clamp(position, left.left + 1e-6, right.right - 1e-6);
    compress(left, left.left, position);
    compress(right, position, right.right);
    return true;
}

bool gradientSetColour(Gradient &g, int stop, int side, const double rgba[4], bool opacityOnly, const double *fg, const double *bg) {
    const int count = int(g.segments.size()) + 1;
    if (!rgba || stop < 0 || stop >= count || side < 0 || side > 2) return false;
    for (int k = 0; k < 4; ++k)
        if (!std::isfinite(rgba[k]) || rgba[k] < 0 || rgba[k] > 1) return false;
    GradientSegment *right = stop < int(g.segments.size()) ? &g.segments[std::size_t(stop)] : nullptr;
    GradientSegment *left = stop > 0 ? &g.segments[std::size_t(stop) - 1] : nullptr;
    // Colour and opacity are independent, at hard edges too; an edited end becomes fixed.
    auto apply = [&](GradientSegment &s, bool rightEnd) {
        double c[4];
        segmentColour(s, rightEnd, fg, bg, c);
        if (opacityOnly) c[3] = rgba[3];
        else std::copy_n(rgba, 3, c);
        std::copy_n(c, 4, rightEnd ? s.rightColour : s.leftColour);
        (rightEnd ? s.rightSource : s.leftSource) = SourceFixed;
    };
    if (left && (side != 2 || !right)) apply(*left, true);
    if (right && (side != 1 || !left)) apply(*right, false);
    return true;
}

int gradientAddStop(Gradient &g, double position, const double *fg, const double *bg) {
    if (!std::isfinite(position) || position <= 0 || position >= 1 || g.segments.size() >= 512) return -1;
    for (std::size_t i = 0; i < g.segments.size(); ++i) {
        GradientSegment &s = g.segments[i];
        if (position > s.left + 1e-6 && position < s.right - 1e-6) {
            // the legacy engine’s split: the colour there becomes a fixed boundary; each half gets a central midpoint.
            double colour[4];
            gradientColour(g, position, fg, bg, colour);
            GradientSegment added = s;
            added.left = position;
            added.middle = (position + s.right) / 2;
            added.leftSource = SourceFixed;
            std::copy_n(colour, 4, added.leftColour);
            s.right = position;
            s.middle = (s.left + position) / 2;
            s.rightSource = SourceFixed;
            std::copy_n(colour, 4, s.rightColour);
            g.segments.insert(g.segments.begin() + std::ptrdiff_t(i) + 1, added);
            return int(i) + 1;
        }
    }
    return -1;
}

bool gradientRemoveStop(Gradient &g, int stop) {
    if (stop < 1 || stop >= int(g.segments.size())) return false;   // the ends stay at 0 and 1
    GradientSegment &left = g.segments[std::size_t(stop) - 1];
    const GradientSegment &gone = g.segments[std::size_t(stop)];
    left.right = gone.right;
    left.middle = (left.left + left.right) / 2;
    left.rightSource = gone.rightSource;
    std::copy_n(gone.rightColour, 4, left.rightColour);
    g.segments.erase(g.segments.begin() + stop);
    return true;
}

bool gradientSetTransition(Gradient &g, int stop, int blend, int colouring, double midpoint) {
    if (stop < 0 || stop >= int(g.segments.size()) || blend < 0 || blend > 5 || colouring < 0 || colouring > 2 || !std::isfinite(midpoint) ||
        midpoint < 0 || midpoint > 1)
        return false;
    GradientSegment &s = g.segments[std::size_t(stop)];
    s.blend = blend;
    s.colouring = colouring;
    s.middle = s.left + (s.right - s.left) * midpoint;
    return true;
}

namespace {

GradientSegment segment(double l, double r, const double *a, const double *b, int blend = BlendLinear, int colouring = ColouringRgb) {
    GradientSegment s;
    s.left = l;
    s.right = r;
    s.middle = (l + r) / 2;
    std::copy_n(a, 4, s.leftColour);
    std::copy_n(b, 4, s.rightColour);
    s.blend = blend;
    s.colouring = colouring;
    return s;
}

}  // namespace

std::vector<Gradient> stockGradients() {
    std::vector<Gradient> out;
    const double black[4] = {0, 0, 0, 1}, white[4] = {1, 1, 1, 1}, red[4] = {1, 0, 0, 1};
    Gradient g = newGradient("Foreground to Background");
    g.segments[0].leftSource = SourceForeground;
    g.segments[0].rightSource = SourceBackground;
    out.push_back(g);
    g = newGradient("Foreground to Transparent");
    g.segments[0].leftSource = SourceForeground;
    g.segments[0].rightSource = SourceForegroundTransparent;
    out.push_back(g);
    g = newGradient("Black to White");
    out.push_back(g);
    g.name = "Spectrum";
    g.segments = {segment(0, 1, red, red, BlendLinear, ColouringHsvCcw)};
    out.push_back(g);
    g.name = "Sunset";
    const double night[4] = {0.10, 0.08, 0.30, 1}, violet[4] = {0.55, 0.20, 0.50, 1}, orange[4] = {1, 0.50, 0.15, 1}, gold[4] = {1, 0.88, 0.45, 1};
    g.segments = {segment(0, 0.35, night, violet), segment(0.35, 0.7, violet, orange), segment(0.7, 1, orange, gold)};
    out.push_back(g);
    g.name = "Chrome";
    const double steel[4] = {0.55, 0.60, 0.66, 1}, sky[4] = {0.85, 0.92, 1, 1}, earth[4] = {0.30, 0.24, 0.18, 1};
    g.segments = {segment(0, 0.48, steel, sky, BlendSine), segment(0.48, 0.52, earth, white, BlendSine), segment(0.52, 1, white, steel, BlendSine)};
    out.push_back(g);
    g.name = "Transparent Stripes";
    const double clear[4] = {0, 0, 0, 0};
    g.segments.clear();
    for (int i = 0; i < 8; ++i) g.segments.push_back(segment(i / 8.0, (i + 1) / 8.0, i % 2 ? clear : black, i % 2 ? clear : black, BlendStep));
    out.push_back(g);
    return out;
}

}  // namespace oma::core
