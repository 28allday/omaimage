#include "backend.h"
#include <oma/gpu/pipeline.h>
#include <oma/gpu/projection.h>
#include <oma/gpu/device.h>
#include <algorithm>
#include <cstring>
#include <exception>
#include <cstdio>
#include <mutex>

namespace OCIO = OCIO_NAMESPACE;
using namespace oma::gpu;
namespace {
struct ContextData {
    explicit ContextData(Options options) : engine(std::move(options)) {}
    Context engine;
    std::mutex blurMutex;
    Image blurScratch;
};
Context &engineContext(void *p) { return static_cast<ContextData *>(p)->engine; }
void reason(char *to, size_t size, const std::string &text) { std::snprintf(to,size,"%s",text.c_str()); }
Pipeline pipeline(const void *processor,bool packed=true) {
    if(!processor)throw std::invalid_argument("Missing viewing processor");
    Pipeline p;p.colour(*static_cast<const OCIO::ConstProcessorRcPtr *>(processor));
    if(packed)p.packDisplay();
    return p;
}
// The representative tile checks device support and parity. The editor measures
// the complete filter independently at each horizontal and vertical kernel size.
Pipeline blurClass() {Pipeline p;p.sampledGaussianBlur(8,8);return p;}
void stats(const Result &result,OmaGpuStats *s) {
    s->usedVulkan=result.usedVulkan;s->milliseconds=result.milliseconds;s->uploaded=result.uploadedBytes;
    s->downloaded=result.downloadedBytes;s->allocations=result.imageAllocations;
    reason(s->reason,sizeof(s->reason),result.fallbackReason);
}
void report(const Benchmark &b,OmaGpuStats *s) {
    *s={};s->passed=b.passed;s->preferred=b.preferVulkan;s->cpuMs=b.cpuMs;s->gpuMs=b.vulkanMs;s->maxError=b.maxError;
    reason(s->reason,sizeof(s->reason),b.reason);
}
Options options(const char *device,uint64_t budget) {
    Options o;o.deviceName=device ? device : "";o.memoryBudgetBytes=budget;
    if(const auto *shared=currentSharedDevice())o.vulkan=shared->vulkan;
    return o;
}
void *create(const char *device,uint64_t budget) {
    try {return new ContextData(options(device,budget));}catch(...) {return nullptr;}
}
void destroy(void *p) {delete static_cast<ContextData *>(p);}
int info(void *p,OmaGpuInfo *out) {
    try {const auto c=engineContext(p).capabilities();*out={};out->available=c.vulkan;out->maxTextureSize=c.maxTextureSize;
        reason(out->device,sizeof(out->device),c.device);reason(out->reason,sizeof(out->reason),c.reason);return 0;
    }catch(...) {return 1;}
}
int transform(void *p,const void *processor,const float *rgba,int w,int h,size_t stride,int mode,float *out,OmaGpuStats *s) {
    *s={};
    try {
        const ImageView input{w,h,rgba,stride};auto ops=pipeline(processor,false);auto &context=engineContext(p);
        const auto result=context.run(input,ops,mode==0 ? Preference::Automatic : mode==1 ? Preference::Vulkan : Preference::Cpu);
        if(!result.image.valid())return 1;
        std::copy(result.image.rgba.begin(),result.image.rgba.end(),out);
        s->usedVulkan=result.usedVulkan;s->milliseconds=result.milliseconds;s->uploaded=result.uploadedBytes;
        s->downloaded=result.downloadedBytes;s->allocations=result.imageAllocations;
        reason(s->reason,sizeof(s->reason),result.fallbackReason);return 0;
    }catch(const std::exception &e) {reason(s->reason,sizeof(s->reason),e.what());return 1;}
    catch(...) {reason(s->reason,sizeof(s->reason),"GPU adapter failed");return 1;}
}
int transformPacked(void *p,const void *processor,const float *rgba,int w,int h,size_t stride,int mode,uint8_t *out,OmaGpuStats *s) {
    *s={};
    try {
        const ImageView input{w,h,rgba,stride};auto ops=pipeline(processor);auto &context=engineContext(p);
        const auto result=context.run(input,ops,mode==0 ? Preference::Automatic : mode==1 ? Preference::Vulkan : Preference::Cpu);
        if(!result.packed || result.bytes.size()!=size_t(w)*h*4)return 1;
        std::copy(result.bytes.begin(),result.bytes.end(),out);
        stats(result,s);return 0;
    }catch(const std::exception &e) {reason(s->reason,sizeof(s->reason),e.what());return 1;}
    catch(...) {reason(s->reason,sizeof(s->reason),"GPU adapter failed");return 1;}
}
int blur(void *p,float *rgba,int w,int h,size_t stride,double sigmaX,double sigmaY,int right,int bottom,OmaGpuStats *s) {
    *s={};
    try {
        Pipeline ops;
        if (right == 0 && bottom == 0) ops.sampledGaussianBlurExact(sigmaX, sigmaY);
        else ops.geglGaussianBlur(float(sigmaX),float(sigmaY),right,bottom);
        auto &data=*static_cast<ContextData *>(p);
        std::lock_guard lock(data.blurMutex);
        auto result=data.engine.runReusing(ImageView{w,h,rgba,stride},ops,std::move(data.blurScratch),Preference::VulkanOnly);
        stats(result,s);
        const bool accepted=result.usedVulkan && result.image.valid();
        if(accepted)for(int y=0;y<h;++y)std::copy_n(result.image.rgba.data()+size_t(y)*w*4,size_t(w)*4,reinterpret_cast<float *>(reinterpret_cast<char *>(rgba)+size_t(y)*stride));
        data.blurScratch=std::move(result.image);
        return accepted ? 0 : 1;
    }catch(const std::exception &e) {reason(s->reason,sizeof(s->reason),e.what());return 1;}
    catch(...) {reason(s->reason,sizeof(s->reason),"GPU adapter failed");return 1;}
}
int blurDecision(void *p,int w,int h) {   // 0 untried, 1 CPU, 2 Vulkan, 3 being measured
    try {
        auto &context=engineContext(p);
        const int d=int(context.decision(w,h,blurClass()));
        return d==1 && context.busy() ? 3 : d;
    }catch(...) {return 1;}
}
int blurQualification(void *p,int w,int h) {
    try {
        auto &context=engineContext(p);
        const int d=int(context.parityDecision(w,h,blurClass()));
        return d==1 && context.busy() ? 3 : d;
    }catch(...) {return 1;}
}
int blurWarmup(void *p,const float *rgba,int w,int h,size_t stride) {
    // blur() retains its download buffer across tiles and slider updates.
    // Calibrate that same path, including the initial allocation in warm-up.
    try {return engineContext(p).warmup(ImageView{w,h,rgba,stride},blurClass(),true);}catch(...) {return 0;}
}
int benchmark(void *p,const void *processor,const float *rgba,int w,int h,size_t stride,OmaGpuStats *s) {
    try {report(engineContext(p).benchmark(ImageView{w,h,rgba,stride},pipeline(processor)),s);return 0;}
    catch(const std::exception &e) {*s={};reason(s->reason,sizeof(s->reason),e.what());return 1;}
    catch(...) {return 1;}
}
int lastBenchmark(void *p,OmaGpuStats *s) {
    try {report(engineContext(p).lastBenchmark(),s);return 0;}catch(...) {return 1;}
}
int decision(void *p,const void *processor,int w,int h) {
    try {return int(engineContext(p).decision(w,h,pipeline(processor)));}catch(...) {return 1;}
}
int warmup(void *p,const void *processor,const float *rgba,int w,int h,size_t stride) {
    try {return engineContext(p).warmup(ImageView{w,h,rgba,stride},pipeline(processor));}catch(...) {return 0;}
}
ProjectionLayer projectionLayer(const OmaProjectionLayer &l) {
    ProjectionLayer p;p.identity=l.identity;p.revision=l.revision;p.rgba=l.rgba;p.opacity=l.opacity;
    p.mode=static_cast<ProjectionLayer::Mode>(l.mode);
    p.compositeSpace=static_cast<ProjectionLayer::Space>(l.composite_space);p.blendSpace=static_cast<ProjectionLayer::Space>(l.blend_space);
    p.compositeMode=static_cast<ProjectionLayer::Composite>(l.composite_mode);
    p.kind=static_cast<ProjectionLayer::Kind>(l.kind);p.passThrough=l.pass_through!=0;p.quantise=l.quantise;
    p.fill=l.fill;p.adjust=l.adjust;for(int i=0;i<12;++i)p.adj[i]=l.adj[i];p.adjSpace=l.adj_space;
    p.adjTable=l.adj_table;p.adjTableLen=l.adj_table_len;
    p.extent={l.ext_x,l.ext_y,l.ext_w,l.ext_h};p.update={l.upd_x,l.upd_y,l.upd_w,l.upd_h};return p;
}
void *projectionCreate(const char *device,uint64_t budget) {
    try {return new Projection(options(device,budget));}catch(...) {return nullptr;}
}
void projectionDestroy(void *p) {delete static_cast<Projection *>(p);}
int projectionCached(void *p,const OmaProjectionLayer *layers,int count,int x,int y,int w,int h,uint64_t *revisions) {
    try {
        auto &projection=*static_cast<Projection *>(p);
        const bool native=count>0 && std::any_of(layers,layers+count,[](const OmaProjectionLayer &layer) {
            return layer.composite_mode==ProjectionLayer::NativeUnion;
        });
        if(native && !projection.supportsNativeCompositing()) {
            if (std::getenv("OMA_GPU_PROJECTION_TRACE"))
                std::fprintf(stderr,"projection: native GPU composition unavailable on this device (Float32 preservation controls)\n");
            return OMA_PROJECTION_NATIVE_PRECISION_UNAVAILABLE;
        }
        for(int i=0;i<count;++i)revisions[i]=projection.residentRevision(projectionLayer(layers[i]));
        return 0;
    } catch(...) {return 1;}
}
int projectionRender(void *p,const OmaProjectionLayer *layers,int count,int x,int y,int w,int h,float *out,uint64_t *uploaded,uint64_t *downloaded) {
    if(count<1 || count>64)return 1;
    try {
        std::vector<ProjectionLayer> stack;for(int i=0;i<count;++i)stack.push_back(projectionLayer(layers[i]));
        // out null: the result stays on the device, for projectionMirror.
        auto result=static_cast<Projection *>(p)->render(stack,{x,y,w,h},out,out!=nullptr);
        if(!result.fallbackReason.empty() && std::getenv("OMA_GPU_PROJECTION_TRACE"))fprintf(stderr,"projection: device refused: %s\n",result.fallbackReason.c_str());
        if(!result.usedVulkan)return 1;
        *uploaded=result.uploadedBytes;*downloaded=result.downloadedBytes;return 0;
    }catch(...) {return 1;}
}
int sharedDeviceCreate(const char *device,const char *const *extensions,int count,OmaSharedDevice *out) {
    try {
        std::vector<std::string> ext;for(int i=0;i<count;++i)if(extensions[i])ext.emplace_back(extensions[i]);
        const auto &d=sharedDevice(device?device:"",ext);
        *out={};reason(out->name,sizeof(out->name),d.name);reason(out->reason,sizeof(out->reason),d.reason);
        if(!d.valid())return 1;
        out->instance=d.instance;out->physicalDevice=d.physicalDevice;out->device=d.device;out->getInstanceProcAddr=d.getInstanceProcAddr;
        out->queueFamily=d.queueFamily;out->queueIndex=d.queueIndex;return 0;
    }catch(const std::exception &e) {reason(out->reason,sizeof(out->reason),e.what());return 1;}
}
}
namespace {
int projectionMirror(void *p,uint64_t doc,int iw,int ih,int x,int y,int w,int h,const float *pixels,size_t stride) {
    return static_cast<Projection *>(p)->mirror(doc,iw,ih,{x,y,w,h},pixels,stride);
}
int projectionHold(void *p,uint64_t doc,uint64_t *image,int *layout,int *w,int *h) {
    Projection::Held held;if(!static_cast<Projection *>(p)->hold(doc,&held))return 1;
    *image=held.image;*layout=held.layout;*w=held.width;*h=held.height;return 0;
}
void projectionRelease(void *p,uint64_t doc,int layout,uint64_t semaphore,uint64_t value) {static_cast<Projection *>(p)->release(doc,layout,semaphore,value);}
void projectionDrop(void *p,uint64_t doc) {static_cast<Projection *>(p)->drop(doc);}
int projectionRead(void *p,uint64_t doc,int x,int y,int w,int h,float *pixels,size_t stride) {return static_cast<Projection *>(p)->read(doc,{x,y,w,h},pixels,stride)?0:1;}
}
extern "C" const OmaColourGpuApi *oma_colour_gpu_api() {
    static const OmaColourGpuApi api{OMA_COLOUR_GPU_ABI,OCIO::GetVersion(),create,destroy,info,transform,benchmark,lastBenchmark,decision,warmup,transformPacked,blur,blurDecision,blurWarmup,projectionCreate,projectionDestroy,projectionCached,projectionRender,sharedDeviceCreate,projectionMirror,projectionHold,projectionRelease,projectionDrop,projectionRead,blurQualification};return &api;
}
