#include "projection.h"
#include "document.h"
#include "transformrows.h"
#include "api/omaprojection.h"
#include "../gpu/engine/include/oma/gpu/projectionlayer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <limits>
#include <optional>

namespace oma::core {
void compositeWithBackdrop(const DocumentState &, const Rect &, Surface &, const Surface *, std::size_t);
}

namespace {
using namespace oma::core;
using Mode = oma::gpu::ProjectionLayer;
using Clock = std::chrono::steady_clock;
constexpr double gpuAdmissionRatio = .85;

// The graphics runtime and its device belong to the interface thread. A document rendered on
// another thread sees no hooks and uses its ordinary CPU renderer.
struct Hooks {
    void *user = nullptr;
    OmaProjectionAvailable available = nullptr;
    OmaProjectionCached cached = nullptr;
    OmaProjectionRender render = nullptr;
    OmaProjectionMirror mirror = nullptr;
    OmaProjectionDrop drop = nullptr;
    OmaProjectionRead read = nullptr;
    bool enabled = true, mirroring = false, nativePrecisionRefused = false;
    uint64_t generation = 0;
    OmaProjectionStats stats{};
    OmaProjectionDeviceStats device{};
    OmaProjectionHostStats host{512ULL * 1024 * 1024, 0, 0, 0};
};
thread_local Hooks hooks;
std::atomic<uint64_t> serial{1};
uint64_t bytes(Rect r) { return uint64_t(r.w) * r.h * 16; }
double elapsed(Clock::time_point t) { return std::chrono::duration<double,std::milli>(Clock::now()-t).count(); }

void readMirrorPixels(const Surface &surface, Rect area, float *pixels) {
    if (bytes(area) < 4 * 1024 * 1024) {
        surface.read(area, pixels);
        return;
    }
    // Pack disjoint row bands before submitting the single texture upload.
    constexpr int bandHeight = 16;
    static transform::detail::RowWorkers workers(std::min(4u, std::thread::hardware_concurrency()));
    workers.run(1 + (area.h - 1) / bandHeight, [&](int band) {
        const int row = band * bandHeight;
        const Rect part{area.x, area.y + row, area.w, std::min(bandHeight, area.h - row)};
        surface.read(part, pixels + std::size_t(row) * area.w * 4);
    });
}

int blendMode(Blend mode) {
    switch (mode) {
    case Blend::Normal: return Mode::Normal;
    case Blend::Multiply: return Mode::Multiply;
    case Blend::Screen: return Mode::Screen;
    case Blend::Overlay: return Mode::Overlay;
    case Blend::Darken: return Mode::Darken;
    case Blend::Lighten: return Mode::Lighten;
    case Blend::Difference: return Mode::Difference;
    case Blend::Exclusion: return Mode::Exclusion;
    case Blend::LinearDodge: return Mode::Addition;
    case Blend::Subtract: return Mode::Subtract;
    case Blend::HardLight: return Mode::HardLight;
    default: return -1;
    }
}

template<class A, class B>
bool sameOwner(const A &a, const B &b) { return !a.owner_before(b) && !b.owner_before(a); }

struct Source {
    uint64_t identity = serial++, revision = 0;
    std::weak_ptr<const Layer> layer;
    Rect bounds;
    std::weak_ptr<const LayerMask> mask, secondMask;
    // A merged slider edit can release the preceding Layer while all of its pixels stay resident.
    // Weak tile identities distinguish edits (including a tile becoming empty) without pinning pixels.
    std::vector<std::weak_ptr<const Tile>> tiles;

    Rect changedPixels(const LayerPtr &now) const {
        if (sameOwner(layer, now)) return {};
        const Rect area = now->bounds();
        if (area.w != bounds.w || area.h != bounds.h || !sameOwner(mask, now->mask) ||
            !sameOwner(secondMask, now->secondMask) ||
            ((now->mask || now->secondMask) && (area.x != bounds.x || area.y != bounds.y))) return area;
        Rect changed;
        std::size_t i = 0;
        const auto &pixels = now->pixels;
        for (int y = 0; y < pixels.rows(); ++y) for (int x = 0; x < pixels.columns(); ++x, ++i)
            if (!sameOwner(tiles[i], pixels.tileIdentity(x,y))) changed = changed.united(pixels.tileRect(x,y));
        changed.x += area.x;
        changed.y += area.y;
        return changed;
    }

