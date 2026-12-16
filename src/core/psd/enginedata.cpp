// the reference editor’s EngineData. See enginedata.h.
#include "enginedata.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace oma::psd {
namespace {

constexpr int kMaxDepth = 128;
constexpr std::size_t kMaxNodes = 1 << 20;

struct Reader {
    const uint8_t *data;
    std::size_t size, at = 0, nodes = 0;
    bool space(uint8_t c) const { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0; }
    void skip() { while (at < size && space(data[at])) ++at; }
    bool delimiter(uint8_t c) const { return space(c) || c == '[' || c == ']' || c == '<' || c == '>' || c == '(' || c == ')' || c == '/'; }
    std::string token() {
        const std::size_t start = at;
        while (at < size && !delimiter(data[at])) ++at;
        return std::string(reinterpret_cast<const char *>(data + start), at - start);
    }
    bool value(EngineValue &out, int depth) {
        skip();
        if (at >= size || depth > kMaxDepth || ++nodes > kMaxNodes) return false;
        const uint8_t c = data[at];
        if (c == '<' && at + 1 < size && data[at + 1] == '<') {
            at += 2;
            out.kind = EngineValue::Dict;
            for (;;) {
                skip();
                if (at + 1 < size && data[at] == '>' && data[at + 1] == '>') { at += 2; return true; }
                if (at >= size || data[at] != '/') return false;
                ++at;
                std::string key = token();
                EngineValue v;
                if (!value(v, depth + 1)) return false;
                out.dict.emplace_back(std::move(key), std::move(v));
            }
        }
        if (c == '[') {
            ++at;
            out.kind = EngineValue::Array;
            for (;;) {
                skip();
                if (at < size && data[at] == ']') { ++at; return true; }
                EngineValue v;
                if (!value(v, depth + 1)) return false;
                out.items.push_back(std::move(v));
            }
        }
        if (c == '(') {
            ++at;
            out.kind = EngineValue::String;
            while (at < size && data[at] != ')') {
                if (data[at] == '\\' && at + 1 < size) ++at;
                out.bytes += char(data[at++]);
            }
            if (at >= size) return false;
            ++at;
            return true;
        }
        if (c == '/') {
            ++at;
            out.kind = EngineValue::Name;
            out.name = token();
            return true;
        }
        const std::string t = token();
        if (t.empty()) return false;
        if (t == "true" || t == "false") {
            out.kind = EngineValue::Boolean;
            out.flag = t == "true";
            return true;
        }
        char *end = nullptr;
        const double v = std::strtod(t.c_str(), &end);
        if (!end || *end || !std::isfinite(v)) return false;
        out.kind = EngineValue::Number;
        out.number = v;
        out.integer = t.find('.') == std::string::npos;
        out.literal = t;
        return true;
    }
};

void appendUtf8(std::string &out, uint32_t c) {
    if (c < 0x80) out += char(c);
    else if (c < 0x800) { out += char(0xc0 | (c >> 6)); out += char(0x80 | (c & 0x3f)); }
    else if (c < 0x10000) { out += char(0xe0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3f)); out += char(0x80 | (c & 0x3f)); }
    else { out += char(0xf0 | (c >> 18)); out += char(0x80 | ((c >> 12) & 0x3f)); out += char(0x80 | ((c >> 6) & 0x3f)); out += char(0x80 | (c & 0x3f)); }
}

void indent(std::string &out, int depth) { out.append(std::size_t(depth), '\t'); }
std::string number(const EngineValue &v) {
    if (!v.literal.empty()) return v.literal;
    if (v.integer) return std::to_string(static_cast<long long>(std::llround(v.number)));
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.5f", v.number);
    std::string s = buffer;
    // The reference writer writes .5 and -.5, not 0.5.
    if (s.rfind("0.", 0) == 0) s.erase(0, 1);
    else if (s.rfind("-0.", 0) == 0) s.erase(1, 1);
    return s;
}
void write(std::string &out, const EngineValue &v, int depth);
void writeDict(std::string &out, const EngineValue &v, int depth) {
    out += "<<\n";
    for (const auto &[key, member] : v.dict) {
        indent(out, depth + 1);
        out += "/" + key;
        if (member.kind == EngineValue::Dict) {
            out += "\n";
            indent(out, depth + 1);
            writeDict(out, member, depth + 1);
        } else {
            out += " ";
            write(out, member, depth + 1);
        }
        out += "\n";
    }
    indent(out, depth);
    out += ">>";
}
void write(std::string &out, const EngineValue &v, int depth) {
    switch (v.kind) {
    case EngineValue::Dict: writeDict(out, v, depth); break;
    case EngineValue::Array: {
        // Arrays of dictionaries go one to a line; others stay on the line.
        bool nested = false;
        for (const auto &item : v.items) nested |= item.kind == EngineValue::Dict;
        out += "[";
        for (const auto &item : v.items) {
            if (nested) {
                out += "\n";
                indent(out, depth + 1);
            } else {
                out += " ";
            }
            write(out, item, depth + 1);
        }
        if (nested) {
            out += "\n";
            indent(out, depth);
        } else {
            out += " ";
        }
        out += "]";
        break;
    }
    case EngineValue::String:
        out += "(";
        for (char c : v.bytes) {
            if (c == '(' || c == ')' || c == '\\') out += '\\';
            out += c;
        }
        out += ")";
        break;
    case EngineValue::Name: out += "/" + v.name; break;
    case EngineValue::Boolean: out += v.flag ? "true" : "false"; break;
    case EngineValue::Number: out += number(v); break;
    case EngineValue::None: break;
    }
}

}  // namespace

