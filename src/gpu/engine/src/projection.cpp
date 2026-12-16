#include <oma/gpu/projection.h>
#if OMA_GPU_WITH_VULKAN
#include <libplacebo/vulkan.h>
#include <libplacebo/dispatch.h>
#include <libplacebo/shaders/custom.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <thread>
#include <vector>

namespace oma::gpu {
using Clock=std::chrono::steady_clock;
using Key=std::tuple<uint64_t,int,int,int,int>;
// A source tile is the layer's own extent, not the render rect: a text
// layer on an 8 MP canvas is a few hundred pixels wide, and a document
// with 142 of them must fit on the card.
// Keyed on the pixels and their size, never their position: a moved layer
// composites from the same tile at another offset and uploads nothing.
[[maybe_unused]] static Key key(const ProjectionLayer &l,ProjectionRect) {return {l.identity,0,0,l.extent.width,l.extent.height};}
static bool emptyExtent(const ProjectionLayer &l) {return l.extent.width<=0 || l.extent.height<=0;}
struct Projection::State {
    Options options;
    std::mutex mutex;
    explicit State(Options o):options(std::move(o)) {}
#if OMA_GPU_WITH_VULKAN
    struct Tile {pl_tex texture=nullptr;uint64_t revision=0,used=0;};
    pl_log log=nullptr;
    pl_vulkan vk=nullptr;
    pl_dispatch dispatch=nullptr;
    pl_tex output[2]={};
    // A persistent host-mapped staging buffer for the readback, so the copy
    // out of it can be split across threads.
    pl_buf staging=nullptr;
    // Per document: the whole image on the device (see Projection::mirror).
    struct Composite {pl_tex tex=nullptr;bool held=false;};
    std::map<uint64_t,Composite> composites;
    pl_tex lastOutput=nullptr;ProjectionRect lastRect;   // the previous render's result, for mirror()
    VkSemaphore heldSem=VK_NULL_HANDLE;uint64_t heldValue=0;
    std::map<Key,Tile> tiles;
    uint64_t tick=0;
    bool attempted=false;
    bool nativeFloatControls=false;
    // keepHeld: a composite the interface holds may be mid-copy on its queue, and
    // stays until it is released; everything else goes.
    void clear(bool keepHeld=false) {
        if(vk) {
            for(auto &entry:tiles)pl_tex_destroy(vk->gpu,&entry.second.texture);
            for(auto &t:output)pl_tex_destroy(vk->gpu,&t);
            pl_buf_destroy(vk->gpu,&staging);
            for(auto it=composites.begin();it!=composites.end();) {
                if(keepHeld && it->second.held) {++it;continue;}
                pl_tex_destroy(vk->gpu,&it->second.tex);it=composites.erase(it);
            }
            lastOutput=nullptr;
            for(auto &lv:levels)for(auto &t:lv)pl_tex_destroy(vk->gpu,&t);
            for(auto &t:tables)pl_tex_destroy(vk->gpu,&t.second);
        }
        tables.clear();
        levels.clear();
        tiles.clear();
    }
    ~State() {clear();if(vk && heldSem)pl_vulkan_sem_destroy(vk->gpu,&heldSem);pl_dispatch_destroy(&dispatch);if(options.vulkan)vk=nullptr;else pl_vulkan_destroy(&vk);pl_log_destroy(&log);}
    void init() {
        if(!attempted) {
            attempted=true;
            pl_log_params logging{};logging.log_level=PL_LOG_ERR;
            log=pl_log_create(PL_API_VER,&logging);
            auto p=pl_vulkan_default_params;p.allow_software=false;
            if(!options.deviceName.empty())p.device_name=options.deviceName.c_str();
            vk=options.vulkan?static_cast<pl_vulkan>(options.vulkan):pl_vulkan_create(log,&p);
            if(vk) {
                dispatch=pl_dispatch_create(log,vk->gpu);
                if(vk->api_version>=VK_API_VERSION_1_2) {
                    auto properties=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(vk->get_proc_addr(vk->instance,"vkGetPhysicalDeviceProperties2"));
                    if(properties) {
                        VkPhysicalDeviceFloatControlsProperties controls{};
                        controls.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES;
                        VkPhysicalDeviceProperties2 device{};
                        device.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;device.pNext=&controls;
                        properties(vk->phys_device,&device);
                        nativeFloatControls=controls.shaderDenormPreserveFloat32 &&
                            controls.shaderSignedZeroInfNanPreserveFloat32 && controls.shaderRoundingModeRTEFloat32;
                    }
                }
            }
        }
        if(!vk || !dispatch)throw std::runtime_error("Resident projection device unavailable");
    }
    uint64_t bytes() const {
        uint64_t n=0;
        for(const auto &e:tiles)n+=uint64_t(e.second.texture->params.w)*e.second.texture->params.h*16;
        for(auto t:output)if(t)n+=uint64_t(t->params.w)*t->params.h*16;
        for(const auto &lv:levels)for(auto t:lv)if(t)n+=uint64_t(t->params.w)*t->params.h*16;
        for(const auto &c:composites)if(c.second.tex)n+=uint64_t(c.second.tex->params.w)*c.second.tex->params.h*16;
        for(const auto &t:tables)n+=uint64_t(t.second->params.w)*t.second->params.h*std::max(1,t.second->params.d)*16;
        return n;
    }
    bool makeRoom(uint64_t required, const std::set<Key> &keep) {
        if (required > options.memoryBudgetBytes) return false;
        const uint64_t limit = options.memoryBudgetBytes - required;
        if (bytes() > limit) clearTables();
        while (bytes() > limit) {
            auto oldest = tiles.end();
            for (auto it = tiles.begin(); it != tiles.end(); ++it)
                if (!keep.count(it->first) && (oldest == tiles.end() || it->second.used < oldest->second.used)) oldest = it;
            if (oldest == tiles.end()) return false;
            pl_tex_destroy(vk->gpu,&oldest->second.texture);
            tiles.erase(oldest);
        }
        return true;
    }
    bool cached(const ProjectionLayer &l,ProjectionRect r) {
        auto it=tiles.find(key(l,r));
        if(it==tiles.end() || it->second.revision!=l.revision)return false;
        it->second.used=++tick;return true;
    }
    uint64_t residentRevision(const ProjectionLayer &l) {
        auto it=tiles.find(key(l,{}));
        return it==tiles.end()?0:it->second.revision;
    }
    static pl_shader_desc descriptor(const char *name,pl_tex texture) {
        pl_shader_desc d{};d.desc.name=name;d.desc.type=PL_DESC_SAMPLED_TEX;
        d.binding.object=texture;d.binding.sample_mode=PL_TEX_SAMPLE_NEAREST;
        d.binding.address_mode=PL_TEX_ADDRESS_CLAMP;return d;
    }
    // One source of a pass: a resident tile or a group's intermediate, at an
    // offset inside the rect, with the layer's compositing and an optional
    // mask tile whose alpha scales the source alpha.
    struct Src {pl_tex tex=nullptr;int ex=0,ey=0,ew=0,eh=0;float opacity=1,fill=1;int mode=0,cs=0,bs=0,cm=0,quant=0;pl_tex mask=nullptr;int mx=0,my=0,mw=0,mh=0;};
    struct Adjust {int op=0,space=0;float p[12]={0,0,0,0,0,0,0,0,0,0,0,0};const float *table=nullptr;int tableLen=0;};
    // A gradient map's table as a one-row texture, kept by its contents:
    // the same map renders every block of every frame from one upload.
    std::map<uint64_t,pl_tex> tables;
    void clearTables() {
        for(auto &t:tables)pl_tex_destroy(vk->gpu,&t.second);
        tables.clear();
    }
    pl_tex tableTexture(const float *rgb,int len,bool cube=false) {
        const size_t rows=cube?size_t(len)*len*len:size_t(len);
        const uint64_t tableBytes=uint64_t(rows)*16;
        if(tableBytes>options.memoryBudgetBytes)throw std::runtime_error("Lookup table exceeds the memory budget");
        uint64_t h=(1469598103934665603ULL^uint64_t(len))^(cube?0x9e3779b97f4a7c15ULL:0);
        const unsigned char *b=reinterpret_cast<const unsigned char *>(rgb);
        for(size_t i=0;i<rows*3*sizeof(float);++i)h=(h^b[i])*1099511628211ULL;
        if(auto it=tables.find(h);it!=tables.end())return it->second;
        if(tables.size()>=32 || bytes()>options.memoryBudgetBytes-tableBytes)clearTables();
        if(bytes()>options.memoryBudgetBytes-tableBytes)throw std::runtime_error("Lookup table exceeds the residency budget");
        auto caps=static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE);
        const auto format=pl_find_fmt(vk->gpu,PL_FMT_FLOAT,4,32,32,caps);
        if(!format)throw std::runtime_error("Gradient map table format unavailable");
        std::vector<float> rgba(rows*4);
        for(size_t i=0;i<rows;++i) {for(int c=0;c<3;++c)rgba[i*4+c]=rgb[i*3+c];rgba[i*4+3]=1;}
        pl_tex_params p{};p.w=len;p.h=cube?len:1;p.d=cube?len:0;p.format=format;p.sampleable=p.host_writable=true;
        pl_tex tex=pl_tex_create(vk->gpu,&p);
        if(!tex)throw std::runtime_error("Gradient map table allocation failed");
        pl_tex_transfer_params upload{};upload.tex=tex;upload.ptr=rgba.data();
        if(!pl_tex_upload(vk->gpu,&upload)) {pl_tex_destroy(vk->gpu,&tex);throw std::runtime_error("Gradient map table upload failed");}
        tables[h]=tex;return tex;
    }
    void pass(const std::vector<Src> &srcs,pl_tex backdrop,pl_tex target,bool first,const ProjectionRect &area,const Adjust *adj=nullptr) {
        std::vector<pl_shader_desc> bindings;
        std::vector<pl_shader_var> variables;
        // The shader variables keep c_str() pointers into these names, so the
        // container must never move an element: a deque, not a vector (a masked
        // layer and an adjustment overran the vector's reserve and freed them).
        std::deque<std::string> names;
        std::vector<int> ints;ints.reserve(srcs.size()*13);
        for(const auto &l:srcs) {ints.insert(ints.end(),{l.mode,l.cs,l.bs,l.ex,l.ey,l.ew,l.eh,l.cm,l.quant,l.mx,l.my,l.mw,l.mh});}
        std::string body="ivec2 p=ivec2(gl_GlobalInvocationID.xy);\n";
        if(backdrop) {bindings.push_back(descriptor("back_pixels",backdrop));body+="color=texelFetch(back_pixels,p,0);\n";}
        else body+="color=vec4(0.0);\n";

        auto var=[&](const std::string &name,const void *data,bool isInt) {
            names.push_back(name);pl_shader_var v{};v.var=isInt?pl_var_int(names.back().c_str()):pl_var_float(names.back().c_str());
            v.data=const_cast<void *>(data);v.dynamic=true;variables.push_back(v);return names.back();};
        int adjInts[2]={0,0};float adjP[12]={0,0,0,0,0,0,0,0,0,0,0,0};
        if(adj && adj->op) {
            adjInts[0]=adj->op;adjInts[1]=adj->space;for(int i=0;i<12;++i)adjP[i]=adj->p[i];
            const std::string opName=var("adj_op",adjInts,true),spaceName=var("adj_space",adjInts+1,true);
            // three vec4s of parameters: brightness-contrast uses the first two floats,
            // color balance all twelve (black, white, gamma, each per channel)
            for(int k=0;k<3;++k) {
                names.push_back(k==0?"adj_p":k==1?"adj_q":"adj_r");pl_shader_var v{};v.var=pl_var_vec4(names.back().c_str());v.data=adjP+4*k;v.dynamic=true;variables.push_back(v);
            }
            if(adj->op==3) {
                // color lookup: the cube as a 3D texture, tetrahedral as oma:color-lookup.
                // Vibrance (p.y) is one too, on a grid of whole 8-bit levels, then
                // Saturation: a lerp by p.x from 0.288 R + 0.712 G, as oma:vibrance.
                bindings.push_back(descriptor("adj_cube",tableTexture(adj->table,adj->tableLen,true)));
                const bool vibrance=adj->p[1]>0.5f;
                const std::string n1=std::to_string(adj->tableLen-1)+".0",n2=std::to_string(adj->tableLen-2);
                body+=vibrance?"if(color.a>0.0) { vec3 u=to3(color.rgb,"+spaceName+"); vec3 v=vec3(onlevels(u.r,"+n1+"),onlevels(u.g,"+n1+"),onlevels(u.b,"+n1+"));"
                              :"if(color.a>0.0) { vec3 v=clamp(to3(color.rgb,"+spaceName+"),0.0,1.0)*"+n1+";";
                body+=" ivec3 i0=min(ivec3(v),ivec3("+n2+")); vec3 d=v-vec3(i0);"
                      " vec3 c000=texelFetch(adj_cube,i0,0).rgb, c111=texelFetch(adj_cube,i0+ivec3(1),0).rgb, p1, p2; vec4 w;"
                      " if(d.r>d.g) { if(d.g>d.b) {p1=texelFetch(adj_cube,i0+ivec3(1,0,0),0).rgb;p2=texelFetch(adj_cube,i0+ivec3(1,1,0),0).rgb;w=vec4(1.0-d.r,d.r-d.g,d.g-d.b,d.b);}"
                      " else if(d.r>d.b) {p1=texelFetch(adj_cube,i0+ivec3(1,0,0),0).rgb;p2=texelFetch(adj_cube,i0+ivec3(1,0,1),0).rgb;w=vec4(1.0-d.r,d.r-d.b,d.b-d.g,d.g);}"
                      " else {p1=texelFetch(adj_cube,i0+ivec3(0,0,1),0).rgb;p2=texelFetch(adj_cube,i0+ivec3(1,0,1),0).rgb;w=vec4(1.0-d.b,d.b-d.r,d.r-d.g,d.g);} }"
                      " else { if(d.b>d.g) {p1=texelFetch(adj_cube,i0+ivec3(0,0,1),0).rgb;p2=texelFetch(adj_cube,i0+ivec3(0,1,1),0).rgb;w=vec4(1.0-d.b,d.b-d.g,d.g-d.r,d.r);}"
                      " else if(d.b>d.r) {p1=texelFetch(adj_cube,i0+ivec3(0,1,0),0).rgb;p2=texelFetch(adj_cube,i0+ivec3(0,1,1),0).rgb;w=vec4(1.0-d.g,d.g-d.b,d.b-d.r,d.r);}"
                      " else {p1=texelFetch(adj_cube,i0+ivec3(0,1,0),0).rgb;p2=texelFetch(adj_cube,i0+ivec3(1,1,0),0).rgb;w=vec4(1.0-d.g,d.g-d.r,d.r-d.b,d.b);} }"
                      " color=vec4(from3(w.x*c000+w.y*p1+w.z*p2+w.w*c111,"+spaceName+"),color.a);";
                if(vibrance)body+=" float g=dot(color.rgb,vec3(0.288,0.712,0.0)); color.rgb=clamp(vec3(g)+(color.rgb-vec3(g))*adj_p.x,0.0,1.0);";
                body+=" }\n";
            } else if(adj->op==5) {
                // a curve per channel on the gamma values, linear between the 256 measured levels, as oma:ps-brightness-contrast
                bindings.push_back(descriptor("adj_table",tableTexture(adj->table,adj->tableLen)));
                body+="if(color.a>0.0) { vec3 v=clamp(to3(color.rgb,"+spaceName+"),0.0,1.0)*255.0; ivec3 i0=min(ivec3(v),ivec3(254)); vec3 d=v-vec3(i0);"
                      " vec3 lo=vec3(texelFetch(adj_table,ivec2(i0.r,0),0).r,texelFetch(adj_table,ivec2(i0.g,0),0).g,texelFetch(adj_table,ivec2(i0.b,0),0).b);"
                      " vec3 hi=vec3(texelFetch(adj_table,ivec2(i0.r+1,0),0).r,texelFetch(adj_table,ivec2(i0.g+1,0),0).g,texelFetch(adj_table,ivec2(i0.b+1,0),0).b);"
                      " color=vec4(from3(mix(lo,hi,d),"+spaceName+"),color.a); }\n";
            } else if(adj->op==2) {
                // gradient map: luminosity of the gamma values into the table, as oma:gradient-map
                bindings.push_back(descriptor("adj_table",tableTexture(adj->table,adj->tableLen)));
                const std::string last=std::to_string(adj->tableLen-1),second=std::to_string(adj->tableLen-2);
                body+="if(color.a>0.0) { vec3 v=to3(color.rgb,"+spaceName+"); float y=clamp(0.30*v.r+0.59*v.g+0.11*v.b,0.0,1.0)*"+last+".0;"
                      " int k=min(int(y),"+second+"); float t=y-float(k);"
                      " vec3 lo=texelFetch(adj_table,ivec2(k,0),0).rgb,hi=texelFetch(adj_table,ivec2(k+1,0),0).rgb;"
                      " color=vec4(from3(mix(lo,hi,t),"+spaceName+"),color.a); }\n";
            } else
            body+="color=adjust(color,"+opName+","+spaceName+",adj_p,adj_q,adj_r);\n";
        }
        for(size_t i=0;i<srcs.size();++i) {
            const auto &l=srcs[i];const std::string n=std::to_string(i);const int *k=&ints[i*13];
            names.push_back("source_"+n);bindings.push_back(descriptor(names.back().c_str(),l.tex));
            const std::string source=names.back();
            // Select native shader branches by layer structure; offsets, opacity
            // and Fill stay dynamic so movement reuses the compiled program.
            const std::string opacity=var("opacity_"+n,&l.opacity,false),fill=var("fill_"+n,&l.fill,false),mode=(l.cm==ProjectionLayer::NativeUnion && l.mode==0)?"0":var("mode_"+n,k,true),cs=var("cs_"+n,k+1,true),bs=var("bs_"+n,k+2,true),
                ex=var("ex_"+n,k+3,true),ey=var("ey_"+n,k+4,true),ew=var("ew_"+n,k+5,true),eh=var("eh_"+n,k+6,true),cm=l.cm==ProjectionLayer::NativeUnion?"3":var("cm_"+n,k+7,true),quant=(l.cm==ProjectionLayer::NativeUnion && l.quant==0)?"0":var("q_"+n,k+8,true);
            body+="{ ivec2 q=p-ivec2("+ex+","+ey+"); vec4 f=(q.x>=0&&q.y>=0&&q.x<"+ew+"&&q.y<"+eh+")?texelFetch("+source+",q,0):vec4(0.0); float ov="+opacity+"; ";
            if(l.mask) {
                names.push_back("mask_"+n);bindings.push_back(descriptor(names.back().c_str(),l.mask));
                const std::string mask=names.back(),mx=var("mx_"+n,k+9,true),my=var("my_"+n,k+10,true),mw=var("mw_"+n,k+11,true),mh=var("mh_"+n,k+12,true);
                body+="ivec2 m=p-ivec2("+mx+","+my+"); ov*=(m.x>=0&&m.y>=0&&m.x<"+mw+"&&m.y<"+mh+")?texelFetch("+mask+",m,0).a:0.0; ";
            }
            body+="f=quantise(f,"+quant+","+cs+"); ";
            body+=(first && i==0 && l.cm!=ProjectionLayer::NativeUnion)?"f.a*=ov; color=f;":"color=compose(color,f,ov,"+fill+","+mode+","+cs+","+bs+","+cm+");";
            body+=" }\n";
        }
        // the legacy engine’s layer mode, per pixel: alpha by union; colours converted to
        // the composite space, the blend function run in the blend space, the
        // union lerp taken in the composite space, and the result brought back
        // to linear for the next layer. Space 1 is babl's sRGB TRC; space 2 the
        // imported-type hook's 1.45 gamma on linear values. Composite 2 is the
        // engine's replace, which a pass-through group with opacity or a mask
        // uses. A group result held in an 8- or 16-bit engine buffer rounds
        // to those bits in its composite space before it composites.
        const char *baseHeader=R"(
float to1(float v,int s) {
    if(s==1)return v>0.0031308?1.055*pow(v,1.0/2.4)-0.055:12.92*v;
    if(s==2) {float r=pow(abs(v),1.0/1.45);return v<0.0?-r:r;}
    return v;
}
float from1(float v,int s) {
    if(s==1)return v>0.04045?pow((v+0.055)/1.055,2.4):v/12.92;
    if(s==2) {float r=pow(abs(v),1.45);return v<0.0?-r:r;}
    return v;
}
vec3 to3(vec3 v,int s) {return s==0?v:vec3(to1(v.r,s),to1(v.g,s),to1(v.b,s));}
// A grid of n+1 nodes on whole 8-bit levels, floor(i*255/n+0.5): where v, 0..1, falls
// along it.
float levelnode(float i,float n) {return floor(i*255.0/n+0.5);}
float onlevels(float v,float n) {
    float x=clamp(v,0.0,1.0)*255.0,i=min(floor(x*n/255.0),n-1.0);
    if(x<levelnode(i,n) && i>0.0)i-=1.0; else if(x>levelnode(i+1.0,n) && i<n-1.0)i+=1.0;
    return clamp(i+(x-levelnode(i,n))/(levelnode(i+1.0,n)-levelnode(i,n)),0.0,n);
}
vec3 from3(vec3 v,int s) {return s==0?v:vec3(from1(v.r,s),from1(v.g,s),from1(v.b,s));}
vec4 quantise(vec4 f,int bits,int cs) {
    if(bits==0)return f;
    float m=bits==8?255.0:65535.0;
    vec3 c=to3(f.rgb,cs);
    c=floor(clamp(c,0.0,1.0)*m+0.5)/m;
    float a=floor(clamp(f.a,0.0,1.0)*m+0.5)/m;
    return vec4(from3(c,cs),a);
}
vec3 blendfn(vec3 b,vec3 f,int mode,float fill) {
    if(mode==1)return b*f;
    if(mode==2)return vec3(1.0)-(vec3(1.0)-b)*(vec3(1.0)-f);
    if(mode==3)return mix(2.0*b*f,vec3(1.0)-2.0*(vec3(1.0)-f)*(vec3(1.0)-b),greaterThanEqual(b,vec3(0.5)));
    if(mode==4)return min(b,f);
    if(mode==5)return max(b,f);
    if(mode==6)return abs(b-fill*f);   // PSD Fill weights the operation
    if(mode==7)return b+f-2.0*b*f;
    if(mode==8)return b+fill*f;
    if(mode==9)return b-f;
    if(mode==10) {
        vec3 hi=min(vec3(1.0)-(vec3(1.0)-b)*(vec3(1.0)-(f-0.5)*2.0),vec3(1.0));
        vec3 lo=min(b*(f*2.0),vec3(1.0));
        return mix(lo,hi,greaterThan(f,vec3(0.5)));
    }
    if(mode==11) {
        // the reference editor’s Lighter Color: the layer wins only when strictly lighter,
        // by the 0.30/0.59/0.11 luma on the blend values (bin/prepare-blend-modes)
        const vec3 lum=vec3(0.30,0.59,0.11);
        return dot(f,lum)>dot(b,lum)?f:b;
    }
    return f;
}
// The blend result in the composite space; with Fill below one on a
// fill-weighted mode the engine compensates the coverage afterwards, there.
vec3 blended(vec4 b,vec4 f,float fill,int mode,int cs,int bs,vec3 bc,vec3 fc) {
    vec3 blend=fc;
    if(mode!=0) {
        vec3 bb=bs==cs?bc:to3(b.rgb,bs),fb=bs==cs?fc:to3(f.rgb,bs);
        vec3 r=blendfn(bb,fb,mode,fill);
        blend=bs==cs?r:to3(from3(r,bs),cs);
        if(fill<1.0 && b.a>0.0 && f.a>0.0)blend=bc+(blend-bc)/fill;
    }
    return blend;
}
// A very small numerator cannot retain a floating-point product residual.
// Divide its integer significands and round once, including the subnormal range.
float nativeTinyQuotient(float numerator,float denominator) {
    uint nb=floatBitsToUint(numerator), db=floatBitsToUint(denominator);
    uint sign=(nb^db)&0x80000000u;
    nb&=0x7fffffffu;db&=0x7fffffffu;
    if(db==0u || nb>=0x7f800000u || db>=0x7f800000u)return numerator/denominator;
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
// Native document blend equations and evaluation order. The compatibility
// compositor above retains its independent colour-space and Fill semantics.
vec3 nativeBlend(vec3 b,vec3 f,int mode,float fill) {
    precise vec3 result=f;
    if(mode==1)result=b*f;
    else if(mode==2)result=b+f-b*f;
    else if(mode==3)result=mix(2.0*b*f,1.0-2.0*(1.0-b)*(1.0-f),greaterThanEqual(b,vec3(0.5)));
    else if(mode==4)result=mix(b,f,lessThan(f,b));
    else if(mode==5)result=mix(b,f,greaterThan(f,b));
    else if(mode==6)result=fill<1.0?abs(b-fill*f):abs(b-f);
    else if(mode==7)result=b+f-2.0*b*f;
    else if(mode==8) {
        result=fill<1.0?b+fill*f:b+f;
        if(fill<1.0)result=mix(result,vec3(0.0),lessThan(result,vec3(0.0)));
        result=mix(result,vec3(1.0),greaterThan(result,vec3(1.0)));
    }
    else if(mode==9) {result=b-f;result=mix(result,vec3(0.0),lessThan(result,vec3(0.0)));}
    else if(mode==10)result=mix(2.0*b*f,1.0-2.0*(1.0-b)*(1.0-f),greaterThanEqual(f,vec3(0.5)));
    else if(mode==11) {
        precise float back=.30*b.r+.59*b.g+.11*b.b;
        precise float front=.30*f.r+.59*f.g+.11*f.b;
        result=front>back?f:b;
    }
    return result;
}
vec4 compose(vec4 b,vec4 f,float ov,float fill,int mode,int cs,int bs,int cm) {
    if(cm==3) {   // the native float compositor, in document values
        precise float a=f.a*ov;
        if(a<=0.0)return b;
        // Match the native straight-colour compositor on an empty backdrop.
        if(b.a<=0.0)return vec4(f.rgb,a);
        precise float behind=b.a*(1.0-a), coverage=a+behind;
        precise vec3 paint=f.rgb;
        if(mode!=0 && b.a>0.0) {
            precise vec3 mixed=nativeBlend(b.rgb,f.rgb,mode,fill);
            paint=(1.0-b.a)*f.rgb+b.a*mixed;
        }
        precise vec3 numerator=paint*a+b.rgb*behind;
        precise vec3 quotient=numerator/coverage;
        // Retain the low product terms explicitly; this does not depend on
        // the implementation fusing a multiply-add for the division residual.
        precise vec3 qh=uintBitsToFloat(floatBitsToUint(quotient)&uvec3(0xfffff000u));
        precise vec3 ql=quotient-qh;
        precise float dh=uintBitsToFloat(floatBitsToUint(coverage)&0xfffff000u);
        precise float dl=coverage-dh;
        precise vec3 product=quotient*coverage;
        precise vec3 error=((qh*dh-product)+qh*dl+ql*dh)+ql*dl;
        precise vec3 residual=(numerator-product)-error;
        precise vec3 correction=residual/coverage;
        // The correction division also needs its low product terms when the
        // final result is next to a binary rounding midpoint.
        precise vec3 ch=uintBitsToFloat(floatBitsToUint(correction)&uvec3(0xfffff000u));
        precise vec3 cl=correction-ch;
        precise vec3 cp=correction*coverage;
        precise vec3 ce=((ch*dh-cp)+ch*dl+cl*dh)+cl*dl;
        precise vec3 cr=(residual-cp)-ce;
        precise vec3 refined=correction+cr/coverage;
        precise vec3 colour=quotient+refined;
        // Keep enough exponent headroom for the two compensated products.
        for(int channel=0;channel<3;++channel)
            if(abs(numerator[channel])<5.42101086242752217e-20)
                colour[channel]=nativeTinyQuotient(numerator[channel],coverage);
        return vec4(colour,coverage);
    }
    if(cm==2) {   // replace: colour and alpha lerp towards the layer by opacity*mask
        float na=(f.a-b.a)*ov+b.a;
        float ratio=ov*(na!=0.0?f.a/na:0.0);
        vec3 bc=to3(b.rgb,cs),fc=to3(f.rgb,cs);
        return vec4(from3((fc-bc)*ratio+bc,cs),na);
    }
    vec3 bc=to3(b.rgb,cs),fc=to3(f.rgb,cs);
    vec3 blend=blended(b,f,fill,mode,cs,bs,bc,fc);
    f.a*=ov;
    // gimp:normal's SIMD path (the engine's on x86) composites only where the
    // layer's coverage is positive; the other modes take it as it comes.
    if(mode==0 && f.a<=0.0)return b;
    if(cm==1) {   // clip to backdrop: the layer only tints what is already there
        if(b.a==0.0 || f.a==0.0)return b;
        return vec4(from3(blend*f.a+bc*(1.0-f.a),cs),b.a);
    }
    float a=f.a+(1.0-f.a)*b.a;
    if(f.a==0.0 || a==0.0)return vec4(b.rgb,a);
    if(b.a==0.0)return vec4(f.rgb,a);
    float ratio=f.a/a;
    vec3 oc=ratio*(b.a*(blend-fc)+fc-bc)+bc;
    return vec4(from3(oc,cs),a);
}
// An adjustment over the backdrop, colour only, where there is any alpha.
vec4 adjust(vec4 c,int op,int space,vec4 p,vec4 q,vec4 r) {
    if(op==0 || c.a<=0.0)return c;
    vec3 v=to3(c.rgb,space);
    if(op==1) {   // brightness-contrast: p.x = brightness/2, p.y = slant
        v=p.x<0.0?v*(1.0+p.x):v+(vec3(1.0)-v)*p.x;
        v=(v-0.5)*p.y+0.5;
    }
    if(op==4) {   // color balance, a Levels per channel: p = input black, q = input white, r = gamma (oma_ps_color_balance_apply)
        vec3 span=q.xyz-p.xyz;
        vec3 t=mix(vec3(greaterThanEqual(v,p.xyz)),clamp((v-p.xyz)/max(span,vec3(1e-6)),0.0,1.0),vec3(greaterThan(span,vec3(1e-6))));
        v=pow(t,r.xyz);
    }
    return vec4(from3(v,space),c.a);
}
)";
        const bool nativePass=std::any_of(srcs.begin(),srcs.end(),[](const Src &source){return source.cm==3;});
        if(nativePass && !nativeFloatControls)throw std::runtime_error("Native projection requires Float32 preservation controls");
        const std::string header=(nativePass?std::string(R"(#extension GL_EXT_spirv_intrinsics : require
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4464], 4459, 32);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4466], 4461, 32);
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4467], 4462, 32);
)"):std::string())+baseHeader;
        pl_shader sh=pl_dispatch_begin(dispatch);
        pl_custom_shader c{};c.header=header.c_str();c.body=body.c_str();c.input=PL_SHADER_SIG_NONE;c.output=PL_SHADER_SIG_COLOR;
        c.compute=true;c.compute_group_size[0]=16;c.compute_group_size[1]=16;
        c.descriptors=bindings.data();c.num_descriptors=int(bindings.size());
        c.variables=variables.data();c.num_variables=int(variables.size());
        if(!pl_shader_custom(sh,&c)) {pl_dispatch_abort(dispatch,&sh);throw std::runtime_error("Projection shader compilation failed");}
        pl_dispatch_params p{};p.shader=&sh;p.target=target;p.rect={0,0,area.width,area.height};
        if(!pl_dispatch_finish(dispatch,&p))throw std::runtime_error("Projection dispatch failed");
    }
    // Intermediates per nesting depth: level 0 is the document, each open
    // group composites its children one level up. Two per level, ping-pong.
    std::vector<std::array<pl_tex,2>> levels;
    Result render(const std::vector<ProjectionLayer> &layers,ProjectionRect r,float *into,bool readback) {
        Result result;init();
        const uint64_t targetBytes=uint64_t(r.width)*r.height*16;
        if(r.width<=0 || r.height<=0 || uint32_t(r.width)>vk->gpu->limits.max_tex_2d_dim || uint32_t(r.height)>vk->gpu->limits.max_tex_2d_dim ||
           layers.empty() || layers.size()>256)
            throw std::runtime_error("Projection stack exceeds texture or layer limits");
        // Structure: begins and ends balance, a mask follows a begin, depth is bounded.
        int depth=0,maxDepth=0;
        for(size_t i=0;i<layers.size();++i) {
            const auto &l=layers[i];
            if(l.kind==ProjectionLayer::GroupBegin) {if(++depth>6)throw std::runtime_error("Projection groups nest too deep");maxDepth=std::max(maxDepth,depth);}
            else if(l.kind==ProjectionLayer::GroupEnd) {if(--depth<0)throw std::runtime_error("Projection group end without begin");}
            else if(l.kind==ProjectionLayer::GroupMask) {if(i==0 || layers[i-1].kind!=ProjectionLayer::GroupBegin)throw std::runtime_error("Projection mask without its group");}
            else if(l.kind!=ProjectionLayer::Layer)throw std::runtime_error("Invalid projection entry");
        }
        if(depth!=0)throw std::runtime_error("Projection group left open");
        std::set<Key> protectedKeys;
        uint64_t required=targetBytes*2*(maxDepth+1);
        for(const auto &l:layers) {
            if(!l.identity || !std::isfinite(l.opacity) || l.opacity<0 || l.opacity>1 || l.mode<ProjectionLayer::Normal || l.mode>ProjectionLayer::LumaLightenOnly ||
               l.compositeSpace<ProjectionLayer::Linear || l.compositeSpace>ProjectionLayer::TextGamma || l.blendSpace<ProjectionLayer::Linear || l.blendSpace>ProjectionLayer::Srgb ||
               l.compositeMode<0 || l.compositeMode>ProjectionLayer::NativeUnion || (l.quantise!=0 && l.quantise!=8 && l.quantise!=16) ||
               (l.kind==ProjectionLayer::Layer && (!std::isfinite(l.fill) || l.fill<0 || (l.fill==0 && l.compositeMode!=ProjectionLayer::NativeUnion) || l.fill>1)) || l.adjust<0 || l.adjust>5 || (l.adjust==2 && (!l.adjTable || l.adjTableLen<2)) || (l.adjust==5 && (!l.adjTable || l.adjTableLen!=256)) ||
               (l.adjust==3 && (!l.adjTable || l.adjTableLen<2 || l.adjTableLen>256)) || l.adjSpace<0 || l.adjSpace>1)
                throw std::runtime_error("Invalid projection layer");
            if(l.kind==ProjectionLayer::GroupBegin || l.kind==ProjectionLayer::GroupEnd)continue;
            if(emptyExtent(l))continue;
            const uint64_t tileBytes=uint64_t(l.extent.width)*l.extent.height*16;
            const auto k=key(l,r);protectedKeys.insert(k);
            if(tiles.find(k)==tiles.end())required+=tileBytes;
            if(!cached(l,r) && !l.rgba)throw std::runtime_error("Resident projection source was evicted");
            if(l.rgba) {
                const bool partial=tiles.count(k) && tiles.at(k).revision!=0 && l.update.width>0 && l.update.height>0;
                const size_t n=partial?size_t(l.update.width)*l.update.height*4:size_t(l.extent.width)*l.extent.height*4;
                // Coverage may sit a step outside [0,1]: a filter chain or a
                // resampled Smart Object leaves it there and the engine
                // composites it as it is, by the union algebra the shader shares.
                // Reduce the predicate so the compiler can check several
                // samples at once, while still rejecting every NaN/infinity.
                bool finite=true;
                for(size_t i=0;i<n;++i)finite &= std::isfinite(l.rgba[i]);
                if(!finite)throw std::runtime_error("Nonfinite projection source");
            }
        }
        if(required>options.memoryBudgetBytes)throw std::runtime_error("Projection stack exceeds the memory budget");
        // A smaller dirty rectangle can use the existing output/intermediate
        // storage. Dispatch, download and mirror still use only its live area.
        auto discardTargets=[&](bool tight) {
            auto discard=[&](pl_tex &t,bool unused) {
                if(t && (t->params.w<r.width || t->params.h<r.height ||
                         (tight && (unused || t->params.w!=r.width || t->params.h!=r.height))))
                    pl_tex_destroy(vk->gpu,&t);
            };
            for(auto &t:output)discard(t,false);
            for(size_t i=0;i<levels.size();++i)for(auto &t:levels[i])discard(t,int(i)>=maxDepth);
        };
        auto allocationNeeded=[&] {
            uint64_t needed=required;
            for(auto t:output)if(t)needed-=targetBytes;
            for(int i=0;i<std::min<int>(maxDepth,levels.size());++i)for(auto t:levels[i])if(t)needed-=targetBytes;
            return needed;
        };
        discardTargets(false);
        uint64_t needed=allocationNeeded();
        // Reclaim oversized or unused targets before evicting source tiles.
        // Reuse must not refuse a job that fits with exact-size targets.
        if(bytes()>options.memoryBudgetBytes-needed) {
            discardTargets(true);
            needed=allocationNeeded();
        }
        if(!makeRoom(needed,protectedKeys))throw std::runtime_error("Projection residency budget exhausted");
        auto caps=static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE|PL_FMT_CAP_STORABLE|PL_FMT_CAP_RENDERABLE|PL_FMT_CAP_HOST_READABLE);
        const auto format=pl_find_fmt(vk->gpu,PL_FMT_FLOAT,4,32,32,caps);
        if(!format)throw std::runtime_error("Float projection storage unavailable");
        if(!(format->caps & PL_FMT_CAP_BLITTABLE))throw std::runtime_error("Float projection storage cannot take partial updates");
        for(const auto &l:layers) {
            if(l.kind==ProjectionLayer::GroupBegin || l.kind==ProjectionLayer::GroupEnd || emptyExtent(l))continue;
            auto &tile=tiles[key(l,r)];
            if(!tile.texture) {
                pl_tex_params p{};p.w=l.extent.width;p.h=l.extent.height;p.format=format;p.sampleable=p.host_writable=true;p.blit_dst=true;
                tile.texture=pl_tex_create(vk->gpu,&p);++result.imageAllocations;
            }
            if(!tile.texture) {tiles.erase(key(l,r));throw std::runtime_error("Projection source allocation failed");}
            if(l.rgba) {
                const bool partial=tile.revision!=0 && l.update.width>0 && l.update.height>0 &&
                    !(l.update.x==l.extent.x && l.update.y==l.extent.y && l.update.width==l.extent.width && l.update.height==l.extent.height);
                const ProjectionRect u=partial?l.update:l.extent;
                if(u.x<l.extent.x || u.y<l.extent.y || u.x+u.width>l.extent.x+l.extent.width || u.y+u.height>l.extent.y+l.extent.height)
                    throw std::runtime_error("Projection update leaves the tile");
                if(!partial) {
                    pl_tex_transfer_params upload{};upload.tex=tile.texture;upload.ptr=const_cast<float *>(l.rgba);
                    if(!pl_tex_upload(vk->gpu,&upload)) {tile.revision=0;throw std::runtime_error("Projection source upload failed");}
                } else {
                    // Upload through a staging texture and blit on the device to avoid a
                    // stall on the next readback.
                    pl_tex_params sp{};sp.w=u.width;sp.h=u.height;sp.format=format;sp.host_writable=true;sp.blit_src=true;
                    pl_tex staging=pl_tex_create(vk->gpu,&sp);
                    if(!staging)throw std::runtime_error("Projection update staging allocation failed");
                    pl_tex_transfer_params upload{};upload.tex=staging;upload.ptr=const_cast<float *>(l.rgba);
                    const bool up=pl_tex_upload(vk->gpu,&upload);
                    if(up) {
                        pl_tex_blit_params b{};b.src=staging;b.dst=tile.texture;b.sample_mode=PL_TEX_SAMPLE_NEAREST;
                        b.src_rc={0,0,0,u.width,u.height,1};
                        b.dst_rc={u.x-l.extent.x,u.y-l.extent.y,0,u.x-l.extent.x+u.width,u.y-l.extent.y+u.height,1};
                        pl_tex_blit(vk->gpu,&b);
                    }
                    pl_tex_destroy(vk->gpu,&staging);
                    if(!up) {tile.revision=0;throw std::runtime_error("Projection update upload failed");}
                }
                result.uploadedBytes+=uint64_t(u.width)*u.height*16;tile.revision=l.revision;
            }
            tile.used=++tick;
        }
        pl_tex_params p{};p.w=r.width;p.h=r.height;p.format=format;p.sampleable=true;
        p.storable=p.renderable=p.host_readable=true;p.host_writable=false;p.blit_src=true;
        for(auto &t:output)if(!t) {t=pl_tex_create(vk->gpu,&p);++result.imageAllocations;if(!t)throw std::runtime_error("Projection target allocation failed");}
        if(int(levels.size())<maxDepth)levels.resize(maxDepth);
        for(int d=0;d<maxDepth;++d)for(auto &t:levels[d])if(!t) {t=pl_tex_create(vk->gpu,&p);++result.imageAllocations;if(!t)throw std::runtime_error("Projection intermediate allocation failed");}
        pl_dispatch_reset_frame(dispatch);
        // Walk the stack with a level per open group. Each level keeps its
        // current texture and whether anything has been drawn into it yet.
        struct Level {pl_tex tex[2];int cur=0;bool first=true;ProjectionLayer group;pl_tex mask=nullptr;ProjectionRect maskExtent;};
        std::vector<Level> stack;
        stack.push_back({{output[0],output[1]},0,true,{},nullptr,{}});
        std::vector<Src> batch;
        auto srcOf=[&](const ProjectionLayer &l) {
            Src s;s.tex=tiles.at(key(l,r)).texture;s.ex=l.extent.x-r.x;s.ey=l.extent.y-r.y;s.ew=l.extent.width;s.eh=l.extent.height;
            s.opacity=l.opacity;s.fill=l.fill;s.mode=l.mode;s.cs=l.compositeSpace;s.bs=l.blendSpace;s.cm=l.compositeMode;return s;};
        auto flush=[&]() {
            if(batch.empty())return;
            Level &lv=stack.back();
            pass(batch,lv.first?nullptr:lv.tex[lv.cur],lv.tex[1-lv.cur],lv.first,r);
            lv.first=false;lv.cur=1-lv.cur;batch.clear();
        };
        for(size_t i=0;i<layers.size();++i) {
            const auto &l=layers[i];
            if(l.kind==ProjectionLayer::Layer) {
                if(emptyExtent(l))continue;
                batch.push_back(srcOf(l));
                if(batch.size()==7)flush();
            } else if(l.kind==ProjectionLayer::GroupBegin) {
                flush();
                const int d=int(stack.size());   // levels[d-1] serves depth d
                Level child{{levels[d-1][0],levels[d-1][1]},0,true,l,nullptr,{}};
                if(i+1<layers.size() && layers[i+1].kind==ProjectionLayer::GroupMask && !emptyExtent(layers[i+1])) {
                    const auto &m=layers[i+1];child.mask=tiles.at(key(m,r)).texture;child.maskExtent=m.extent;
                }
                if(l.passThrough) {   // children composite onto what is there: start from a copy of it
                    Level &parent=stack.back();
                    if(!parent.first) {pass({},parent.tex[parent.cur],child.tex[0],false,r);child.first=false;child.cur=0;}
                }
                stack.push_back(child);
            } else if(l.kind==ProjectionLayer::GroupEnd) {
                flush();
                Level child=stack.back();stack.pop_back();
                Level &parent=stack.back();
                if(child.group.adjust && !child.first) {   // the adjustment over the copied backdrop
                    Adjust a;a.op=child.group.adjust;a.space=child.group.adjSpace;for(int i=0;i<12;++i)a.p[i]=child.group.adj[i];
                    a.table=child.group.adjTable;a.tableLen=child.group.adjTableLen;
                    pass({},child.tex[child.cur],child.tex[1-child.cur],false,r,&a);child.cur=1-child.cur;
                }
                if(child.first)continue;   // an empty group: nothing to composite
                Src g;g.tex=child.tex[child.cur];g.ex=0;g.ey=0;g.ew=r.width;g.eh=r.height;
                g.opacity=child.group.opacity;g.mode=child.group.mode;g.cs=child.group.compositeSpace;g.bs=child.group.blendSpace;g.cm=child.group.compositeMode;g.quant=child.group.quantise;
                if(child.mask) {g.mask=child.mask;g.mx=child.maskExtent.x-r.x;g.my=child.maskExtent.y-r.y;g.mw=child.maskExtent.width;g.mh=child.maskExtent.height;}
                pass({g},parent.first?nullptr:parent.tex[parent.cur],parent.tex[1-parent.cur],parent.first,r);
                parent.first=false;parent.cur=1-parent.cur;
            }
        }
        flush();
        Level &top=stack.back();
        if(top.first) {pass({},nullptr,top.tex[0],false,r);top.cur=0;top.first=false;}   // nothing drew: a clear
        lastOutput=top.tex[top.cur];lastRect=r;
        if(!readback) {pl_gpu_flush(vk->gpu);result.usedVulkan=true;return result;}
        if(!into) {result.image=Image(r.width,r.height);into=result.image.rgba.data();}
        pl_tex_transfer_params download{};download.tex=top.tex[top.cur];download.rc={0,0,0,r.width,r.height,1};
        const char *viaPtr=std::getenv("OMA_GPU_PROJECTION_STAGING");   // =0: the plain download, for comparison
        if(viaPtr && viaPtr[0]=='0') {
            download.ptr=into;
            if(!pl_tex_download(vk->gpu,&download))throw std::runtime_error("Projection download failed");
        } else {
            if(!staging || staging->params.size<targetBytes) {
                pl_buf_destroy(vk->gpu,&staging);
                pl_buf_params bp{};bp.size=targetBytes;bp.host_mapped=true;bp.host_readable=true;bp.memory_type=PL_BUF_MEM_HOST;
                staging=pl_buf_create(vk->gpu,&bp);++result.imageAllocations;
                if(!staging || !staging->data)throw std::runtime_error("Projection staging allocation failed");
            }
            download.buf=staging;download.buf_offset=0;
            if(!pl_tex_download(vk->gpu,&download))throw std::runtime_error("Projection download failed");
            while(pl_buf_poll(vk->gpu,staging,UINT64_MAX)) {}
            // One core copies at about 6 GB/s here, the memory takes several times that.
            const size_t chunks=targetBytes<(size_t(16)<<20) ? 1 : std::min<size_t>(8,std::max(1u,std::thread::hardware_concurrency()));
            const size_t step=(targetBytes/chunks+15)&~size_t(15);
            std::vector<std::thread> copiers;
            for(size_t c=1;c<chunks;++c) {
                const size_t at=c*step;if(at>=targetBytes)break;
                copiers.emplace_back([=] {std::memcpy(reinterpret_cast<char *>(into)+at,reinterpret_cast<const char *>(staging->data)+at,std::min(step,targetBytes-at));});
            }
            std::memcpy(into,staging->data,std::min(step,targetBytes));
            for(auto &t:copiers)t.join();
        }
        result.downloadedBytes=targetBytes;result.usedVulkan=true;return result;
    }
    pl_fmt floatFormat() {
        return pl_find_fmt(vk->gpu,PL_FMT_FLOAT,4,32,32,static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE|PL_FMT_CAP_BLITTABLE));
    }
    int mirror(uint64_t doc,int iw,int ih,ProjectionRect r,const float *pixels,size_t stride) {
        init();
        if(iw<=0 || ih<=0 || r.width<=0 || r.height<=0 || r.x<0 || r.y<0 || r.x+r.width>iw || r.y+r.height>ih)return 1;
        auto &c=composites[doc];
        if(c.held)return 1;
        int created=0;
        if(c.tex && (c.tex->params.w!=iw || c.tex->params.h!=ih))pl_tex_destroy(vk->gpu,&c.tex);
        const uint64_t uploadBytes=pixels?uint64_t(r.width)*r.height*16:0;
        if(!makeRoom(uploadBytes+(c.tex?0:uint64_t(iw)*ih*16),{}))return 1;
        if(!c.tex) {
            const auto fmt=floatFormat();if(!fmt) {composites.erase(doc);return 1;}
            pl_tex_params p{};p.w=iw;p.h=ih;p.format=fmt;p.sampleable=p.blit_src=p.blit_dst=true;
            c.tex=pl_tex_create(vk->gpu,&p);if(!c.tex) {composites.erase(doc);return 1;}
            created=2;
        }
        pl_tex_blit_params b{};b.dst=c.tex;b.sample_mode=PL_TEX_SAMPLE_NEAREST;
        b.dst_rc={r.x,r.y,0,r.x+r.width,r.y+r.height,1};
        if(!pixels) {
            if(!lastOutput || r.x<lastRect.x || r.y<lastRect.y || r.x+r.width>lastRect.x+lastRect.width || r.y+r.height>lastRect.y+lastRect.height)return 1;
            const int sx=r.x-lastRect.x,sy=r.y-lastRect.y;
            b.src=lastOutput;b.src_rc={sx,sy,0,sx+r.width,sy+r.height,1};pl_tex_blit(vk->gpu,&b);
            return created;
        }
        // Whole upload into a staging texture and a device blit: a
        // sub-rectangle upload from a host pointer stalls (see render()).
        pl_tex_params sp{};sp.w=r.width;sp.h=r.height;sp.format=floatFormat();sp.host_writable=true;sp.blit_src=true;
        pl_tex stagingTex=pl_tex_create(vk->gpu,&sp);if(!stagingTex)return 1;
        pl_tex_transfer_params up{};up.tex=stagingTex;up.ptr=const_cast<float *>(pixels);up.row_pitch=stride==size_t(r.width)*16?0:stride;
        const bool ok=pl_tex_upload(vk->gpu,&up);
        if(ok) {b.src=stagingTex;b.src_rc={0,0,0,r.width,r.height,1};pl_tex_blit(vk->gpu,&b);}
        pl_tex_destroy(vk->gpu,&stagingTex);
        return ok?created:1;
    }
    bool hold(uint64_t doc,Projection::Held *out) {
        init();
        auto it=composites.find(doc);
        if(it==composites.end() || !it->second.tex || it->second.held)return false;
        if(!heldSem) {pl_vulkan_sem_params sp{};sp.type=VK_SEMAPHORE_TYPE_TIMELINE;heldSem=pl_vulkan_sem_create(vk->gpu,&sp);if(!heldSem)return false;}
        pl_vulkan_hold_params hp{};hp.tex=it->second.tex;hp.layout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;hp.qf=VK_QUEUE_FAMILY_IGNORED;
        hp.semaphore={heldSem,++heldValue};
        if(!pl_vulkan_hold_ex(vk->gpu,&hp))return false;
        it->second.held=true;pl_gpu_flush(vk->gpu);
        // Wait here, on the host: the interface's queue cannot wait on it,
        // and the engine thread waited for the download the same way.
        auto wait=reinterpret_cast<PFN_vkWaitSemaphores>(vk->get_proc_addr(vk->instance,"vkWaitSemaphores"));
        if(!wait)wait=reinterpret_cast<PFN_vkWaitSemaphores>(vk->get_proc_addr(vk->instance,"vkWaitSemaphoresKHR"));
        VkSemaphoreWaitInfo wi{};wi.sType=VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;wi.semaphoreCount=1;wi.pSemaphores=&heldSem;wi.pValues=&heldValue;
        if(!wait || wait(vk->device,&wi,UINT64_C(5000000000))!=VK_SUCCESS) {release(doc,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,0,0);return false;}
        out->image=reinterpret_cast<uint64_t>(pl_vulkan_unwrap(vk->gpu,it->second.tex,nullptr,nullptr));
        out->layout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;out->width=it->second.tex->params.w;out->height=it->second.tex->params.h;
        return true;
    }
    void release(uint64_t doc,int layout,uint64_t semaphore,uint64_t value) {
        auto it=composites.find(doc);
        if(it==composites.end() || !it->second.tex || !it->second.held)return;
        pl_vulkan_release_params rp{};rp.tex=it->second.tex;rp.layout=static_cast<VkImageLayout>(layout);rp.qf=VK_QUEUE_FAMILY_IGNORED;
        if(semaphore)rp.semaphore={reinterpret_cast<VkSemaphore>(semaphore),value};
        pl_vulkan_release_ex(vk->gpu,&rp);it->second.held=false;
    }
    void drop(uint64_t doc) {
        auto it=composites.find(doc);if(it==composites.end())return;
        if(vk)pl_tex_destroy(vk->gpu,&it->second.tex);
        composites.erase(it);
    }
    bool read(uint64_t doc,ProjectionRect r,float *pixels,size_t stride) {
        auto it=composites.find(doc);
        if(it==composites.end() || !it->second.tex || it->second.held || !pixels)return false;
        const auto *t=it->second.tex;
        if(r.width<=0 || r.height<=0 || r.x<0 || r.y<0 || r.x+r.width>t->params.w || r.y+r.height>t->params.h)return false;
        if(!makeRoom(uint64_t(r.width)*r.height*16,{}))return false;
        // A device blit into a rect-sized texture and a whole download of it:
        // sub-rectangle transfers with a row pitch have stalled here before.
        pl_tex_params p{};p.w=r.width;p.h=r.height;p.format=floatFormat();p.host_readable=true;p.blit_dst=true;
        pl_tex part=pl_tex_create(vk->gpu,&p);if(!part)return false;
        pl_tex_blit_params b{};b.src=it->second.tex;b.dst=part;b.sample_mode=PL_TEX_SAMPLE_NEAREST;
        b.src_rc={r.x,r.y,0,r.x+r.width,r.y+r.height,1};b.dst_rc={0,0,0,r.width,r.height,1};
        pl_tex_blit(vk->gpu,&b);
        pl_tex_transfer_params d{};d.tex=part;d.ptr=pixels;d.row_pitch=stride==size_t(r.width)*16?0:stride;
        const bool ok=pl_tex_download(vk->gpu,&d);
        pl_tex_destroy(vk->gpu,&part);
        return ok;
    }
