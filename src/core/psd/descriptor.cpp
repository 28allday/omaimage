#include "descriptor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oma::psd {

namespace {

class Cursor {
public:
    Cursor(const uint8_t *data, std::size_t size) : m_data(data), m_size(size) {}
    bool ok() const { return m_ok; }
    bool need(std::size_t count) {
        if (!m_ok || count > m_size - m_position) m_ok = false;
        return m_ok;
    }
    uint8_t u8() { return need(1) ? m_data[m_position++] : 0; }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t v = uint32_t(m_data[m_position]) << 24 | uint32_t(m_data[m_position + 1]) << 16 |
                           uint32_t(m_data[m_position + 2]) << 8 | m_data[m_position + 3];
        m_position += 4;
        return v;
    }
    uint64_t u64() {
        const uint64_t high = u32();
        return high << 32 | u32();
    }
    double f64() {
        const uint64_t bits = u64();
        double value;
        std::memcpy(&value, &bits, 8);
        return value;
    }
    // A class or key id: a length, or zero meaning four characters.
    std::string id(bool *wide = nullptr) {
        uint32_t length = u32();
        if (wide) *wide = length == 4;
        if (!length) length = 4;
        if (length > 4096 || !need(length)) {
            m_ok = false;
            return {};
        }
        std::string value(reinterpret_cast<const char *>(m_data + m_position), length);
        m_position += length;
        return value;
    }
    std::string four() {
        if (!need(4)) return {};
        std::string value(reinterpret_cast<const char *>(m_data + m_position), 4);
        m_position += 4;
        return value;
    }
    std::string unicode() {
        const uint32_t units = u32();
        if (units > (1u << 24) || !need(std::size_t(units) * 2)) {
            m_ok = false;
            return {};
        }
        std::string out;
        for (uint32_t i = 0; i < units; ++i) {
            uint32_t c = uint32_t(m_data[m_position]) << 8 | m_data[m_position + 1];
            m_position += 2;
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < units) {
                const uint32_t low = uint32_t(m_data[m_position]) << 8 | m_data[m_position + 1];
                if (low >= 0xDC00 && low < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                    m_position += 2;
                    ++i;
                }
            }
            if (!c) continue;
            if (c < 0x80) out += char(c);
            else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
            else if (c < 0x10000) { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
            else { out += char(0xF0 | c >> 18); out += char(0x80 | (c >> 12 & 63)); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
        }
        return out;
    }
    std::vector<uint16_t> units() {
        const uint32_t count = u32();
        if (count > (1u << 24) || !need(std::size_t(count) * 2)) {
            m_ok = false;
            return {};
        }
        std::vector<uint16_t> out(count);
        for (uint32_t i = 0; i < count; ++i, m_position += 2) out[i] = uint16_t(m_data[m_position] << 8 | m_data[m_position + 1]);
        return out;
    }
    std::size_t position() const { return m_position; }
    const uint8_t *at(std::size_t position) const { return m_data + position; }
    // How a reference's Identifier and Index items are laid out (see readValue), and whether one was met.
    bool bareReferenceIds = false, sawReferenceId = false;
    std::vector<uint8_t> bytes(std::size_t count) {
        if (!need(count)) return {};
        std::vector<uint8_t> value(m_data + m_position, m_data + m_position + count);
        m_position += count;
        return value;
    }
private:
    const uint8_t *m_data;
    std::size_t m_size, m_position = 0;
    bool m_ok = true;
};

constexpr int kMaxDepth = 32;

bool readDescriptor(Cursor &in, Descriptor &out, int depth);

bool readValue(Cursor &in, DescriptorValue &out, int depth) {
    if (depth > kMaxDepth) return false;
    const std::string type = in.four();
    if (!in.ok()) return false;
    out.type = type;
    if (type == "doub") { out.kind = DescriptorValue::Double; out.number = in.f64(); }
    else if (type == "UntF") { out.kind = DescriptorValue::Unit; out.unit = in.four(); out.number = in.f64(); }
    else if (type == "UnFl") {
        out.kind = DescriptorValue::Unit;
        out.unit = in.four();
        const uint32_t count = in.u32();
        // The count is the file's: the numbers must be there before a list is made for them.
        if (count > (1u << 20) || !in.need(std::size_t(count) * 8)) return false;
        out.list.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            DescriptorValue v;
            v.kind = DescriptorValue::Double;
            v.number = in.f64();
            if (!i) out.number = v.number;
            out.list.push_back(v);
        }
    }
    else if (type == "long") { out.kind = DescriptorValue::Integer; out.integer = int32_t(in.u32()); out.number = double(out.integer); }
    else if (type == "comp") { out.kind = DescriptorValue::LargeInteger; out.integer = int64_t(in.u64()); out.number = double(out.integer); }
    else if (type == "bool") { out.kind = DescriptorValue::Boolean; out.flag = in.u8() != 0; }
    else if (type == "TEXT") {
        out.kind = DescriptorValue::Text;
        const std::size_t start = in.position();
        out.text = in.unicode();
        // The same characters as stored, for writing back exactly.
        if (in.ok()) {
            const uint8_t *p = in.at(start);
            const uint32_t count = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
            out.units.resize(count);
            for (uint32_t i = 0; i < count; ++i) out.units[i] = uint16_t(p[4 + 2 * i] << 8 | p[5 + 2 * i]);
        }
    }
    else if (type == "enum") {
        out.kind = DescriptorValue::Enum;
        bool a = false, b = false;
        out.unit = in.id(&a);
        out.text = in.id(&b);
        out.longIds = a || b;
    }
    else if (type == "Objc" || type == "GlbO") {
        out.kind = DescriptorValue::Object;
        out.object = std::make_shared<Descriptor>();
        if (!readDescriptor(in, *out.object, depth + 1)) return false;
    }
    else if (type == "ObAr") {
        // An object array (a warp's mesh points): an item count, then one descriptor whose
        // values are the arrays (UnFl lists, one entry per item).
        out.integer = in.u32();
        out.kind = DescriptorValue::Object;
        out.object = std::make_shared<Descriptor>();
        if (!readDescriptor(in, *out.object, depth + 1)) return false;
    }
    else if (type == "VlLs") {
        out.kind = DescriptorValue::List;
        const uint32_t count = in.u32();
        if (count > (1u << 22)) return false;
        for (uint32_t i = 0; i < count; ++i) {
            DescriptorValue v;
            if (!readValue(in, v, depth + 1)) return false;
            out.list.push_back(std::move(v));
        }
    }
    else if (type == "tdta") { out.kind = DescriptorValue::Raw; out.raw = in.bytes(in.u32()); }
    else if (type == "type" || type == "GlbC") { out.kind = DescriptorValue::Class; out.units = in.units(); out.unit = in.id(&out.longIds); }
    else if (type == "alis" || type == "Pth ") { out.kind = DescriptorValue::Raw; out.raw = in.bytes(in.u32()); }
    else if (type == "obj ") {
        // A reference: a list of typed items, kept whole as bytes.
        out.kind = DescriptorValue::Raw;
        const std::size_t start = in.position();
        const uint32_t count = in.u32();
        if (count > 4096) return false;
        for (uint32_t i = 0; i < count; ++i) {
            const std::string form = in.four();
            if (form == "prop") { in.unicode(); in.id(); in.id(); }
            else if (form == "Clss") { in.unicode(); in.id(); }
            else if (form == "Enmr") { in.unicode(); in.id(); in.id(); in.id(); }
            else if (form == "rele") { in.unicode(); in.id(); in.u32(); }
            else if (form == "Idnt" || form == "indx") {
                // Written two ways: with the class it names, as an Offset is, or as the number alone.
                // The first is tried; parseDescriptor reads again the other way if that does not hold.
                in.sawReferenceId = true;
                if (!in.bareReferenceIds) { in.unicode(); in.id(); }
                in.u32();
            }
            else if (form == "name") { in.unicode(); in.id(); in.unicode(); }
            else return false;
        }
        if (in.ok()) out.raw.assign(in.at(start), in.at(in.position()));
    }
    else return false;
    return in.ok();
}

