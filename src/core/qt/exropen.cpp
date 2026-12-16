// OpenEXR files: decoded as 32-bit float RGBA, then brought into working light (linear sRGB) by
// the interface's colour pipeline, which reads the file's colour-space tags itself. Without a
// pipeline (the engine alone), a file's embedded ICC profile converts it and anything else is taken
// as linear sRGB already. Resolution comes from xDensity and the pixel aspect ratio; metadata from
// the whole XMP packet the app stores, else from the five standard text attributes.
#include <QByteArray>
#include <QColorSpace>
#include <QFile>
#include <QString>
#include "../openwork.h"

#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfFloatAttribute.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfInputFile.h>
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfStandardAttributes.h>
#include <OpenEXR/ImfStringAttribute.h>

#include <lcms2.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <stddef.h>
#include <stdint.h>
extern "C" {
#include "../api/bridge.h"
int oma_core_adopt_pixels(const float *rgba, int width, int height, double resolution, const char *path);
int oma_core_set_resolution(double x, double y);
int oma_core_set_xmp(const char *xml, const char *name);
}
std::string omaFieldsXmpFrom(const std::string values[5]);

namespace {

// The interface's colour pipeline, as it installed it.
struct Pipeline {
    OmaColourInputFunc input = nullptr;
    OmaColourApplyFunc apply = nullptr;
    OmaColourFreeFunc release = nullptr;
    OmaColourExportFunc output = nullptr;
    OmaColourFileInfoFunc info = nullptr;
    void *user = nullptr;
    OmaColourProfileFunc profile = nullptr;
    OmaColourNativePreviewFunc nativePreview = nullptr;
    OmaColourInputNameFunc inputName = nullptr;
    std::mutex profileLock;
    std::shared_ptr<void> srgb[2];
};
Pipeline &pipeline() {
    static Pipeline p;
    return p;
}

std::string text(const Imf::Header &header, const char *name) {
    const auto *a = header.findTypedAttribute<Imf::StringAttribute>(name);
    return a ? a->value() : std::string();
}

struct Decoded {
    bool oversize = false;
    std::vector<float> rgba;
    int width = 0, height = 0;
    double xres = 72, yres = 72;
    std::string xmp;
    std::string fields[5];
    QByteArray icc;          // oma:icc, when the file carries its source profile
};

bool decode(const char *path, Decoded &out) {
    try {
        Imf::InputFile file(path);
        const Imf::Header &header = file.header();
        const auto window = header.dataWindow();
        const int64_t w = int64_t(window.max.x) - window.min.x + 1, h = int64_t(window.max.y) - window.min.y + 1;
        if (!oma::core::OpenWork::rasterFits(w, h)) {
            out.oversize = w > 0 && h > 0;
            return false;
        }
        out.width = int(w);
        out.height = int(h);
        out.rgba.assign(std::size_t(w) * std::size_t(h) * 4, 0.f);
        const Imf::ChannelList &channels = header.channels();
        const bool grey = !channels.findChannel("R") && channels.findChannel("Y");
        if (!grey && !channels.findChannel("R") && !channels.findChannel("G") && !channels.findChannel("B")) return false;
        // Rows land at the data window's origin: the buffer is addressed from (min.x, min.y).
        char *base = reinterpret_cast<char *>(out.rgba.data()) -
                     (std::ptrdiff_t(window.min.x) + std::ptrdiff_t(window.min.y) * std::ptrdiff_t(w)) * std::ptrdiff_t(4 * sizeof(float));
        const std::size_t xStride = 4 * sizeof(float), yStride = std::size_t(w) * xStride;
        Imf::FrameBuffer frame;
        const char *names[4] = {"R", "G", "B", "A"};
        for (int c = 0; c < 4; ++c) {
            const char *name = grey && c < 3 ? "Y" : names[c];
            if (grey && c > 0 && c < 3) continue;   // copied from the grey below
            frame.insert(name, Imf::Slice(Imf::FLOAT, base + c * sizeof(float), xStride, yStride, 1, 1, c == 3 ? 1.0 : 0.0));
        }
        file.setFrameBuffer(frame);
        file.readPixels(window.min.y, window.max.y);
        if (grey)
            for (std::size_t i = 0; i < out.rgba.size(); i += 4) out.rgba[i + 1] = out.rgba[i + 2] = out.rgba[i];
        for (float &v : out.rgba)
            if (!std::isfinite(v)) v = 0.f;

        if (const auto *density = header.findTypedAttribute<Imf::FloatAttribute>("xDensity"); density && density->value() > 0) {
            out.xres = density->value();
            const double aspect = header.pixelAspectRatio();
            out.yres = aspect > 0 && std::isfinite(aspect) ? out.xres * aspect : out.xres;
        }
        out.xmp = text(header, "oma:metadata");
        const char *fieldNames[5] = {"title", "owner", "comments", "keywords", "copyright"};
        for (int i = 0; i < 5; ++i) out.fields[i] = text(header, fieldNames[i]);
        if (text(header, "oma:colorSpace") == "Source profile")
            out.icc = QByteArray::fromBase64(QByteArray::fromStdString(text(header, "oma:icc")));
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

// Into working light. The pipeline is given the file and a linear sRGB profile as the default
// for an untagged file; it answers with the tagged space's conversion when there is one.
bool toWorking(const char *path, Decoded &d) {
    Pipeline &p = pipeline();
    const std::size_t pixels = std::size_t(d.width) * d.height;
    if (p.input && p.apply) {
        const QByteArray linear = QColorSpace(QColorSpace::SRgbLinear).iccProfile();
        char error[512] = {0};
        void *processor = p.input(reinterpret_cast<const unsigned char *>(linear.constData()), int(linear.size()), 0, path, error, int(sizeof error), p.user);
        if (!processor) return false;
        // In bands: the pipeline takes an int count.
        bool ok = true;
        const std::size_t band = std::size_t(1) << 24;
        const auto release = [&](void *value) { if (p.release) p.release(value); };
        std::unique_ptr<void, decltype(release)> owned(processor, release);
        // The editor creates the processor on its own thread. Only the
        // detached CPU transform and its input pixels cross to the worker.
        oma::core::OpenWork::run(oma::core::OpenWork::Colour, [&] {
            for (std::size_t at = 0; ok && at < pixels; at += band)
                ok = p.apply(processor, d.rgba.data() + at * 4, int(std::min(band, pixels - at))) == 0;
        });
        return ok;
    }
    if (d.icc.isEmpty()) return true;
    cmsHPROFILE from = cmsOpenProfileFromMem(d.icc.constData(), cmsUInt32Number(d.icc.size()));
    const QByteArray workingIcc = QColorSpace(QColorSpace::SRgbLinear).iccProfile();
    cmsHPROFILE to = cmsOpenProfileFromMem(workingIcc.constData(), cmsUInt32Number(workingIcc.size()));
    cmsHTRANSFORM transform = from && to ? cmsCreateTransform(from, TYPE_RGBA_FLT, to, TYPE_RGBA_FLT, INTENT_RELATIVE_COLORIMETRIC,
                                                              cmsFLAGS_COPY_ALPHA | cmsFLAGS_NOOPTIMIZE)
                                         : nullptr;
    if (from) cmsCloseProfile(from);
    if (to) cmsCloseProfile(to);
    if (!transform) return false;
    cmsDoTransform(transform, d.rgba.data(), d.rgba.data(), cmsUInt32Number(pixels));
    cmsDeleteTransform(transform);
    return true;
}

}  // namespace

// True when the file starts with OpenEXR's magic number.
bool omaIsExr(const char *path) {
    QFile file(QString::fromUtf8(path));
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray magic = file.read(4);
    return magic.size() == 4 && uint8_t(magic[0]) == 0x76 && uint8_t(magic[1]) == 0x2f && uint8_t(magic[2]) == 0x31 && uint8_t(magic[3]) == 0x01;
}

int omaOpenExr(const char *path) {
    using oma::core::OpenWork;
    Decoded d;
    bool decoded = false;
    OpenWork::run(OpenWork::Reading, [&] { decoded = decode(path, d); });
    if (d.oversize) return OpenWork::rejectRasterSize();
    if (!decoded || !toWorking(path, d)) return 1;
    if (oma_core_adopt_pixels(d.rgba.data(), d.width, d.height, d.xres, path)) return 1;
    oma_core_set_resolution(d.xres, d.yres);
    // The file's own metadata comes with it, not as an edit.
    std::string xmp = d.xmp;
    if (xmp.empty()) xmp = omaFieldsXmpFrom(d.fields);
    if (!xmp.empty()) oma_core_set_xmp(xmp.c_str(), nullptr);
    return 0;
}

// The decoded picture in working light, for previews.
bool omaDecodeExr(const char *path, std::vector<float> &rgba, int *width, int *height) {
    Decoded d;
    if (!decode(path, d) || !toWorking(path, d)) return false;
    rgba = std::move(d.rgba);
    *width = d.width;
    *height = d.height;
    return true;
}

// OpenEXR out: the pixels as given (the output's linear values, straight alpha), 32-bit float
// or 16-bit half, with the attributes the reader above takes back: density, the output profile
// when there is one, and the metadata chosen.
int omaWriteExr(const char *path, const float *rgba, int width, int height, double xres, double yres, const unsigned char *icc, int iccSize,
                const OmaExportOptions *options) {
    if (!path || !rgba || width < 1 || height < 1) return 1;
    try {
        Imf::Header header(width, height, float(xres > 0 && yres > 0 ? yres / xres : 1.0));
        const int compression = options ? options->compression : 1;
        header.compression() = compression == 0 ? Imf::NO_COMPRESSION : compression == 2 ? Imf::PIZ_COMPRESSION : Imf::ZIP_COMPRESSION;
        header.insert("xDensity", Imf::FloatAttribute(float(xres > 0 ? xres : 72)));
        if (icc && iccSize > 0) {
            header.insert("oma:colorSpace", Imf::StringAttribute("Source profile"));
            header.insert("oma:icc", Imf::StringAttribute(QByteArray(reinterpret_cast<const char *>(icc), iccSize).toBase64().toStdString()));
        }
        if (options && options->metadata == 2) {
            char *xml = oma_doc_metadata_xml();
            if (xml && *xml) header.insert("oma:metadata", Imf::StringAttribute(xml));
            std::free(xml);
        }
        const bool half = options && options->bits == 16;
        const bool alpha = !options || options->alpha;
        const char *names[4] = {"R", "G", "B", "A"};
        for (int c = 0; c < (alpha ? 4 : 3); ++c) header.channels().insert(names[c], Imf::Channel(half ? Imf::HALF : Imf::FLOAT));
        // The writer only reads its frame buffer, so the caller's samples serve as they are.
        const std::size_t count = std::size_t(width) * height * 4;
        float *samples = const_cast<float *>(rgba);
        std::vector<Imath::half> halves;
        Imf::FrameBuffer frame;
        if (half) {
            halves.resize(count);
            for (std::size_t i = 0; i < count; ++i) halves[i] = Imath::half(samples[i]);
            for (int c = 0; c < (alpha ? 4 : 3); ++c)
                frame.insert(names[c], Imf::Slice(Imf::HALF, reinterpret_cast<char *>(halves.data() + c), 4 * sizeof(Imath::half),
                                                  std::size_t(width) * 4 * sizeof(Imath::half)));
        } else {
            for (int c = 0; c < (alpha ? 4 : 3); ++c)
                frame.insert(names[c], Imf::Slice(Imf::FLOAT, reinterpret_cast<char *>(samples + c), 4 * sizeof(float),
                                                  std::size_t(width) * 4 * sizeof(float)));
        }
        // Written beside the destination, then renamed into place.
        const std::string temporary = std::string(path) + ".part";
        try {
            Imf::OutputFile file(temporary.c_str(), header);
            file.setFrameBuffer(frame);
            file.writePixels(height);
        } catch (...) {
            // A full disk, most often: no half-written file stays beside the destination.
            std::remove(temporary.c_str());
            throw;
        }
        if (std::rename(temporary.c_str(), path) != 0) {
            std::remove(temporary.c_str());
            return 1;
        }
        return 0;
    } catch (const std::exception &) {
        return 1;
    }
}

// The colour input files open under now (the interface's choice), or empty.
std::string omaColourInputName() {
    Pipeline &p = pipeline();
    const char *name = p.inputName && p.user ? p.inputName(p.user) : nullptr;
    return name ? name : "";
}

extern "C" {

// File Export in the editor uses the configured output space, without a display/view transform.
int oma_core_export_flat(const char *path) {
    Pipeline &p = pipeline();
    return p.output && p.user ? p.output(path, p.user) : -1;
}

// Use the same lossless OCIO processor as file export when decoding a
// recognized sRGB PSD. Its last few float bits matter to 16-bit layer codes.
bool oma_core_convert_srgb(float *rgba, std::size_t count, bool output) {
    Pipeline &p = pipeline();
    std::shared_ptr<void> transform;
    OmaColourApplyFunc apply;
    {
        std::lock_guard<std::mutex> lock(p.profileLock);
        if (!p.profile || !p.apply || !p.release) return false;
        auto &cached = p.srgb[output ? 1 : 0];
        if (!cached) {
            const auto icc = QColorSpace(QColorSpace::SRgb).iccProfile();
            char error[256] = {};
            void *processor = p.profile(reinterpret_cast<const unsigned char *>(icc.constData()), icc.size(), output,
                                        error, sizeof error, p.user);
            if (!processor) return false;
            cached = std::shared_ptr<void>(processor, p.release);
        }
        transform = cached;
        apply = p.apply;
    }
    return !apply(transform.get(), rgba, int(count));
}

void oma_colour_set_pipeline(OmaColourInputFunc input, OmaColourApplyFunc apply, OmaColourFreeFunc release, OmaColourExportFunc output,
                             OmaColourFileInfoFunc info, void *user) {
    Pipeline &p = pipeline();
    std::lock_guard<std::mutex> lock(p.profileLock);
    p.srgb[0].reset();
    p.srgb[1].reset();
    p.input = input;
    p.apply = apply;
    p.release = release;
    p.output = output;
    p.info = info;
    p.user = user;
}
void oma_colour_set_profile_processor(OmaColourProfileFunc processor) {
    Pipeline &p = pipeline();
    std::lock_guard<std::mutex> lock(p.profileLock);
    p.srgb[0].reset();
    p.srgb[1].reset();
    p.profile = processor;
}
void oma_colour_set_native_preview_policy(OmaColourNativePreviewFunc policy) { pipeline().nativePreview = policy; }
void oma_colour_set_input_name(OmaColourInputNameFunc name) { pipeline().inputName = name; }

}  // extern "C"
