// Reads the structure of a PSD or PSB file. Nothing here knows about the engine.
// The file is mapped; every offset is checked before use, because damaged and
// hostile files are expected. Channels decode on demand.
#pragma once
#include <cstddef>
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace oma::psd {

enum ColourMode { kBitmap = 0, kGrayscale = 1, kIndexed = 2, kRGB = 3, kCMYK = 4, kMultichannel = 7, kDuotone = 8, kLab = 9 };

struct Span {
    const uint8_t *data = nullptr;
    std::size_t size = 0;
    bool empty() const { return size == 0; }
};

struct Rect32 {
    int32_t top = 0, left = 0, bottom = 0, right = 0;
    int64_t width() const { return int64_t(right) - left; }
    int64_t height() const { return int64_t(bottom) - top; }
};

struct Channel {
    int16_t id = 0;              // 0.. colour, -1 alpha, -2 user mask, -3 real user mask
    Span data;                   // compression word and samples
};

// Decode retained channel bytes without a mapped document or colour conversion.
// Used when a save changes the sample depth or PSD/PSB container.
bool decodeChannelSamples(const Channel &channel, int64_t width, int64_t height, int depth, bool big, float *dest);
bool channelDataCanHold(const Channel &channel, int64_t width, int64_t height, int depth, bool big);

// The most one decoded plane may take. Compressed bytes can honestly claim a thousand times their
// size, so the stored bytes alone do not bound it: a plane past a quarter of this machine's memory
// is not attempted. Zero restores that default.
std::size_t planeMemoryLimit();
void setPlaneMemoryLimit(std::size_t bytes);
// Throws std::bad_alloc for a plane of float samples past the limit, before anything is allocated.
void requirePlaneMemory(int64_t width, int64_t height, int planes = 1);

struct InfoBlock {
    char key[5] = {0};
    Span data;
};

struct Mask {
    bool present = false;
    Rect32 rect;
    uint8_t outside = 0;         // the mask's value where it stores no samples
    bool disabled = false;
    bool inverted = false;
    bool unlinked = false;       // flag bit 0: its position does not follow the layer
    bool fromRendering = false;  // flag bit 3: an adjustment's rendered placeholder
    double userDensity = 1.0, userFeather = 0.0, vectorDensity = 1.0, vectorFeather = 0.0;
    bool hasReal = false;        // a vector and a pixel mask together
    Rect32 realRect;
    uint8_t realOutside = 0;
    bool realDisabled = false;
};

enum class Section { None = 0, OpenFolder = 1, ClosedFolder = 2, Divider = 3 };

struct LayerRecord {
    Rect32 rect;
    std::vector<Channel> channels;
    char blendKey[5] = {0};
    uint8_t opacity = 255;
    uint8_t clipping = 0;
    uint8_t flags = 0;           // bit 1 hidden
    Mask mask;
    Span maskData;               // the layer mask section as written, for a writer to copy back
    Span blendingRanges;
    std::string name;            // UTF-8: the Unicode name when there is one
    std::vector<InfoBlock> info;
    Section section = Section::None;
    char sectionKey[5] = {0};    // the group's own blend key
    const InfoBlock *find(const char *key) const;
    bool hidden() const { return flags & 2; }
};

struct ImageResource {
    uint16_t id = 0;
    std::string name;
    Span data;
};

class PsdFile {
public:
    // Null when the file is not one, or its structure does not hold together.
    static std::unique_ptr<PsdFile> open(const std::string &path, std::string *error);
    ~PsdFile();
    PsdFile(const PsdFile &) = delete;
    PsdFile &operator=(const PsdFile &) = delete;

    bool isBig() const { return m_big; }           // PSB
    bool hasLegacyPsbLengths() const { return m_legacyPsbLengths; }
    int width() const { return m_width; }
    int height() const { return m_height; }
    int depth() const { return m_depth; }          // 1, 8, 16 or 32
    int mode() const { return m_mode; }
    int channelCount() const { return m_channels; }
    int colourChannels() const;                    // what the mode stores per pixel
    Span bytes() const { return {m_map, m_size}; }
    Span colourModeData() const { return m_colourModeData; }
    const std::vector<ImageResource> &resources() const { return m_resources; }
    const ImageResource *resource(uint16_t id) const;
    Span iccProfile() const;
    double resolution() const;                     // pixels per inch, 72 when absent
    bool mergedHasAlpha() const { return m_mergedAlpha; }
    const std::vector<LayerRecord> &layers() const { return m_layers; }   // file order: bottom first
    std::vector<LayerRecord> takeLayers() { return std::move(m_layers); }
    const std::vector<InfoBlock> &globalInfo() const { return m_globalInfo; }

    // Decodes a channel's samples to floats, 0..1 for integers. width*height values.
    // False when the data is damaged; dest is then undefined.
    bool decodeChannel(const Channel &channel, int64_t width, int64_t height, float *dest) const;
    // Whether the channel's stored bytes could hold that many samples at all. Asked before room
    // is made for them: the size comes from the file, and a few bytes can claim any amount.
    bool channelCanHold(const Channel &channel, int64_t width, int64_t height) const;
    // One plane of the merged image, row-major. False when absent or damaged.
    bool decodeMerged(int plane, float *dest) const;
    // Decode in lockstep without allocating full float planes. Null channels
    // selects the first count planes of the merged image. Rows are borrowed.
    using RowConsumer = std::function<void(int y, const std::vector<std::vector<float>> &planes)>;
    bool decodeRows(const Channel *channels, int count, int width, int height, const RowConsumer &consume) const;
    // The same question of the merged image and the document's own size.
    bool mergedCanHold() const;

private:
    PsdFile() = default;
    bool parse(std::string *error);
    bool parseResources(Span span);
    bool parseLayerInfo(Span span, std::string *error);
    bool parseMergedLayout();
    const uint8_t *m_map = nullptr;
    std::size_t m_size = 0;
    bool m_big = false;
    bool m_legacyPsbLengths = false;
    int m_width = 0, m_height = 0, m_depth = 0, m_mode = 0, m_channels = 0;
    Span m_colourModeData, m_merged;
    std::vector<ImageResource> m_resources;
    std::vector<LayerRecord> m_layers;
    std::vector<InfoBlock> m_globalInfo;
    bool m_mergedAlpha = false;
    int m_mergedCompression = -1;
    std::vector<std::pair<std::size_t, std::size_t>> m_mergedRows;   // RLE: offset, size per row
};

// PackBits, into exactly size bytes. False when the input would overrun either side.
bool unpackBits(const uint8_t *in, std::size_t inSize, uint8_t *out, std::size_t size);

// UTF-16 big-endian code units as UTF-8, dropping the reference editor’s terminating zero.
std::string utf16Name(const uint8_t *data, std::size_t units);

}  // namespace oma::psd
