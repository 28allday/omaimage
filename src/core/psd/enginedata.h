// the reference editor’s EngineData: the text engine's settings for a type layer (and Txt2, the document's
// text table), in a PostScript-like syntax: << /Key value >> dictionaries, [ ] arrays, /Names,
// numbers, true/false and (strings), which hold UTF-16 with a byte-order mark. Parsing is bounded
// and keeps every value; writing gives back what was read.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace oma::psd {

struct EngineValue {
    enum Kind { None, Number, Boolean, Name, String, Array, Dict } kind = None;
    double number = 0;
    bool integer = false;       // written without a decimal point
    std::string literal;        // a number as written, so it writes back exactly
    bool flag = false;
    std::string name;           // a /Name, without the slash
    std::string bytes;          // a string's bytes, unescaped
    std::vector<EngineValue> items;                          // an array
    std::vector<std::pair<std::string, EngineValue>> dict;   // a dictionary, in order

    const EngineValue *find(const char *key) const;         // a dictionary member, or null
    EngineValue *find(const char *key);
    double num(const char *key, double fallback = 0) const;
    bool boolean(const char *key, bool fallback = false) const;
    // A string's text as UTF-8 (UTF-16 with a byte-order mark, else Latin-1).
    std::string text() const;
    static EngineValue fromText(const std::string &utf8);   // UTF-16BE with its mark
    static EngineValue fromNumber(double v, bool integer = false);
};

// The root dictionary, or null when the data is damaged.
std::unique_ptr<EngineValue> parseEngineData(const uint8_t *data, std::size_t size);
// Text in the original layout: tabs for nesting, one member a line.
std::string writeEngineData(const EngineValue &root);

}  // namespace oma::psd
