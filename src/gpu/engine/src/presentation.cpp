#include <oma/gpu/presentation.h>
#include "packedrgb.h"
#include <rhi/qrhi.h>
#include <rhi/qshaderbaker.h>
#include <chrono>
#include <QPointer>
#include <QRegularExpression>
#include <QMatrix4x4>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QCoreApplication>
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace oma::gpu {
namespace O = OCIO_NAMESPACE;
QString canvasSurfaceFormat(QQuickWindow *window) {
    const auto *sc=static_cast<QRhiSwapChain *>(window->rendererInterface()->getResource(window,QSGRendererInterface::RhiSwapchainResource));
    if(!sc)return QStringLiteral("SDR");
    switch(sc->format()) {
    case QRhiSwapChain::HDRExtendedSrgbLinear:return QStringLiteral("scRGB");
    case QRhiSwapChain::HDR10:return QStringLiteral("HDR10");
    case QRhiSwapChain::HDRExtendedDisplayP3Linear:return QStringLiteral("Extended linear Display P3");
    default:return QStringLiteral("SDR");
    }
}
namespace {
template<class T> using Owned = std::unique_ptr<T>;
template<class T> void create(const Owned<T> &resource) {
    if(!resource || !resource->create())throw std::runtime_error("Cannot allocate canvas graphics resources");
}
QShader bake(const QByteArray &text,QShader::Stage stage) {
    QShaderBaker baker;
    baker.setSourceString(text,stage);
    baker.setGeneratedShaders({{QShader::SpirvShader,QShaderVersion(100)}});
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    const auto shader=baker.bake();
    if(!shader.isValid())throw std::runtime_error(baker.errorMessage().isEmpty() ? "Canvas shader compilation produced no executable" : baker.errorMessage().toStdString());
    return shader;
}
const QByteArray uniforms=R"(
layout(std140,binding=0) uniform Params { mat4 matrix; vec4 sampling; } ub;
)";
QShader vertexShader() {
    return bake("#version 440\n"+uniforms+R"(
layout(location=0) in vec2 position;
layout(location=1) in vec2 texcoord;
layout(location=0) out vec2 uv;
void main() { uv=texcoord; gl_Position=ub.matrix*vec4(position,0.0,1.0); }
)",QShader::VertexStage);
}
struct Lut {
    Owned<QRhiTexture> texture;
    Owned<QRhiSampler> sampler;
    QByteArray data;
    int width=0,height=0,depth=0;
};
struct Tile {
    Owned<QRhiTexture> texture,display;
    Owned<QRhiTextureRenderTarget> target;
    Owned<QRhiShaderResourceBindings> bindings,presentBindings;
    QRect dirty;
    quint64 revision=0;
    bool filled=false;   // pixels have reached it: until then its textures hold whatever the card left there
};
struct Vertex { float x,y,u,v; };
}

bool CanvasDeviceSource::pick() {
    std::lock_guard lock(m_mutex);
    if(m_retired)return false;
    ++m_pending;return true;
}
void CanvasDeviceSource::signalled(quint64 value,int layout) {
    {std::lock_guard lock(m_mutex);if(m_pending>0)--m_pending;m_value=std::max(m_value,value);m_layout=layout;}
    m_done.notify_all();
}
bool CanvasDeviceSource::retire(int *layout,quint64 *value) {
    std::unique_lock lock(m_mutex);
    m_retired=true;
    // After its sync a frame renders without the engine thread, so this
    // wait ends within a frame; the bound only guards a lost frame.
    const bool done=m_done.wait_for(lock,std::chrono::seconds(2),[this] {return m_pending==0;});
    *layout=m_layout;*value=m_value;return done;
}