    void remember(const LayerPtr &now, uint64_t newRevision) {
        if (revision != newRevision) {
            const auto &pixels = now->pixels;
            tiles.clear();
            tiles.reserve(std::size_t(pixels.columns()) * pixels.rows());
            for (int y = 0; y < pixels.rows(); ++y) for (int x = 0; x < pixels.columns(); ++x)
                tiles.push_back(pixels.tileIdentity(x,y));
            revision = newRevision;
        }
        bounds = now->bounds();
        layer = now;
        mask = now->mask;
        secondMask = now->secondMask;
    }
};
struct Stack {
    std::vector<OmaProjectionLayer> entries;
    std::vector<LayerPtr> layers;
    bool collect(const std::vector<LayerPtr> &children, int depth = 0) {
        if (depth > 6) return false;
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            const auto &l = **it;
            if (!l.visible) continue;
            const int mode = blendMode(l.blend);
            if (mode < 0 || l.clipped || l.knockout || l.isAdjustment || l.style || l.frameStroke || l.restrictedChannels ||
                !l.blendRanges.empty() ||
                (l.isGroup && (l.mask || l.secondMask || (l.passThrough && l.blend != Blend::Normal)))) return false;
            if (entries.size() >= 64) return false;
            OmaProjectionLayer p{};
            p.mode = mode;
            p.composite_mode = Mode::NativeUnion;
            const bool weighted = l.blend == Blend::Difference || l.blend == Blend::LinearDodge;
            if (weighted && (l.opacity == 0 || (l.isGroup && l.fill != 1))) return false;
            p.opacity = float(weighted ? l.opacity : l.opacity * l.fill);
            p.fill = weighted ? float(l.fill) : 1.f;
            if (l.isGroup) {
                // Partial Pass Through Fill uses the native, backdrop-dependent child steps.
                if (l.passThrough && l.fill < 1) return false;
                p.kind = Mode::GroupBegin;
                p.pass_through = l.passThrough;
                if (l.passThrough) p.composite_mode = Mode::Replace;
                p.identity = 1;  // markers hold no source texture
                entries.push_back(p);
                layers.push_back(nullptr);
                if (!collect(l.children, depth + 1) || entries.size() >= 64) return false;
                p.kind = Mode::GroupEnd;
                entries.push_back(p);
                layers.push_back(nullptr);
            } else {
                const Rect r = l.bounds();
                if (r.empty()) continue;
                p.ext_x = r.x; p.ext_y = r.y; p.ext_w = r.w; p.ext_h = r.h;
                entries.push_back(p);
                layers.push_back(*it);
            }
        }
        return true;
    }
};

}

extern "C" {
void oma_projection_set_hooks(OmaProjectionAvailable a, OmaProjectionCached c, OmaProjectionRender r, void *user) {
    hooks.available = a; hooks.cached = c; hooks.render = r; hooks.user = user;
    hooks.generation = serial++;
    hooks.nativePrecisionRefused = false;
    hooks.mirror = nullptr; hooks.drop = nullptr; hooks.read = nullptr;
}
void oma_projection_set_device_hooks(OmaProjectionMirror mirror, OmaProjectionDrop drop, OmaProjectionRead read) {
    hooks.mirror = mirror; hooks.drop = drop; hooks.read = read;
}
void oma_projection_set_mirroring(int on) { hooks.mirroring = on != 0; }
int oma_projection_set_enabled(int on) { const bool was = hooks.enabled; hooks.enabled = on != 0; return was; }
void oma_projection_stats(OmaProjectionStats *out) { if (out) *out = hooks.stats; }
void oma_projection_reset_stats() { hooks.stats = {}; }
void oma_projection_device_stats(OmaProjectionDeviceStats *out) { if (out) *out = hooks.device; }
void oma_projection_set_host_budget(size_t size) { hooks.host.budget = size; }
void oma_projection_host_stats(OmaProjectionHostStats *out) { if (out) *out = hooks.host; }
}

namespace oma::core {
// One unchanged bottom-stack composite, held in the normal budgeted Surface tiles.
struct CpuBackdrop {
    Surface pixels;
    std::vector<std::weak_ptr<const Layer>> previous, lower;
    std::weak_ptr<const ColourEncoding> encoding;
    int width = 0, height = 0;
    unsigned builds = 0, hits = 0, invalidations = 0;
    uint64_t peak = 0;

