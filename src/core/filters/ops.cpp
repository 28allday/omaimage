#include "ops.h"
#include "../../common/gaussian.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <memory>
#include <map>
#include <mutex>

namespace oma::core::filters {

namespace {

Param real(const char *name, const char *label, double minimum, double maximum, double fallback) {
    return {name, label, kDouble, minimum, maximum, fallback, nullptr, {}, {}};
}
Param flag(const char *name, const char *label, bool fallback) { return {name, label, kBool, 0, 1, fallback ? 1.0 : 0.0, nullptr, {}, {}}; }

std::vector<float> &equalizeCurve() {
    static std::vector<float> curve;
    return curve;
}

#include "photographic.inc"

const std::map<std::string, PixelOp> &ops() {
    static const std::map<std::string, PixelOp> table = [] {
        std::map<std::string, PixelOp> t;
        auto add = [&](PixelOp op) { t[op.op] = std::move(op); };
        add({"oma:light", "Light",
             {real("exposure", "Exposure (EV)", -5, 5, 0), real("contrast", "Contrast", -100, 100, 0),
              real("highlights", "Highlights", -100, 100, 0), real("shadows", "Shadows", -100, 100, 0),
              real("whites", "Whites", -100, 100, 0), real("blacks", "Blacks", -100, 100, 0)}, false, light});
        add({"oma:clarity-dehaze", "Clarity / Dehaze",
             {real("clarity", "Clarity", -100, 100, 0), real("dehaze", "Dehaze", -100, 100, 0),
              {"radius", "Radius (px)", kInt, 1, 100, 16, nullptr, {}, {}}}, false, clarityDehaze});
        add({"oma:grain", "Grain",
             {real("amount", "Amount", 0, 100, 0), real("size", "Size (px)", 1, 8, 1.5),
              real("roughness", "Roughness", 0, 100, 50), {"seed", "Seed", kInt, 0, 65535, 1, nullptr, {}, {}}}, false, grain});
        add({"gegl:gaussian-blur", "Gaussian Blur",
             {real("std-dev-x", "Size X", 0, 1500, 1.5), real("std-dev-y", "Size Y", 0, 1500, 1.5), flag("clip-extent", "Clip to the input extent", true)},
             false, [](const std::vector<double> &v, std::vector<float> &rgba, Rect &rect, const Rect &, int, std::string *) {
                 const auto [mx, my] = gaussian::blurStraight(rgba, rect.w, rect.h, v[0], v[1], v[2] != 0);
                 rect = {rect.x - mx, rect.y - my, rect.w + 2 * mx, rect.h + 2 * my};
                 return true;
             }});
        auto invert = [](const std::vector<double> &, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *) {
            for (std::size_t i = 0; i < rgba.size(); i += 4)
                for (int c = 0; c < 3; ++c) rgba[i + std::size_t(c)] = 1.f - rgba[i + std::size_t(c)];
            return true;
        };
        add({"gegl:invert-linear", "Linear Invert", {}, false, invert});
        add({"gegl:invert-gamma", "Invert", {}, true, invert});
        add({"gegl:value-invert", "Value Invert", {}, true, [](const std::vector<double> &, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *) {
                 // HSV value inverted, hue and saturation kept.
                 for (std::size_t i = 0; i < rgba.size(); i += 4) {
                     float *p = &rgba[i];
                     const float hi = std::max({p[0], p[1], p[2]});
                     const float value = 1.f - hi;
                     if (hi <= 0.f) { p[0] = p[1] = p[2] = 1.f; continue; }
                     for (int c = 0; c < 3; ++c) p[c] = value * (p[c] / hi);
                 }
                 return true;
             }});
        // the legacy engine’s Brightness-Contrast on perceptual values: brightness halves toward black or white,
        // contrast turns the line about middle grey.
        add({"gimp:brightness-contrast", "Brightness-Contrast", {real("brightness", "Brightness", -1, 1, 0), real("contrast", "Contrast", -1, 1, 0)}, true,
             [](const std::vector<double> &v, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *) {
                 const double brightness = v[0] / 2, slant = std::tan((v[1] + 1) * M_PI / 4);
                 for (std::size_t i = 0; i < rgba.size(); i += 4)
                     for (int c = 0; c < 3; ++c) {
                         double x = rgba[i + std::size_t(c)];
                         x = brightness < 0 ? x * (1 + brightness) : x + (1 - x) * brightness;
                         rgba[i + std::size_t(c)] = float((x - 0.5) * slant + 0.5);
                     }
                 return true;
             }});
        // GEGL's on linear light: (x - 0.5) contrast + 0.5 + brightness.
        add({"gegl:brightness-contrast", "Brightness Contrast", {real("contrast", "Contrast", -5, 5, 1), real("brightness", "Brightness", -3, 3, 0)}, false,
             [](const std::vector<double> &v, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *) {
                 for (std::size_t i = 0; i < rgba.size(); i += 4)
                     for (int c = 0; c < 3; ++c) rgba[i + std::size_t(c)] = float((rgba[i + std::size_t(c)] - 0.5) * v[0] + 0.5 + v[1]);
                 return true;
             }});
        // GEGL's Exposure: the black level subtracted, then a gain of 2 ^ exposure over what is left.
        add({"gegl:exposure", "Exposure", {real("black-level", "Black level", -0.1, 0.1, 0), real("exposure", "Exposure", -10, 10, 0)}, false,
             [](const std::vector<double> &v, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *) {
                 const double white = std::exp2(-v[1]), gain = 1 / std::max(white - v[0], 1e-6);
                 for (std::size_t i = 0; i < rgba.size(); i += 4)
                     for (int c = 0; c < 3; ++c) rgba[i + std::size_t(c)] = float((rgba[i + std::size_t(c)] - v[0]) * gain);
                 return true;
             }});
        // Shadows/Highlights (Image > Adjustments), the reference editor’s controls and defaults. Each pixel's
        // neighbourhood brightness (a Gaussian of the luminance, one per Radius) says how far it is in
        // the shadows or the highlights, Tone how wide those ranges reach into the midtones; Amount
        // lifts the shadows and brings the highlights down. Midtone adds or takes contrast about the
        // middle, and Color moves between changing brightness alone (0) and scaling the channels
        // together (100), which keeps a lifted colour's saturation. On perceptual values.
        add({"gegl:shadows-highlights", "Shadows/Highlights",
             {real("shadows-amount", "Shadows Amount", 0, 100, 35), real("shadows-tone", "Shadows Tone", 0, 100, 50),
              real("shadows-radius", "Shadows Radius", 0, 2500, 30), real("highlights-amount", "Highlights Amount", 0, 100, 0),
              real("highlights-tone", "Highlights Tone", 0, 100, 50), real("highlights-radius", "Highlights Radius", 0, 2500, 30),
              real("color", "Color", -100, 100, 20), real("midtone", "Midtone", -100, 100, 0)},
             true, [](const std::vector<double> &v, std::vector<float> &rgba, Rect &rect, const Rect &, int, std::string *) {
                 const std::size_t n = rgba.size() / 4;
                 if (!n) return true;
                 const double aS = v[0] / 100, tS = v[1] / 100, rS = v[2], aH = v[3] / 100, tH = v[4] / 100, rH = v[5];
                 const double colour = std::clamp(v[6] / 100, -1.0, 1.0), mid = v[7] / 100;
                 // The luminance, and its neighbourhood at each radius (blurred as a grey image).
                 std::vector<float> lum(n);
                 for (std::size_t i = 0; i < n; ++i)
                     lum[i] = float(std::clamp(0.2126 * rgba[i * 4] + 0.7152 * rgba[i * 4 + 1] + 0.0722 * rgba[i * 4 + 2], 0.0, 1.0));
                 const auto neighbourhood = [&](double radius) {
                     std::vector<float> grey(n * 4);
                     for (std::size_t i = 0; i < n; ++i) grey[i * 4] = grey[i * 4 + 1] = grey[i * 4 + 2] = lum[i], grey[i * 4 + 3] = 1.f;
                     Rect r = rect;
                     if (radius > 0) geglGaussianBlur(grey, r, radius / 2, radius / 2, true);
                     std::vector<float> out(n);
                     for (std::size_t i = 0; i < n; ++i) out[i] = grey[i * 4];
                     return out;
                 };
                 const std::vector<float> shade = aS > 0 ? neighbourhood(rS) : std::vector<float>{};
                 const std::vector<float> light = aH > 0 ? neighbourhood(rH) : std::vector<float>{};
                 for (std::size_t i = 0; i < n; ++i) {
                     float *p = &rgba[i * 4];
                     const double l = lum[i];
                     double target = l;
                     if (aS > 0 && tS > 0) {
                         const double w = std::clamp((tS - shade[i]) / tS, 0.0, 1.0);
                         target += aS * w * w * (1 - target) * 0.75;
                     }
                     if (aH > 0 && tH > 0) {
                         const double w = std::clamp((light[i] - (1 - tH)) / tH, 0.0, 1.0);
                         target -= aH * w * w * target * 0.75;
                     }
                     if (mid != 0) target += mid * (target - 0.5) * (1 - std::fabs(2 * target - 1));
                     target = std::clamp(target, 0.0, 1.0);
                     if (target == l) continue;
                     const double ratio = l > 1e-6 ? target / l : 1;
                     const double keep = std::clamp((colour + 1) / 2, 0.0, 1.0);   // -100 .. 100 -> 0 .. 1
                     for (int c = 0; c < 3; ++c) {
                         const double byLight = p[c] + (target - l), byRatio = p[c] * ratio;
                         p[c] = float(byLight * (1 - keep) + byRatio * keep);
                     }
                 }
                 return true;
             }});
        // Equalize: each colour value through the curve oma_equalize measured.
        add({"oma:equalize", "Equalize", {}, true,
             [](const std::vector<double> &, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *why) {
                 const std::vector<float> &curve = equalizeCurve();
                 if (curve.size() < 2) {
                     if (why) *why = "Equalize has nothing to measure.";
                     return false;
                 }
                 const double last = double(curve.size() - 1);
                 for (std::size_t i = 0; i < rgba.size(); i += 4)
                     for (int c = 0; c < 3; ++c) {
                         const double at = std::clamp(double(rgba[i + std::size_t(c)]), 0.0, 1.0) * last;
                         const std::size_t k = std::min(std::size_t(at), curve.size() - 2);
                         const double t = at - double(k);
                         rgba[i + std::size_t(c)] = float(curve[k] * (1 - t) + curve[k + 1] * t);
                     }
                 return true;
             }});
        return t;
    }();
    return table;
}

}  // namespace

Surface gaussianBlurSurface(const Surface &source, Rect &bounds, double sx, double sy, bool clip,
                            GaussianSurfaceTimes *times) {
    using Clock = std::chrono::steady_clock;
    const auto start = times ? Clock::now() : Clock::time_point{};
    const int width = source.width(), height = source.height();
    const int rx = gaussian::radius(sx), ry = gaussian::radius(sy);
    const int mx = clip ? 0 : rx, my = clip ? 0 : ry;
    const int outWidth = width + 2 * mx, outHeight = height + 2 * my;
    Surface result(outWidth, outHeight);
    if (width && height) {
        const auto convolve = gaussian::convolveRow();
        const auto xWeights = rx ? gaussian::weights(sx, rx) : std::vector<double>{1.0};
        const auto yWeights = ry ? gaussian::weights(sy, ry) : std::vector<double>{1.0};
        const std::size_t stride = std::size_t(outWidth) * 4;
        auto horizontal = std::make_unique_for_overwrite<float[]>(stride * height);

        // Tile reads and allocations can throw. Keep the original available until
        // every worker has finished and propagate the failure on the calling thread.
        auto rows = [](int count, bool parallel, const auto &body, int rowsPerWorker = 4) {
            std::exception_ptr failure;
            std::once_flag first;
            eachRow(count, [&](int i) {
                try { body(i); }
                catch (...) { std::call_once(first, [&] { failure = std::current_exception(); }); }
            }, parallel, rowsPerWorker);
            if (failure) std::rethrow_exception(failure);
        };
        // Each worker first touches a contiguous portion of the intermediate image.
        const bool parallel = std::size_t(outWidth) * height * xWeights.size() >= 65536;
        const int bands = parallel ? std::clamp(int(std::thread::hardware_concurrency()), 1, std::max(1, height / 4)) : 1;
        rows(bands, parallel, [&](int band) {
            const int first = int(std::int64_t(band) * height / bands);
            const int end = int(std::int64_t(band + 1) * height / bands);
            for (int y = first; y < end; ++y) {
                float *out = horizontal.get() + stride * y;
                auto read = [&](float *row) { source.read({0, y, width, 1}, row); };
                if (rx) gaussian::horizontalRow(out, width, xWeights, clip, gaussian::AlphaMode::Straight, convolve, read);
                else {
                    read(out);
                    gaussian::premultiply(out, stride);
                }
            }
        }, 1);
        const auto middle = times ? Clock::now() : Clock::time_point{};
        // Each tile owns up to 256 full scanlines and can occupy a whole worker.
        rows(result.columns() * result.rows(), std::size_t(outWidth) * outHeight >= 65536, [&](int i) {
            const int column = i % result.columns(), tileRow = i / result.columns();
            const Rect area = result.tileRect(column, tileRow);
            auto tile = result.writableTile(column, tileRow);
            const float *first = horizontal.get() + std::size_t(area.x) * 4;
            std::vector<const float *> taps(yWeights.size());
            for (int y = 0; y < area.h; ++y) {
                float *out = tile.samples() + std::size_t(y) * kTileSize * 4;
                if (ry) {
                    gaussian::verticalTaps(taps, first, stride, height, area.y + y - my, clip);
                    convolve(out, area.w * 4, taps.data(), yWeights.data(), taps.size());
                } else std::copy_n(first + std::size_t(area.y + y) * stride, std::size_t(area.w) * 4, out);
                gaussian::unpremultiply(out, std::size_t(area.w) * 4);
            }
        }, 1);
        if (times) {
            using Ms = std::chrono::duration<double, std::milli>;
            times->horizontalMs = Ms(middle - start).count();
            times->verticalMs = Ms(Clock::now() - middle).count();
        }
    }
    bounds = {bounds.x - mx, bounds.y - my, outWidth, outHeight};
    return result;
}

bool tryGaussianDevice(Surface &pixels, Rect &rect, const ColourEncoding &encoding, double sx, double sy, bool clip,
                       const GaussianDevice &device, const GaussianPlan &plan, std::vector<float> *scratch, const Rect *region,
                       GaussianWarmup *warmup) {
    if (warmup) *warmup = GaussianWarmup{warmup->cpuMs};
    if (!device || !(sx >= 0 && sx <= 32 && sy >= 0 && sy <= 32) || (sx < .01 && sy < .01) || rect.empty()) return false;
    const int mx = gaussian::radius(sx), my = gaussian::radius(sy);
    if (mx != gaussian::radius(float(sx)) || my != gaussian::radius(float(sy))) return false;
    const Rect extent = clip ? rect : Rect{rect.x - mx, rect.y - my, rect.w + 2 * mx, rect.h + 2 * my};
    const Rect wanted = region ? extent.intersected(*region) : extent;
    if (wanted.empty()) return false;
    // Keep the complete kernel neighbourhood. The original extent, not the
    // selection edge, is where edge repeat or transparent padding begins.
    // The device supports deviations through 32. Keep a fixed halo for a
    // selected preview so changing the radius reuses one admission measurement
    // and the same device allocations, just as an uncropped preview does.
    constexpr int halo = 96;
    const Rect out = region ? Rect{wanted.x - halo, wanted.y - halo, wanted.w + 2 * halo, wanted.h + 2 * halo}.intersected(extent) : extent;
    // All jobs for this image have the same dimensions, so one admission measurement
    // covers the edges too. A 2048-square float RGBA job needs 64 MiB of host input.
    int tw = std::min(2048, out.w), th = std::min(2048, out.h);
    if (plan && !plan(out.w, out.h, tw, th)) return false;
    tw = std::min({tw, out.w, 2048});
    th = std::min({th, out.h, 2048});
    // An interior must remain after removing both kernel borders. Otherwise
    // the next tile could fail to advance (or read beyond the current one).
    if (tw <= 0 || th <= 0 || (tw < out.w && tw <= 2 * mx) || (th < out.h && th <= 2 * my)) return false;
    std::int64_t warmupTiles = 0;
    if (warmup && warmup->cpuMs > 0) {
        const auto tileCount = [](int length, int tile, int radius) -> std::int64_t {
            return length <= tile ? 1 : 2 + (length - tile - 1) / (tile - 2 * radius);
        };
        warmupTiles = tileCount(out.w, tw, mx) * tileCount(out.h, th, my);
    }
    std::vector<float> local;
    auto &tile = scratch ? *scratch : local;
    tile.resize(std::size_t(tw) * th * 4);
    Surface result(wanted.w, wanted.h);
    int warmupIndex = 0;
    for (int y = 0; y < out.h;) {
        const int top = std::clamp(y - my, 0, out.h - th);
        const int endY = top + th == out.h ? out.h : top + th - my;
        for (int x = 0; x < out.w;) {
            const int left = std::clamp(x - mx, 0, out.w - tw);
            const int endX = left + tw == out.w ? out.w : left + tw - mx;
            const bool measure = warmupTiles > 2 && ++warmupIndex == 2;
            const auto start = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            pixels.read({out.x - rect.x + left, out.y - rect.y + top, tw, th}, tile.data());
            encoding.toLinear(tile.data(), std::size_t(tw) * th);
            if (!device(tile.data(), tw, th, sx, sy)) return false;
            encoding.fromLinear(tile.data(), std::size_t(tw) * th);
            // Publish only after every tile succeeds. Retain its interior and
            // use the device's edge clamp only at the image boundary.
            const Rect keep = Rect{out.x + x, out.y + y, endX - x, endY - y}.intersected(wanted);
            if (!keep.empty()) {
                const float *interior = tile.data() + (std::size_t(keep.y - out.y - top) * tw + keep.x - out.x - left) * 4;
                result.write({keep.x - wanted.x, keep.y - wanted.y, keep.w, keep.h}, interior, std::size_t(tw) * 4);
            }
            if (measure) {
                warmup->secondTileMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                warmup->remainingTiles = warmupTiles - 2;
                warmup->finishOnCpu = warmup->cpuMs < .85 * warmup->secondTileMs * warmup->remainingTiles;
                if (warmup->finishOnCpu) return false;
                warmupTiles = 0;
            }
            x = endX;
        }
        y = endY;
    }
    rect = wanted;
    pixels = std::move(result);
    return true;
}

void setEqualizeCurve(std::vector<float> curve) { equalizeCurve() = std::move(curve); }

const PixelOp *pixelOp(const std::string &op) {
    const auto &t = ops();
    const auto it = t.find(op);
    return it == t.end() ? nullptr : &it->second;
}

void geglGaussianBlur(std::vector<float> &rgba, Rect &rect, double deviationX, double deviationY, bool clip) {
    const int mx = gaussian::axis(rgba, rect.w, rect.h, deviationX, false, clip);
    rect.x -= mx;
    rect.w += 2 * mx;
    const int my = gaussian::axis(rgba, rect.w, rect.h, deviationY, true, clip);
    rect.y -= my;
    rect.h += 2 * my;
}

}  // namespace oma::core::filters