#else
    int mirror(uint64_t,int,int,ProjectionRect,const float *,size_t) {return 1;}
    bool hold(uint64_t,Projection::Held *) {return false;}
    void release(uint64_t,int,uint64_t,uint64_t) {}
    void drop(uint64_t) {}
    bool read(uint64_t,ProjectionRect,float *,size_t) {return false;}
    void clear() {}
    bool cached(const ProjectionLayer &,ProjectionRect) {return false;}
    uint64_t residentRevision(const ProjectionLayer &) {return 0;}
    Result render(const std::vector<ProjectionLayer> &,ProjectionRect,float *,bool) {throw std::runtime_error("Built without Vulkan projection");}
#endif
};
Projection::Projection(Options o):state_(std::make_unique<State>(std::move(o))) {}
Projection::~Projection()=default;
bool Projection::supportsNativeCompositing() {
#if OMA_GPU_WITH_VULKAN
    std::lock_guard lock(state_->mutex);
    state_->init();
    return state_->nativeFloatControls;
#else
    return false;
#endif
}
bool Projection::cached(const ProjectionLayer &l,ProjectionRect r) {std::lock_guard lock(state_->mutex);return state_->cached(l,r);}
uint64_t Projection::residentRevision(const ProjectionLayer &l) {std::lock_guard lock(state_->mutex);return state_->residentRevision(l);}
void Projection::clear() {std::lock_guard lock(state_->mutex);state_->clear();}
int Projection::mirror(uint64_t d,int w,int h,ProjectionRect r,const float *p,size_t stride) {
    std::lock_guard lock(state_->mutex);
    try {return state_->mirror(d,w,h,r,p,stride);}catch(const std::exception &) {return 1;}
}
bool Projection::hold(uint64_t d,Held *out) {std::lock_guard lock(state_->mutex);try {return state_->hold(d,out);}catch(const std::exception &) {return false;}}
void Projection::release(uint64_t d,int layout,uint64_t sem,uint64_t value) {std::lock_guard lock(state_->mutex);state_->release(d,layout,sem,value);}
void Projection::drop(uint64_t d) {std::lock_guard lock(state_->mutex);state_->drop(d);}
bool Projection::read(uint64_t d,ProjectionRect r,float *p,size_t stride) {std::lock_guard lock(state_->mutex);try {return state_->read(d,r,p,stride);}catch(const std::exception &) {return false;}}
Result Projection::render(const std::vector<ProjectionLayer> &l,ProjectionRect r,float *into,bool download) {
    const auto start=Clock::now();Result result;
    std::lock_guard lock(state_->mutex);
    try {result=state_->render(l,r,into,download);}
    catch(const std::exception &e) {result={};result.fallbackReason=e.what();state_->clear(true);}
    result.milliseconds=std::chrono::duration<double,std::milli>(Clock::now()-start).count();return result;
}
}
