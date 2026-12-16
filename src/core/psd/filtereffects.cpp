#include "filtereffects.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <zlib.h>

namespace oma::psd {

namespace {

constexpr uint64_t kLimit = 128ull * 1024 * 1024;

struct Reader {
    const uint8_t *data;
    uint64_t position, end;
    bool ok = true;
    uint64_t uint(int bytes) {
        if (!ok || uint64_t(bytes) > end - position) { ok = false; return 0; }
        uint64_t value = 0;
        for (int i = 0; i < bytes; ++i) value = value << 8 | data[position++];
        return value;
    }
    int32_t int32() { return int32_t(uint32_t(uint(4))); }
    bool skip(uint64_t bytes) {
        if (!ok || bytes > end - position) return ok = false;
        position += bytes;
        return true;
    }
};

// One plane: compression 0 raw, 1 PackBits with 32-bit row lengths, 2 zip, 3 zip with prediction.
bool decodePlane(const uint8_t *data, uint64_t length, int compression, int64_t w, int64_t h, int depth, std::vector<float> &out) {
    if ((depth != 8 && depth != 16 && depth != 32) || w <= 0 || h <= 0 || w > 100000 || h > 100000) return false;
    const uint64_t bytes = uint64_t(depth / 8), rowSize = uint64_t(w) * bytes, size = rowSize * uint64_t(h);
    if (size > kLimit || length > kLimit) return false;
    std::vector<uint8_t> pixels;
    if (compression == 0) {
        if (length != size) return false;
        pixels.assign(data, data + size);
    } else if (compression == 1) {
        pixels.assign(size, 0);
        if (uint64_t(h) * 4 > length) return false;
        uint64_t position = uint64_t(h) * 4;
        for (int64_t y = 0; y < h; ++y) {
            const uint8_t *p = data + y * 4;
            const uint64_t rowLength = uint64_t(p[0]) << 24 | uint64_t(p[1]) << 16 | uint64_t(p[2]) << 8 | p[3];
            if (rowLength > length - position) return false;
            const uint64_t end = position + rowLength;
            uint64_t x = 0;
            while (position < end) {
                const int control = int8_t(data[position++]);
                if (control == -128) continue;
                const uint64_t count = control >= 0 ? uint64_t(control) + 1 : uint64_t(1 - control);
                if (count > rowSize - x) return false;
                if (control >= 0) {
                    if (count > end - position) return false;
                    std::memcpy(&pixels[uint64_t(y) * rowSize + x], data + position, count);
                    position += count;
                } else {
                    if (position == end) return false;
                    std::memset(&pixels[uint64_t(y) * rowSize + x], data[position++], count);
                }
                x += count;
            }
            if (x != rowSize) return false;
        }
        if (position != length) return false;
    } else if (compression == 2 || compression == 3) {
        // A zlib stream; The reference writer writes some of these with a zero Adler-32 and opens them.
        if (length < 6 || (data[0] & 0x0f) != 8 || (data[1] & 0x20) || ((unsigned(data[0]) << 8 | data[1]) % 31)) return false;
        pixels.assign(size + 1, 0);
        z_stream stream{};
        stream.next_in = const_cast<Bytef *>(data + 2);
        stream.avail_in = uInt(length - 6);
        stream.next_out = pixels.data();
        stream.avail_out = uInt(size + 1);
        if (inflateInit2(&stream, -15) != Z_OK) return false;
        const int status = inflate(&stream, Z_FINISH);
        const bool exact = status == Z_STREAM_END && stream.total_out == size && stream.total_in == length - 6;
        inflateEnd(&stream);
        if (!exact) return false;
        pixels.resize(size);
        const uint8_t *t = data + length - 4;
        const uint32_t stored = uint32_t(t[0]) << 24 | uint32_t(t[1]) << 16 | uint32_t(t[2]) << 8 | t[3];
        if (stored && stored != adler32(adler32(0, nullptr, 0), pixels.data(), uInt(size))) return false;
        if (compression == 3) {
            std::vector<uint8_t> row32(depth == 32 ? rowSize : 0);
            for (int64_t y = 0; y < h; ++y) {
                uint8_t *row = &pixels[uint64_t(y) * rowSize];
                if (depth == 16) {
                    uint16_t previous = uint16_t(row[0] << 8 | row[1]);
                    for (int64_t x = 1; x < w; ++x) {
                        previous = uint16_t(previous + (row[2 * x] << 8 | row[2 * x + 1]));
                        row[2 * x] = uint8_t(previous >> 8);
                        row[2 * x + 1] = uint8_t(previous);
                    }
                } else {
                    for (uint64_t x = 1; x < rowSize; ++x) row[x] = uint8_t(row[x] + row[x - 1]);
                    if (depth == 32) {
                        std::memcpy(row32.data(), row, rowSize);
                        for (int64_t x = 0; x < w; ++x)
                            for (int b = 0; b < 4; ++b) row[4 * x + b] = row32[uint64_t(b) * uint64_t(w) + uint64_t(x)];
                    }
                }
            }
        }
    } else {
        return false;
    }
    out.resize(uint64_t(w) * uint64_t(h));
    for (uint64_t i = 0; i < out.size(); ++i) {
        const uint8_t *p = &pixels[i * bytes];
        if (depth == 8) out[i] = p[0] / 255.f;
        else if (depth == 16) out[i] = float(p[0] << 8 | p[1]) / 65535.f;
        else {
            const uint32_t v = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
            float f;
            std::memcpy(&f, &v, 4);
            if (!std::isfinite(f)) return false;   // a damaged record; the reference editor’s saved pixels stay
            out[i] = f;
        }
    }
    return true;
}

}  // namespace

bool readFilterEffects(const Span &block, const std::string &placement, FilterEffects &out) {
    // Each block is read on its own: nothing a damaged one decoded may stay for the next.
    out = FilterEffects{};
    if (block.empty() || placement.empty()) return false;
    Reader r{block.data, 0, block.size};
    const uint64_t version = r.uint(4);
    if (!r.ok || version < 1 || version > 3) return false;
    for (int records = 0; r.ok && r.position < r.end && records < 4096; ++records) {
        const uint64_t recordSize = r.uint(8);
        const uint64_t start = r.position;
        if (!r.ok || recordSize > r.end - start) return false;
        const uint64_t end = start + recordSize, outerEnd = r.end;
        r.end = end;
        const uint64_t idLength = r.uint(1);
        if (!r.ok || !idLength || idLength > end - r.position) return false;
        const std::string id(reinterpret_cast<const char *>(block.data + r.position), idLength);
        r.position += idLength;
        if (id == placement) {
            r.uint(4);   // record version
            const uint64_t bodySize = r.uint(8);
            if (!r.ok || bodySize < 24 || bodySize > end - r.position) return false;
            const uint64_t bodyEnd = r.position + bodySize;
            out.cacheRect.top = r.int32();
            out.cacheRect.left = r.int32();
            out.cacheRect.bottom = r.int32();
            out.cacheRect.right = r.int32();
            out.depth = int(r.uint(4));
            const uint64_t channels = r.uint(4);
            if (!r.ok || channels > 64) return false;
            const int64_t cw = out.cacheRect.width(), ch = out.cacheRect.height();
            for (uint64_t c = 0; c < channels + 2; ++c) {
                const uint64_t written = r.uint(4);
                if (!r.ok || written > 1) return false;
                if (!written) continue;
                const uint64_t length = r.uint(8);
                if (!r.ok) return false;
                if (!length) continue;
                if (length < 2 || length > r.end - r.position) return false;
                const int compression = int(r.uint(2));
                const int slot = c < 3 ? int(c) : c == channels + 1 ? 3 : -1;
                if (slot >= 0 && !decodePlane(block.data + r.position, length - 2, compression, cw, ch, out.depth, out.cache[slot])) return false;
                r.position += length - 2;
            }
            if (r.position != bodyEnd) return false;
            if (r.position < end && r.uint(1) == 1) {
                out.maskRect.top = r.int32();
                out.maskRect.left = r.int32();
                out.maskRect.bottom = r.int32();
                out.maskRect.right = r.int32();
                const uint64_t length = r.uint(8);
                if (!r.ok || length < 2 || length > r.end - r.position) return false;
                const int compression = int(r.uint(2));
                if (!decodePlane(block.data + r.position, length - 2, compression, out.maskRect.width(), out.maskRect.height(), out.depth, out.mask)) return false;
                out.hasMask = true;
            }
            return r.ok;
        }
        r.end = outerEnd;
        const uint64_t padding = (4 - recordSize % 4) % 4;
        r.position = end;
        if (!r.skip(padding)) return false;
    }
    return false;
}

namespace {

void put(std::vector<uint8_t> &out, uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) out.push_back(uint8_t(value >> (8 * i)));
}

// A plane stored raw at depth: compression word 0, then the samples.
std::vector<uint8_t> rawPlane(const std::vector<float> &plane, int depth) {
    std::vector<uint8_t> out;
    put(out, 0, 2);
    for (float v : plane) {
        if (depth == 8) out.push_back(uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)));
        else if (depth == 16) put(out, uint64_t(std::lround(std::clamp(v, 0.f, 1.f) * 65535)), 2);
        else {
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            put(out, bits, 4);
        }
    }
    return out;
}

