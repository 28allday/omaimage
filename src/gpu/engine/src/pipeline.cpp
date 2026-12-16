#include <oma/gpu/pipeline.h>
#include "packedrgb.h"
#include "../../../common/gaussian.h"
#if OMA_GPU_WITH_VULKAN
#include <libplacebo/vulkan.h>
#include <libplacebo/dispatch.h>
#include <libplacebo/shaders/custom.h>
#endif
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <optional>
#include <set>
#include <deque>
#include <thread>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace OCIO = OCIO_NAMESPACE;
namespace oma::gpu {
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }
bool cancelled(const std::atomic_bool *flag) { return flag && flag->load(); }
std::string number(float value) { std::ostringstream out; out.imbue(std::locale::classic()); out << std::scientific << std::setprecision(9) << value; return out.str(); }
struct Operation {
    enum Kind { Colour, Matrix, Blur, Over, Pack } kind;
    OCIO::ConstProcessorRcPtr colour;
    std::array<float, 16> matrix{};
    double sigma = 0, sigmaY = 0;
    float opacity = 1;
    int right=0,bottom=0;
    bool sampled = false;
    std::shared_ptr<const Image> foreground;
};
std::vector<float> weights(float sigma) {
    if (sigma >= 1) {
        const double q = sigma >= 2.5 ? .98711*sigma-.96330
            : 3.97156-4.14554*std::sqrt(1-.26891*sigma);
        const double b0=1.57825+q*(2.44413+q*(1.4281+q*.422205));
        const double a1=q*(2.44413+q*(2*1.4281+q*3*.422205))/b0;
        const double a2=(-1.4281*q*q-3*.422205*q*q*q)/b0;
        const double a3=.422205*q*q*q/b0;
        const double gain=1-a1-a2-a3;
        const int radius=int(std::ceil(7*sigma))+8;
        const int length=radius*3+128;
        std::vector<double> impulse(size_t(length)+3,0);
        for(int i=0;i<length;++i)
            impulse[i]=gain*(i==radius)+a1*(i>=1?impulse[i-1]:0)
                +a2*(i>=2?impulse[i-2]:0)+a3*(i>=3?impulse[i-3]:0);
        for(int i=length-1;i>=0;--i)
            impulse[i]=gain*impulse[i]+a1*impulse[i+1]+a2*impulse[i+2]+a3*impulse[i+3];
        std::vector<float> result(impulse.begin(),impulse.begin()+radius*2+1);
        double sum=0;for(float v:result)sum+=v;for(float &v:result)v/=sum;
        return result;
    }
    const int length = std::max(1,int(std::ceil(6.5*sigma)) | 1);
    const int radius = length / 2;
    std::vector<float> result(size_t(radius) * 2 + 1);
    double sum = 0;
    for (int x = -radius; x <= radius; ++x) { result[x + radius] = std::exp(-0.5 * x * x / (sigma * sigma)); sum += result[x + radius]; }
    for (float &v : result) v /= sum;
    return result;
}
std::vector<std::array<float,3>> boundaryResponse(float sigma) {
    if(sigma<1)return {};
    const double q=sigma>=2.5?.98711*sigma-.96330:3.97156-4.14554*std::sqrt(1-.26891*sigma);
    const double b0=1.57825+q*(2.44413+q*(1.4281+q*.422205));
    const double a=q*(2.44413+q*(2*1.4281+q*3*.422205))/b0;
    const double b=(-1.4281*q*q-3*.422205*q*q*q)/b0,c=.422205*q*q*q/b0;
    std::array<double,3> u{1,0,0},v{0,1,0},w{0,0,1};
    std::vector<std::array<float,3>> result;
    for(int i=0;i<=int(std::ceil(7*sigma))+8;++i) {
        std::array<double,3> next;for(int j=0;j<3;++j)next[j]=a*u[j]+b*v[j]+c*w[j];
        result.push_back({float(next[0]),float(next[1]),float(next[2])});w=v;v=u;u=next;
    }
    return result;
}
void cpuBoundary(Image &image,float sigma,int axis,int limit) {
    if(limit<1)return;
    const auto response=boundaryResponse(sigma);
    const int extent=axis?image.height:image.width;
    if(response.empty() || limit<1 || limit+2>=extent)return;
    const Image original=image;
    auto sample=[&](int coordinate,int line,int channel) {
        const auto *p=original.rgba.data()+(axis?size_t(coordinate)*image.width+line:size_t(line)*image.width+coordinate)*4;
        return p[channel]*(channel<3?p[3]:1);
    };
    for(int line=0;line<(axis?image.width:image.height);++line)for(int d=0;d<int(response.size()) && d<limit;++d) {
        float values[4];const int position=limit-1-d;
        for(int c=0;c<4;++c) {
            values[c]=sample(position,line,c);
            for(int k=0;k<3;++k)values[c]+=response[d][k]*(sample(limit-1+k,line,c)-sample(limit+k,line,c));
        }
        auto *out=image.rgba.data()+(axis?size_t(position)*image.width+line:size_t(line)*image.width+position)*4;
        for(int c=0;c<3;++c)out[c]=values[3]>1e-12f?values[c]/values[3]:0;out[3]=values[3];
    }
}
void cpuBlur(Image &image, double sigmaX, double sigmaY, const std::atomic_bool *cancel,int right,int bottom,bool sampled) {
    if (sampled) {
        gaussian::blurStraight(image.rgba, image.width, image.height, sigmaX, sigmaY, true, cancel);
        return;
    }
    Image temporary(image.width, image.height);
    for (int pass = 0; pass < 2; ++pass) {
        const float sigma = pass ? sigmaY : sigmaX;
        if (sigma < 0.01f) continue;
        const auto kernel = weights(sigma); const int radius = int(kernel.size()) / 2;
        for (int y = 0; y < image.height; ++y) {
            if (cancelled(cancel)) return;
            for (int x = 0; x < image.width; ++x) {
                float sum[4] = {};
                for (int k = -radius; k <= radius; ++k) {
                    const int sx = pass ? x : std::clamp(x + k, 0, image.width - 1);
                    const int sy = pass ? std::clamp(y + k, 0, image.height - 1) : y;
                    const float *p = &image.rgba[(size_t(sy) * image.width + sx) * 4];
                    for (int c = 0; c < 4; ++c) sum[c] += p[c] * (c < 3 ? p[3] : 1) * kernel[k + radius];
                }
                float *out = &temporary.rgba[(size_t(y) * image.width + x) * 4];
                for (int c = 0; c < 3; ++c) out[c] = sum[3] > 1e-12f ? sum[c] / sum[3] : 0;
                out[3] = sum[3];
            }
        }
        image.rgba.swap(temporary.rgba);
        cpuBoundary(image,sigma,pass,pass?bottom:right);
    }
}
// The display byte: clamp to 0..1, round half up, non-finite becomes zero.
// Colour channels are clamped BEFORE coverage multiplies them, exactly as
// the application's own CPU packer has always done, so an infinite channel
// still lands on coverage and a NaN lands on zero.
int displayByte(float v) { return int(std::clamp(std::isfinite(v) ? v : 0.f, 0.f, 1.f) * 255.f + .5f); }
void packImage(const Image &image, std::vector<uint8_t> &out) {
    out.resize(size_t(image.width) * image.height * 4);
    for (size_t i = 0, n = out.size(); i < n; i += 4) {
        const float *p = image.rgba.data() + i;
        const float a = std::clamp(std::isfinite(p[3]) ? p[3] : 0.f, 0.f, 1.f);
        out[i]     = uint8_t(displayByte(std::clamp(p[2], 0.f, 1.f) * a));
        out[i + 1] = uint8_t(displayByte(std::clamp(p[1], 0.f, 1.f) * a));
        out[i + 2] = uint8_t(displayByte(std::clamp(p[0], 0.f, 1.f) * a));
        out[i + 3] = uint8_t(displayByte(a));
    }
}
bool packed(const std::vector<Operation> &ops) { return !ops.empty() && ops.back().kind == Operation::Pack; }
void cpu(Image &image, const std::vector<Operation> &ops, const std::atomic_bool *cancel) {
    for (const auto &op : ops) {
        if (cancelled(cancel)) return;
        if (op.kind == Operation::Colour) {
            OCIO::PackedImageDesc desc(image.rgba.data(), image.width, image.height, 3, OCIO::BIT_DEPTH_F32, sizeof(float), 4 * sizeof(float), size_t(image.width) * 16);
            op.colour->getDefaultCPUProcessor()->apply(desc);
        } else if (op.kind == Operation::Blur) cpuBlur(image, op.sigma, op.sigmaY, cancel,op.right,op.bottom,op.sampled);
        else if (op.kind == Operation::Pack) continue;   // packed after the last operation, see run()
        else for (size_t i = 0; i < image.rgba.size(); i += 4) {
            if ((i & 16383) == 0 && cancelled(cancel)) return;
            float *p = image.rgba.data() + i;
            if (op.kind == Operation::Matrix) {
                const float r = p[0], g = p[1], b = p[2];
                for (int c = 0; c < 3; ++c) p[c] = op.matrix[c*4] * r + op.matrix[c*4+1] * g + op.matrix[c*4+2] * b + op.matrix[c*4+3];
            } else {
                const float *f = op.foreground->rgba.data() + i;
                const float a = std::clamp(f[3] * op.opacity, 0.f, 1.f), back = p[3] * (1 - a), result = a + back;
                for (int c = 0; c < 3; ++c) p[c] = result > 1e-12f ? (f[c] * a + p[c] * back) / result : 0;
                p[3] = result;
            }
        }
    }
}
}
Image::Image(int w, int h) : width(w), height(h) {
    if (w <= 0 || h <= 0 || uint64_t(w) * h > (1ULL << 28)) throw std::invalid_argument("Invalid image dimensions");
    rgba.resize(size_t(w) * h * 4);
}
bool ImageView::valid() const {
    return width > 0 && height > 0 && uint64_t(width) * height <= (1ULL << 28)
        && pixels && rowBytes >= size_t(width) * 16 && rowBytes % sizeof(float) == 0
        && rowBytes <= SIZE_MAX / size_t(height);
}
bool Image::valid() const { return view().valid() && rgba.size() == size_t(width) * height * 4; }
ImageView Image::view() const { return {width, height, rgba.data(), size_t(std::max(0, width)) * 16}; }
struct Pipeline::State { std::vector<Operation> operations; };
Pipeline::Pipeline() : state_(std::make_shared<State>()) {}
Pipeline &Pipeline::colour(OCIO::ConstProcessorRcPtr processor) {
    if (!processor) throw std::invalid_argument("Missing colour processor");
    if (!state_->operations.empty() && state_->operations.back().kind == Operation::Pack) throw std::invalid_argument("packDisplay must be the last operation");
    if (!state_.unique()) state_ = std::make_shared<State>(*state_);
    Operation op{}; op.kind = Operation::Colour; op.colour = std::move(processor); state_->operations.push_back(std::move(op)); return *this;
}
Pipeline &Pipeline::matrix(const std::array<float, 16> &matrix) {
    if (!std::all_of(matrix.begin(), matrix.end(), [](float x) { return std::isfinite(x); })) throw std::invalid_argument("Invalid matrix");
    if (matrix[12] != 0 || matrix[13] != 0 || matrix[14] != 0 || matrix[15] != 1) throw std::invalid_argument("Matrix must preserve coverage alpha");
    if (!state_->operations.empty() && state_->operations.back().kind == Operation::Pack) throw std::invalid_argument("packDisplay must be the last operation");
    if (!state_.unique()) state_ = std::make_shared<State>(*state_);
    Operation op{}; op.kind = Operation::Matrix; op.matrix = matrix; state_->operations.push_back(std::move(op)); return *this;
}
Pipeline &Pipeline::exposure(float stops) {
    if (!std::isfinite(stops) || std::abs(stops) > 24) throw std::invalid_argument("Invalid exposure");
    const float gain = std::exp2(stops); return matrix({gain,0,0,0, 0,gain,0,0, 0,0,gain,0, 0,0,0,1});
}
Pipeline &Pipeline::gaussianBlur(float sigma) { return gaussianBlur(sigma, sigma); }
Pipeline &Pipeline::gaussianBlur(float sigmaX, float sigmaY) {
    for (float sigma : {sigmaX, sigmaY})
        if (!std::isfinite(sigma) || sigma < 0 || sigma > 32) throw std::invalid_argument("Blur sigma must be between 0 and 32");
    if (sigmaX < 0.01f && sigmaY < 0.01f) return *this;
    if (!state_->operations.empty() && state_->operations.back().kind == Operation::Pack) throw std::invalid_argument("packDisplay must be the last operation");
    if (!state_.unique()) state_ = std::make_shared<State>(*state_);
    Operation op{}; op.kind = Operation::Blur; op.sigma = sigmaX; op.sigmaY = sigmaY; state_->operations.push_back(std::move(op)); return *this;
}
Pipeline &Pipeline::sampledGaussianBlur(float sigmaX, float sigmaY) {
    if (sigmaX >= 0 && sigmaY >= 0 && sigmaX < .01f && sigmaY < .01f) return *this;
    return sampledGaussianBlurExact(sigmaX, sigmaY);
}
Pipeline &Pipeline::sampledGaussianBlurExact(double sigmaX, double sigmaY) {
    for (double sigma : {sigmaX, sigmaY})
        if (!std::isfinite(sigma) || sigma < 0 || sigma > 32) throw std::invalid_argument("Blur sigma must be between 0 and 32");
    if (!gaussian::radius(sigmaX) && !gaussian::radius(sigmaY)) return *this;
    if (!state_->operations.empty() && state_->operations.back().kind == Operation::Pack)
        throw std::invalid_argument("packDisplay must be the last operation");
    if (!state_.unique()) state_ = std::make_shared<State>(*state_);
    Operation op{};
    op.kind = Operation::Blur;
    op.sampled = true;
    op.sigma = sigmaX;
    op.sigmaY = sigmaY;
    state_->operations.push_back(std::move(op));
    return *this;
}
Pipeline &Pipeline::packDisplay() {
    if (!state_->operations.empty() && state_->operations.back().kind == Operation::Pack) throw std::invalid_argument("packDisplay must be the last operation");
    if (!state_.unique()) state_ = std::make_shared<State>(*state_);
    Operation op{}; op.kind = Operation::Pack; state_->operations.push_back(std::move(op)); return *this;
}
Pipeline &Pipeline::geglGaussianBlur(float sigmaX,float sigmaY,int right,int bottom) {
    if(right<1 || bottom<1)throw std::invalid_argument("Invalid finite blur extent");
    gaussianBlur(sigmaX,sigmaY);
    if(sigmaX<.01f && sigmaY<.01f)return *this;
    auto &op=state_->operations.back();op.right=right;op.bottom=bottom;return *this;
}
Pipeline &Pipeline::over(std::shared_ptr<const Image> foreground, float opacity) {
    if (!foreground || !foreground->valid() || !std::isfinite(opacity) || opacity < 0 || opacity > 1) throw std::invalid_argument("Invalid composite");
    if (!state_->operations.empty() && state_->operations.back().kind == Operation::Pack) throw std::invalid_argument("packDisplay must be the last operation");
    if (!state_.unique()) state_ = std::make_shared<State>(*state_);
    Operation op{}; op.kind = Operation::Over; op.foreground = std::move(foreground); op.opacity = opacity; state_->operations.push_back(std::move(op)); return *this;
}

