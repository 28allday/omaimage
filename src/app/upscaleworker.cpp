#include "upscaleprotocol.h"
#include "verifiedruntime.h"
#include "../core/worker/nomos.h"
#include <array>
#include <cstdio>

namespace {
using namespace oma::upscale;
using Rgb = std::array<float, 3>;

// The network has no alpha channel. Extend edge colours a short distance
// into transparent pixels without letting invisible RGB contaminate them.
std::vector<float> networkInput(const std::vector<float> &rgba, int w, int h) {
    const int area = w * h;
    std::vector<float> rgb(area * 3);
    std::vector<unsigned char> known(area);
    for (int i = 0; i < area; ++i) {
        if (rgba[4 * i + 3] <= 0) continue;
        known[i] = 1;
        for (int c = 0; c < 3; ++c)
            rgb[c * area + i] = std::clamp(rgba[4 * i + c], 0.f, 1.f);
    }
    for (int pass = 1; pass <= 6; ++pass) {
        bool changed = false;
        for (int i = 0; i < area; ++i) {
            if (known[i]) continue;
            const int x = i % w;
            for (int j : {x ? i - 1 : -1, x + 1 < w ? i + 1 : -1, i - w, i + w}) {
                if (j < 0 || j >= area || !known[j] || known[j] > pass) continue;
                for (int c = 0; c < 3; ++c)
                    rgb[c * area + i] = rgb[c * area + j];
                known[i] = pass + 1;
                changed = true;
                break;
            }
        }
        if (!changed) break;
    }
    return rgb;
}

struct Cubic {
    int index;
    float weight[4];
    Cubic(int i, int factor) {
        const float pos = (i + .5f) / factor - .5f;
        const int n = int(std::floor(pos));
        index = border + n - 1;
        const float t = pos - n, t2 = t * t, t3 = t2 * t;
        weight[0] = -.5f * t + t2 - .5f * t3;
        weight[1] = 1.f - 2.5f * t2 + 1.5f * t3;
        weight[2] = .5f * t + 2.f * t2 - 1.5f * t3;
        weight[3] = -.5f * t2 + .5f * t3;
    }
};

std::vector<float> render(const Request &q, const std::vector<float> &rgba, const std::vector<float> &sr) {
    const int w = q.paddedWidth(), h = q.paddedHeight(), stride = 4 * w, plane = stride * 4 * h;
    const int factor = q.factor, width = q.width * factor, height = q.height * factor;
    // The network can change overall colour and brightness. Keep the source
    // as the base and use only detail above the original pixel grid from the
    // prediction. The 2x option area-averages each 2x2 group in the 4x result.
    auto average = [&](int x, int y, int c, int step) {
        const float *p = sr.data() + c * plane + y * stride + x;
        if (step == 1) return *p;
        float sum = 0;
        for (int j = 0; j < step; ++j)
            for (int i = 0; i < step; ++i)
                sum += p[j * stride + i];
        return sum / (step * step);
    };
    std::vector<Rgb> low(w * h);
    for (int y = border - 2; y < h - border + 2; ++y)
        for (int x = border - 2; x < w - border + 2; ++x)
            for (int c = 0; c < 3; ++c)
                low[y * w + x][c] = average(4 * x, 4 * y, c, 4);
    std::vector<float> out(q.outputs());
    std::vector<Cubic> cols;
    cols.reserve(width);
    for (int x = 0; x < width; ++x)
        cols.emplace_back(x, factor);
    const int step = 4 / factor;
    for (int y = 0; y < height; ++y) {
        const Cubic row(y, factor);
        for (int x = 0; x < width; ++x) {
            const auto &col = cols[x];
            float *dst = out.data() + 4 * (y * width + x);
            Rgb base{}, coarse{}, lo, hi;
            lo.fill(INFINITY);
            hi.fill(-INFINITY);
            float alpha = 0, minAlpha = 1;
            for (int j = 0; j < 4; ++j) {
                for (int i = 0; i < 4; ++i) {
                    const int k = (row.index + j) * w + col.index + i;
                    const auto *src = rgba.data() + 4 * k;
                    const float a = std::clamp(src[3], 0.f, 1.f);
                    const float weight = row.weight[j] * col.weight[i];
                    alpha += weight * a;
                    minAlpha = std::min(minAlpha, a);
                    if (a <= 0) continue;
                    for (int c = 0; c < 3; ++c) {
                        base[c] += weight * a * src[c];
                        coarse[c] += weight * low[k][c];
                        lo[c] = std::min(lo[c], src[c]);
                        hi[c] = std::max(hi[c], src[c]);
                    }
                }
            }
            if (alpha <= 1.e-6f) continue;
            dst[3] = std::min(1.f, alpha);
            const float contrast = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
            const float amount = q.strength * .01f * minAlpha * std::min(1.f, contrast * 64.f);
            for (int c = 0; c < 3; ++c) {
                const float detail = average(4 * border + x * step, 4 * border + y * step, c, step) - coarse[c];
                const float value = base[c] / alpha;
                // Avoid colour fringes where the reconstructed alpha is tiny.
                // Preserve pre-existing HDR values outside the model range.
                dst[c] = minAlpha <= 0 ? std::clamp(value, lo[c], hi[c])
                                       : std::clamp(value + amount * detail, std::min(lo[c], 0.f), std::max(hi[c], 1.f));
            }
        }
    }
    return out;
}
} // namespace

int omaUpscaleWorker() try {
    std::unique_ptr<VerifiedRuntime> runtime;
    std::unique_ptr<oma::inference::Nomos> model;
    for (;;) {
        Request q;
        const auto got = std::fread(&q, 1, sizeof q, stdin);
        if (!got && std::feof(stdin)) return 0;
        if (got != sizeof q || !q.valid()) return 2;
        std::vector<float> rgba(q.inputs());
        if (std::fread(rgba.data(), sizeof(float), rgba.size(), stdin) != rgba.size() ||
            !std::all_of(rgba.begin(), rgba.end(), [](float x) { return std::isfinite(x); }))
            return 2;
        if (!model) {
            runtime = std::make_unique<VerifiedRuntime>(VerifiedRuntime::Task::Upscale);
            model = std::make_unique<oma::inference::Nomos>(*runtime->api, runtime->path, runtime->device);
        }
        auto rgb = networkInput(rgba, q.paddedWidth(), q.paddedHeight());
        const auto image = model->enlarge(q.paddedWidth(), q.paddedHeight(), rgb.data());
        const auto out = render(q, rgba, image);
        const Reply reply{magic, uint32_t(model->usingGpu())};
        if (std::fwrite(&reply, sizeof reply, 1, stdout) != 1 ||
            std::fwrite(out.data(), sizeof(float), out.size(), stdout) != out.size() || std::fflush(stdout))
            return 3;
    }
} catch (const std::exception &e) {
    std::fprintf(stderr, "upscale: %.240s\n", e.what());
    return 1;
}