void putRect(std::vector<uint8_t> &out, const Rect32 &r) {
    for (int32_t v : {r.top, r.left, r.bottom, r.right}) put(out, uint32_t(v), 4);
}

// One record: its id, version 1, the cache's rect, depth and planes (red, green, blue, an unused
// slot, alpha), then the mask.
std::vector<uint8_t> record(const FilterEffectsRecord &r) {
    const FilterEffects &e = r.effects;
    std::vector<uint8_t> body;
    putRect(body, e.cacheRect);
    put(body, uint32_t(e.depth), 4);
    put(body, 3, 4);
    for (int c = 0; c < 5; ++c) {
        const int slot = c < 3 ? c : c == 4 ? 3 : -1;
        if (slot < 0 || e.cache[slot].empty()) {
            put(body, 0, 4);
            continue;
        }
        const std::vector<uint8_t> plane = rawPlane(e.cache[slot], e.depth);
        put(body, 1, 4);
        put(body, plane.size(), 8);
        body.insert(body.end(), plane.begin(), plane.end());
    }
    std::vector<uint8_t> out;
    out.push_back(uint8_t(r.placement.size()));
    out.insert(out.end(), r.placement.begin(), r.placement.end());
    put(out, 1, 4);
    put(out, body.size(), 8);
    out.insert(out.end(), body.begin(), body.end());
    if (e.hasMask && !e.mask.empty()) {
        out.push_back(1);
        putRect(out, e.maskRect);
        const std::vector<uint8_t> plane = rawPlane(e.mask, e.depth);
        put(out, plane.size(), 8);
        out.insert(out.end(), plane.begin(), plane.end());
    } else {
        out.push_back(0);
    }
    return out;
}