const EngineValue *EngineValue::find(const char *key) const {
    for (const auto &[k, v] : dict)
        if (k == key) return &v;
    return nullptr;
}
EngineValue *EngineValue::find(const char *key) {
    for (auto &[k, v] : dict)
        if (k == key) return &v;
    return nullptr;
}
double EngineValue::num(const char *key, double fallback) const {
    const EngineValue *v = find(key);
    return v && v->kind == Number ? v->number : fallback;
}
bool EngineValue::boolean(const char *key, bool fallback) const {
    const EngineValue *v = find(key);
    return v && v->kind == Boolean ? v->flag : fallback;
}
std::string EngineValue::text() const {
    std::string out;
    const auto *b = reinterpret_cast<const unsigned char *>(bytes.data());
    const std::size_t n = bytes.size();
    if (n >= 2 && b[0] == 0xfe && b[1] == 0xff) {
        for (std::size_t i = 2; i + 1 < n; i += 2) {
            uint32_t c = uint32_t(b[i]) << 8 | b[i + 1];
            if (c >= 0xd800 && c < 0xdc00 && i + 3 < n) {
                const uint32_t low = uint32_t(b[i + 2]) << 8 | b[i + 3];
                if (low >= 0xdc00 && low < 0xe000) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                    i += 2;
                }
            }
            appendUtf8(out, c);
        }
        return out;
    }
    for (std::size_t i = 0; i < n; ++i) appendUtf8(out, b[i]);
    return out;
}
EngineValue EngineValue::fromText(const std::string &utf8) {
    EngineValue v;
    v.kind = String;
    v.bytes = "\xfe\xff";
    const auto *s = reinterpret_cast<const unsigned char *>(utf8.data());
    for (std::size_t i = 0; i < utf8.size();) {
        uint32_t c = s[i];
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= extra == 3 ? 0x07 : extra == 2 ? 0x0f : extra == 1 ? 0x1f : 0x7f;
        ++i;
        for (int k = 0; k < extra && i < utf8.size(); ++k, ++i) c = (c << 6) | (s[i] & 0x3f);
        const auto unit = [&](uint32_t u) { v.bytes += char(u >> 8); v.bytes += char(u & 0xff); };
        if (c >= 0x10000) {
            c -= 0x10000;
            unit(0xd800 + (c >> 10));
            unit(0xdc00 + (c & 0x3ff));
        } else {
            unit(c);
        }
    }
    return v;
}
EngineValue EngineValue::fromNumber(double value, bool integer) {
    EngineValue v;
    v.kind = Number;
    v.number = value;
    v.integer = integer;
    return v;
}

std::unique_ptr<EngineValue> parseEngineData(const uint8_t *data, std::size_t size) {
    if (!data || !size || size > 256u * 1024 * 1024) return nullptr;
    Reader r{data, size};
    auto root = std::make_unique<EngineValue>();
    r.skip();
    // Txt2 is a dictionary's members without the brackets, up to its NUL padding.
    if (r.at < size && data[r.at] == '/') {
        root->kind = EngineValue::Dict;
        for (;;) {
            r.skip();
            if (r.at >= size) return root;
            if (data[r.at] != '/') return nullptr;
            ++r.at;
            std::string key = r.token();
            EngineValue v;
            if (!r.value(v, 1)) return nullptr;
            root->dict.emplace_back(std::move(key), std::move(v));
        }
    }
    if (!r.value(*root, 0) || root->kind != EngineValue::Dict) return nullptr;
    return root;
}

std::string writeEngineData(const EngineValue &root) {
    std::string out = "\n\n";
    write(out, root, 0);
    out += "\n";
    return out;
}

}  // namespace oma::psd
