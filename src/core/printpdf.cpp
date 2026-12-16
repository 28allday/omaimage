#include "printplates.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <locale>
#include <sstream>
#include <glib.h>
#include <set>
#include <string_view>
#include <zlib.h>

namespace oma::core::printing {
namespace {
std::string number(double value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(6);
    out << std::fixed << value;
    return out.str();
}
std::string nameOf(const std::string &name) {
    // PDF names are bytes. Escape every byte outside the safe ASCII set,
    // including delimiters and the escape byte itself.
    std::string output = "/";
    constexpr char chars[] = "0123456789ABCDEF";
    for (unsigned char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')
            output.push_back(char(c));
        else {
            output += '#';
            output += chars[c >> 4];
            output += chars[c & 15];
        }
    }
    return output;
}

class Pdf {
    std::vector<uint8_t> bytes;
    std::vector<std::size_t> offsets{0};
    void append(std::string_view text) { bytes.insert(bytes.end(), text.begin(), text.end()); }

  public:
    Pdf() { append("%PDF-1.7\n%\xe2\xe3\xcf\xd3\n"); }
    int reserve() {
        offsets.push_back(0);
        return int(offsets.size() - 1);
    }
    void write(int id, const std::string &body) {
        offsets[id] = bytes.size();
        append(std::to_string(id) + " 0 obj\n");
        append(body);
        append("\nendobj\n");
    }
    static std::string ref(int id) { return std::to_string(id) + " 0 R"; }
    int stream(const std::string &props, const uint8_t *data, std::size_t size) {
        uLongf length = compressBound(uLong(size));
        std::vector<uint8_t> packed(length);
        if (compress2(packed.data(), &length, data, uLong(size), Z_BEST_SPEED) != Z_OK) return -1;
        const int id = reserve();
        offsets[id] = bytes.size();
        append(std::to_string(id) + " 0 obj\n<< " + props + " /Filter /FlateDecode /Length " + std::to_string(length) +
               " >>\nstream\n");
        bytes.insert(bytes.end(), packed.data(), packed.data() + length);
        append("\nendstream\nendobj\n");
        return id;
    }
    bool finish(int root, std::vector<uint8_t> &result) {
        const auto start = bytes.size();
        const auto n = std::to_string(offsets.size());
        append("xref\n0 " + n + "\n0000000000 65535 f \n");
        for (std::size_t i = 1; i < offsets.size(); ++i) {
            if (offsets[i] == 0 || offsets[i] > 9999999999ull) return false;
            char line[40];
            std::snprintf(line, sizeof line, "%010zu 00000 n \n", offsets[i]);
            append(line);
        }
        append("trailer\n<< /Size " + n + " /Root " + ref(root) + " >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n");
        result = std::move(bytes);
        return true;
    }
};
} // namespace

bool pdf(const Page &page, bool separations, std::vector<uint8_t> &output, std::string &error, const Tick &tick) {
    error.clear();
    const auto fail = [&](const char *s) {
        error = s;
        return false;
    };
    if (page.w < 1 || page.h < 1 || page.plates.width() != page.w || page.plates.height() != page.h ||
        std::size_t(page.w) * page.h > 64000000 || page.spots.size() > 51 || page.profile.size() > 67108864)
        return fail("Check the print dimensions, profile and plate count.");
    const double width = page.w * 72. / page.dpiX, height = page.h * 72. / page.dpiY;
    if (!(width > 0 && width <= 14400 && height > 0 && height <= 14400))
        return fail("Check the print resolution and paper size.");
    const auto dims = number(width) + " " + number(height);
    const std::array<std::string, 4> process = {"Cyan", "Magenta", "Yellow", "Black"};
    const int pages = separations ? 4 + int(page.spots.size()) : 1,
              images = separations ? pages : 1 + int(page.spots.size());
    if (std::size_t(page.w) * page.h * std::size_t(4 + page.spots.size()) > 512000000)
        return fail("The set of print plates is too large.");
    try {
        std::set<std::string> names{"All","None","Cyan","Magenta","Yellow","Black"};
        for (const auto &ink : page.spots)
            if (!ink || ink->name.empty() || !g_utf8_validate(ink->name.data(), ink->name.size(), nullptr) ||
                !names.insert(ink->name).second)
                return fail("Give each spot a unique name distinct from the process inks, All and None.");
        Pdf doc;
        const int catalog = doc.reserve(), tree = doc.reserve();
        std::string kids, labels;
        std::string processSpace = "/DeviceCMYK";
        if (!separations && !page.profile.empty()) {
            const int icc = doc.stream("/N 4 /Alternate /DeviceCMYK", page.profile.data(), page.profile.size());
            if (icc < 0) return fail("Could not embed the print profile.");
            processSpace = "[/ICCBased " + Pdf::ref(icc) + "]";
        }
        const std::string imageKeys = "/Type /XObject /Subtype /Image /Width " + std::to_string(page.w) + " /Height " +
                                      std::to_string(page.h) + " /BitsPerComponent 8 /Interpolate false ";
        std::vector<float> row(std::size_t(page.w) * 4);
        int done = 0;
        for (int i = 0; i < pages; ++i) {
            const int sheet = doc.reserve();
            kids += Pdf::ref(sheet) + " ";
            std::string resources, program;
            for (int j = 0; j < (separations ? 1 : images); ++j) {
                const int plane = separations ? i : j ? j + 3 : -1;
                const bool full = plane < 0;
                const auto *spot = plane >= 4 ? page.spots[std::size_t(plane - 4)].get() : nullptr;
                std::string colour = full ? processSpace : "/DeviceGray";
                if (plane >= 4 && (!spot || spot->name.empty())) return fail("A spot plate has no name.");
                if (spot && !separations) {
                    if (spot->colourSpace != 0)
                        return fail("Set an RGB preview colour for this spot ink, or output separate plates.");
                    std::string rgb;
                    for (int c = 0; c < 3; ++c)
                        rgb += number(spot->colour[c] / 65535.) + " ";
                    colour = "[/Separation " + nameOf(spot->name) +
                             " /DeviceRGB << /FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [" + rgb +
                             "] /N 1 >>] /Decode [1 0]";
                }
                if (separations) {
                    const auto label = spot ? spot->name : process[i];
                    // A PDF text string with a byte-order mark uses big-endian UTF-16.
                    glong count = 0;
                    std::unique_ptr<gunichar2, decltype(&g_free)> units(
                        g_utf8_to_utf16(label.data(), label.size(), nullptr, &count, nullptr), g_free);
                    if (!units) return fail("Cannot encode a plate label.");
                    std::string hex = "FEFF";
                    for (glong i = 0; i < count; ++i)
                        for (int shift : {12, 8, 4, 0})
                            hex += "0123456789ABCDEF"[(units.get()[i] >> shift) & 15];
                    labels += std::to_string(i) + " << /P <" + hex + "> >> ";
                }
                std::vector<uint8_t> raw(std::size_t(page.w) * page.h * (full ? 4 : 1));
                auto *dst = raw.data();
                const auto byte = [](float value) { return uint8_t(std::lround(std::clamp(value, 0.f, 1.f) * 255.f)); };
                for (int y = 0; y < page.h; ++y) {
                    if (tick && y % 32 == 0 && !tick((done + double(y) / page.h) / images)) return fail("Cancelled.");
                    if (spot && !spot->pixels)
                        std::fill(row.begin(), row.end(), 0.f);
                    else
                        (spot ? *spot->pixels : page.plates).read({0, y, page.w, 1}, row.data());
                    for (int x = 0; x < page.w; ++x) {
                        const auto *p = row.data() + 4 * x;
                        if (full)
                            for (int c = 0; c < 4; ++c)
                                *dst++ = byte(1.f - p[c]);
                        else
                            *dst++ = byte(p[spot ? 0 : plane]);
                    }
                }
                const int image = doc.stream(imageKeys + "/ColorSpace " + colour, raw.data(), raw.size());
                if (image < 0) return fail("Could not compress a plate.");
                const auto key = "/Plate" + std::to_string(done++);
                resources += key + " " + Pdf::ref(image) + " ";
                program += std::string("q\n") + (spot && !separations ? "/Overprint gs\n" : "") + number(width) + " 0 0 " +
                           number(height) + " 0 0 cm\n" + key + " Do\nQ\n";
            }
            const int content = doc.stream("", reinterpret_cast<const uint8_t *>(program.data()), program.size());
            if (content < 0) return fail("Could not write a print page.");
            doc.write(sheet,
                      "<< /Type /Page /Parent " + Pdf::ref(tree) + " /MediaBox [0 0 " + dims +
                          "] /Resources << /XObject << " + resources +
                          ">> /ExtGState << /Overprint << /Type /ExtGState /OP true /op true /OPM 1 >> >> >> /Contents " +
                          Pdf::ref(content) + " >>");
        }
        doc.write(tree, "<< /Type /Pages /Count " + std::to_string(pages) + " /Kids [ " + kids + "] >>");
        doc.write(catalog, "<< /Type /Catalog /Pages " + Pdf::ref(tree) +
                               (separations ? " /PageLabels << /Nums [ " + labels + "] >>" : "") + " >>");
        if (tick && !tick(1)) return fail("Cancelled.");
        return doc.finish(catalog, output) || fail("The print file is too large.");
    } catch (const std::bad_alloc &) {
        return fail("Not enough memory for this print job.");
    }
}
} // namespace oma::core::printing
