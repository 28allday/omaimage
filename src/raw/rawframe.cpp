#include "rawframe.h"
#include "dnginput.h"
#include <libraw/libraw.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <thread>

namespace omaraw {

const std::vector<std::string> &rawExtensions() {
    static const std::vector<std::string> list={
        "3fr","arw","cr2","cr3","crw","dcr","dng","erf","fff","iiq","k25","kdc","mef","mos","mrw",
        "nef","nrw","orf","pef","raf","raw","rw2","rwl","sr2","srf","srw","x3f"};
    return list;
}

static std::string extension(const std::string &path) {
    const auto dot=path.find_last_of('.');
    if(dot==std::string::npos || path.find('/',dot)!=std::string::npos)return {};
    std::string ext=path.substr(dot+1);
    std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c) {return char(std::tolower(c));});
    return ext;
}
bool isRawPath(const std::string &path) {
    const auto ext=extension(path);
    const auto &list=rawExtensions();
    return std::find(list.begin(),list.end(),ext)!=list.end();
}

bool isRawSource(const std::string &path) {
    if(extension(path)!="dng")return isRawPath(path);
    unsigned char head[3];
    std::ifstream file(path,std::ios::binary);
    if(!file.read(reinterpret_cast<char *>(head),3) || head[0]!=0xff || head[1]!=0xd8 || head[2]!=0xff)
        return true;
    auto raw=std::make_unique<LibRaw>();
    return !raw->open_file(path.c_str()) && raw->imgdata.idata.raw_count>0;
}

static bool invert(const float in[3][3],float out[3][3]) {
    const double a=in[0][0],b=in[0][1],c=in[0][2],d=in[1][0],e=in[1][1],f=in[1][2],g=in[2][0],h=in[2][1],i=in[2][2];
    const double det=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    if(std::fabs(det)<1e-12)return false;
    const double r[3][3]={{e*i-f*h,c*h-b*i,b*f-c*e},{f*g-d*i,a*i-c*g,c*d-a*f},{d*h-e*g,b*g-a*h,a*e-b*d}};
    for(int y=0;y<3;++y)for(int x=0;x<3;++x)out[y][x]=float(r[y][x]/det);
    return true;
}

bool decode(const std::string &path,Frame &frame,std::string &error) try {
    // open_buffer borrows its input until the decoder is destroyed.
    std::vector<uint8_t> input;
    const bool dng=extension(path)=="dng";
    if(dng && !prepareDng(path,input,error))return false;
    const auto fail=[&](int code,const char *message) {
        if(dng && code==LIBRAW_FILE_UNSUPPORTED)
            error="OmaImage could not read the full image in this DNG. Try exporting a separate uncompressed DNG or 16-bit TIFF from the original app.";
        else error=std::string(message)+" ("+libraw_strerror(code)+").";
        return false;
    };
    // LibRaw holds the whole unpacked sensor; keep it off the stack.
    auto raw=std::make_unique<LibRaw>();
    int rc=input.empty() ? raw->open_file(path.c_str()) : raw->open_buffer(input.data(),input.size());
    if(rc)return fail(rc,"This file could not be read as a camera RAW");
    auto &data=raw->imgdata;
    auto &p=data.params;
    p.output_bps=16;p.gamm[0]=1;p.gamm[1]=1;          // linear
    p.no_auto_bright=1;p.use_camera_wb=1;p.use_auto_wb=0;
    p.highlight=0;                                      // clip: every channel reaches white together
    p.user_flip=-1;                                     // the file's own orientation
    // Camera colour out, no matrix: white balance and the matrix are develop
    // decisions. Four-colour sensors have no 3x3 camera matrix, so LibRaw's
    // own sRGB conversion stands in and the matrix below stays identity.
    const bool threeColour=data.idata.colors==3;
    p.output_color=threeColour ? 0 : 1;
    rc=raw->unpack();
    if(rc)return fail(rc,"The RAW data could not be unpacked");
    rc=raw->dcraw_process();
    if(rc)return fail(rc,"The RAW data could not be processed");
    int status=0;
    std::unique_ptr<libraw_processed_image_t,decltype(&LibRaw::dcraw_clear_mem)> image(
        raw->dcraw_make_mem_image(&status),LibRaw::dcraw_clear_mem);
    if(!image || image->type!=LIBRAW_IMAGE_BITMAP || (image->colors!=3 && image->colors!=1) ||
       image->bits!=16 || image->width<1 || image->height<1 ||
       image->data_size<size_t(image->width)*image->height*image->colors*sizeof(uint16_t)) {
        error="The RAW data did not produce an RGB or monochrome image.";return false;
    }
    frame=Frame();
    frame.width=image->width;frame.height=image->height;
    const size_t count=size_t(image->width)*image->height*3;
    frame.rgb.resize(count);
    const bool monochrome=image->colors==1;
    if(!monochrome)std::memcpy(frame.rgb.data(),image->data,count*sizeof(uint16_t));
    else for(size_t i=0;i<count/3;++i) {
        uint16_t value;
        std::memcpy(&value,image->data+i*sizeof value,sizeof value);
        std::fill_n(frame.rgb.data()+3*i,3,value);
    }
    image.reset();

    const auto &colour=data.color;
    if(threeColour && !monochrome)for(int y=0;y<3;++y)for(int x=0;x<3;++x)frame.camToRec709[y][x]=colour.rgb_cam[y][x];
    const float *mul=colour.cam_mul[0]>0 && colour.cam_mul[1]>0 && colour.cam_mul[2]>0 ? colour.cam_mul : colour.pre_mul;
    if(!monochrome && mul[0]>0 && mul[1]>0 && mul[2]>0)for(int c=0;c<3;++c)frame.asShotMul[c]=mul[c]/mul[1];
    if(threeColour && !monochrome) {
        // LibRaw's table (non-DNG) or the DNG's own matrix; a DNG may carry
        // two, the second is normally the D65 one.
        auto take=[&](auto rows) {
            float m[3][3],inverse[3][3];double sum=0;
            for(int y=0;y<3;++y)for(int x=0;x<3;++x) {m[y][x]=rows[y][x];sum+=std::fabs(m[y][x]);}
            if(sum<1e-6 || !invert(m,inverse))return false;
            std::memcpy(frame.xyzToCam,m,sizeof m);return true;
        };
        frame.hasXyzToCam=take(colour.cam_xyz) || take(colour.dng_color[1].colormatrix) || take(colour.dng_color[0].colormatrix);
    }
    const float baseline=colour.dng_levels.baseline_exposure;
    frame.baselineExposure=std::isfinite(baseline) && std::fabs(baseline)<=8 ? baseline : 0;
    frame.make=data.idata.make;frame.model=data.idata.model;frame.lens=data.lens.Lens;
    frame.iso=data.other.iso_speed;frame.shutter=data.other.shutter;
    frame.aperture=data.other.aperture;frame.focal=data.other.focal_len;
    frame.timestamp=static_cast<long long>(data.other.timestamp);
    return true;
} catch(const std::bad_alloc &) {
    error="There is not enough memory to develop this camera RAW.";
    return false;
}