bool readDescriptor(Cursor &in, Descriptor &out, int depth) {
    out.className = in.units();
    out.classNameRead = true;
    out.classId = in.id(&out.longClassId);
    const uint32_t count = in.u32();
    if (!in.ok() || count > (1u << 20)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        bool wide = false;
        std::string key = in.id(&wide);
        DescriptorValue value;
        if (!in.ok() || !readValue(in, value, depth)) return false;
        value.longKey = wide;
        out.items.emplace_back(std::move(key), std::move(value));
    }
    return in.ok();
}

}  // namespace

const DescriptorValue *Descriptor::find(const char *key) const {
    for (const auto &item : items)
        if (item.first == key) return &item.second;
    return nullptr;
}
double Descriptor::number(const char *key, double fallback) const {
    const DescriptorValue *v = find(key);
    if (!v) return fallback;
    switch (v->kind) {
    // Stored as the file's own bits and written back so; read, one that is not a number is absent.
    case DescriptorValue::Double: case DescriptorValue::Unit: return std::isfinite(v->number) ? v->number : fallback;
    // An integer's value is its integer: the writers set that alone (the parser sets both).
    case DescriptorValue::Integer: case DescriptorValue::LargeInteger: return double(v->integer);
    default: return fallback;
    }
}
bool Descriptor::boolean(const char *key, bool fallback) const {
    const DescriptorValue *v = find(key);
    return v && v->kind == DescriptorValue::Boolean ? v->flag : fallback;
}
std::string Descriptor::enumValue(const char *key) const {
    const DescriptorValue *v = find(key);
    return v && v->kind == DescriptorValue::Enum ? v->text : std::string();
}
std::string Descriptor::text(const char *key) const {
    const DescriptorValue *v = find(key);
    return v && v->kind == DescriptorValue::Text ? v->text : std::string();
}
const Descriptor *Descriptor::child(const char *key) const {
    const DescriptorValue *v = find(key);
    return v && v->kind == DescriptorValue::Object ? v->object.get() : nullptr;
}
const std::vector<DescriptorValue> *Descriptor::list(const char *key) const {
    const DescriptorValue *v = find(key);
    return v && v->kind == DescriptorValue::List ? &v->list : nullptr;
}
std::string Descriptor::unit(const char *key) const {
    const DescriptorValue *v = find(key);
    return v && v->kind == DescriptorValue::Unit ? v->unit : std::string();
}

