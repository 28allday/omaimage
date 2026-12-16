#include "rawspatial.h"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <lensfun.h>
#include <mutex>

namespace omaraw {
namespace {
struct Profiles {
    lfDatabase db;
    std::mutex lock;
    Profiles() {db.Load();}
    const lfCamera *camera(const Frame &f) {
        if(f.model.empty())return nullptr;
        auto matches=db.FindCameras(nullptr,f.model.c_str());
        const auto *cam=matches?matches[0]:nullptr;
        lf_free(matches);
        return cam;
    }
};
Profiles &profiles() {static Profiles data;return data;}
std::string lower(std::string s) {
    for(char &c:s)c=char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
float light(const float *v) {return .2126f*v[0]+.7152f*v[1]+.0722f*v[2];}
double mix(double x,double y,double t) {return x+(y-x)*t;}
}

std::vector<std::string> lensProfiles(const Frame &f,const std::string &search) {
    auto &p=profiles();std::lock_guard<std::mutex> guard(p.lock);
    std::vector<std::string> result;
    if(search.empty()) {
        if(f.lens.empty())return {};
        auto matches=p.db.FindLenses(p.camera(f),nullptr,f.lens.c_str());
        if(matches)for(auto m=matches;*m;++m)result.emplace_back((*m)->Model);
        lf_free(matches);
    } else {
        const auto term=lower(search);
        auto all=p.db.GetLenses();
        if(all)for(auto m=all;*m;++m)if(lower((*m)->Model).find(term)!=std::string::npos)result.emplace_back((*m)->Model);
    }
    return result;
}

bool Calibration::valid() const {
    if(grid.size()!=side*side || name.empty() || name.size()>512)return false;
    for(const auto &n:grid) {
        for(float v:n)if(!std::isfinite(v) || std::abs(v)>32)return false;
        if(n[6]<=0)return false;
    }
    return true;
}

Calibration calibrate(const Frame &f,const std::string &name) {
    if(f.width<2 || f.height<2 || name.empty())return {};
    auto &p=profiles();std::lock_guard<std::mutex> guard(p.lock);
    const auto *camera=p.camera(f);
    const lfLens *lens=nullptr;
    const auto all=p.db.GetLenses();
    if(all)for(auto m=all;*m;++m)if(name==(*m)->Model && (!lens ||
        (camera && std::abs((*m)->CropFactor-camera->CropFactor)<std::abs(lens->CropFactor-camera->CropFactor))))lens=*m;
    if(!lens)return {};
    const float focal=f.focal>0?f.focal:lens->MinFocal;
    if(!(focal>0) || (f.focal<=0 && lens->MinFocal!=lens->MaxFocal))return {};
    lfModifier mod(lens,camera?camera->CropFactor:lens->CropFactor,f.width,f.height);
    const int flags=LF_MODIFY_TCA|LF_MODIFY_DISTORTION|(f.aperture>0?LF_MODIFY_VIGNETTING:0);
    const int used=mod.Initialize(lens,LF_PF_F32,focal,f.aperture,1000,0,LF_RECTILINEAR,flags|LF_MODIFY_SCALE,false);
    if(!(used&flags))return {};
    Calibration result;result.name=name;
    const int n=Calibration::side;
    for(int j=0;j<n;++j)for(int i=0;i<n;++i) {
        const float x=float(f.width-1)*i/(n-1),y=float(f.height-1)*j/(n-1);
        alignas(16) float xy[8]={x,y,x,y,x,y};
        if(used&(LF_MODIFY_DISTORTION|LF_MODIFY_TCA|LF_MODIFY_SCALE))
            mod.ApplySubpixelGeometryDistortion(x,y,1,1,xy);
        alignas(16) float v[4]={1,1,1,1};
        if(used&LF_MODIFY_VIGNETTING)mod.ApplyColorModification(v,xy[2],xy[3],1,1,LF_CR_3(RED,GREEN,BLUE),12);
        Calibration::Node node{};
        for(int k=0;k<6;k++)node[k]=xy[k]/((k%2?f.height:f.width)-1);
        node[6]=v[0];result.grid.push_back(node);
    }
    if(!result.valid())return {};
    return result;
}

void Spatial::clamp() {
    auto limit=[](double &v,double lo,double hi) {v=std::clamp(std::isfinite(v)?v:0.,lo,hi);};
    turns=(turns%4+4)%4;
    limit(angle,-45,45);
    limit(left,0,99);limit(right,0,99-left);limit(top,0,99);limit(bottom,0,99-top);
    for(double *v:{&distortion,&vignette,&redFringe,&blueFringe})limit(*v,-100,100);
    limit(sharpen,0,150);limit(radius,.5,3);
    for(double *v:{&masking,&lumaNoise,&colourNoise})limit(*v,0,100);
    if(!lens.valid())lens={};
    if(masks.size()>maxMasks)masks.resize(maxMasks);
    for(auto &m:masks) {
        for(double *v:{&m.x,&m.y,&m.endX,&m.endY})limit(*v,0,1);
        limit(m.feather,0,100);limit(m.exposure,-5,5);
        for(double *v:{&m.contrast,&m.saturation,&m.warmth})limit(*v,-100,100);
    }
}

Projection::Projection(const Frame &f,const Spatial &spatial):frame(f),s(spatial) {
    const int w=s.turns%2?f.height:f.width,h=s.turns%2?f.width:f.height;
    x0=std::min(w-1,int(std::round(w*s.left/100)));
    y0=std::min(h-1,int(std::round(h*s.top/100)));
    width=std::max(1,w-x0-int(std::round(w*s.right/100)));
    height=std::max(1,h-y0-int(std::round(h*s.bottom/100)));
    const double theta=s.angle*3.141592653589793/180;
    const double co=std::cos(theta),si=std::sin(theta);
    // Fit the inverse-rotated rectangle entirely inside the photograph.
    const double scale=1/(co+std::abs(si)*std::max(double(w)/h,double(h)/w));
    a=d=scale*co;b=scale*si;c=-b;
    for(int t=0;t<s.turns;t++) {std::swap(a,c);std::swap(b,d);c=-c;d=-d;}
    dx=(f.width-1)*.5+a*(x0-(w-1)*.5)+b*(y0-(h-1)*.5);
    dy=(f.height-1)*.5+c*(x0-(w-1)*.5)+d*(y0-(h-1)*.5);
    optics=s.distortion || s.vignette || s.redFringe || s.blueFringe || !s.lens.grid.empty();
    identity=!optics && !s.angle && !s.turns && !x0 && !y0 && width==f.width && height==f.height;
}

Calibration::Node Projection::map(double x,double y) const {
    const double u=(a*x+b*y+dx)/std::max(1,frame.width-1),v=(c*x+d*y+dy)/std::max(1,frame.height-1);
    Calibration::Node n={float(u),float(v),float(u),float(v),float(u),float(v),1};
    if(!optics)return n;
    if(!s.lens.grid.empty()) {
        constexpr int side=Calibration::side;
        const double gx=std::clamp(u,0.,1.)*(side-1),gy=std::clamp(v,0.,1.)*(side-1);
        const int i=std::min(int(gx),side-2),j=std::min(int(gy),side-2);
        const auto *p=s.lens.grid.data()+j*side+i;
        for(int k=0;k<7;k++)n[k]=mix(mix(p[0][k],p[1][k],gx-i),mix(p[side][k],p[side+1][k],gx-i),gy-j);
    }
    const double xx=(u-.5)*frame.width,yy=(v-.5)*frame.height;
    const double r2=4*(xx*xx+yy*yy)/(double(frame.width)*frame.width+double(frame.height)*frame.height);
    const double scale=(1+s.distortion*.003*r2)/(1+std::max(0.,s.distortion)*.003);
    for(int k=0;k<6;k++) {
        const double fringe=k<2?s.redFringe:k>=4?s.blueFringe:0;
        n[k]=.5+(n[k]-.5)*scale*(1+fringe*.00005);
    }
    if(s.vignette)n[6]*=std::exp2(s.vignette*.02*r2*r2);
    return n;
}

Point Projection::original(double u,double v) const {
    const auto n=map(std::clamp(u*width-.5,0.,double(width-1)),std::clamp(v*height-.5,0.,double(height-1)));
    return {std::clamp(double(n[2]),0.,1.),std::clamp(double(n[3]),0.,1.)};
}

void Projection::sample(int x,int y,uint16_t *rgb) const {
    if(!optics && !s.angle) {
        const auto *p=frame.rgb.data()+(size_t(c*x+d*y+dy)*frame.width+size_t(a*x+b*y+dx))*3;
        std::copy_n(p,3,rgb);return;
    }
    const auto n=map(x,y);
    for(int k=0;k<3;k++) {
        const double px=std::clamp(double(n[2*k]),0.,1.)*(frame.width-1),py=std::clamp(double(n[2*k+1]),0.,1.)*(frame.height-1);
        const int i=int(px),j=int(py),r=i+1<frame.width?3:0,bottom=j+1<frame.height?3*frame.width:0;
        const auto *p=frame.rgb.data()+(size_t(j)*frame.width+i)*3+k;
        const double val=mix(mix(p[0],p[r],px-i),mix(p[bottom],p[bottom+r],px-i),py-j);
        rgb[k]=uint16_t(std::clamp(val*n[6]+.5,0.,65535.));
    }
}

double Projection::coverage(const LocalMask &m,Point p) const {
    const double x=(p.x-m.x)*frame.width,y=(p.y-m.y)*frame.height;
    const double vx=(m.endX-m.x)*frame.width,vy=(m.endY-m.y)*frame.height;
    const double length2=vx*vx+vy*vy;
    if(length2<1e-12)return 0;
    const double distance=m.radial?std::sqrt((x*x+y*y)/length2):(x*vx+y*vy)/length2;
    const double feather=std::max(.00001,m.feather*.01);
    const double t=std::clamp(((m.radial?1:.5+feather*.5)-distance)/feather,0.,1.);
    const double weight=t*t*(3-2*t);
    return m.invert?1-weight:weight;
}

void Projection::adjust(int x,int y,float *rgba) const {
    if(s.masks.empty())return;
    const auto pt=original((x+.5)/width,(y+.5)/height);
    for(const auto &m:s.masks) {
        const double w=coverage(m,pt);
        if(!w)continue;
        const double l=light(rgba),factor=std::exp2(w*m.exposure),warm=std::exp2(w*m.warmth*.005);
        for(int k=0;k<3;k++) {
            const double v=l+(rgba[k]-l)*(1+w*m.saturation*.01);
            rgba[k]=(.18+(v-.18)*std::exp2(w*m.contrast*.01))*factor*(k==0?warm:k==2?1/warm:1);
        }
    }
}

void Projection::detailRow(const float *input,int stride,int rows,int start,int y,int count,float *out) const {
    // A bilateral mean separates luminance and chroma residuals. Sharpen
    // only the residual retained after denoising. A soft noise threshold
    // protects small variations in smooth areas when masking is raised.
    const float sigma=s.radius;
    const int reach=std::min(6,int(std::ceil(2*sigma)));
    float kernel[13];
    for(int i=-reach;i<=reach;i++)kernel[i+reach]=std::exp(-.5f*i*i/(sigma*sigma));
    for(int x=start;x<start+count;x++,out+=4) {
        const float *p=input+4*(size_t(y)*stride+x);
        const float lum=light(p),range=.02f+.24f*std::abs(lum);
        float sum[3]={},total=0;
        for(int j=std::max(0,y-reach);j<=std::min(rows-1,y+reach);j++)
            for(int i=std::max(0,x-reach);i<=std::min(stride-1,x+reach);i++) {
                const float *q=input+4*(size_t(j)*stride+i);
                const float diff=(light(q)-lum)/range;
                const float w=kernel[j-y+reach]*kernel[i-x+reach]/(1+diff*diff);
                for(int k=0;k<3;k++)sum[k]+=w*q[k];
                total+=w;
            }
        const float mean=light(sum)/total,residual=lum-mean;
        const float gate=s.masking?std::min(1.,std::abs(residual)/(range*s.masking*.004)):1;
        const float sharpened=mean+residual*(1-s.lumaNoise*.01)*(1+gate*s.sharpen*.01);
        for(int k=0;k<3;k++)out[k]=sharpened+mix(p[k]-lum,sum[k]/total-mean,s.colourNoise*.01);
        out[3]=1;
    }
}
}