struct Context::State {
    std::mutex mutex;
    Capabilities caps;
    Options options;
    bool attempted = false, failed = false;
    std::map<std::string, bool> admitted;
    std::deque<std::string> admittedOrder;   // oldest verdict first: evicted one at a time, never wiped wholesale
    explicit State(Options o) : options(std::move(o)) {}
    const char *precisionRefusal(const std::vector<Operation> &ops) const {
        if (!caps.exactSampledGaussian && std::any_of(ops.begin(), ops.end(), [](const Operation &op) { return op.sampled; }))
            return "Sampled Gaussian requires Float64 and Float32/64 preservation controls";
        return nullptr;
    }
#if OMA_GPU_WITH_VULKAN
    pl_log log = nullptr;
    pl_vulkan vk = nullptr;
    pl_dispatch dispatch = nullptr;
    pl_tex pool[2] = {};
    pl_tex packPool = nullptr;        // 8-bit BGRA target of packDisplay
    pl_tex foregroundPool = nullptr;
    std::shared_ptr<const Image> foregroundSource;
    std::mutex logMutex;
    std::string logError;
    std::string lastError() { std::lock_guard lock(logMutex); return logError; }
    struct Lut {
        pl_gpu gpu; pl_tex texture; uint64_t bytes; std::string name; pl_tex_sample_mode sampling;
        ~Lut() { pl_tex_destroy(gpu, &texture); }
    };
    struct Shader { std::string text, function; std::vector<std::shared_ptr<Lut>> luts; };
    std::map<std::string, Shader> colours;
    ~State() {
        colours.clear();
        if (vk) { pl_tex_destroy(vk->gpu, &pool[0]); pl_tex_destroy(vk->gpu, &pool[1]); pl_tex_destroy(vk->gpu, &packPool); pl_tex_destroy(vk->gpu, &foregroundPool); }
        pl_dispatch_destroy(&dispatch); if (options.vulkan) vk = nullptr; else pl_vulkan_destroy(&vk); pl_log_destroy(&log);
    }
    void initialise() {
        if (attempted) return;
        attempted = true;
        pl_log_params lp{};
        lp.log_level = PL_LOG_ERR; lp.log_priv = this;
        lp.log_cb = [](void *p, pl_log_level, const char *message) { auto &s = *static_cast<State *>(p); std::lock_guard lock(s.logMutex); s.logError = message; };
        log = pl_log_create(PL_API_VER, &lp);
        auto params = pl_vulkan_default_params;
        params.allow_software = false;
        auto extraFeatures = pl_vulkan_recommended_features;
        extraFeatures.features.shaderFloat64 = VK_TRUE;
        params.features = &extraFeatures;
        if (!options.deviceName.empty()) params.device_name = options.deviceName.c_str();
        vk = options.vulkan ? static_cast<pl_vulkan>(options.vulkan) : pl_vulkan_create(log, &params);
        if (!vk) { caps.reason = lastError().empty() ? "No suitable Vulkan device" : lastError(); return; }
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(vk->phys_device, &properties);
        caps.device = properties.deviceName; caps.vendorId = properties.vendorID; caps.deviceId = properties.deviceID; caps.apiVersion = properties.apiVersion;
        caps.maxTextureSize = vk->gpu->limits.max_tex_2d_dim;
        if (vk->features && vk->features->features.shaderFloat64 && properties.apiVersion >= VK_API_VERSION_1_2) {
            VkPhysicalDeviceFloatControlsProperties controls{};
            controls.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES;
            VkPhysicalDeviceProperties2 props{};
            props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            props.pNext = &controls;
            vkGetPhysicalDeviceProperties2(vk->phys_device, &props);
            caps.exactSampledGaussian = controls.shaderDenormPreserveFloat32 && controls.shaderSignedZeroInfNanPreserveFloat32 &&
                controls.shaderRoundingModeRTEFloat32 && controls.shaderDenormPreserveFloat64 &&
                controls.shaderSignedZeroInfNanPreserveFloat64 && controls.shaderRoundingModeRTEFloat64;
        }
        const auto fmt = pl_find_fmt(vk->gpu, PL_FMT_FLOAT, 4, 32, 32, static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE | PL_FMT_CAP_STORABLE | PL_FMT_CAP_RENDERABLE | PL_FMT_CAP_HOST_READABLE));
        if (!fmt || !vk->gpu->glsl.compute) { caps.reason = "Vulkan device lacks float32 compute images"; return; }
        dispatch = pl_dispatch_create(log, vk->gpu);
        caps.vulkan = dispatch != nullptr;
        if (!caps.vulkan) caps.reason = "Cannot create Vulkan shader dispatcher";
    }
    std::shared_ptr<Lut> texture(const char *name, const float *data, unsigned w, unsigned h, unsigned d, int channels, OCIO::Interpolation interpolation) {
        const auto fmt = pl_find_fmt(vk->gpu, PL_FMT_FLOAT, channels == 1 ? 1 : 4, 32, 32, static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE | PL_FMT_CAP_LINEAR));
        if (!fmt || !data || uint64_t(w) * std::max(1u,h) * std::max(1u,d) * (channels == 1 ? 4 : 16) > options.memoryBudgetBytes / 4 || w > 65536 || h > 65536 || d > 256 || uint64_t(w) * std::max(1u,h) * std::max(1u,d) > (1ULL << 24)) throw std::runtime_error("Unsupported OCIO LUT resource");
        std::vector<float> rgba;
        if (channels == 3) {
            const size_t count = size_t(w) * std::max(1u,h) * std::max(1u,d);
            rgba.resize(count * 4);
            for (size_t i = 0; i < count; ++i) { std::memcpy(rgba.data() + 4*i, data + 3*i, 12); rgba[4*i+3] = 1; }
            data = rgba.data();
        }
        pl_tex_params tp{}; tp.w = w; tp.h = h; tp.d = d; tp.format = fmt; tp.sampleable = true; tp.initial_data = data;
        pl_tex tex = pl_tex_create(vk->gpu, &tp);
        if (!tex) throw std::runtime_error("Cannot upload OCIO LUT");
        return std::shared_ptr<Lut>(new Lut{vk->gpu, tex, uint64_t(w) * std::max(1u,h) * std::max(1u,d) * (channels == 1 ? 4 : 16), name, interpolation == OCIO::INTERP_NEAREST ? PL_TEX_SAMPLE_NEAREST : PL_TEX_SAMPLE_LINEAR});
    }
    const Shader &colourShader(const OCIO::ConstProcessorRcPtr &processor) {
        const std::string key = processor->getCacheID();
        if (const auto found = colours.find(key); found != colours.end()) return found->second;
        auto desc = OCIO::GpuShaderDesc::CreateShaderDesc();
        desc->setLanguage(OCIO::GPU_LANGUAGE_GLSL_4_0);
        desc->setAllowTexture1D(false); desc->setFunctionName("oma_colour"); desc->setResourcePrefix("oma_ocio_");
        processor->getDefaultGPUProcessor()->extractGpuShaderInfo(desc);
        if (desc->getNumUniforms()) throw std::runtime_error("Dynamic OCIO uniforms require the CPU path");
        Shader shader; shader.function = "oma_colour";
        // libplacebo assigns Vulkan descriptors and generates SPIR-V. OCIO
        // supplies the colour mathematics; declarations are supplied below.
        shader.text = std::regex_replace(std::string(desc->getShaderText()), std::regex("uniform\\s+sampler[123]D\\s+[A-Za-z0-9_]+\\s*;"), "");
        for (unsigned i = 0; i < desc->getNumTextures(); ++i) {
            const char *tex = nullptr, *sampler = nullptr; unsigned w = 0, h = 0;
            OCIO::GpuShaderCreator::TextureType channels; OCIO::GpuShaderCreator::TextureDimensions dimensions; OCIO::Interpolation interpolation;
            desc->getTexture(i, tex, sampler, w, h, channels, dimensions, interpolation);
            const float *values = nullptr; desc->getTextureValues(i, values);
            shader.luts.push_back(texture(sampler, values, w, h, 0, channels == OCIO::GpuShaderCreator::TEXTURE_RED_CHANNEL ? 1 : 3, interpolation));
        }
        for (unsigned i = 0; i < desc->getNum3DTextures(); ++i) {
            const char *tex = nullptr, *sampler = nullptr; unsigned edge = 0; OCIO::Interpolation interpolation;
            desc->get3DTexture(i, tex, sampler, edge, interpolation);
            const float *values = nullptr; desc->get3DTextureValues(i, values);
            shader.luts.push_back(texture(sampler, values, edge, edge, edge, 3, interpolation));
        }
        uint64_t bytes = 0;
        for (const auto &lut : shader.luts) bytes += lut->bytes;
        if (bytes > options.memoryBudgetBytes / 4) throw std::runtime_error("OCIO LUT exceeds GPU memory budget");
        for (const auto &entry : colours) for (const auto &lut : entry.second.luts) bytes += lut->bytes;
        if (colours.size() >= 16 || bytes > options.memoryBudgetBytes / 4) colours.clear();
        return colours.emplace(key, std::move(shader)).first->second;
    }
    static pl_shader_desc sampled(const char *name, pl_tex tex, pl_tex_sample_mode sampling = PL_TEX_SAMPLE_NEAREST) {
        pl_shader_desc desc{}; desc.desc.name = name; desc.desc.type = PL_DESC_SAMPLED_TEX;
        desc.binding.object = tex; desc.binding.sample_mode = sampling; desc.binding.address_mode = PL_TEX_ADDRESS_CLAMP;
        return desc;
    }
    void pass(pl_tex from, pl_tex to, const std::string &body, const Shader *shader = nullptr,
              pl_tex foreground = nullptr, const std::vector<pl_shader_var> &variables = {}) {
        std::vector<pl_shader_desc> descriptors{sampled("oma_input", from)};
        if (shader) for (const auto &lut : shader->luts) descriptors.push_back(sampled(lut->name.c_str(), lut->texture, lut->sampling));
        if (foreground) descriptors.push_back(sampled("oma_foreground", foreground));
        pl_shader sh = pl_dispatch_begin(dispatch);
        pl_custom_shader params{};
        params.header = shader ? shader->text.c_str() : nullptr; params.body = body.c_str();
        params.input = PL_SHADER_SIG_NONE; params.output = PL_SHADER_SIG_COLOR; params.compute = true;
        params.compute_group_size[0] = 16; params.compute_group_size[1] = 16;
        params.descriptors = descriptors.data(); params.num_descriptors = descriptors.size();
        params.variables = variables.data(); params.num_variables = int(variables.size());
        if (!pl_shader_custom(sh, &params)) { pl_dispatch_abort(dispatch, &sh); throw std::runtime_error("Vulkan shader construction failed"); }
        pl_dispatch_params dp{}; dp.shader = &sh; dp.target = to;
        if (!pl_dispatch_finish(dispatch, &dp)) throw std::runtime_error(lastError().empty() ? "Vulkan shader dispatch failed" : lastError());
    }
    bool gpu(ImageView input, const std::vector<Operation> &ops, Result &stats, const std::atomic_bool *cancel) {
        if (const char *reason = precisionRefusal(ops)) throw std::runtime_error(reason);
        const bool trace = std::getenv("OMA_TRACE_BLUR") && ops.size() == 1 && ops.front().kind == Operation::Blur;
        auto stamp = trace ? Clock::now() : Clock::time_point{};
        const auto lap = [&]() { if (!trace) return 0.; const auto now=Clock::now(); const double ms=std::chrono::duration<double,std::milli>(now-stamp).count(); stamp=now; return ms; };
        const uint64_t imageBytes = uint64_t(input.width) * input.height * 16;
        // Two resident intermediates, upload/download staging and composite.
        // Reserve the remaining quarter for cached colour LUTs.
        if (imageBytes > options.memoryBudgetBytes / 8 || input.width > caps.maxTextureSize || input.height > caps.maxTextureSize)
            throw std::runtime_error("Image exceeds GPU memory or texture budget");
        const auto fmt = pl_find_fmt(vk->gpu, PL_FMT_FLOAT, 4, 32, 32, static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE | PL_FMT_CAP_STORABLE | PL_FMT_CAP_RENDERABLE | PL_FMT_CAP_HOST_READABLE));
        pl_tex_params tp{}; tp.w = input.width; tp.h = input.height; tp.format = fmt;
        tp.sampleable = tp.storable = tp.renderable = tp.host_readable = tp.host_writable = true;
        for (auto &tex : pool) {
            if (!tex || tex->params.w != tp.w || tex->params.h != tp.h) ++stats.imageAllocations;
            if (!pl_tex_recreate(vk->gpu, &tex, &tp)) throw std::runtime_error("Vulkan image allocation failed");
        }
        pl_dispatch_reset_frame(dispatch);
        const double poolMs=lap();
        pl_tex_transfer_params upload{}; upload.tex = pool[0]; upload.ptr = const_cast<float *>(input.pixels); upload.row_pitch = input.rowBytes;
        if (!pl_tex_upload(vk->gpu, &upload)) throw std::runtime_error("Vulkan image upload failed");
        stats.uploadedBytes += imageBytes;
        const double uploadMs=lap();
        int current = 0;
        const std::string sample = "ivec2 pos=ivec2(gl_GlobalInvocationID.xy); vec4 source=texelFetch(oma_input,pos,0);\n";
        for (const auto &op : ops) {
            if (cancelled(cancel)) return false;
            if (op.kind == Operation::Pack) {
                // The last operation: pack into an 8-bit target and read that
                // back, a quarter of the float download. Same byte as the CPU
                // reference: clamp, coverage, round half up, non-finite to 0.
                const auto fmt8 = pl_find_fmt(vk->gpu, PL_FMT_UNORM, 4, 8, 8, static_cast<pl_fmt_caps>(PL_FMT_CAP_STORABLE | PL_FMT_CAP_RENDERABLE | PL_FMT_CAP_HOST_READABLE));
                if (!fmt8) throw std::runtime_error("Vulkan device lacks 8-bit storage images");
                pl_tex_params pp{}; pp.w = input.width; pp.h = input.height; pp.format = fmt8;
                pp.storable = pp.renderable = pp.host_readable = true;
                if (!packPool || packPool->params.w != pp.w || packPool->params.h != pp.h) ++stats.imageAllocations;
                if (!pl_tex_recreate(vk->gpu, &packPool, &pp)) throw std::runtime_error("Vulkan pack allocation failed");
                pass(pool[current], packPool, sample +
                     "vec3 c=mix(clamp(source.rgb,0.0,1.0),vec3(0.0),vec3(isnan(source.rgb)));\n"
                     "float a=(isnan(source.a)||isinf(source.a)) ? 0.0 : clamp(source.a,0.0,1.0);\n"
                     "vec4 v=vec4(c.b*a,c.g*a,c.r*a,a);\n"
                     "color=floor(v*255.0+0.5)/255.0;");
                stats.bytes.resize(size_t(input.width) * input.height * 4);
                pl_tex_transfer_params download{}; download.tex = packPool; download.ptr = stats.bytes.data();
                if (!pl_tex_download(vk->gpu, &download)) throw std::runtime_error("Vulkan pack download failed");
                stats.downloadedBytes += stats.bytes.size();
                stats.packed = true;
                return true;
            }
            if (op.kind == Operation::Blur) {
                if (op.sampled) {
                    Shader exactHeader;
                    // Request denormal preservation, signed-zero/Inf/NaN preservation and
                    // round-to-nearest-even at both widths via SPV_KHR_float_controls.
                    exactHeader.text = R"(#extension GL_ARB_gpu_shader_fp64 : require
#extension GL_EXT_spirv_intrinsics : require
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4464], 4459, 32);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4466], 4461, 32);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4467], 4462, 32);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4464], 4459, 64);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4466], 4461, 64);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4467], 4462, 64);
float exactBlurQuotient(float numerator,float denominator) {
    uint nb=floatBitsToUint(numerator), db=floatBitsToUint(denominator);
    uint sign=(nb^db)&0x80000000u;
    nb&=0x7fffffffu;db&=0x7fffffffu;
    if(db==0u || nb>=0x7f800000u || db>=0x7f800000u)return numerator/denominator;
    // Division by either sign of one changes only the sign of a finite value.
    // Preserve subnormals and signed zero without entering the quotient loop.
    if(db==0x3f800000u)return uintBitsToFloat(sign|nb);
    if(nb==0u)return uintBitsToFloat(sign);
    int ne=int(nb>>23)-127,de=int(db>>23)-127;
    uint nm=(nb&0x7fffffu)|0x800000u,dm=(db&0x7fffffu)|0x800000u;
    if((nb>>23)==0u) {nm=nb;int shift=23-findMSB(nm);nm<<=shift;ne=-126-shift;}
    if((db>>23)==0u) {dm=db;int shift=23-findMSB(dm);dm<<=shift;de=-126-shift;}
    int exponent=ne-de;
    if(nm<dm) {nm<<=1;--exponent;}
    uint remainder=nm-dm;
    if(exponent>127)return uintBitsToFloat(sign|0x7f800000u);
    if(exponent< -150)return uintBitsToFloat(sign);
    if(exponent== -150)return uintBitsToFloat(sign|(remainder!=0u?1u:0u));
    int digits=exponent< -126?exponent+149:23;
    uint significand=1u;
    for(int bit=0;bit<digits;++bit) {
        remainder<<=1;significand<<=1;
        if(remainder>=dm) {remainder-=dm;significand|=1u;}
    }
    uint twice=remainder<<1;
    if(twice>dm || (twice==dm && (significand&1u)!=0u))++significand;
    if(exponent< -126)return uintBitsToFloat(sign|significand);
    if(significand==0x1000000u) {significand>>=1;++exponent;}
    if(exponent>127)return uintBitsToFloat(sign|0x7f800000u);
    return uintBitsToFloat(sign|(uint(exponent+127)<<23)|(significand&0x7fffffu));
}
float exactBlurProduct(float left,float right) {
    precise float product=left*right;
    if((floatBitsToUint(product)&0x7fffffffu)==0u &&
       (floatBitsToUint(left)&0x7fffffffu)!=0u &&
       (floatBitsToUint(right)&0x7fffffffu)!=0u) {
        // A 24-bit by 24-bit significand product fits exactly in Float64.
        // Recompute a possible flushed tiny result, then round once to Float32.
        precise double wide=double(left)*double(right);
        return float(wide);
    }
    return product;
}
)";
                    for (int axis = 0; axis < 2; ++axis) {
                        const double sigma = axis ? op.sigmaY : op.sigma;
                        const int radius = gaussian::radius(sigma);
                        if (!radius) continue;
                        const auto kernel = gaussian::weights(sigma, radius);
                        // A fixed uniform size allows both axes and all slider values to reuse shaders.
                        std::array<std::array<uint32_t, 2>, 193> encodedWeights{};
                        if (kernel.size() > encodedWeights.size())
                            throw std::runtime_error("Sampled Gaussian kernel exceeds supported radius");
                        for (size_t k = 0; k < kernel.size(); ++k) {
                            uint64_t bits;
                            std::memcpy(&bits, &kernel[k], sizeof(bits));
                            encodedWeights[k] = {uint32_t(bits), uint32_t(bits >> 32)};
                        }
                        auto weightVar = pl_var_uint("oma_blur_weights64");
                        weightVar.dim_v = 2;
                        weightVar.dim_a = int(encodedWeights.size());
                        std::vector<pl_shader_var> vars{{weightVar,encodedWeights.data(),true},{pl_var_int("oma_blur_radius"),&radius,true}};
                        const bool incoming=axis==1 && gaussian::radius(op.sigma)>0;
                        const bool keep=axis==0 && gaussian::radius(op.sigmaY)>0;
                        std::string body="ivec2 pos=ivec2(gl_GlobalInvocationID.xy); ivec2 size=textureSize(oma_input,0); precise dvec4 total=dvec4(0.0);\n"
                            "for(int k=-oma_blur_radius;k<=oma_blur_radius;++k) {\n"
                            "vec4 p=texelFetch(oma_input,clamp(pos+ivec2("+std::string(axis?"0,k":"k,0")+"),ivec2(0),size-1),0);\n"
                            "precise vec4 sampleValue="+std::string(incoming?"p":"(p.a==1.0 ? p : vec4(exactBlurProduct(p.r,p.a),exactBlurProduct(p.g,p.a),exactBlurProduct(p.b,p.a),p.a))")+";\n"
                            "precise dvec4 term=dvec4(sampleValue)*packDouble2x32(oma_blur_weights64[k+oma_blur_radius]); total=total+term; }\n"
                            "precise vec4 sum=vec4(total);\n";
                        body+=keep?"color=sum;":"color=vec4(sum.a>0.0 ? vec3(exactBlurQuotient(sum.r,sum.a),exactBlurQuotient(sum.g,sum.a),exactBlurQuotient(sum.b,sum.a)) : vec3(0.0),sum.a);";
                        pass(pool[current], pool[1-current], body, &exactHeader, nullptr, vars);
                        current = 1-current;
                        if (cancelled(cancel)) return false;
                    }
                    continue;
                }
                for (int axis = 0; axis < 2; ++axis) {
                    const float sigma = axis ? op.sigmaY : op.sigma;
                    if (sigma < 0.01f) continue;
                    const auto kernel = weights(sigma); const int radius = int(kernel.size()) / 2;
                    std::string body = "ivec2 pos=ivec2(gl_GlobalInvocationID.xy); ivec2 size=textureSize(oma_input,0); vec4 sum=vec4(0.0); vec4 p;\n";
                    for (int k = -radius; k <= radius; ++k) {
                        body += "p=texelFetch(oma_input,clamp(pos+ivec2(" + std::to_string(axis ? 0 : k) + "," +
                                std::to_string(axis ? k : 0) + "),ivec2(0),size-1),0); sum+=vec4(p.rgb*p.a,p.a)*" + number(kernel[k+radius]) + ";\n";
                    }
                    body += "color=vec4(sum.a>1e-12 ? sum.rgb/sum.a : vec3(0.0),sum.a);";
                    pass(pool[current], pool[1-current], body);
                    current = 1-current;
                    const int limit=axis?op.bottom:op.right,extent=axis?input.height:input.width;
                    const auto response=boundaryResponse(sigma);
                    if(limit>0 && limit+2<extent && !response.empty()) {
                        // GEGL seeds its reverse recurrence with the last
                        // filtered pixel and the following two. Recover the
                        // resulting homogeneous correction from four already
                        // convolved pixels, retaining its finite-edge result.
                        std::string correction=sample+"color=source; int d="+std::to_string(limit-1)+"-pos."+(axis?"y":"x")+";\n";
                        correction+="if(d>=0 && d<"+std::to_string(response.size())+") { const vec3 responses["+std::to_string(response.size())+"]=vec3[](";
                        for(size_t i=0;i<response.size();++i) {if(i)correction+=",";const auto &r=response[i];correction+="vec3("+number(r[0])+","+number(r[1])+","+number(r[2])+")";}
                        correction+="); vec4 v=vec4(source.rgb*source.a,source.a); vec4 p[4];\n";
                        for(int k=0;k<4;++k)correction+="p["+std::to_string(k)+"]=texelFetch(oma_input,ivec2("+(axis?"pos.x":std::to_string(limit-1+k))+","+(axis?std::to_string(limit-1+k):"pos.y")+"),0); p["+std::to_string(k)+"].rgb*=p["+std::to_string(k)+"].a;\n";
                        correction+="v+=(p[0]-p[1])*responses[d].x+(p[1]-p[2])*responses[d].y+(p[2]-p[3])*responses[d].z; color=vec4(v.a>1e-12 ? v.rgb/v.a : vec3(0),v.a); }";
                        pass(pool[current],pool[1-current],correction);current=1-current;
                    }
                    if (cancelled(cancel)) return false;
                }
            } else if (op.kind == Operation::Colour) {
                const auto &shader = colourShader(op.colour);
                pass(pool[current], pool[1-current], sample + "color=oma_colour(vec4(source.rgb," +
                     packedRgbAlpha + ")); color.a=source.a;", &shader);
                current = 1-current;
            } else if (op.kind == Operation::Matrix) {
                std::string body = sample;
                for (int c = 0; c < 3; ++c) body += "color[" + std::to_string(c) + "]=dot(vec4(source.rgb,1.0),vec4(" + number(op.matrix[c*4]) + "," + number(op.matrix[c*4+1]) + "," + number(op.matrix[c*4+2]) + "," + number(op.matrix[c*4+3]) + "));\n";
                pass(pool[current], pool[1-current], body + "color.a=source.a;"); current = 1-current;
            } else {
                if (foregroundSource != op.foreground) {
                    auto fp = tp; fp.storable = fp.renderable = fp.host_readable = false;
                    if (!foregroundPool || foregroundPool->params.w != fp.w || foregroundPool->params.h != fp.h) ++stats.imageAllocations;
                    if (!pl_tex_recreate(vk->gpu, &foregroundPool, &fp)) throw std::runtime_error("Vulkan composite allocation failed");
                    pl_tex_transfer_params transfer{}; transfer.tex = foregroundPool; transfer.ptr = const_cast<float *>(op.foreground->rgba.data());
                    if (!pl_tex_upload(vk->gpu, &transfer)) throw std::runtime_error("Vulkan composite upload failed");
                    stats.uploadedBytes += op.foreground->rgba.size() * sizeof(float);
                    foregroundSource = op.foreground;
                }
                pass(pool[current], pool[1-current], sample + "vec4 f=texelFetch(oma_foreground,pos,0); float a=clamp(f.a*" + number(op.opacity) + ",0.0,1.0); float back=source.a*(1.0-a); float alpha=a+back; color=vec4(alpha>1e-12 ? (f.rgb*a+source.rgb*back)/alpha : vec3(0.0),alpha);", nullptr, foregroundPool);
                current = 1-current;
            }
        }
        const double dispatchMs=lap();
        auto &output=stats.image;
        output.width=input.width;output.height=input.height;
        output.rgba.resize(size_t(input.width)*input.height*4);
        const double allocateMs=lap();
        pl_tex_transfer_params download{}; download.tex = pool[current]; download.ptr = output.rgba.data();
        if (!pl_tex_download(vk->gpu, &download)) throw std::runtime_error("Vulkan image download failed");
        if(trace) std::fprintf(stderr,"blur-device: sigma=%.3f size=%dx%d pool=%.3f upload=%.3f dispatch=%.3f allocate=%.3f readback_wait=%.3f ms\n",
                              ops.front().sigma,input.width,input.height,poolMs,uploadMs,dispatchMs,allocateMs,lap());
        stats.downloadedBytes += output.rgba.size() * sizeof(float);
        return true;
    }