namespace {

struct Writer {
    std::vector<uint8_t> out;
    void u32(uint32_t v) { for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(v >> s)); }
    void u64(uint64_t v) { u32(uint32_t(v >> 32)); u32(uint32_t(v)); }
    void f64(double v) { uint64_t bits; std::memcpy(&bits, &v, 8); u64(bits); }
    void four(const std::string &k) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(i < int(k.size()) ? k[std::size_t(i)] : ' ')); }
    void id(const std::string &k, bool wide = false) {
        if (k.size() == 4 && !wide) { u32(0); four(k); return; }
        u32(uint32_t(k.size()));
        out.insert(out.end(), k.begin(), k.end());
    }
    void units(const std::vector<uint16_t> &u) {
        u32(uint32_t(u.size()));
        for (uint16_t c : u) { out.push_back(uint8_t(c >> 8)); out.push_back(uint8_t(c)); }
    }
    static std::vector<uint16_t> fromUtf8(const std::string &s, bool terminate) {
        std::vector<uint16_t> u;
        for (std::size_t i = 0; i < s.size();) {
            const uint8_t c = uint8_t(s[i]);
            uint32_t code = c;
            int extra = 0;
            if (c >= 0xF0) { code = c & 7; extra = 3; }
            else if (c >= 0xE0) { code = c & 15; extra = 2; }
            else if (c >= 0xC0) { code = c & 31; extra = 1; }
            ++i;
            for (int k = 0; k < extra && i < s.size(); ++k, ++i) code = code << 6 | (uint8_t(s[i]) & 63);
            if (code >= 0x10000) { code -= 0x10000; u.push_back(uint16_t(0xD800 + (code >> 10))); u.push_back(uint16_t(0xDC00 + (code & 0x3ff))); }
            else u.push_back(uint16_t(code));
        }
        if (terminate) u.push_back(0);
        return u;
    }
    void value(const DescriptorValue &v);
    void descriptor(const Descriptor &d) {
        units(d.className.empty() && !d.classNameRead ? std::vector<uint16_t>{0} : d.className);
        id(d.classId, d.longClassId);
        u32(uint32_t(d.items.size()));
        for (const auto &item : d.items) {
            id(item.first, item.second.longKey);
            value(item.second);
        }
    }
};

