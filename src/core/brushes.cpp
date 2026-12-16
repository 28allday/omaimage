#include "brushes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <sstream>

namespace oma::core {

namespace {

constexpr int kMaxSide = 10000;          // the legacy engine’s largest brush side
constexpr uint32_t kBrushMagic = 0x47494d50;  // "legacy"
const char *const kSelectNames[] = {"constant", "incremental", "angular", "velocity", "random", "pressure", "xtilt", "ytilt"};
const char *const kShapeNames[] = {"circle", "square", "diamond"};

uint32_t be32(const std::string &b, std::size_t at) {
    return uint32_t(uint8_t(b[at])) << 24 | uint32_t(uint8_t(b[at + 1])) << 16 | uint32_t(uint8_t(b[at + 2])) << 8 |
           uint32_t(uint8_t(b[at + 3]));
}
uint16_t be16(const std::string &b, std::size_t at) { return uint16_t(uint8_t(b[at]) << 8 | uint8_t(b[at + 1])); }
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
// Names in old files may be Latin-1.
std::string toUtf8(const std::string &s) {
    if (validUtf8(s)) return s;
    std::string out;
    for (char ch : s) {
        const uint8_t c = uint8_t(ch);
        if (c < 0x80) out.push_back(ch);
        else {
            out.push_back(char(0xc0 | c >> 6));
            out.push_back(char(0x80 | (c & 0x3f)));
        }
    }
    return out;
}

// One line from at, without its line break; false at the end.
bool line(const std::string &b, std::size_t &at, std::string *out) {
    if (at >= b.size()) return false;
    const std::size_t end = b.find('\n', at);
    *out = b.substr(at, end == std::string::npos ? std::string::npos : end - at);
    if (!out->empty() && out->back() == '\r') out->pop_back();
    at = end == std::string::npos ? b.size() : end + 1;
    return true;
}

bool number(const std::string &s, double *out) {
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double v = 0;
    if (!(in >> v) || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

std::string decimal(double v) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(17);
    out << v;
    return out.str();
}

// PackBits rows, each with its byte count first (the reference editor’s RLE).
bool unpackRows(const std::string &b, std::size_t &at, int width, int height, uint8_t *out) {
    if (at + std::size_t(height) * 2 > b.size()) return false;
    std::vector<int> counts(static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) counts[std::size_t(y)] = be16(b, at + std::size_t(y) * 2);
    at += std::size_t(height) * 2;
    for (int y = 0; y < height; ++y) {
        const std::size_t end = at + std::size_t(counts[std::size_t(y)]);
        if (end > b.size()) return false;
        uint8_t *row = out + std::size_t(y) * width;
        int x = 0;
        while (at < end && x < width) {
            const int n = int8_t(b[at++]);
            if (n >= 0) {
                for (int k = 0; k <= n && at < end && x < width; ++k) row[x++] = uint8_t(b[at++]);
            } else if (n != -128) {
                if (at >= end) return false;
                const uint8_t v = uint8_t(b[at++]);
                for (int k = 0; k < 1 - n && x < width; ++k) row[x++] = v;
            }
        }
        at = end;
    }
    return true;
}

}  // namespace

bool BrushBitmap::valid() const {
    return width >= 1 && height >= 1 && width <= kMaxSide && height <= kMaxSide &&
           mask.size() == std::size_t(width) * height && (rgb.empty() || rgb.size() == mask.size() * 3) && spacing >= 1;
}

bool GeneratedBrush::valid() const {
    return shape >= 0 && shape <= 2 && spikes >= 2 && spikes <= 20 && spacing >= 1 && spacing <= 5000 &&
           std::isfinite(radius) && radius >= 0.1 && radius <= 4000 && std::isfinite(hardness) && hardness >= 0 &&
           hardness <= 1 && std::isfinite(aspect) && aspect >= 1 && aspect <= 20 && std::isfinite(angle) && angle >= 0 &&
           angle <= 180;
}

int Brush::spacing() const {
    switch (kind) {
    case Generated: return generated.spacing;
    case Bitmap: return bitmap.spacing;
    default: return pipe.spacing;
    }
}

bool pipeFramesValid(const std::vector<BrushBitmap> &frames) {
    if (frames.empty() || frames.size() > 256) return false;
    int64_t pixels = 0;
    for (const BrushBitmap &f : frames) {
        if (!f.valid() || f.width > 4096 || f.height > 4096) return false;
        pixels += int64_t(f.width) * f.height;
        if (pixels > 32 * 1024 * 1024) return false;
    }
    return true;
}

bool pipeLayoutValid(int frames, int dimension, const int *rank, const int *select) {
    if (dimension < 1 || dimension > 4 || !rank || !select) return false;
    int64_t product = 1;
    for (int i = 0; i < dimension; ++i) {
        if (rank[i] < 1 || rank[i] > 256 || select[i] < 0 || select[i] > 7) return false;
        product *= rank[i];
        if (product > 65536) return false;
    }
    // Native files may leave trailing cells out, but no frame may become unreachable.
    return product >= frames;
}

int pipePick(const BrushPipe &pipe, int *index, const PipeInput &in, std::mt19937 &random) {
    const int count = int(pipe.frames.size());
    if (count <= 1) return 0;
    int total = 1;
    for (int i = 0; i < pipe.dimension; ++i) total *= std::max(1, pipe.rank[i]);
    int stride = total, picked = 0;
    for (int i = 0; i < pipe.dimension; ++i) {
        const int rank = std::max(1, pipe.rank[i]);
        stride /= rank;
        int ix;
        switch (pipe.select[i]) {
        case PipeIncremental: ix = (index[i] + 1) % rank; break;
        // Offset a quarter turn: hoses were made to match the reference editor’s.
        case PipeAngular: ix = int(std::lround((1.0 - in.direction + 0.25) * rank)) % rank; break;
        case PipeVelocity: ix = int(std::lround(in.velocity * rank)); break;
        case PipeRandom: ix = std::uniform_int_distribution<int>(0, rank - 1)(random); break;
        case PipePressure: ix = int(std::lround(in.pressure * (rank - 1))); break;
        case PipeTiltX: ix = int(std::lround(in.xtilt / 2.0 * rank)) + rank / 2; break;
        case PipeTiltY: ix = int(std::lround(in.ytilt / 2.0 * rank)) + rank / 2; break;
        default: ix = index[i]; break;
        }
        index[i] = std::clamp(ix, 0, rank - 1);
        picked += stride * index[i];
    }
    return std::clamp(picked, 0, count - 1);
}

Tip generatedTip(const GeneratedBrush &b) {
    Tip tip;
    tip.diameter = 2 * b.radius;
    tip.hardness = b.hardness;
    tip.roundness = 1 / std::clamp(b.aspect, 1.0, 20.0);
    tip.angle = b.angle;
    tip.shape = b.shape;
    tip.spikes = b.spikes;
    return tip;
}

BrushBitmap renderGenerated(const GeneratedBrush &b, const std::string &name) {
    // the legacy engine’s size for the mask: the tip's turned axes, odd on both sides.
    const double angle = std::round(b.angle * 1000) / 1000 * M_PI / 180, s = std::sin(angle), c = std::cos(angle);
    const double r = b.radius, shortR = r / std::clamp(b.aspect, 1.0, 20.0);
    const double ax = c * r, ay = -s * r, bx = s * shortR, by = c * shortR;
    double hw, hh;
    switch (b.shape) {
    case 1: hw = std::fabs(ax) + std::fabs(bx); hh = std::fabs(ay) + std::fabs(by); break;
    case 2: hw = std::max(std::fabs(ax), std::fabs(bx)); hh = std::max(std::fabs(ay), std::fabs(by)); break;
    default: hw = std::hypot(ax, bx); hh = std::hypot(ay, by); break;
    }
    if (b.spikes > 2) hw = hh = std::hypot(r, shortR);
    int w = std::max(1, int(std::ceil(hw * 2))), h = std::max(1, int(std::ceil(hh * 2)));
    if (!(w & 1)) ++w;
    if (!(h & 1)) ++h;
    BrushBitmap out;
    out.width = w;
    out.height = h;
    out.name = name;
    out.spacing = b.spacing;
    out.mask.assign(std::size_t(w) * h, 0);
    // Pixel centres at whole offsets from the middle pixel, as legacy renders it.
    const Coverage cover = dab(generatedTip(b), w / 2 + 0.5, h / 2 + 0.5);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) out.mask[std::size_t(y) * w + x] = uint8_t(std::lround(std::clamp(cover.at(x, y), 0.f, 1.f) * 255));
    return out;
}

// ---- files ----

bool readVbr(const std::string &bytes, Brush *out) {
    std::size_t at = 0;
    std::string text;
    if (!line(bytes, at, &text) || text != "GIMP-VBR" || !line(bytes, at, &text)) return false;
    const bool shaped = text.rfind("1.5", 0) == 0;
    if (!shaped && text.rfind("1.0", 0) != 0) return false;
    Brush brush;
    brush.kind = Brush::Generated;
    if (!line(bytes, at, &brush.name)) return false;
    brush.name = toUtf8(brush.name.substr(0, 255));
    GeneratedBrush &g = brush.generated;
    if (shaped) {
        if (!line(bytes, at, &text)) return false;
        const auto found = std::find(std::begin(kShapeNames), std::end(kShapeNames), text);
        if (found == std::end(kShapeNames)) return false;
        g.shape = int(found - std::begin(kShapeNames));
    }
    double v[6];
    const int fields = shaped ? 6 : 5;
    for (int i = 0; i < fields; ++i)
        if (!line(bytes, at, &text) || !number(text, &v[i])) return false;
    int k = 0;
    g.spacing = int(std::lround(std::clamp(v[k++], 1.0, 5000.0)));
    g.radius = std::clamp(v[k++], 0.1, 4000.0);
    if (shaped) {
        if (v[k] < 2 || v[k] > 20) return false;
        g.spikes = int(v[k++]);
    }
    g.hardness = std::clamp(v[k++], 0.0, 1.0);
    g.aspect = std::clamp(v[k++], 1.0, 20.0);
    g.angle = std::fmod(std::fmod(v[k++], 180.0) + 180.0, 180.0);
    *out = std::move(brush);
    return true;
}

bool readGbr(const std::string &b, std::size_t *offset, BrushBitmap *out) {
    std::size_t at = *offset;
    if (at + 20 > b.size()) return false;
    uint32_t headerSize = be32(b, at), version = be32(b, at + 4);
    const uint32_t width = be32(b, at + 8), height = be32(b, at + 12);
    uint32_t bytes = be32(b, at + 16);
    std::size_t nameAt;
    BrushBitmap bitmap;
    if (version == 1) {
        // No magic and no spacing.
        nameAt = at + 20;
        bitmap.spacing = 25;
        if (headerSize < 20) return false;
    } else if (version == 2 || version == 3) {
        if (at + 28 > b.size() || be32(b, at + 20) != kBrushMagic || headerSize < 28) return false;
        if (version == 3) {
            if (bytes != 18) return false;   // CinePaint's half-float grey
            bytes = 2;
        }
        nameAt = at + 28;
        bitmap.spacing = int(std::clamp<uint32_t>(be32(b, at + 24), 1, 5000));
    } else {
        return false;
    }
    if (width < 1 || height < 1 || width > uint32_t(kMaxSide) || height > uint32_t(kMaxSide) ||
        (bytes != 1 && bytes != 2 && bytes != 4))
        return false;
    const std::size_t dataAt = at + headerSize;
    if (dataAt < nameAt || dataAt > b.size() || dataAt - nameAt > 256) return false;
    std::string name = b.substr(nameAt, dataAt - nameAt);
    name = name.substr(0, name.find('\0'));
    bitmap.name = name.empty() ? "Unnamed" : toUtf8(name);
    const std::size_t count = std::size_t(width) * height;
    if (dataAt + count * bytes > b.size()) return false;
    bitmap.width = int(width);
    bitmap.height = int(height);
    bitmap.mask.resize(count);
    const auto *data = reinterpret_cast<const uint8_t *>(b.data() + dataAt);
    if (bytes == 1) {
        std::copy_n(data, count, bitmap.mask.begin());
    } else if (bytes == 2) {
        for (std::size_t i = 0; i < count; ++i) {
            // IEEE half, big-endian.
            const uint16_t h = uint16_t(data[i * 2] << 8 | data[i * 2 + 1]);
            const int e = h >> 10 & 0x1f, m = h & 0x3ff;
            double v = e == 0 ? std::ldexp(m, -24) : e == 31 ? 1 : std::ldexp(1024 + m, e - 25);
            if (h & 0x8000) v = 0;
            bitmap.mask[i] = uint8_t(std::lround(std::clamp(v, 0.0, 1.0) * 255));
        }
    } else {
        bitmap.rgb.resize(count * 3);
        for (std::size_t i = 0; i < count; ++i) {
            std::copy_n(data + i * 4, 3, &bitmap.rgb[i * 3]);
            bitmap.mask[i] = data[i * 4 + 3];
        }
    }
    *offset = dataAt + count * bytes;
    *out = std::move(bitmap);
    return true;
}

bool readGih(const std::string &bytes, Brush *out) {
    std::size_t at = 0;
    std::string name, params;
    if (!line(bytes, at, &name) || !line(bytes, at, &params)) return false;
    std::istringstream in(params);
    int count = 0;
    if (!(in >> count) || count < 1 || count > 256) return false;
    Brush brush;
    brush.kind = Brush::Pipe;
    brush.name = toUtf8(name.substr(0, 255));
    BrushPipe &pipe = brush.pipe;
    // the legacy engine’s defaults for a parameter left out.
    int ranks[4] = {1, 1, 1, 1}, select[4] = {PipeRandom, PipeRandom, PipeRandom, PipeRandom}, dimension = 1;
    std::string token;
    bool any = false;
    while (in >> token) {
        const std::size_t colon = token.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = token.substr(0, colon), value = token.substr(colon + 1);
        any = true;
        if (key == "dim") dimension = std::clamp(std::atoi(value.c_str()), 1, 4);
        else if (key.size() == 5 && key.rfind("rank", 0) == 0 && key[4] >= '0' && key[4] <= '3')
            ranks[key[4] - '0'] = std::max(1, std::atoi(value.c_str()));
        else if (key.size() == 4 && key.rfind("sel", 0) == 0 && key[3] >= '0' && key[3] <= '3') {
            const auto found = std::find(std::begin(kSelectNames), std::end(kSelectNames), value);
            select[key[3] - '0'] = found == std::end(kSelectNames) ? PipeConstant : int(found - std::begin(kSelectNames));
        }
    }
    if (!any) {
        // A bare count: one sequence, frame after frame.
        dimension = 1;
        ranks[0] = count;
        select[0] = PipeIncremental;
    }
    for (int i = 0; i < count; ++i) {
        BrushBitmap frame;
        if (!readGbr(bytes, &at, &frame)) return false;
        pipe.frames.push_back(std::move(frame));
    }
    pipe.dimension = dimension;
    for (int i = 0; i < 4; ++i) {
        pipe.rank[i] = i < dimension ? std::min(ranks[i], 256) : 1;
        pipe.select[i] = i < dimension ? select[i] : PipeConstant;
    }
    pipe.spacing = pipe.frames.front().spacing;
    *out = std::move(brush);
    return true;
}

std::vector<Brush> readAbr(const std::string &b, const std::string &stem) {
    std::vector<Brush> brushes;
    if (b.size() < 4) return brushes;
    const int version = be16(b, 0), sub = be16(b, 2);
    auto add = [&](int width, int height, const std::string &name, int spacing, std::vector<uint8_t> mask) {
        Brush brush;
        brush.kind = Brush::Bitmap;
        brush.name = name;
        brush.bitmap.width = width;
        brush.bitmap.height = height;
        brush.bitmap.name = name;
        brush.bitmap.spacing = std::clamp(spacing, 1, 1000);
        brush.bitmap.mask = std::move(mask);
        brushes.push_back(std::move(brush));
    };
    char number[16];
    if (version == 1 || version == 2) {
        std::size_t at = 4;
        for (int i = 0; i < sub && at + 6 <= b.size(); ++i) {
            const int type = be16(b, at);
            const uint32_t size = be32(b, at + 2);
            const std::size_t next = at + 6 + size;
            if (next > b.size()) break;
            at += 6;
            if (type == 2) {   // sampled; computed tips (type 1) have no pixels
                if (at + 6 > next) break;
                const int spacing = be16(b, at + 4);
                at += 6;
                std::string name;
                if (version == 2) {
                    if (at + 4 > next) break;
                    const uint32_t chars = be32(b, at);
                    at += 4;
                    if (at + std::size_t(chars) * 2 > next) break;
                    for (uint32_t k = 0; k < chars; ++k) {
                        const uint16_t u = be16(b, at + std::size_t(k) * 2);
                        if (!u) break;
                        if (u < 0x80) name.push_back(char(u));
                        else if (u < 0x800) {
                            name.push_back(char(0xc0 | u >> 6));
                            name.push_back(char(0x80 | (u & 0x3f)));
                        } else {
                            name.push_back(char(0xe0 | u >> 12));
                            name.push_back(char(0x80 | (u >> 6 & 0x3f)));
                            name.push_back(char(0x80 | (u & 0x3f)));
                        }
                    }
                    at += std::size_t(chars) * 2;
                }
                // Antialiasing, short bounds, then long bounds (top, left, bottom, right), depth.
                if (at + 1 + 8 + 16 + 2 + 1 > next) break;
                at += 1 + 8;
                const int top = int32_t(be32(b, at)), left = int32_t(be32(b, at + 4));
                const int bottom = int32_t(be32(b, at + 8)), right = int32_t(be32(b, at + 12));
                const int depth = be16(b, at + 16);
                const int compressed = uint8_t(b[at + 18]);
                at += 19;
                const int width = right - left, height = bottom - top;
                if (width < 1 || height < 1 || width > kMaxSide || height > kMaxSide || depth != 8) break;
                std::vector<uint8_t> mask(std::size_t(width) * height);
                if (compressed) {
                    if (!unpackRows(b, at, width, height, mask.data())) break;
                } else {
                    if (at + mask.size() > next) break;
                    std::copy_n(b.data() + at, mask.size(), reinterpret_cast<char *>(mask.data()));
                }
                std::snprintf(number, sizeof number, "%03d", i);
                add(width, height, name.empty() ? stem + "-" + number : stem + "-" + name, spacing, std::move(mask));
            }
            at = next;
        }
        return brushes;
    }
    if ((version != 6 && version != 7 && version != 10) || (sub != 1 && sub != 2)) return brushes;
    // Find the samples among the 8BIM sections.
    std::size_t at = 4, end = 0;
    while (at + 12 <= b.size()) {
        if (b.compare(at, 4, "8BIM") != 0) return brushes;
        const std::string key = b.substr(at + 4, 4);
        const uint32_t size = be32(b, at + 8);
        at += 12;
        if (key == "samp") {
            end = std::min(b.size(), at + std::size_t(size));
            break;
        }
        at += size;
    }
    for (int index = 0; end && at + 4 <= end; ++index) {
        const uint32_t size = be32(b, at);
        at += 4;
        const std::size_t next = at + ((std::size_t(size) + 3) & ~std::size_t(3));
        // A key and unknown bytes: 47 for sub-version 1, 301 for 2.
        at += sub == 1 ? 47 : 301;
        if (at + 19 > end) break;
        const int top = int32_t(be32(b, at)), left = int32_t(be32(b, at + 4));
        const int bottom = int32_t(be32(b, at + 8)), right = int32_t(be32(b, at + 12));
        const int depth = be16(b, at + 16) >> 3;
        const int compressed = uint8_t(b[at + 18]);
        at += 19;
        const int width = right - left, height = bottom - top;
        if (width < 1 || height < 1 || width > kMaxSide || height > kMaxSide || compressed > 1 || (compressed && depth != 1) ||
            depth < 1 || depth > 2)
            break;
        std::vector<uint8_t> mask(std::size_t(width) * height);
        if (compressed) {
            if (!unpackRows(b, at, width, height, mask.data())) break;
        } else if (depth == 1) {
            if (at + mask.size() > end) break;
            std::copy_n(b.data() + at, mask.size(), reinterpret_cast<char *>(mask.data()));
        } else {
            if (at + mask.size() * 2 > end) break;
            // Sixteen-bit samples, little-endian as legacy reads them.
            for (std::size_t i = 0; i < mask.size(); ++i) {
                const unsigned v = uint8_t(b[at + i * 2]) | unsigned(uint8_t(b[at + i * 2 + 1])) << 8;
                mask[i] = uint8_t(v * 255 / 65535);
            }
        }
        std::snprintf(number, sizeof number, "%03d", index);
        add(width, height, stem + "-" + number, 25, std::move(mask));
        at = next;
    }
    return brushes;
}

std::vector<Brush> readBrushFile(const std::string &bytes, const std::string &extension, const std::string &stem) {
    std::string ext = extension;
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    Brush brush;
    if (ext == ".vbr") return readVbr(bytes, &brush) ? std::vector<Brush>{brush} : std::vector<Brush>{};
    if (ext == ".gih") return readGih(bytes, &brush) ? std::vector<Brush>{brush} : std::vector<Brush>{};
    if (ext == ".gbr") {
        std::size_t at = 0;
        if (!readGbr(bytes, &at, &brush.bitmap)) return {};
        brush.kind = Brush::Bitmap;
        brush.name = brush.bitmap.name;
        return {brush};
    }
    if (ext == ".abr") return readAbr(bytes, stem);
    return {};
}

std::string writeVbr(const Brush &brush) {
    const GeneratedBrush &g = brush.generated;
    const bool shaped = g.shape != 0 || g.spikes > 2;
    std::string out = "GIMP-VBR\n";
    out += shaped ? "1.5\n" : "1.0\n";
    out += brush.name.substr(0, 255) + "\n";
    if (shaped) out += std::string(kShapeNames[std::clamp(g.shape, 0, 2)]) + "\n";
    out += std::to_string(g.spacing) + "\n";
    out += decimal(g.radius) + "\n";
    if (shaped) out += std::to_string(g.spikes) + "\n";
    out += decimal(g.hardness) + "\n" + decimal(g.aspect) + "\n" + decimal(g.angle) + "\n";
    return out;
}

std::string writeGbr(const BrushBitmap &bitmap, const std::string &name) {
    const std::string label = (name.empty() ? std::string("Unnamed") : name.substr(0, 255)) + std::string(1, '\0');
    std::string out;
    put32(out, uint32_t(28 + label.size()));
    put32(out, 2);
    put32(out, uint32_t(bitmap.width));
    put32(out, uint32_t(bitmap.height));
    put32(out, bitmap.colour() ? 4 : 1);
    put32(out, kBrushMagic);
    put32(out, uint32_t(bitmap.spacing));
    out += label;
    const std::size_t count = bitmap.mask.size();
    if (bitmap.colour()) {
        out.reserve(out.size() + count * 4);
        for (std::size_t i = 0; i < count; ++i) {
            out.append(reinterpret_cast<const char *>(&bitmap.rgb[i * 3]), 3);
            out.push_back(char(bitmap.mask[i]));
        }
    } else {
        out.append(reinterpret_cast<const char *>(bitmap.mask.data()), count);
    }
    return out;
}

std::string writeGih(const Brush &brush) {
    const BrushPipe &pipe = brush.pipe;
    if (!pipeFramesValid(pipe.frames) || !pipeLayoutValid(int(pipe.frames.size()), pipe.dimension, pipe.rank, pipe.select))
        return {};
    const BrushBitmap &first = pipe.frames.front();
    std::string out = brush.name.substr(0, 255) + "\n" + std::to_string(pipe.frames.size()) +
                      " ncells:" + std::to_string(pipe.frames.size()) + " cellwidth:" + std::to_string(first.width) +
                      " cellheight:" + std::to_string(first.height) + " step:" + std::to_string(pipe.spacing) +
                      " dim:" + std::to_string(pipe.dimension) + " cols:1 rows:1 placement:constant";
    for (int i = 0; i < pipe.dimension; ++i)
        out += " rank" + std::to_string(i) + ":" + std::to_string(pipe.rank[i]) + " sel" + std::to_string(i) + ":" +
               kSelectNames[pipe.select[i]];
    out += "\n";
    for (const BrushBitmap &frame : pipe.frames) {
        BrushBitmap copy = frame;
        copy.spacing = pipe.spacing;
        out += writeGbr(copy, frame.name.empty() ? "Frame" : frame.name);
    }
    return out;
}

const char *brushExtension(const Brush &brush) {
    switch (brush.kind) {
    case Brush::Generated: return ".vbr";
    case Brush::Bitmap: return ".gbr";
    default: return ".gih";
    }
}

// ---- stock tips ----

namespace {

Brush parametric(const char *name, int shape, double diameter, double hardness, double aspect, double angle, int spikes,
                 int spacing) {
    Brush b;
    b.kind = Brush::Generated;
    b.name = name;
    b.generated.shape = shape;
    b.generated.radius = diameter / 2;
    b.generated.hardness = hardness;
    b.generated.aspect = aspect;
    b.generated.angle = angle;
    b.generated.spikes = spikes;
    b.generated.spacing = spacing;
    return b;
}

// Bitmap tips drawn from a fixed seed, so every library has the same ones.
Brush sampled(const char *name, int size, int spacing, const std::function<float(int, int, std::mt19937 &)> &paint) {
    Brush b;
    b.kind = Brush::Bitmap;
    b.name = name;
    b.bitmap.name = name;
    b.bitmap.width = b.bitmap.height = size;
    b.bitmap.spacing = spacing;
    b.bitmap.mask.resize(std::size_t(size) * size);
    std::mt19937 random(0x0a1a);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
            b.bitmap.mask[std::size_t(y) * size + x] = uint8_t(std::lround(std::clamp(paint(x, y, random), 0.f, 1.f) * 255));
    return b;
}

}  // namespace

std::vector<Brush> stockBrushes() {
    std::vector<Brush> out{
        parametric("Hard Round", 0, 40, 1, 1, 0, 2, 10),
        parametric("Round 75", 0, 40, 0.75, 1, 0, 2, 10),
        parametric("Round 50", 0, 40, 0.5, 1, 0, 2, 10),
        parametric("Round 25", 0, 40, 0.25, 1, 0, 2, 10),
        parametric("Soft Round", 0, 40, 0, 1, 0, 2, 10),
        parametric("Hard Square", 1, 30, 1, 1, 0, 2, 15),
        parametric("Soft Square", 1, 30, 0.5, 1, 0, 2, 15),
        parametric("Hard Diamond", 2, 30, 1, 1, 0, 2, 15),
        parametric("Flat", 0, 40, 0.9, 4, 45, 2, 10),
        parametric("Chisel", 1, 30, 1, 8, 45, 2, 5),
        parametric("Star", 0, 50, 1, 3, 90, 5, 25),
        parametric("Sparkle", 0, 50, 0.6, 6, 0, 4, 25),
    };
    // Spatter: soft dots scattered over a disc.
    struct Dot { double x, y, r; };
    std::vector<Dot> dots;
    {
        std::mt19937 random(0x5a77);
        std::uniform_real_distribution<double> unit(0, 1);
        for (int i = 0; i < 46; ++i) {
            const double a = unit(random) * 2 * M_PI, d = std::sqrt(unit(random)) * 27;
            dots.push_back({32 + d * std::cos(a), 32 + d * std::sin(a), 1.2 + unit(random) * 3.3});
        }
    }
    out.push_back(sampled("Spatter", 64, 50, [&](int x, int y, std::mt19937 &) {
        float v = 0;
        for (const Dot &d : dots) {
            const double e = std::hypot(x + 0.5 - d.x, y + 0.5 - d.y);
            v = std::max(v, float(std::clamp(d.r - e + 0.5, 0.0, 1.0)));
        }
        return v;
    }));
    // Chalk: a grainy disc, thinning toward its edge.
    out.push_back(sampled("Chalk", 48, 20, [](int x, int y, std::mt19937 &random) {
        const double d = std::hypot(x + 0.5 - 24, y + 0.5 - 24) / 22;
        const double grain = std::uniform_real_distribution<double>(0, 1)(random);
        if (d >= 1 || grain < 0.25 + 0.5 * d * d) return 0.f;
        return float(0.55 + 0.45 * grain);
    }));
    // Dry Brush: streaks across, of uneven weight.
    {
        std::mt19937 random(0xd27b);
        std::uniform_real_distribution<double> unit(0, 1);
        std::vector<double> weight(56);
        for (double &w : weight) w = unit(random) < 0.3 ? 0 : 0.35 + 0.65 * unit(random);
        out.push_back(sampled("Dry Brush", 56, 10, [weight](int x, int y, std::mt19937 &random) {
            const double across = std::fabs(y + 0.5 - 28) / 26, along = std::fabs(x + 0.5 - 28) / 26;
            if (across >= 1 || along >= 1) return 0.f;
            const double fade = 1 - std::pow(along, 6);
            return float(weight[std::size_t(y)] * fade * (0.8 + 0.2 * std::uniform_real_distribution<double>(0, 1)(random)));
        }));
    }
    return out;
}

}  // namespace oma::core
