// Float RGBA pixels in copy-on-write tiles. Colour contract v1: unassociated
// linear Rec.709 D65. A copy of a Surface shares every tile, so undo states cost
// only the tiles an edit changes. A tile of one colour stores just that colour.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oma::core {

constexpr int kTileSize = 256;
constexpr std::size_t kTileSamples = std::size_t(kTileSize) * kTileSize * 4;
using Colour = std::array<float, 4>;

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
    Rect intersected(const Rect &o) const;
    Rect united(const Rect &o) const;   // an empty rect adds nothing
    bool operator==(const Rect &o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

// Bytes of tile pixels that exist, resident or swapped. Shared tiles count once.
std::size_t tileBytes();
// Bytes of tile pixels in memory. Stays near the budget unless pins hold more.
std::size_t residentTileBytes();
// Over this many resident bytes, the least recently used tiles go to a swap file.
void setTileBudget(std::size_t bytes);
std::size_t tileBudget();
// The folder for the swap file. It is created on first use and unlinked at once.
void setTileSwapDirectory(const std::string &directory);
// In priority order. Live slots on removed volumes remain readable.
void setTileSwapDirectories(const std::vector<std::string> &directories);
std::string activeTileSwapDirectory();
struct TileSwapStats { std::size_t writes = 0, reads = 0, slots = 0; };
TileSwapStats tileSwapStats();

class Tile;

// Keeps a tile's pixels in memory while it lives. Reading needs one; so does writing.
class TilePin {
public:
    TilePin() = default;
    explicit TilePin(const Tile *tile);
    TilePin(TilePin &&other) noexcept : m_tile(other.m_tile), m_samples(other.m_samples) {
        other.m_tile = nullptr;
        other.m_samples = nullptr;
    }
    TilePin &operator=(TilePin &&other) noexcept;
    TilePin(const TilePin &) = delete;
    TilePin &operator=(const TilePin &) = delete;
    ~TilePin();
    float *samples() const { return m_samples; }   // null when the tile is solid
private:
    const Tile *m_tile = nullptr;
    float *m_samples = nullptr;
};

class Tile {
public:
    explicit Tile(const Colour &solid);
    Tile(const Tile &other);
    ~Tile();
    Tile &operator=(const Tile &) = delete;
    bool isSolid() const;
    const Colour &solid() const { return m_solid; }
    TilePin materialize();                 // allocates the pixels on first use, pinned
private:
    friend class TilePin;
    friend struct TileStore;
    float *pinSamples() const;
    void unpin() const;
    Colour m_solid;
    mutable std::atomic<float *> m_samples{nullptr};
    mutable std::atomic<int> m_pins{0};            // -1 while being written out
    mutable std::atomic<bool> m_referenced{false}; // second chance for the eviction clock
    mutable std::shared_ptr<struct TileSwapFile> m_swapFile;
    mutable long long m_swapSlot = -1;             // where the pixels are, when not resident
    mutable std::size_t m_registry = std::size_t(-1);
    bool m_hasPixels = false;
};

class Surface {
public:
    Surface() = default;
    Surface(int width, int height);
    int width() const { return m_width; }
    int height() const { return m_height; }

    // Reads the rect into w*h*4 floats, stride w*4. Outside the surface is 0.
    void read(const Rect &rect, float *dest) const;
    // Writes RGBA floats, optionally from a wider row. Parts outside the surface are ignored.
    void write(const Rect &rect, const float *source, std::size_t rowSamples = 0);
    void fill(const Rect &rect, const Colour &colour);
    // write() for a rect inside one tile. Workers may call it on different tiles at once.
    void writeUnshared(const Rect &rect, const float *source) { write(rect, source); }
    Colour pixel(int x, int y) const;

    // Direct tile access for renderers. Null means fully transparent.
    int columns() const { return m_columns; }
    int rows() const { return m_rows; }
    const Tile *tile(int column, int row) const { return m_tiles[index(column, row)].get(); }
    std::weak_ptr<const Tile> tileIdentity(int column, int row) const { return m_tiles[index(column, row)]; }
    TilePin writableTile(int column, int row);   // materialized, unshared, pinned
    // Share an entire aligned tile when drawing it over clear preserves every pixel bit.
    bool shareTileOverClear(const Surface &source, int column, int row);
    bool sharesTile(const Surface &other, int column, int row) const {
        return m_tiles[index(column, row)] == other.m_tiles[index(column, row)];
    }
    // True while both hold exactly the same tiles: nothing written to either since one was copied.
    bool sharesAllTiles(const Surface &other) const {
        return m_width == other.m_width && m_height == other.m_height && m_tiles == other.m_tiles;
    }
    void setSolidTile(int column, int row, const Colour &colour);
    Rect tileRect(int column, int row) const;

private:
    std::size_t index(int column, int row) const { return std::size_t(row) * m_columns + column; }
    Tile &unshared(int column, int row);
    int m_width = 0, m_height = 0, m_columns = 0, m_rows = 0;
    std::vector<std::shared_ptr<const Tile>> m_tiles;
};

}  // namespace oma::core