class CanvasRenderer : public QObject, public QSGSimpleTextureNode {
    QQuickWindow *m_window;
    // The scene graph texture owns the output QRhiTexture. Destroy its
    // render target and pass before releasing that texture.
    Owned<QSGTexture> m_output;
    Owned<QRhiRenderPassDescriptor> m_outputPass;
    Owned<QRhiTextureRenderTarget> m_target;
    QPointer<CanvasItem> m_item;
    std::shared_ptr<const CanvasFrame> m_frame;
    O::ConstProcessorRcPtr m_processor;
    std::shared_ptr<const CanvasProof> m_proof;
    std::shared_ptr<CanvasCounters> m_counters;
    QTransform m_transform;
    QSizeF m_size;
    bool m_smooth=true,m_failed=false,m_announced=false,m_pending=false;
    quint64 m_generation=0;
    QString m_key;
    Owned<QRhiBuffer> m_vertices,m_uniforms,m_quad;
    Owned<QRhiSampler> m_sampler;
    Owned<QRhiGraphicsPipeline> m_pipeline,m_colourPipeline;
    Owned<QRhiRenderPassDescriptor> m_colourPass;
    std::vector<Tile> m_tiles;
    std::vector<Lut> m_luts;
    QShader m_vertex,m_fragment,m_colourVertex,m_colourFragment;
    QRhi *m_rhi=nullptr;
    QRhiRenderPassDescriptor *m_pass=nullptr;
    // The composite this frame copies from (picked in sync), and Qt's view of it.
    std::shared_ptr<CanvasDeviceSource> m_device;
    Owned<QRhiTexture> m_composite;

    void fail(const QString &message) {
        qWarning("canvas: %s",qPrintable(message));
        m_failed=true;
        QMetaObject::invokeMethod(QCoreApplication::instance(),[item=m_item,message] {
            if(item)item->reportFailure(message);
        },Qt::QueuedConnection);
    }
    QRhiTextureRenderTarget *renderTarget() const {return m_target.get();}
public:
    explicit CanvasRenderer(QQuickWindow *window):m_window(window),m_rhi(window->rhi()) {
        // Synchronization already runs inside a scheduled frame. Render the
        // changed canvas before Qt's main pass without queuing another frame.
        connect(window,&QQuickWindow::beforeRendering,this,[this] {
            if(!m_pending || m_failed || !m_target) {resolveDevice();return;}
            auto *sc=m_window->swapChain();
            auto *cb=sc?sc->currentFrameCommandBuffer():static_cast<QRhiCommandBuffer *>(
                m_window->rendererInterface()->getResource(m_window,QSGRendererInterface::RhiRedirectCommandBuffer));
            if(!cb) {fail(QStringLiteral("Canvas command buffer unavailable; using CPU display"));return;}
            m_pending=false;render(cb);markDirty(QSGNode::DirtyMaterial);
        },Qt::DirectConnection);
    }
    // A node is deleted in sync, never between a frame's render and its end:
    // a composite it picked up and did not use goes back at the last signal.
    ~CanvasRenderer() override {resolveDevice();}
    // The composite picked in sync goes back: its copies (if any) finished.
    void resolveDevice() {
        if(!m_device)return;
        m_device->signalled(0,m_composite ? m_composite->nativeTexture().layout : m_device->layout());
        m_device.reset();m_composite.reset();
    }
    bool synchronize(CanvasItem *item) {
        m_item=item;m_frame=item->m_frame;m_processor=item->m_processor;m_proof=item->m_proof;
        if(m_frame && m_frame->device && m_device!=m_frame->device && m_frame->device->pick()) {
            resolveDevice();   // superseded before its frame
            m_device=m_frame->device;
        }
        m_counters=item->m_counters;m_transform=item->m_transform;
        m_size=item->size();m_smooth=item->m_smooth;
        if(m_failed)return false;
        if(!m_rhi || m_rhi->backend()!=QRhi::Vulkan || !m_rhi->isTextureFormatSupported(QRhiTexture::RGBA32F)) {
            fail(QStringLiteral("Float canvas textures are unavailable; using CPU display"));return false;
        }
        const QSize size=item->m_buffer.isEmpty()?QSize(qRound(m_size.width()),qRound(m_size.height()))*m_window->effectiveDevicePixelRatio():item->m_buffer;
        if(size.isEmpty())return false;
        try {
            if(!m_target || size!=m_target->pixelSize()) {
                if(size.width()>m_rhi->resourceLimit(QRhi::TextureSizeMax) || size.height()>m_rhi->resourceLimit(QRhi::TextureSizeMax) ||
                   quint64(size.width())*size.height()*8>CanvasItem::memoryBudget())throw std::runtime_error("Canvas viewport exceeds memory budget");
                m_pipeline.reset();m_target.reset();m_outputPass.reset();m_output.reset();
                Owned<QRhiTexture> output(m_rhi->newTexture(QRhiTexture::RGBA8,size,1,QRhiTexture::RenderTarget));create(output);
                m_target.reset(m_rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(QRhiColorAttachment(output.get()))));
                m_outputPass.reset(m_target->newCompatibleRenderPassDescriptor());m_pass=m_outputPass.get();
                m_target->setRenderPassDescriptor(m_pass);create(m_target);
                m_output.reset(m_window->createTextureFromRhiTexture(output.get(),QQuickWindow::TextureHasAlphaChannel));
                if(!m_output)throw std::runtime_error("Canvas scene graph texture unavailable");
                output.release();setTexture(m_output.get());
                setFiltering(QSGTexture::Linear);
            }
        }catch(const std::exception &e) {fail(QString::fromUtf8(e.what()));return false;}
        setRect(0,0,m_size.width(),m_size.height());m_pending=true;
        if(qEnvironmentVariableIsSet("OMA_GPU_CANVAS_TRACE"))qInfo("canvas: sync %dx%d tiles=%zu",int(m_size.width()),int(m_size.height()),m_frame ? m_frame->tiles.size() : 0);
        return true;
    }