#else
    void initialise() { attempted = true; caps.reason = "Built with CPU processing only"; }
#endif
    static std::string key(ImageView image, const std::vector<Operation> &ops) {
        std::ostringstream out; out.imbue(std::locale::classic()); out << std::hexfloat << image.width << 'x' << image.height << ':';
        for (const auto &op : ops) {
            out << op.kind << ':' << op.sigma << ':' << op.sigmaY << ':' << number(op.opacity);
            out << ':' << op.right << ':' << op.bottom << ':' << op.sampled;
            if (op.colour) out << op.colour->getCacheID();
            if (op.kind == Operation::Matrix) for (float v : op.matrix) out << number(v);
        }
        return out.str();
    }
    Result run(ImageView input, const std::vector<Operation> &ops, Preference preference, const std::atomic_bool *cancel, Image storage = {}) {
        const auto start = Clock::now(); Result result;
        if (!input.valid()) throw std::invalid_argument("Invalid input image");
        for (const auto &op : ops) if (op.foreground && (!op.foreground->valid() || op.foreground->width != input.width || op.foreground->height != input.height)) throw std::invalid_argument("Composite dimensions differ");
        if (cancelled(cancel)) { result.cancelled = true; return result; }
        const bool wantsBytes = packed(ops);
        if(!wantsBytes)result.image=std::move(storage);
        const auto admission = admitted.find(key(input, ops));
        const bool requested = preference == Preference::Vulkan || preference == Preference::VulkanOnly ||
                               (preference == Preference::Automatic && admission != admitted.end() && admission->second);
        if (requested) {
            initialise();
#if OMA_GPU_WITH_VULKAN
            if (caps.vulkan && !failed) {
                try { result.usedVulkan = gpu(input, ops, result, cancel) && (wantsBytes ? !result.bytes.empty() : result.image.valid()); }
                catch (const std::exception &e) {
                    failed = pl_gpu_is_failed(vk->gpu);
                    result.fallbackReason = e.what();
                    if (failed) { caps.vulkan = false; caps.reason = result.fallbackReason; }
                    // An unsupported job does not disable unrelated operations.
                    if (admission != admitted.end()) admitted.erase(admission);
                }
            } else
#endif
                result.fallbackReason = caps.reason.empty() ? "Vulkan disabled after a device failure" : caps.reason;
        }
        if (cancelled(cancel)) { result.image = {}; result.bytes.clear(); result.packed = false; result.cancelled = true; result.milliseconds = elapsed(start); return result; }
        if (!result.usedVulkan) { result.image = {}; result.bytes.clear(); result.packed = false; }
        if (!result.usedVulkan && preference == Preference::VulkanOnly) {
            if (result.fallbackReason.empty()) result.fallbackReason = "Vulkan was required and is unavailable";
            result.milliseconds = elapsed(start); return result;
        }
        if (!result.usedVulkan) {
            result.image.width = input.width; result.image.height = input.height;
            if (input.rowBytes == size_t(input.width) * 16)
                result.image.rgba.assign(input.pixels, input.pixels + size_t(input.width) * input.height * 4);
            else {
                result.image.rgba.resize(size_t(input.width) * input.height * 4);
                for (int y = 0; y < input.height; ++y)
                    std::memcpy(result.image.rgba.data() + size_t(y) * input.width * 4,
                                reinterpret_cast<const char *>(input.pixels) + size_t(y) * input.rowBytes, size_t(input.width) * 16);
            }
            cpu(result.image, ops, cancel);
            if (wantsBytes && !cancelled(cancel)) { packImage(result.image, result.bytes); result.image = {}; result.packed = true; }
        }
        result.cancelled = cancelled(cancel); if (result.cancelled) { result.image = {}; result.bytes.clear(); result.packed = false; }
        result.milliseconds = elapsed(start); return result;
    }
};
struct Context::Worker {
    struct Job { Image image; Pipeline pipeline; bool reuseVulkanOutput = false; };
    mutable std::mutex mutex;
    std::condition_variable ready;
    std::optional<Job> job;
    std::set<std::string> tried;
    std::deque<std::string> triedOrder;      // oldest attempt first, so a long session keeps measuring new sizes
    Benchmark last;
    bool stop = false, running = false;
    std::thread thread;
    ~Worker() {
        { std::lock_guard lock(mutex); stop = true; job.reset(); }
        ready.notify_one();
        if (thread.joinable()) thread.join();
    }
};
Context::Context(Options options) : state_(std::make_unique<State>(std::move(options))), worker_(std::make_unique<Worker>()) {}
Context::~Context() { worker_.reset(); }
Capabilities Context::capabilities() { std::lock_guard lock(state_->mutex); state_->initialise(); return state_->caps; }
Result Context::run(const Image &image, const Pipeline &pipeline, Preference preference, const std::atomic_bool *cancel) {
    return run(image.view(), pipeline, preference, cancel);
}
Result Context::run(ImageView image, const Pipeline &pipeline, Preference preference, const std::atomic_bool *cancel) {
    return runReusing(image,pipeline,{},preference,cancel);
}
Result Context::runReusing(ImageView image, const Pipeline &pipeline, Image storage, Preference preference, const std::atomic_bool *cancel) {
    if (preference == Preference::Cpu) return State({}).run(image, pipeline.state_->operations, Preference::Cpu, cancel,std::move(storage));
    std::unique_lock lock(state_->mutex, std::defer_lock);
    if (preference == Preference::Automatic && !lock.try_lock())
        return State({}).run(image, pipeline.state_->operations, Preference::Cpu, cancel,std::move(storage));
    if (!lock.owns_lock()) lock.lock();
    return state_->run(image, pipeline.state_->operations, preference, cancel,std::move(storage));
}
Benchmark Context::benchmark(const Image &image, const Pipeline &pipeline, int repeats, bool reuseVulkanOutput) {
    return benchmark(image.view(), pipeline, repeats, reuseVulkanOutput);
}
Benchmark Context::benchmark(ImageView image, const Pipeline &pipeline, int repeats, bool reuseVulkanOutput) {
    Benchmark result;
    const auto key = state_->key(image, pipeline.state_->operations);
    {
        std::lock_guard lock(state_->mutex);
        state_->admitted.erase(key);
        state_->initialise();
        if (!state_->caps.vulkan || state_->failed) { result.reason = state_->caps.reason; return result; }
        if (const char *reason = state_->precisionRefusal(pipeline.state_->operations)) { result.reason = reason; return result; }
    }
    repeats = std::clamp(repeats, 1, 9);
    std::vector<double> cpuTimes, gpuTimes;
    Image vulkanStorage;
    for (int i = -1; i < repeats; ++i) {
        // CPU references can be slow. Only hold the device lock for GPU work,
        // so another view can keep using its already measured pipeline.
        const auto reference = run(image, pipeline, Preference::Cpu);
        auto candidate = runReusing(image, pipeline, std::move(vulkanStorage), Preference::Vulkan);
        if (!candidate.usedVulkan) { result.reason = candidate.fallbackReason; return result; }
        double sum = 0, maximum = 0;
        if (reference.packed) {
            // Display bytes: coverage must agree exactly, colour within one
            // step, and on average far closer than that.
            if (!candidate.packed || candidate.bytes.size() != reference.bytes.size()) { result.reason = "Vulkan returned no packed result"; return result; }
            for (size_t n = 0; n < reference.bytes.size(); ++n) {
                const int difference = std::abs(int(reference.bytes[n]) - int(candidate.bytes[n]));
                if ((n & 3) == 3 && difference) { result.reason = "Vulkan changed display coverage"; return result; }
                maximum = std::max(maximum, double(difference)); sum += difference;
            }
            result.maxError = std::max(result.maxError, maximum / 255.0); result.meanError = std::max(result.meanError, sum / reference.bytes.size() / 255.0);
            if (maximum > 1 || result.meanError > 0.0002) { result.reason = "Vulkan result exceeded byte parity tolerance"; return result; }
        } else {
            for (size_t n = 0; n < reference.image.rgba.size(); ++n) {
                const double difference = std::abs(double(reference.image.rgba[n]) - candidate.image.rgba[n]);
                if (!std::isfinite(difference)) { result.reason = "Non-finite Vulkan parity result"; return result; }
                maximum = std::max(maximum, difference); sum += difference;
            }
            result.maxError = std::max(result.maxError, maximum); result.meanError = std::max(result.meanError, sum / reference.image.rgba.size());
            if (maximum > 0.002 || result.meanError > 0.0001) { result.reason = "Vulkan result exceeded float parity tolerance"; return result; }
        }
        if (i >= 0) { cpuTimes.push_back(reference.milliseconds); gpuTimes.push_back(candidate.milliseconds); }
        if (reuseVulkanOutput) vulkanStorage = std::move(candidate.image);
    }
    std::sort(cpuTimes.begin(), cpuTimes.end()); std::sort(gpuTimes.begin(), gpuTimes.end());
    result.cpuMs = cpuTimes[cpuTimes.size()/2]; result.vulkanMs = gpuTimes[gpuTimes.size()/2];
    result.passed = true; result.preferVulkan = result.vulkanMs < result.cpuMs * 0.85;
    {
        std::lock_guard lock(state_->mutex);
        // A key measured again (its old verdict was dropped above, or after a failed job) takes
        // its place at the back: left where it first stood, its turn to go would come early and
        // take the new verdict with it.
        auto &order = state_->admittedOrder;
        order.erase(std::remove(order.begin(), order.end(), key), order.end());
        order.push_back(key);
        if (order.size() > 128) { state_->admitted.erase(order.front()); order.pop_front(); }
        state_->admitted[key] = result.preferVulkan;
    }
    result.reason = result.preferVulkan ? "Vulkan passed parity and end-to-end timing" : "CPU is faster including transfers";
    if (std::getenv("OMA_TRACE_BLUR") && pipeline.state_->operations.size() == 1 && pipeline.state_->operations.front().kind == Operation::Blur)
        std::fprintf(stderr, "blur-calibration: size=%dx%d cpu=%.3f gpu=%.3f preferred=%d max_error=%.9g\n",
                     image.width, image.height, result.cpuMs, result.vulkanMs, int(result.preferVulkan), result.maxError);
    return result;
}
Result Context::runAdaptive(ImageView image, const Pipeline &pipeline, const std::atomic_bool *cancel) {
    auto result = run(image, pipeline, Preference::Automatic, cancel);
    if (!result.cancelled) warmup(image, pipeline);
    return result;
}
Decision Context::decision(int width, int height, const Pipeline &pipeline) const {
    return measuredDecision(width, height, pipeline, false);
}
Decision Context::parityDecision(int width, int height, const Pipeline &pipeline) const {
    return measuredDecision(width, height, pipeline, true);
}
Decision Context::measuredDecision(int width, int height, const Pipeline &pipeline, bool parityOnly) const {
    const auto key = State::key(ImageView{width,height,nullptr,0}, pipeline.state_->operations);
    {
        std::unique_lock lock(state_->mutex, std::try_to_lock);
        if (!lock.owns_lock()) return Decision::Cpu;
        if (state_->attempted && (!state_->caps.vulkan || state_->failed || state_->precisionRefusal(pipeline.state_->operations))) return Decision::Cpu;
        const auto found = state_->admitted.find(key);
        if (found != state_->admitted.end()) return (parityOnly || found->second) ? Decision::Vulkan : Decision::Cpu;
    }
    std::lock_guard lock(worker_->mutex);
    return worker_->job || worker_->tried.count(key) ? Decision::Cpu : Decision::Untried;
}
bool Context::warmup(ImageView image, const Pipeline &pipeline, bool reuseVulkanOutput) {
    if (!image.valid() || uint64_t(image.width) * image.height * 16 > 64ULL * 1024 * 1024 ||
        decision(image.width,image.height,pipeline) != Decision::Untried) return false;
    const auto key = State::key(image, pipeline.state_->operations);
    auto &worker = *worker_;
    std::lock_guard lock(worker.mutex);
    if (worker.job || worker.tried.count(key)) return false;
    Worker::Job job{Image(image.width, image.height), pipeline, reuseVulkanOutput};
    for (int y = 0; y < image.height; ++y)
        std::memcpy(job.image.rgba.data() + size_t(y) * image.width * 4,
                    reinterpret_cast<const char *>(image.pixels) + size_t(y) * image.rowBytes, size_t(image.width) * 16);
    worker.tried.insert(key); worker.triedOrder.push_back(key);
    if (worker.triedOrder.size() > 128) { worker.tried.erase(worker.triedOrder.front()); worker.triedOrder.pop_front(); }
    worker.job = std::move(job);
    if (!worker.thread.joinable()) worker.thread = std::thread([this, workerPtr = &worker] {
        auto &w = *workerPtr;
        for (;;) {
            std::optional<Worker::Job> job;
            { std::unique_lock lock(w.mutex); w.ready.wait(lock, [&] { return w.stop || w.job.has_value(); });
              if (w.stop) return;
              job.swap(w.job); w.running = true; }
            Benchmark report;
            try { report = benchmark(job->image, job->pipeline, 3, job->reuseVulkanOutput); }
            catch (const std::exception &e) { report.reason = e.what(); }
            { std::lock_guard lock(w.mutex); w.last = std::move(report); w.running = false; }
        }
    });
    worker.ready.notify_one();
    return true;
}
Benchmark Context::lastBenchmark() const { std::lock_guard lock(worker_->mutex); return worker_->last; }
bool Context::busy() const { std::lock_guard lock(worker_->mutex); return worker_->job.has_value() || worker_->running; }

}