    static uint64_t allocation(int w, int h) {
        const uint64_t tiles = ((uint64_t(w) + kTileSize - 1) / kTileSize) *
                               ((uint64_t(h) + kTileSize - 1) / kTileSize);
        constexpr uint64_t tileSize = kTileSamples * sizeof(float);
        return tiles > std::numeric_limits<uint64_t>::max() / tileSize ?
               std::numeric_limits<uint64_t>::max() : tiles * tileSize;
    }
    static bool eligible(const DocumentState &s) {
        if (s.width <= 0 || s.height <= 0 || s.compositeLevels != 0 || s.layers.size() < 3 || s.layers.size() > 64 ||
            allocation(s.width,s.height) > 128ULL * 1024 * 1024) return false;
        for (const auto &l : s.layers)
            if (l->isGroup || !l->children.empty() || l->isAdjustment || l->clipped || l->knockout ||
                l->style || l->frameStroke || l->maskShown) return false;
        return true;
    }
    void clearPixels() {
        if (!lower.empty()) ++invalidations;
        lower.clear();
        pixels = Surface();
    }
    bool matches(const DocumentState &s) const {
        if (lower.empty() || lower.size() > s.layers.size()) return false;
        for (std::size_t i = 0; i < lower.size(); ++i)
            if (!sameOwner(lower[i], s.layers[s.layers.size() - 1 - i])) return false;
        return true;
    }
    bool prepare(const DocumentState &s, Rect area) {
        if (!eligible(s)) {
            clearPixels(); previous.clear(); encoding.reset(); width = height = 0;
            return false;
        }
        if (width != s.width || height != s.height || !sameOwner(encoding, s.encoding)) {
            clearPixels(); previous.clear();
            width = s.width; height = s.height; encoding = s.encoding;
        }
        bool ready = matches(s);
        if (!ready) clearPixels();
        std::size_t common = 0;
        while (common < previous.size() && common < s.layers.size() &&
               sameOwner(previous[common], s.layers[s.layers.size() - 1 - common])) ++common;
        // A small dirty patch must not pay to draw an entire new canvas cache.
        // An already valid backdrop can serve any partial region.
        std::size_t visible = 0;
        for (std::size_t i = 0; i < common; ++i) visible += s.layers[s.layers.size()-1-i]->visible;
        if (!ready && visible >= 2 && common < s.layers.size() && area == Rect{0,0,s.width,s.height}) {
            auto bottom = s;
            bottom.layers.erase(bottom.layers.begin(), bottom.layers.end() - common);
            pixels = Surface(s.width,s.height);
            compositeInto(bottom, area, pixels);
            for (auto it = bottom.layers.rbegin(); it != bottom.layers.rend(); ++it) lower.emplace_back(*it);
            ready = true;
            ++builds;
            peak = std::max(peak, allocation(s.width,s.height));
        } else if (ready) ++hits;
        previous.clear();
        for (auto it = s.layers.rbegin(); it != s.layers.rend(); ++it) previous.emplace_back(*it);
        return ready;
    }
    ~CpuBackdrop() {
        if (std::getenv("OMA_TRACE_BACKDROP"))
            std::fprintf(stderr,"backdrop-cache: builds=%u hits=%u invalidations=%u lower=%zu peak_bytes=%llu\n",
                         builds,hits,invalidations,lower.size(),static_cast<unsigned long long>(peak));
    }
};

struct DocumentProjection::Cache {
    // A recent, validated warm GPU cost for this document and rendering work.
    // The device generation belongs to Cache; budget, region, encoding and
    // shader operations must also match before this measurement can be reused.
    struct GpuTiming {
        Rect area;
        std::weak_ptr<const ColourEncoding> encoding;
        struct Operation {
            int mode, compositeSpace, blendSpace, compositeMode, kind, passThrough, quantise, adjust;
            float opacity, fill;
            explicit Operation(const OmaProjectionLayer &p)
                : mode(p.mode), compositeSpace(p.composite_space), blendSpace(p.blend_space),
                  compositeMode(p.composite_mode), kind(p.kind), passThrough(p.pass_through),
                  quantise(p.quantise), adjust(p.adjust), opacity(p.opacity), fill(p.fill) {}
            bool operator==(const Operation &) const = default;
        };
        std::vector<Operation> operations;
        uint64_t budget = 0;
        double ms = 0;