private:
    QString addLut(const char *name,const float *values,int w,int h,int d,int channels,O::Interpolation interpolation) {
        if(!values || w<1 || h<1 || d<0 || w>m_rhi->resourceLimit(QRhi::TextureSizeMax) || h>m_rhi->resourceLimit(QRhi::TextureSizeMax))
            throw std::runtime_error("Unsupported canvas colour lookup texture");
        const quint64 count=quint64(w)*h*std::max(1,d);
        quint64 lutBytes=count*16;
        for(const auto &lut:m_luts)lutBytes+=quint64(lut.width)*lut.height*std::max(1,lut.depth)*16;
        if(lutBytes>CanvasItem::memoryBudget()/8)throw std::runtime_error("Canvas colour lookup exceeds memory budget");
        Lut lut;lut.width=w;lut.height=h;lut.depth=d;
        lut.data.resize(qsizetype(count)*16);
        auto *dest=reinterpret_cast<float *>(lut.data.data());
        if(channels==4)std::copy(values,values+count*4,dest);
        else for(quint64 i=0;i<count;++i) {
            dest[i*4]=values[i*channels];
            dest[i*4+1]=channels==1 ? 0 : values[i*channels+1];
            dest[i*4+2]=channels==1 ? 0 : values[i*channels+2];dest[i*4+3]=1;
        }
        lut.texture.reset(d ? m_rhi->newTexture(QRhiTexture::RGBA32F,w,h,d,1,QRhiTexture::ThreeDimensional)
                            : m_rhi->newTexture(QRhiTexture::RGBA32F,{w,h}));
        create(lut.texture);
        const auto filtering=interpolation==O::INTERP_NEAREST ? QRhiSampler::Nearest : QRhiSampler::Linear;
        lut.sampler.reset(m_rhi->newSampler(filtering,filtering,QRhiSampler::None,QRhiSampler::ClampToEdge,QRhiSampler::ClampToEdge,QRhiSampler::ClampToEdge));
        create(lut.sampler);
        const QString declaration=QString("layout(binding=%1) uniform sampler%2D %3;\n").arg(m_luts.size()+2).arg(d ? 3 : 2).arg(QString::fromUtf8(name));
        m_luts.push_back(std::move(lut));return declaration;
    }
    void shader() {
        const bool proofing=m_proof && m_proof->edge>1 && m_proof->nodes.size()==size_t(m_proof->edge)*m_proof->edge*m_proof->edge*4;
        const QString key=QString::fromUtf8(m_processor->getCacheID())+(proofing ? QStringLiteral("|proof %1").arg(m_proof->revision) : QString());
        if(key==m_key && m_colourFragment.isValid())return;
        m_colourPipeline.reset();m_luts.clear();
        for(auto &tile:m_tiles) {tile.bindings.reset();if(tile.texture)tile.dirty=QRect(QPoint(),tile.texture->pixelSize());}
        auto desc=O::GpuShaderDesc::CreateShaderDesc();
        desc->setLanguage(O::GPU_LANGUAGE_GLSL_4_0);desc->setAllowTexture1D(false);
        desc->setFunctionName("oma_colour");desc->setResourcePrefix("oma_canvas_");
        m_processor->getDefaultGPUProcessor()->extractGpuShaderInfo(desc);
        if(desc->getNumUniforms())throw std::runtime_error("Dynamic colour uniforms need CPU display");
        QString declarations;
        for(unsigned i=0;i<desc->getNumTextures();++i) {
            const char *name,*sampler;unsigned w,h;O::GpuShaderCreator::TextureType channels;
            O::GpuShaderCreator::TextureDimensions dimensions;O::Interpolation interpolation;
            desc->getTexture(i,name,sampler,w,h,channels,dimensions,interpolation);
            const float *values=nullptr;desc->getTextureValues(i,values);
            declarations+=addLut(sampler,values,w,h,0,channels==O::GpuShaderCreator::TEXTURE_RED_CHANNEL ? 1 : 3,interpolation);
        }
        for(unsigned i=0;i<desc->getNum3DTextures();++i) {
            const char *name,*sampler;unsigned edge;O::Interpolation interpolation;
            desc->get3DTexture(i,name,sampler,edge,interpolation);
            const float *values=nullptr;desc->get3DTextureValues(i,values);
            declarations+=addLut(sampler,values,edge,edge,edge,3,interpolation);
        }
        QString ocio=QString::fromUtf8(desc->getShaderText());
        ocio.remove(QRegularExpression("uniform\\s+sampler[123]D\\s+[A-Za-z0-9_]+\\s*;"));
        // The proof reads exact texels and weights them itself: hardware
        // filtering is trilinear, and the software display is tetrahedral.
        QString proof=QStringLiteral("vec3 oma_proof(vec3 v) { return v; }\n");
        if(proofing) {
            declarations+=addLut("oma_proof_table",m_proof->nodes.data(),m_proof->edge,m_proof->edge,m_proof->edge,4,O::INTERP_NEAREST);
            proof=QStringLiteral(R"(
vec3 oma_proof(vec3 v) {
    v=mix(v,vec3(0),bvec3(isnan(v.x)||isinf(v.x),isnan(v.y)||isinf(v.y),isnan(v.z)||isinf(v.z)));
    vec3 p=clamp(v,0.0,1.0)*float(%1-1);
    ivec3 base=min(ivec3(p),ivec3(%1-2));vec3 f=p-vec3(base);
    ivec3 sa,sb;float w0,w1,w2,w3;
    if(f.r>=f.g) {
        if(f.g>=f.b)      {sa=ivec3(1,0,0);sb=ivec3(1,1,0);w0=1.0-f.r;w1=f.r-f.g;w2=f.g-f.b;w3=f.b;}
        else if(f.r>=f.b) {sa=ivec3(1,0,0);sb=ivec3(1,0,1);w0=1.0-f.r;w1=f.r-f.b;w2=f.b-f.g;w3=f.g;}
        else              {sa=ivec3(0,0,1);sb=ivec3(1,0,1);w0=1.0-f.b;w1=f.b-f.r;w2=f.r-f.g;w3=f.g;}
    } else {
        if(f.b>=f.g)      {sa=ivec3(0,0,1);sb=ivec3(0,1,1);w0=1.0-f.b;w1=f.b-f.g;w2=f.g-f.r;w3=f.r;}
        else if(f.b>=f.r) {sa=ivec3(0,1,0);sb=ivec3(0,1,1);w0=1.0-f.g;w1=f.g-f.b;w2=f.b-f.r;w3=f.r;}
        else              {sa=ivec3(0,1,0);sb=ivec3(1,1,0);w0=1.0-f.g;w1=f.g-f.r;w2=f.r-f.b;w3=f.b;}
    }
    vec4 q=w0*texelFetch(oma_proof_table,base,0)+w1*texelFetch(oma_proof_table,base+sa,0)
          +w2*texelFetch(oma_proof_table,base+sb,0)+w3*texelFetch(oma_proof_table,base+ivec3(1),0);
    if(%2 && q.a>0.5)return vec3(%3,%4,%5);
    return q.rgb;
}
)").arg(m_proof->edge).arg(m_proof->warn ? "true" : "false")
   .arg(double(m_proof->alarm[0]),0,'f',8).arg(double(m_proof->alarm[1]),0,'f',8).arg(double(m_proof->alarm[2]),0,'f',8);
        }
        m_vertex=vertexShader();
        m_fragment=bake("#version 440\n"+uniforms+R"(
layout(binding=1) uniform sampler2D sourcePixels;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 fragColor;
vec4 displayPixel(ivec2 p) {
    return texelFetch(sourcePixels,clamp(p,ivec2(0),textureSize(sourcePixels,0)-ivec2(1)),0);
}
void main() {
    vec2 pos=uv*vec2(textureSize(sourcePixels,0))-vec2(0.5);
    ivec2 p=ivec2(floor(pos));vec2 f=fract(pos);
    if(ub.sampling.x<0.5)fragColor=displayPixel(ivec2(floor(pos+vec2(0.5))));
    else fragColor=mix(mix(displayPixel(p),displayPixel(p+ivec2(1,0)),f.x),
                       mix(displayPixel(p+ivec2(0,1)),displayPixel(p+ivec2(1,1)),f.x),f.y);
}
)",QShader::FragmentStage);
        m_colourVertex=bake(R"(#version 440
layout(location=0) in vec2 position;
void main() { gl_Position=vec4(position,0.0,1.0); }
)",QShader::VertexStage);
        m_colourFragment=bake(QByteArray("#version 440\n")+R"(
layout(binding=1) uniform sampler2D sourcePixels;
layout(location=0) out vec4 fragColor;
)"+declarations.toUtf8()+ocio.toUtf8()+proof.toUtf8()+R"(
vec4 displayPixel(ivec2 p) {
    vec4 source=texelFetch(sourcePixels,clamp(p,ivec2(0),textureSize(sourcePixels,0)-ivec2(1)),0);
    source=mix(source,vec4(0),bvec4(isnan(source.x)||isinf(source.x),isnan(source.y)||isinf(source.y),isnan(source.z)||isinf(source.z),isnan(source.w)||isinf(source.w)));
    vec3 rgb=oma_proof(oma_colour(vec4(source.rgb,)" + packedRgbAlpha + R"()).rgb);
    float alpha=clamp(source.a,0.0,1.0);
    rgb=clamp(rgb,0.0,1.0)*alpha;
    rgb=mix(rgb,vec3(0),bvec3(isnan(rgb.x)||isinf(rgb.x),isnan(rgb.y)||isinf(rgb.y),isnan(rgb.z)||isinf(rgb.z)));
    return floor(vec4(rgb,alpha)*255.0+0.5)/255.0;
}
void main() {
    fragColor=displayPixel(ivec2(gl_FragCoord.xy));
}
)",QShader::FragmentStage);
        m_key=key;
    }
    void resources(QRhiResourceUpdateBatch *updates) {
        shader();
        quint64 bytes=quint64(renderTarget()->pixelSize().width())*renderTarget()->pixelSize().height()*8;
        for(const auto &tile:m_frame->tiles) {
            if(!tile.sourceRect.contains(tile.rect) || tile.sourceRect.isEmpty() ||
               (!tile.device && (tile.rgba.format()!=QImage::Format_RGBA32FPx4 || tile.rgba.size()!=tile.sourceRect.size() || tile.rgba.isNull())))
                throw std::runtime_error("Invalid canvas source tile");
            bytes+=quint64(tile.sourceRect.width())*tile.sourceRect.height()*(16+4);
        }
        for(const auto &lut:m_luts)bytes+=quint64(lut.width)*lut.height*std::max(1,lut.depth)*16;
        if(bytes>CanvasItem::memoryBudget())throw std::runtime_error("Canvas textures exceed memory budget");
        if(m_generation!=m_frame->generation || m_tiles.size()!=m_frame->tiles.size()) {
            m_pipeline.reset();m_colourPipeline.reset();m_tiles.clear();m_tiles.resize(m_frame->tiles.size());
            m_vertices.reset();m_generation=m_frame->generation;
        }
        if(!m_uniforms) {m_uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic,QRhiBuffer::UniformBuffer,80));create(m_uniforms);}
        if(!m_sampler) {m_sampler.reset(m_rhi->newSampler(QRhiSampler::Nearest,QRhiSampler::Nearest,QRhiSampler::None,QRhiSampler::ClampToEdge,QRhiSampler::ClampToEdge));create(m_sampler);}
        if(!m_quad) {
            m_quad.reset(m_rhi->newBuffer(QRhiBuffer::Immutable,QRhiBuffer::VertexBuffer,3*sizeof(Vertex)));create(m_quad);
            const Vertex triangle[]={{-1,-1,0,0},{3,-1,0,0},{-1,3,0,0}};
            updates->uploadStaticBuffer(m_quad.get(),triangle);
        }
        for(auto &lut:m_luts)if(!lut.data.isEmpty()) {
            QList<QRhiTextureUploadEntry> entries;
            const int plane=lut.width*lut.height*16;
            for(int z=0;z<std::max(1,lut.depth);++z) {
                QRhiTextureSubresourceUploadDescription sub(lut.data.mid(z*plane,plane));
                sub.setSourceSize({lut.width,lut.height});
                entries.append(QRhiTextureUploadEntry(z,0,sub));
            }
            QRhiTextureUploadDescription upload;upload.setEntries(entries.cbegin(),entries.cend());
            updates->uploadTexture(lut.texture.get(),upload);m_counters->uploaded+=lut.data.size();lut.data.clear();
        }
        std::vector<Vertex> vertices;vertices.reserve(m_tiles.size()*6);
        for(size_t i=0;i<m_tiles.size();++i) {
            auto &tile=m_tiles[i];const auto &source=m_frame->tiles[i];
            if(!tile.texture) {
                tile.texture.reset(m_rhi->newTexture(QRhiTexture::RGBA32F,source.sourceRect.size()));create(tile.texture);
                tile.display.reset(m_rhi->newTexture(QRhiTexture::RGBA8,source.sourceRect.size(),1,QRhiTexture::RenderTarget));create(tile.display);
                tile.target.reset(m_rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(QRhiColorAttachment(tile.display.get())),QRhiTextureRenderTarget::PreserveColorContents));
                if(!m_colourPass)m_colourPass.reset(tile.target->newCompatibleRenderPassDescriptor());
                tile.target->setRenderPassDescriptor(m_colourPass.get());create(tile.target);
                m_counters->allocations+=2;
            }
            if(tile.revision!=source.revision && source.device) {
                // From the composite on the card: the changed pixels, or the
                // whole tile after a skipped snapshot. Without the composite
                // this frame (retired before its sync) the tile waits for the
                // next frame, which copies it whole.
                const QRect whole(QPoint(),source.sourceRect.size());
                if(m_device && m_device->size.width()>=source.sourceRect.right()+1 && m_device->size.height()>=source.sourceRect.bottom()+1) {
                    if(!m_composite) {
                        m_composite.reset(m_rhi->newTexture(QRhiTexture::RGBA32F,m_device->size,1,QRhiTexture::UsedAsTransferSource));
                        if(!m_composite->createFrom({m_device->image,m_device->layout()}))throw std::runtime_error("Canvas cannot use the device composite");
                    }
                    const QRect region=tile.revision && tile.revision==source.previousRevision && !source.updated.isEmpty()
                        ? source.updated.intersected(whole) : whole;
                    QRhiTextureCopyDescription copy;copy.setPixelSize(region.size());
                    copy.setSourceTopLeft(source.sourceRect.topLeft()+region.topLeft());copy.setDestinationTopLeft(region.topLeft());
                    updates->copyTexture(tile.texture.get(),m_composite.get(),copy);
                    m_counters->copied+=quint64(region.width())*region.height()*16;
                    tile.revision=source.revision;tile.filled=true;tile.dirty=tile.dirty.united(region);
                }
            } else if(tile.revision!=source.revision) {
                // If Qt skipped an intermediate snapshot, upload the full
                // tile. Otherwise transfer only the changed pixels/halo.
                const QRect region=tile.revision && tile.revision==source.previousRevision && !source.updated.isEmpty()
                    ? source.updated.intersected(source.rgba.rect()) : source.rgba.rect();
                const QImage pixels=region==source.rgba.rect()?source.rgba:source.rgba.copy(region);
                QRhiTextureSubresourceUploadDescription sub(QByteArray(reinterpret_cast<const char *>(pixels.constBits()),pixels.sizeInBytes()));
                sub.setSourceSize(pixels.size());sub.setDataStride(pixels.bytesPerLine());sub.setDestinationTopLeft(region.topLeft());
                updates->uploadTexture(tile.texture.get(),{{0,0,sub}});
                m_counters->uploaded+=pixels.sizeInBytes();tile.revision=source.revision;tile.filled=true;
                tile.dirty=tile.dirty.united(region);
            }
            if(!tile.bindings) {
                QList<QRhiShaderResourceBinding> bindings{
                    QRhiShaderResourceBinding::sampledTexture(1,QRhiShaderResourceBinding::FragmentStage,tile.texture.get(),m_sampler.get())};
                for(size_t j=0;j<m_luts.size();++j)bindings.append(QRhiShaderResourceBinding::sampledTexture(int(j)+2,QRhiShaderResourceBinding::FragmentStage,m_luts[j].texture.get(),m_luts[j].sampler.get()));
                tile.bindings.reset(m_rhi->newShaderResourceBindings());tile.bindings->setBindings(bindings.cbegin(),bindings.cend());create(tile.bindings);
            }
            if(!tile.presentBindings) {
                tile.presentBindings.reset(m_rhi->newShaderResourceBindings());
                tile.presentBindings->setBindings({
                    QRhiShaderResourceBinding::uniformBuffer(0,QRhiShaderResourceBinding::VertexStage|QRhiShaderResourceBinding::FragmentStage,m_uniforms.get()),
                    QRhiShaderResourceBinding::sampledTexture(1,QRhiShaderResourceBinding::FragmentStage,tile.display.get(),m_sampler.get())});
                create(tile.presentBindings);
            }
            const QRectF rect(source.rect);
            const QPointF points[]={rect.topLeft(),rect.topRight(),rect.bottomLeft(),rect.bottomLeft(),rect.topRight(),rect.bottomRight()};
            for(const auto &point:points) {
                const auto view=m_transform.map(point);
                vertices.push_back({float(view.x()),float(view.y()),float((point.x()-source.sourceRect.x())/source.sourceRect.width()),float((point.y()-source.sourceRect.y())/source.sourceRect.height())});
            }
        }
        if(!m_vertices) {m_vertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic,QRhiBuffer::VertexBuffer,int(vertices.size()*sizeof(Vertex))));create(m_vertices);}
        updates->updateDynamicBuffer(m_vertices.get(),0,int(vertices.size()*sizeof(Vertex)),vertices.data());
        if(!m_pipeline) {
            m_pipeline.reset(m_rhi->newGraphicsPipeline());
            m_pipeline->setShaderStages({{QRhiShaderStage::Vertex,m_vertex},{QRhiShaderStage::Fragment,m_fragment}});
            QRhiVertexInputLayout layout;layout.setBindings({{sizeof(Vertex)}});
            layout.setAttributes({{0,0,QRhiVertexInputAttribute::Float2,0},{0,1,QRhiVertexInputAttribute::Float2,8}});
            m_pipeline->setVertexInputLayout(layout);
            m_pipeline->setShaderResourceBindings(m_tiles.front().presentBindings.get());
            m_pipeline->setRenderPassDescriptor(m_pass);m_pipeline->setSampleCount(renderTarget()->sampleCount());
            create(m_pipeline);
        }
        if(!m_colourPipeline) {
            m_colourPipeline.reset(m_rhi->newGraphicsPipeline());
            m_colourPipeline->setShaderStages({{QRhiShaderStage::Vertex,m_colourVertex},{QRhiShaderStage::Fragment,m_colourFragment}});
            QRhiVertexInputLayout layout;layout.setBindings({{sizeof(Vertex)}});
            layout.setAttributes({{0,0,QRhiVertexInputAttribute::Float2,0}});
            m_colourPipeline->setVertexInputLayout(layout);m_colourPipeline->setFlags(QRhiGraphicsPipeline::UsesScissor);
            m_colourPipeline->setShaderResourceBindings(m_tiles.front().bindings.get());
            m_colourPipeline->setRenderPassDescriptor(m_colourPass.get());create(m_colourPipeline);
        }
        QMatrix4x4 matrix=m_rhi->clipSpaceCorrMatrix();matrix.ortho(0,float(m_size.width()),float(m_size.height()),0,-1,1);
        updates->updateDynamicBuffer(m_uniforms.get(),0,64,matrix.constData());
        const float sampling[4]={m_smooth ? 1.f : 0.f,0,0,0};updates->updateDynamicBuffer(m_uniforms.get(),64,16,sampling);
    }
    void render(QRhiCommandBuffer *cb) {
        if(qEnvironmentVariableIsSet("OMA_GPU_CANVAS_TRACE"))qInfo("canvas: render failed=%d frame=%d processor=%d",m_failed,bool(m_frame),bool(m_processor));
        if(m_failed || !m_frame || m_frame->tiles.empty() || !m_processor || m_size.isEmpty()) {resolveDevice();return;}
        auto *updates=m_rhi->nextResourceUpdateBatch();
        try {resources(updates);}catch(const std::exception &e) {updates->release();m_composite.reset();resolveDevice();fail(QString::fromUtf8(e.what()));return;}
        cb->resourceUpdate(updates);
        // Copies from the held composite: submitted and finished here, on
        // this thread, so it goes back to the compositor now. The same
        // whether this frame is presented or grabbed (a grab ends in no
        // frame signal), and the copies are a few MB on the card.
        if(m_composite)m_rhi->finish();
        resolveDevice();
        // Convert changed source pixels once. Panning and zooming sample the
        // resident display cache without repeating OCIO or reading pixels back.
        for(auto &tile:m_tiles)if(!tile.dirty.isEmpty()) {
            const auto size=tile.texture->pixelSize();const auto dirty=tile.dirty;
            cb->beginPass(tile.target.get(),Qt::transparent,{1,0});
            cb->setGraphicsPipeline(m_colourPipeline.get());
            cb->setViewport({0,0,float(size.width()),float(size.height())});
            // QRhi scissors use bottom-left coordinates even on Vulkan.
            cb->setScissor({dirty.x(),size.height()-dirty.y()-dirty.height(),dirty.width(),dirty.height()});
            cb->setShaderResources(tile.bindings.get());
            const QRhiCommandBuffer::VertexInput quad[]={{m_quad.get(),0}};
            cb->setVertexInput(0,1,quad);cb->draw(3);cb->endPass();
            m_counters->converted+=quint64(dirty.width())*dirty.height();tile.dirty={};
        }
        cb->beginPass(renderTarget(),Qt::transparent,{1,0});
        cb->setGraphicsPipeline(m_pipeline.get());
        const auto size=renderTarget()->pixelSize();cb->setViewport({0,0,float(size.width()),float(size.height())});
        const QRhiCommandBuffer::VertexInput vertexBindings[]={{m_vertices.get(),0}};
        cb->setVertexInput(0,1,vertexBindings);
        // A tile still waiting for its first pixels is left out, not shown as it was allocated.
        for(size_t i=0;i<m_tiles.size();++i) {if(!m_tiles[i].filled)continue;cb->setShaderResources(m_tiles[i].presentBindings.get());cb->draw(6,1,int(i)*6);}
        cb->endPass();++m_counters->frames;
        if(!m_announced) {
            m_announced=true;
            QMetaObject::invokeMethod(QCoreApplication::instance(),[item=m_item] {if(item)item->reportPresented();},Qt::QueuedConnection);
        }
        // Retain the GPU textures, not another reference to the source image.
        // GUI edits then detach only a changed tile in the next snapshot.
        m_frame.reset();
    }
};

