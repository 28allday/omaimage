// the reference editor’s action descriptors, the format of styles, fills and many adjustments.
// Parsing is bounds checked and depth limited; a damaged descriptor is just absent.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace oma::psd {

struct DescriptorValue;

struct Descriptor {
    std::string classId;
    std::vector<uint16_t> className;   // the class's display name as stored (UTF-16); empty for none
    bool longClassId = false;          // a four-character id written with its length
    bool classNameRead = false;        // className is as read, even empty; else a made one writes a lone NUL
    std::vector<std::pair<std::string, DescriptorValue>> items;
    const DescriptorValue *find(const char *key) const;
    double number(const char *key, double fallback = 0) const;   // doubles, integers, units
    bool boolean(const char *key, bool fallback = false) const;
    std::string enumValue(const char *key) const;
    std::string text(const char *key) const;
    const Descriptor *child(const char *key) const;
    const std::vector<DescriptorValue> *list(const char *key) const;
    std::string unit(const char *key) const;
};

struct DescriptorValue {
    enum Kind { None, Double, Integer, LargeInteger, Boolean, Text, Enum, Unit, Object, List, Raw, Class } kind = None;
    double number = 0;
    int64_t integer = 0;
    bool flag = false;
    std::string text;        // text; enum value; class name
    std::string unit;        // "#Pnt" pixels-point, "#Ang", "#Prc", "#Pxl"...
    std::shared_ptr<Descriptor> object;
    std::vector<DescriptorValue> list;
    std::vector<uint8_t> raw;
    std::string type;        // the stored type tag ("doub", "UntF", "Objc", "GlbO"...); empty: chosen from kind
    std::vector<uint16_t> units;   // text, a class value's name: UTF-16 exactly as stored
    bool longKey = false;          // the key of the item holding this value: four characters with a length
    bool longIds = false;          // an enum's or class value's four-character ids with a length
};

// Reads a descriptor from data: class name, class id, count, items. Null when damaged.
// consumed, when given, takes how many bytes the descriptor occupied.
std::shared_ptr<Descriptor> parseDescriptor(const uint8_t *data, std::size_t size, std::size_t *consumed = nullptr);

// On a freshly parsed Gray document descriptor, rewrite its neutral swatches in
// the equivalent RGB encoding before applying an RGB output profile.
bool promoteGraySwatches(Descriptor &descriptor);

// Writes a descriptor back: what parseDescriptor read comes back byte for byte. Values made here
// (no stored type or units) take the usual tag for their kind; text is written from UTF-8.
std::vector<uint8_t> writeDescriptor(const Descriptor &descriptor);

}  // namespace oma::psd