Frame reduce(const Frame &source,int longEdge) {
    const int longest=std::max(source.width,source.height);
    if(longEdge<1 || longest<=longEdge)return source;
    const int step=(longest+longEdge-1)/longEdge;
    // Copy the camera metadata without first copying the full-resolution
    // pixel vector: clear() would retain that allocation in the proxy.
    Frame out;
    for(int c=0;c<3;++c) {
        std::copy_n(source.camToRec709[c],3,out.camToRec709[c]);
        std::copy_n(source.xyzToCam[c],3,out.xyzToCam[c]);
    }
    std::copy_n(source.asShotMul,3,out.asShotMul);
    out.hasXyzToCam=source.hasXyzToCam;out.baselineExposure=source.baselineExposure;
    out.make=source.make;out.model=source.model;out.lens=source.lens;
    out.iso=source.iso;out.shutter=source.shutter;out.aperture=source.aperture;out.focal=source.focal;
    out.timestamp=source.timestamp;
    out.width=source.width/step;out.height=source.height/step;
    if(out.width<1 || out.height<1)return source;
    out.rgb.resize(size_t(out.width)*out.height*3);
    const unsigned workers=std::max(1u,std::min(std::thread::hardware_concurrency(),unsigned(out.height)));
    std::vector<std::thread> pool;
    for(unsigned worker=0;worker<workers;++worker)pool.emplace_back([&,worker] {
        const int from=int(size_t(out.height)*worker/workers),to=int(size_t(out.height)*(worker+1)/workers);
        const uint64_t area=uint64_t(step)*step;
        for(int y=from;y<to;++y)for(int x=0;x<out.width;++x) {
            uint64_t sum[3]={0,0,0};
            for(int j=0;j<step;++j) {
                const uint16_t *row=source.rgb.data()+(size_t(y*step+j)*source.width+size_t(x)*step)*3;
                for(int i=0;i<step;++i,row+=3) {sum[0]+=row[0];sum[1]+=row[1];sum[2]+=row[2];}
            }
            uint16_t *dest=out.rgb.data()+(size_t(y)*out.width+x)*3;
            for(int c=0;c<3;++c)dest[c]=uint16_t((sum[c]+area/2)/area);
        }
    });
    for(auto &thread:pool)thread.join();
    return out;
}

}