CanvasItem::CanvasItem(QQuickItem *parent):QQuickItem(parent) {setFlag(ItemHasContents);setAcceptedMouseButtons(Qt::NoButton);}
void CanvasItem::submit(std::shared_ptr<const CanvasFrame> frame,O::ConstProcessorRcPtr processor,const QTransform &transform,bool smooth,
                        std::shared_ptr<const CanvasProof> proof) {
    // QPainter's unscaled image path snaps translations to device pixels,
    // including when SmoothPixmapTransform is set. Match that at 100% so
    // a fractional pan does not soften a hard edge only on the GPU path.
    const qreal dpr=window()?window()->effectiveDevicePixelRatio():1;
    const qreal sx=fixedColorBufferWidth()>0 && width()>0 ? fixedColorBufferWidth()/width() : dpr;
    const qreal sy=fixedColorBufferHeight()>0 && height()>0 ? fixedColorBufferHeight()/height() : dpr;
    const QTransform device=transform*QTransform::fromScale(sx,sy);
    QTransform aligned=transform;
    if(device.type()<=QTransform::TxTranslate)
        aligned.setMatrix(transform.m11(),transform.m12(),transform.m13(),
                          transform.m21(),transform.m22(),transform.m23(),
                          qRound(device.dx())/sx,qRound(device.dy())/sy,transform.m33());
    if(m_frame==frame && m_processor==processor && m_proof==proof && m_transform==aligned && m_smooth==smooth)return;
    m_frame=std::move(frame);m_processor=std::move(processor);m_proof=std::move(proof);m_transform=aligned;m_smooth=smooth;update();
}
QSGNode *CanvasItem::updatePaintNode(QSGNode *old,UpdatePaintNodeData *) {
    if(!window() || width()<=0 || height()<=0 || !m_frame || m_frame->tiles.empty() || !m_processor) {delete old;return nullptr;}
    auto *node=static_cast<CanvasRenderer *>(old);
    if(!node)node=new CanvasRenderer(window());
    if(!node->synchronize(this)) {delete node;return nullptr;}
    return node;
}
void CanvasItem::reportFailure(const QString &reason) {auto callback=failed;if(callback)callback(reason);}
void CanvasItem::reportPresented() {auto callback=presented;if(callback)callback();}
quint64 CanvasItem::memoryBudget() {
    bool ok=false;const quint64 mb=qEnvironmentVariable("OMA_GPU_BUDGET_MB").toULongLong(&ok);
    return (ok ? std::clamp(mb,quint64(1),quint64(4096)) : 512)*1024*1024;
}
}