        bool matches(const DocumentState &state, const Stack &stack, Rect region) const {
            return ms > 0 && std::isfinite(ms) && budget == hooks.host.budget && area == region &&
                   sameOwner(encoding, state.encoding) &&
                   std::equal(operations.begin(), operations.end(), stack.entries.begin(), stack.entries.end(),
                              [](const Operation &op, const OmaProjectionLayer &p) { return op == Operation(p); });
        }
        void remember(const DocumentState &state, const Stack &stack, Rect region, double cost) {
            area = region;
            encoding = state.encoding;
            operations.clear();
            operations.reserve(stack.entries.size());
            for (const auto &entry : stack.entries) operations.emplace_back(entry);
            budget = hooks.host.budget;
            ms = cost;
        }
    } gpuTiming;
    uint64_t generation = hooks.generation, device = serial++;
    std::map<int,Source> sources;
    CpuBackdrop backdrop;
    bool usedDevice = false;
    Rect mirrorBounds, pendingMirror;
    int width = 0, height = 0, entryCount = 0, admission = -1;

    bool render(Stack &stack, Rect area, std::vector<float> &out) {
        auto &entries = stack.entries;
        std::vector<uint64_t> resident(entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (auto &l = stack.layers[i]) entries[i].identity = sources[l->id].identity;
        const int status = hooks.cached(hooks.user, entries.data(), int(entries.size()), area.x,area.y,area.w,area.h,resident.data());
        if (status == OMA_PROJECTION_NATIVE_PRECISION_UNAVAILABLE) hooks.nativePrecisionRefused = true;
        if (status) return false;

        uint64_t needed = bytes(area);
        std::vector<Rect> updates(entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto &l = stack.layers[i];
            if (!l) continue;
            auto &source = sources[l->id];
            auto &p = entries[i];
            p.rgba = nullptr;
            p.upd_x = p.upd_y = p.upd_w = p.upd_h = 0;
            Rect update = l->bounds();
            if (resident[i] && resident[i] == source.revision)
                update = source.changedPixels(l);
            p.revision = update.empty() ? source.revision : serial++;
            if (!update.empty()) {
                updates[i] = update;
                needed += bytes(update);
            }
            if (needed > hooks.host.budget) return false;
        }
        hooks.host.peak = std::max(hooks.host.peak, needed);
        std::vector<std::vector<float>> uploads(entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const Rect r = updates[i];
            if (r.empty()) continue;
            auto &p = entries[i];
            uploads[i].resize(bytes(r)/sizeof(float));
            projectionSource(*stack.layers[i], r, uploads[i].data());
            for (std::size_t a = 3; a < uploads[i].size(); a += 4)
                if (!(uploads[i][a] >= 0 && uploads[i][a] <= 1)) return false;
            p.rgba = uploads[i].data();
            p.upd_x = r.x; p.upd_y = r.y; p.upd_w = r.w; p.upd_h = r.h;
        }
        out.resize(bytes(area)/sizeof(float));
        uint64_t uploaded = 0, downloaded = 0;
        if (hooks.render(hooks.user, entries.data(), int(entries.size()), area.x,area.y,area.w,area.h,out.data(),&uploaded,&downloaded)) return false;
        std::map<int, Source> used;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (const auto &l = stack.layers[i]) {
                auto &source = sources.at(l->id);
                source.remember(l, entries[i].revision);
                used.emplace(l->id, std::move(source));
            }
        }
        sources.swap(used);
        hooks.stats.uploaded += uploaded;
        hooks.stats.downloaded += downloaded;
        return true;
    }
};

DocumentProjection::DocumentProjection() = default;
DocumentProjection::~DocumentProjection() {
    if (cache && cache->usedDevice && cache->generation == hooks.generation && hooks.drop) hooks.drop(hooks.user, cache->device);
}

void DocumentProjection::invalidateMirror() {
    if (cache) {
        cache->mirrorBounds = {};
        cache->pendingMirror = {};
    }
}

bool projectionNativePrecisionRefused() { return hooks.nativePrecisionRefused; }

bool projectionDeviceAvailable() { return hooks.available && hooks.available(hooks.user); }

uint64_t DocumentProjection::deviceId() {
    if (!hooks.mirroring || !hooks.mirror || !projectionDeviceAvailable()) return 0;
    if (!cache || cache->generation != hooks.generation) cache = std::make_unique<Cache>();
    cache->usedDevice = true;
    return cache->device;
}

bool DocumentProjection::sync(const DocumentState &state, const Surface &target) {
    if (!deviceId() || !state.encoding->isLinear()) return false;
    const Rect whole{0,0,state.width,state.height};
    if (whole.empty()) return false;
    Rect area = cache->mirrorBounds == whole ? cache->pendingMirror : whole;
    while (!area.empty()) {
        if (bytes(area) > hooks.host.budget) return false;
        auto pixels = std::make_unique_for_overwrite<float[]>(bytes(area)/sizeof(float));
        readMirrorPixels(target, area, pixels.get());
        const int status = hooks.mirror(hooks.user,cache->device,whole.w,whole.h,
                                        area.x,area.y,area.w,area.h,pixels.get(),std::size_t(area.w)*16);
        if (status != 0 && status != 2) {
            invalidateMirror();
            return false;
        }
        ++hooks.device.cpu_mirrors;
        hooks.device.mirrored_pixels += uint64_t(area.w)*area.h;
        if (area == whole) ++hooks.device.fills;
        if (status == 2 && !(area == whole)) {
            // The device recreated the texture. Pixels outside this patch need a full upload.
            invalidateMirror();
            area = whole;
            continue;
        }
        cache->mirrorBounds = whole;
        cache->pendingMirror = {};
        break;
    }
    return true;
}

bool readDeviceProjection(uint64_t document, const Rect &rect, float *pixels) {
    if (!hooks.read || !document || rect.empty() || !pixels) return false;
    if (hooks.read(hooks.user, document, rect.x, rect.y, rect.w, rect.h, pixels, std::size_t(rect.w)*16)) return false;
    ++hooks.device.device_reads;
    hooks.device.device_read_pixels += uint64_t(rect.w)*rect.h;
    return true;
}

void DocumentProjection::compose(const DocumentState &state, const Rect &dirty, Surface &target) {
    const Rect whole{0,0,state.width,state.height}, area = dirty.intersected(whole);
    if (area.empty()) return;
    ++hooks.stats.validates;
    const char *setting = std::getenv("OMA_GPU_PROJECTION");
    const bool force = setting && !std::strcmp(setting, "1");
    bool rendered = false, cpuReady = false;
    bool backdropReady = false;
    bool backdropWorkDecreased = false;
    if (!force && (cache || CpuBackdrop::eligible(state))) {
        if (!cache || cache->generation != hooks.generation) cache = std::make_unique<Cache>();
        const auto oldCount = cache->backdrop.lower.size();
        backdropReady = cache->backdrop.prepare(state, area);
        // Reuse a CPU decision when its work has decreased. Losing cached
        // layers, or a prior GPU decision, still compares the new CPU path.
        const auto newCount = cache->backdrop.lower.size();
        backdropWorkDecreased = backdropReady && newCount > oldCount && cache->admission == 1;
        if (oldCount != newCount && (newCount < oldCount || cache->admission != 0)) cache->admission = -1;
    }
    auto renderCpu = [&] {
        if (backdropReady) compositeWithBackdrop(state, area, target, &cache->backdrop.pixels, cache->backdrop.lower.size());
        else compositeInto(state, area, target);
    };
    if (hooks.enabled && !hooks.nativePrecisionRefused && hooks.render && hooks.cached && hooks.available && !(setting && !std::strcmp(setting,"0")) &&
        state.compositeLevels == 0 && bytes(area) <= hooks.host.budget && (force || (bytes(area) >= 1024*1024 && state.layers.size() >= 4))) {
        Stack stack;
        bool showingMask = false;
        forEachLayer(state, [&](const Layer &l) { showingMask |= l.maskShown; });
        if (!showingMask && stack.collect(state.layers) && !stack.entries.empty() && projectionDeviceAvailable()) {
            if (!cache || cache->generation != hooks.generation) cache = std::make_unique<Cache>();
            cache->usedDevice = true;
            if (cache->width != whole.w || cache->height != whole.h || cache->entryCount != int(stack.entries.size())) {
                cache->admission = -1;
                cache->width = whole.w;
                cache->height = whole.h;
                cache->entryCount = int(stack.entries.size());
            }
            std::optional<Surface> cpuReference;
            if (!force && backdropWorkDecreased && cache->gpuTiming.matches(state, stack, area)) {
                // The new backdrop reduces CPU work without reducing the GPU
                // stack. Measure the CPU result we need anyway before paying
                // for another pair of GPU trials. Keep the same decision margin.
                const auto cpu = Clock::now();
                renderCpu();
                hooks.stats.cpu_ms = elapsed(cpu);
                cpuReady = true;
                if (cache->gpuTiming.ms >= hooks.stats.cpu_ms * gpuAdmissionRatio) {
                    cache->admission = 0;
                } else {
                    // GPU may still win. Its trial writes to target, so retain
                    // the CPU pixels for comparison and any failure/refusal.
                    cpuReference = target;
                }
            }
            if (force || cache->admission != 0) {
                std::vector<float> pixels;
                const auto start = Clock::now();
                rendered = cache->render(stack, area, pixels);
                hooks.stats.gpu_ms = elapsed(start);
                if (!rendered) cache->gpuTiming.ms = 0;
                if (rendered && !force && cache->admission < 0) {
                    // A dirty redraw normally finds resident sources and compiled shaders.
                    const auto warm = Clock::now();
                    rendered = cache->render(stack, area, pixels);
                    // Both timed paths must deliver their pixels into the document's composite.
                    if (rendered) target.write(area, pixels.data());
                    hooks.stats.gpu_ms = elapsed(warm);
                    if (!rendered) cache->gpuTiming.ms = 0;
                }
                if (rendered && !force && cache->admission < 0) {
                    if (!cpuReady) {
                        const auto cpu = Clock::now();
                        renderCpu();
                        hooks.stats.cpu_ms = elapsed(cpu);
                        cpuReady = true;
                    }
                    std::vector<float> row(std::size_t(area.w)*4);
                    double error = 0;
                    for (int y = 0; y < area.h; ++y) {
                        (cpuReference ? *cpuReference : target).read({area.x,area.y+y,area.w,1},row.data());
                        for (std::size_t i = 0; i < row.size(); ++i) {
                            const double d = std::abs(double(row[i]) - pixels[std::size_t(y)*row.size()+i]);
                            error = std::isfinite(d) ? std::max(error,d) : INFINITY;
                        }
                    }
                    hooks.stats.max_error = error;
                    cache->admission = error < .00002 && hooks.stats.gpu_ms < hooks.stats.cpu_ms * gpuAdmissionRatio;
                    rendered = cache->admission == 1;
                    if (rendered) cache->gpuTiming.remember(state, stack, area, hooks.stats.gpu_ms);
                }
                if (rendered) {
                    ++hooks.stats.gpu_blocks;
                    target.write(area, pixels.data());
                }
            }
            if (cpuReference && !rendered) target = std::move(*cpuReference);
            hooks.stats.admitted = cache->admission == 1;
        }
    }
    if (!rendered) {
        if (!cpuReady) renderCpu();
        ++hooks.stats.cpu_blocks;
    }
    if (!cache) return;
    const bool complete = area == whole;
    const bool canMirror = hooks.mirroring && hooks.mirror && state.encoding->isLinear() && cache->generation == hooks.generation;
    const bool hasBase = canMirror && cache->mirrorBounds == whole;
    if (rendered && canMirror && (complete || (hasBase && cache->pendingMirror.empty()))) {
        const int status = hooks.mirror(hooks.user,cache->device,whole.w,whole.h,area.x,area.y,area.w,area.h,nullptr,0);
        if (status == 0 || (complete && status == 2)) {
            cache->mirrorBounds = whole;
            cache->pendingMirror = {};
            ++hooks.device.gpu_mirrors;
            hooks.device.mirrored_pixels += uint64_t(area.w)*area.h;
        } else invalidateMirror();
    } else if (hasBase && !complete) {
        // CPU and GPU composition both published to target. Combine edits until a canvas needs them.
        cache->pendingMirror = cache->pendingMirror.united(area);
    } else invalidateMirror();
}
}
