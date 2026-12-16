// PSD text layers use a TySh record for each layer. The document's Txt2 table
// holds fonts, styles, frames and runs for point and paragraph text.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "textlayout.h"

namespace oma::psd { struct EngineValue; }
namespace oma::core { struct DocumentState; }

namespace oma::core::textlayer {

// One save's Txt2: the document's own table, extended by every story generated into it.
class TypeTable {
public:
    // The document's table (its Txt2 block), or none. False when it cannot be extended.
    bool begin(const uint8_t *txt2, std::size_t size);
    // The index the next generated story takes (its TySh TextIndex).
    unsigned nextIndex() const { return m_count; }
    bool extended() const { return m_generated > 0; }
    // The Txt2 payload to write: the document's table extended, or a new one.
    std::string finish() const;

    // A generated story's parts, committed only once the whole layer could be written.
    struct Story {
        std::string fonts, frame, editor, style, paragraph;
        unsigned fontCount = 0;
        bool fractional = true;
    };
    bool commit(const Story &story);
    unsigned fontBase() const { return m_fontCount; }
    // Index bases of new sheets and frames in the table.
    unsigned frameIndex() const { return m_original.empty() ? m_count : m_tableCount[3] + (m_count - m_tableCount[4]); }
    unsigned styleIndex() const { return m_original.empty() ? 0 : m_tableCount[1] + (m_count - m_tableCount[4]); }
    unsigned paragraphIndex() const { return m_original.empty() ? 0 : m_tableCount[2] + (m_count - m_tableCount[4]); }
    bool fromDocument() const { return !m_original.empty(); }
    const psd::EngineValue *originalStories();
    // The document's superscript, subscript and small capital proportions as a layer record's
    // resources say them: the table's it came with, or for a new table the first story's that
    // uses them.
    const std::string &proportions();
    // Whether a story drawn in these proportions, using them, is laid out so by the reference editor from
    // this table. A new table takes the first such story's.
    bool admit(const double proportions[5]);
    // The document's glyph width policy (a table it came with, or the first story's).
    bool fractional() const { return m_fractional; }
    bool fractionalKnown() const { return !m_original.empty() || m_generated; }

private:
    std::string m_original;
    std::shared_ptr<const psd::EngineValue> m_stories;
    bool m_readStories = false;
    std::string m_proportions;
    double m_values[5] = {.583, .333, .583, .333, .7};
    bool m_valuesRead = false, m_valuesSet = false;
    void readValues();
    std::size_t m_insert[5] = {};
    unsigned m_tableCount[5] = {};
    bool m_fractional = true;
    std::string m_fonts, m_frames, m_editors, m_styles, m_paragraphs, m_style, m_paragraph;
    unsigned m_fontCount = 0, m_count = 0, m_generated = 0;
};

// Settings from a document with per-layer type records alone.
const TextContent *recordSettings(const DocumentState &state);

// the reference editor’s document settings for new type. Keys 3..7 set script and small capital
// proportions, key 8 selects glyph advance rounding. Without that key use the layout default.
void tableSettings(const uint8_t *txt2, std::size_t size, double proportions[5], int *glyphWidths = nullptr);

// The layer's text as a TySh record, its story committed to table. x, y, width, height: the
// layer's raster. colour converts a run colour (straight RGBA in the document's encoding) to the
// file's values in place; false refuses. False when the text cannot be written as PSD type.
bool writeType(const TextContent &text, double xres, double yres, int x, int y, int width, int height, TypeTable &table,
               const std::function<bool(float *rgba)> &colour, std::vector<uint8_t> *tysh, const std::vector<uint8_t> *sourceType = nullptr);

}  // namespace oma::core::textlayer