void Writer::value(const DescriptorValue &v) {
    std::string type = v.type;
    if (type.empty()) {
        switch (v.kind) {
        case DescriptorValue::Double: type = "doub"; break;
        case DescriptorValue::Unit: type = v.list.empty() ? "UntF" : "UnFl"; break;
        case DescriptorValue::Integer: type = "long"; break;
        case DescriptorValue::LargeInteger: type = "comp"; break;
        case DescriptorValue::Boolean: type = "bool"; break;
        case DescriptorValue::Text: type = "TEXT"; break;
        case DescriptorValue::Enum: type = "enum"; break;
        case DescriptorValue::Object: type = "Objc"; break;
        case DescriptorValue::List: type = "VlLs"; break;
        case DescriptorValue::Class: type = "type"; break;
        case DescriptorValue::Raw: type = "tdta"; break;
        default: type = "long"; break;
        }
    }
    four(type);
    if (type == "doub") f64(v.number);
    else if (type == "UntF") { four(v.unit); f64(v.number); }
    else if (type == "UnFl") {
        four(v.unit);
        u32(uint32_t(v.list.size()));
        for (const auto &item : v.list) f64(item.number);
    }
    else if (type == "long") u32(uint32_t(int32_t(v.integer)));
    else if (type == "comp") u64(uint64_t(v.integer));
    else if (type == "bool") out.push_back(v.flag ? 1 : 0);
    else if (type == "TEXT") units(v.units.empty() ? fromUtf8(v.text, true) : v.units);
    else if (type == "enum") { id(v.unit, v.longIds && v.unit.size() == 4); id(v.text, v.longIds && v.text.size() == 4); }
    else if (type == "Objc" || type == "GlbO") descriptor(v.object ? *v.object : Descriptor{});
    else if (type == "ObAr") {
        // The item count as read; for a new array, the length of the arrays inside.
        uint32_t count = uint32_t(v.integer);
        if (!v.type.size() || !count)
            if (v.object) for (const auto &item : v.object->items) count = std::max<uint32_t>(count, uint32_t(item.second.list.size()));
        u32(count);
        descriptor(v.object ? *v.object : Descriptor{});
    }
    else if (type == "VlLs") {
        u32(uint32_t(v.list.size()));
        for (const auto &item : v.list) value(item);
    }
    else if (type == "type" || type == "GlbC") { units(v.units.empty() ? std::vector<uint16_t>{0} : v.units); id(v.unit, v.longIds); }
    else if (type == "tdta" || type == "alis" || type == "Pth ") { u32(uint32_t(v.raw.size())); out.insert(out.end(), v.raw.begin(), v.raw.end()); }
    else if (type == "obj ") out.insert(out.end(), v.raw.begin(), v.raw.end());
}

}  // namespace

std::vector<uint8_t> writeDescriptor(const Descriptor &descriptor) {
    Writer w;
    w.descriptor(descriptor);
    return std::move(w.out);
}

bool promoteGraySwatches(Descriptor &d) {
    if (d.classId == "Grsc" && d.find("Gry ")) {
        const float value = float(std::clamp(1.0 - d.number("Gry ") / 100.0, 0.0, 1.0));
        DescriptorValue component;
        component.kind = DescriptorValue::Double;
        component.number = double(value) * 255;
        d.classId = "RGBC";
        d.items = {{"Rd  ", component}, {"Grn ", component}, {"Bl  ", component}};
        return true;
    }
    bool changed = false;
    for (auto &[key, value] : d.items) {
        if (value.object) changed |= promoteGraySwatches(*value.object);
        for (auto &entry : value.list)
            if (entry.object) changed |= promoteGraySwatches(*entry.object);
    }
    return changed;
}

std::shared_ptr<Descriptor> parseDescriptor(const uint8_t *data, std::size_t size, std::size_t *consumed) {
    if (!data || !size) return nullptr;
    for (const bool bare : {false, true}) {
        Cursor in(data, size);
        in.bareReferenceIds = bare;
        auto descriptor = std::make_shared<Descriptor>();
        if (readDescriptor(in, *descriptor, 0)) {
            if (consumed) *consumed = in.position();
            return descriptor;
        }
        if (!in.sawReferenceId) break;
    }
    return nullptr;
}

}  // namespace oma::psd