void appendRecord(std::vector<uint8_t> &out, const std::vector<uint8_t> &bytes) {
    put(out, bytes.size(), 8);
    out.insert(out.end(), bytes.begin(), bytes.end());
    while ((out.size()) % 4) out.push_back(0);
}

}  // namespace

std::vector<uint8_t> writeFilterEffects(const Span &existing, const std::vector<FilterEffectsRecord> &records) {
    std::vector<uint8_t> out;
    std::vector<bool> written(records.size(), false);
    uint64_t version = 3;
    if (!existing.empty() && existing.size >= 4) {
        Reader r{existing.data, 0, existing.size};
        version = r.uint(4);
        put(out, version, 4);
        while (r.ok && r.position + 8 <= r.end) {
            const uint64_t size = r.uint(8), start = r.position;
            if (!r.ok || size > r.end - start || size < 1) break;
            const uint64_t idLength = existing.data[start];
            const std::string id(reinterpret_cast<const char *>(existing.data + start + 1), std::min<uint64_t>(idLength, size - 1));
            bool replaced = false;
            for (std::size_t i = 0; i < records.size(); ++i)
                if (records[i].placement == id) {
                    appendRecord(out, record(records[i]));
                    written[i] = replaced = true;
                }
            if (!replaced) appendRecord(out, std::vector<uint8_t>(existing.data + start, existing.data + start + size));
            r.position = start + size;
            r.skip((4 - size % 4) % 4);
        }
    } else {
        put(out, version, 4);
    }
    for (std::size_t i = 0; i < records.size(); ++i)
        if (!written[i]) appendRecord(out, record(records[i]));
    return out;
}

}  // namespace oma::psd
