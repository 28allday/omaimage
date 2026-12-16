#include "rawdevelop.h"
#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace omaraw {

void Settings::clamp() {
    auto limit=[](double &v,double lo,double hi) {v=std::isfinite(v) ? std::min(hi,std::max(lo,v)) : 0;};
    if(!std::isfinite(temperature))temperature=6500;
    limit(temperature,2000,25000);limit(tint,-150,150);limit(exposure,-5,5);
    limit(contrast,-100,100);limit(highlights,-100,100);limit(shadows,-100,100);
    limit(whites,-100,100);limit(blacks,-100,100);limit(vibrance,-100,100);limit(saturation,-100,100);
    for(size_t i=0;i<curve.size();i++) {
        if(!std::isfinite(curve[i]))curve[i]=i/4.;
        limit(curve[i],0,1);
    }
    for(auto &band:mixer) {limit(band.hue,-30,30);limit(band.saturation,-100,100);limit(band.luminance,-100,100);}
    if(version<3)spatial={};else spatial.clamp();
    if(version==1) {curve={0,.25,.5,.75,1};mixer={};}
}
bool Settings::operator==(const Settings &o) const {
    return version==o.version && asShot==o.asShot && temperature==o.temperature && tint==o.tint &&
        exposure==o.exposure && contrast==o.contrast && highlights==o.highlights && shadows==o.shadows &&
        whites==o.whites && blacks==o.blacks && vibrance==o.vibrance && saturation==o.saturation &&
        curve==o.curve && mixer==o.mixer && spatial==o.spatial;
}

// ---- temperature and tint ------------------------------------------------
// The Planckian locus after Kim et al. (2002), 1667..25000 K, in CIE 1960 uv.
// Tint is the distance from the locus along its normal, 3000 units to one uv
// unit. Both numbers describe the LIGHT, so the picture moves the other way:
// a higher temperature names a bluer light and warms the picture, a positive
// tint names a greener light (above the locus) and moves the picture toward
// magenta.
static void locusXy(double T,double &x,double &y) {
    T=std::min(25000.0,std::max(1667.0,T));
    const double t=1e3/T,t2=t*t,t3=t2*t;
    x=T<=4000 ? -0.2661239*t3-0.2343589*t2+0.8776956*t+0.179910
              : -3.0258469*t3+2.1070379*t2+0.2226347*t+0.240390;
    const double x2=x*x,x3=x2*x;
    y=T<=2222 ? -1.1063814*x3-1.34811020*x2+2.18555832*x-0.20219683 :
      T<=4000 ? -0.9549476*x3-1.37418593*x2+2.09137015*x-0.16748867 :
                 3.0817580*x3-5.87338670*x2+3.75112997*x-0.37001483;
}
static void xyToUv(double x,double y,double &u,double &v) {const double d=-2*x+12*y+3;u=4*x/d;v=6*y/d;}
static void uvToXy(double u,double v,double &x,double &y) {const double d=2*u-8*v+4;x=3*u/d;y=2*v/d;}
static void locusUv(double T,double &u,double &v) {double x,y;locusXy(T,x,y);xyToUv(x,y,u,v);}
// Unit normal of the locus at T with a positive v component (the green side).
static void locusNormal(double T,double &nu,double &nv) {
    double u0,v0,u1,v1;const double step=std::max(1.0,T*1e-3);
    locusUv(T-step,u0,v0);locusUv(T+step,u1,v1);
    double tu=u1-u0,tv=v1-v0;const double length=std::hypot(tu,tv);
    tu/=length;tv/=length;nu=-tv;nv=tu;
    if(nv<0) {nu=-nu;nv=-nv;}
}
void balanceToXy(double temperature,double tint,double &x,double &y) {
    double u,v,nu,nv;locusUv(temperature,u,v);locusNormal(temperature,nu,nv);
    uvToXy(u+nu*tint/3000,v+nv*tint/3000,x,y);
}
void xyToBalance(double x,double y,double &temperature,double &tint) {
    double u,v;xyToUv(x,y,u,v);
    auto distance=[&](double mired) {double lu,lv;locusUv(1e6/mired,lu,lv);return std::hypot(u-lu,v-lv);};
    // The distance has one minimum along the locus; scan, then narrow.
    double best=40,bestDistance=1e9;
    for(double mired=40;mired<=600;mired+=4) {const double d=distance(mired);if(d<bestDistance) {bestDistance=d;best=mired;}}
    double lo=std::max(40.0,best-4),hi=std::min(600.0,best+4);
    for(int i=0;i<60;++i) {
        const double a=lo+(hi-lo)/3,b=hi-(hi-lo)/3;
        if(distance(a)<distance(b))hi=b;else lo=a;
    }
    temperature=1e6/((lo+hi)/2);
    double lu,lv,nu,nv;locusUv(temperature,lu,lv);locusNormal(temperature,nu,nv);
    tint=3000*((u-lu)*nu+(v-lv)*nv);
}

// ---- white balance -------------------------------------------------------
static const float XYZ_TO_REC709[3][3]={{3.2404542f,-1.5371385f,-0.4985314f},{-0.9692660f,1.8760108f,0.0415560f},{0.0556434f,-0.2040259f,1.0572252f}};
static const float (*balanceMatrix(const Frame &frame))[3] {return frame.hasXyzToCam ? frame.xyzToCam : XYZ_TO_REC709;}

static bool invert3(const float in[3][3],double out[3][3]) {
    const double a=in[0][0],b=in[0][1],c=in[0][2],d=in[1][0],e=in[1][1],f=in[1][2],g=in[2][0],h=in[2][1],i=in[2][2];
    const double det=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    if(std::fabs(det)<1e-12)return false;
    const double r[3][3]={{e*i-f*h,c*h-b*i,b*f-c*e},{f*g-d*i,a*i-c*g,c*d-a*f},{d*h-e*g,b*g-a*h,a*e-b*d}};
    for(int y=0;y<3;++y)for(int x=0;x<3;++x)out[y][x]=r[y][x]/det;
    return true;
}
// Raw multipliers (green one) that neutralise light of this balance.
static bool multipliersFor(const Frame &frame,double temperature,double tint,double mul[3]) {
    double x,y;balanceToXy(temperature,tint,x,y);
    if(y<1e-6)return false;
    const double XYZ[3]={x/y,1,(1-x-y)/y};
    const auto *m=balanceMatrix(frame);
    double response[3];
    for(int c=0;c<3;++c) {response[c]=m[c][0]*XYZ[0]+m[c][1]*XYZ[1]+m[c][2]*XYZ[2];if(response[c]<1e-6)return false;}
    for(int c=0;c<3;++c)mul[c]=response[1]/response[c];
    return true;
}
// The light a set of raw multipliers neutralises.
static bool balanceFor(const Frame &frame,const double mul[3],double &temperature,double &tint) {
    double inverse[3][3];
    if(!invert3(balanceMatrix(frame),inverse))return false;
    const double response[3]={1/mul[0],1/mul[1],1/mul[2]};
    double XYZ[3];
    for(int c=0;c<3;++c)XYZ[c]=inverse[c][0]*response[0]+inverse[c][1]*response[1]+inverse[c][2]*response[2];
    const double sum=XYZ[0]+XYZ[1]+XYZ[2];
    if(sum<1e-9 || XYZ[0]<=0 || XYZ[1]<=0)return false;
    xyToBalance(XYZ[0]/sum,XYZ[1]/sum,temperature,tint);
    return true;
}
// The as-shot multipliers in the scale multipliersFor() answers in. With a
// camera matrix those are the file's; without one the as-shot light is
// declared to be D65 and everything is relative to that.
static void asShotMultipliers(const Frame &frame,double mul[3]) {
    if(frame.hasXyzToCam) {for(int c=0;c<3;++c)mul[c]=frame.asShotMul[c];return;}
    mul[0]=mul[1]=mul[2]=1;   // XYZ_TO_REC709 maps D65 to equal responses
}
void asShotBalance(const Frame &frame,double &temperature,double &tint) {
    double mul[3];asShotMultipliers(frame,mul);
    if(!balanceFor(frame,mul,temperature,tint)) {temperature=6500;tint=0;}
    temperature=std::min(25000.0,std::max(2000.0,temperature));tint=std::min(150.0,std::max(-150.0,tint));
}
bool neutralBalance(const Frame &frame,int px,int py,double &temperature,double &tint) {
    if(px<0 || py<0 || px>=frame.width || py>=frame.height)return false;
    double sum[3]={0,0,0};int count=0;
    for(int y=std::max(0,py-2);y<=std::min(frame.height-1,py+2);++y)
        for(int x=std::max(0,px-2);x<=std::min(frame.width-1,px+2);++x,++count)
            for(int c=0;c<3;++c)sum[c]+=frame.rgb[(size_t(y)*frame.width+x)*3+c]/65535.0;
    double base[3],mul[3];asShotMultipliers(frame,base);
    for(int c=0;c<3;++c) {
        const double mean=sum[c]/count;
        if(mean<0.002 || mean>0.98)return false;   // too dark to trust, or clipped
        mul[c]=base[c]/mean;
    }
    const double green=mul[1];for(int c=0;c<3;++c)mul[c]/=green;
    if(!balanceFor(frame,mul,temperature,tint))return false;
    temperature=std::min(25000.0,std::max(2000.0,temperature));tint=std::min(150.0,std::max(-150.0,tint));
    return true;
}

// ---- the chain -----------------------------------------------------------
namespace {
struct Chain {
    float gain[3]={1,1,1};
    float matrix[3][3];
    double exposure=1,gamma=1,clip=1,knee=0.7,slope=1;   // slope: shoulder gradient at the knee
    double blackPoint=0,whitePoint=1,shadows=0,highlights=0;
    bool contrast=false,shoulder=false,tone=false,colour=false;
    float saturation=1,vibrance=0;
    float tableMax=1;                 // the largest magnitude the matrix can produce from clipped input
    std::array<double,5> points;
    std::array<Settings::ColourBand,8> mixer;
    bool customCurve=false,customColour=false;

    Chain(const Frame &frame,Settings s) {
        s.clamp();
        if(!s.asShot) {
            double wanted[3],base[3];asShotMultipliers(frame,base);
            if(multipliersFor(frame,s.temperature,s.tint,wanted)) {
                double g[3],least=1e9;
                for(int c=0;c<3;++c) {g[c]=wanted[c]/base[c];least=std::min(least,g[c]);}
                for(int c=0;c<3;++c)gain[c]=float(g[c]/least);
            }
        }
        for(int y=0;y<3;++y) {
            float positive=0,negative=0;
            for(int x=0;x<3;++x) {matrix[y][x]=frame.camToRec709[y][x];(matrix[y][x]>0 ? positive : negative)+=std::fabs(matrix[y][x]);}
            tableMax=std::max({tableMax,positive,negative});
        }
        exposure=std::pow(2.0,s.exposure+frame.baselineExposure);
        gamma=std::pow(1.6,s.contrast/100);contrast=s.contrast!=0;
        clip=contrasted(exposure);
        shoulder=clip>1;if(shoulder)slope=(clip-knee)/(1-knee);
        blackPoint=-s.blacks/100*0.12;whitePoint=1-s.whites/100*0.25;
        shadows=s.shadows/100*0.22;highlights=s.highlights/100*0.22;
        tone=s.blacks!=0 || s.whites!=0 || s.shadows!=0 || s.highlights!=0;
        saturation=float(1+s.saturation/100);vibrance=float(s.vibrance/100);
        colour=s.saturation!=0 || s.vibrance!=0;
        points=s.curve;mixer=s.mixer;
        customCurve=s.version>=2 && points!=Settings().curve;
        if(s.version>=2)for(const auto &band:mixer)
            customColour=customColour || band.hue!=0 || band.saturation!=0 || band.luminance!=0;
    }
    double contrasted(double a) const {return contrast ? 0.18*std::pow(a/0.18,gamma) : a;}
    // Steps 3 to 6 for one channel magnitude.
    double curve(double a) const {
        a=contrasted(a*exposure);
        if(shoulder && a>knee) {
            const double u=(a-knee)/(clip-knee);
            // Rational roll-off: gradient one at the knee, reaches one at the
            // exposed sensor clip; beyond it (the matrix can overshoot) the
            // end gradient continues.
            a=u<=1 ? knee+(1-knee)*slope*u/(1+(slope-1)*u) : 1+(1-knee)/slope*(u-1);
        }
        if(tone) {
            double p=std::pow(a,1/2.2);
            p=std::max(0.0,(p-blackPoint)/(whitePoint-blackPoint));
            if(p<1)p+=shadows*4*p*(1-p)*(1-p);
            const double m=std::min(1.0,std::max(0.0,(p-0.35)/0.65));
            p=std::max(0.0,p+highlights*m*m);
            a=std::pow(p,2.2);
        }
        return a;
    }
    void colourStep(float *rgb) const {
        const float luminance=0.2126f*rgb[0]+0.7152f*rgb[1]+0.0722f*rgb[2];
        const float high=std::max({rgb[0],rgb[1],rgb[2]}),low=std::min({rgb[0],rgb[1],rgb[2]});
        const float already=high>1e-6f ? std::min(1.f,std::max(0.f,(high-low)/high)) : 0;
        // Vibrance moves muted colours most and saturated ones least.
        const float factor=std::max(0.f,saturation*(1+vibrance*(1-already)));
        for(int c=0;c<3;++c)rgb[c]=luminance+(rgb[c]-luminance)*factor;
    }
    void balanced(const uint16_t *in,float *rgb) const {
        float cam[3];
        for(int c=0;c<3;++c)cam[c]=std::min(1.f,in[c]*(1/65535.f)*gain[c]);
        for(int c=0;c<3;++c)rgb[c]=matrix[c][0]*cam[0]+matrix[c][1]*cam[1]+matrix[c][2]*cam[2];
    }
    void finish(float *rgb) const {
        if(!customCurve && !customColour)return;
        if(!customCurve && rgb[0]==rgb[1] && rgb[1]==rgb[2])return;
        double v[3];
        for(int c=0;c<3;c++) {
            v[c]=std::copysign(std::pow(std::fabs(rgb[c]),1/2.2),rgb[c]);
            if(customCurve) {
                // Endpoints translate values outside SDR; never clip HDR or
                // negative working colours merely because the graph is 0..1.
                if(v[c]<0)v[c]+=points[0];
                else if(v[c]>=1)v[c]+=points[4]-1;
                else {double at=v[c]*4;int i=int(at);v[c]=points[i]+(points[i+1]-points[i])*(at-i);}
            }
        }
        if(customColour) {
            const double hi=std::max({v[0],v[1],v[2]}),lo=std::min({v[0],v[1],v[2]}),chroma=hi-lo;
            // Neutral pixels have no hue and remain neutral and unchanged.
            if(chroma>1e-9) {
                double hue=hi==v[0]?(v[1]-v[2])/chroma:hi==v[1]?2+(v[2]-v[0])/chroma:4+(v[0]-v[1])/chroma;
                hue*=60;if(hue<0)hue+=360;
                static constexpr double centres[]={0,30,60,120,180,240,270,300,360};
                int i=0;while(i<7 && hue>=centres[i+1])++i;
                const double u=(hue-centres[i])/(centres[i+1]-centres[i]);
                const double t=u*u*(3-2*u); // smooth transitions at sector centres
                const auto &a=mixer[i],&b=mixer[(i+1)%8];
                const double shift=a.hue+(b.hue-a.hue)*t;
                const double sat=1+(a.saturation+(b.saturation-a.saturation)*t)/100;
                const double light=std::exp2((a.luminance+(b.luminance-a.luminance)*t)/220);
                if(!customCurve && shift==0 && sat==1 && light==1)return;
                const double luminance=.2126*v[0]+.7152*v[1]+.0722*v[2];
                double h=std::fmod(hue+shift+360,360)/60,x=chroma*(1-std::fabs(std::fmod(h,2)-1));
                double rotated[3]={0,0,0};
                switch(int(h)) {
                case 0:rotated[0]=chroma;rotated[1]=x;break;
                case 1:rotated[0]=x;rotated[1]=chroma;break;
                case 2:rotated[1]=chroma;rotated[2]=x;break;
                case 3:rotated[1]=x;rotated[2]=chroma;break;
                case 4:rotated[0]=x;rotated[2]=chroma;break;
                default:rotated[0]=chroma;rotated[2]=x;break;
                }
                const double centre=.2126*rotated[0]+.7152*rotated[1]+.0722*rotated[2];
                for(int c=0;c<3;c++)v[c]=(luminance+(rotated[c]-centre)*sat)*light;
            }
        }
        for(int c=0;c<3;c++)rgb[c]=float(std::copysign(std::pow(std::fabs(v[c]),2.2),v[c]));
    }
};

template<class Rows> void banded(int rows,Rows work) {
    const unsigned workers=std::max(1u,std::min(std::thread::hardware_concurrency(),unsigned(std::max(1,rows/16))));
    if(workers==1) {work(0,rows);return;}
    std::vector<std::thread> pool;
    for(unsigned w=0;w<workers;++w)pool.emplace_back([=] {work(int(size_t(rows)*w/workers),int(size_t(rows)*(w+1)/workers));});
    for(auto &thread:pool)thread.join();
}
void develop(const Frame &frame,Settings settings,int x0,int y0,int width,int rows,float *rgba,bool exact) {
    if(frame.width<1 || frame.height<1 || !rgba || frame.rgb.size()!=size_t(frame.width)*frame.height*3)return;
    settings.clamp();
    const Projection projection(frame,settings.spatial);
    if(y0<0 || rows<1 || y0>projection.height-rows)return;
    if(width==-1)width=projection.width;
    if(x0<0 || width<1 || x0>projection.width-width)return;
    const Chain chain(frame,settings);
    constexpr int N=16384;
    const double top=chain.tableMax;
    const float scale=float(N/std::sqrt(top));
    std::vector<float> table;
    if(!exact) {
        table.resize(N+2);
        for(int i=0;i<N+2;++i) {const double t=double(i)/N;table[i]=float(chain.curve(t*t*top));}
    }
    const bool detail=settings.spatial.detail();
    const int halo=detail?int(std::ceil(2*settings.spatial.radius)):0;
    const int left=std::max(0,x0-halo),right=std::min(projection.width,x0+width+halo);
    const int stride=right-left;
    // Limit the extra allocation even when a caller requests the entire frame.
    for(int start=y0;start<y0+rows;) {
        const int count=std::min(detail?256:rows,y0+rows-start);
        const int first=std::max(0,start-halo),last=std::min(projection.height,start+count+halo);
        std::vector<float> strip(detail?size_t(last-first)*stride*4:0);
        float *target=detail?strip.data():rgba;
        auto transform=[&](int from,int to) {
            for(int row=from;row<to;row++) {
                const int y=first+row;
                float *out=target+size_t(row)*stride*4;
                for(int x=left;x<right;x++,out+=4) {
                    uint16_t sample[3];
                    if(projection.identity)chain.balanced(frame.rgb.data()+(size_t(y)*frame.width+x)*3,out);
                    else {projection.sample(x,y,sample);chain.balanced(sample,out);}
                    for(int c=0;c<3;c++) {
                        if(exact)out[c]=float(std::copysign(chain.curve(std::fabs(out[c])),out[c]));
                        else {
                            const float position=std::min(float(N),std::sqrt(std::fabs(out[c]))*scale);
                            const int index=int(position);const float f=position-index;
                            out[c]=std::copysign(table[index]+(table[index+1]-table[index])*f,out[c]);
                        }
                    }
                    if(chain.colour)chain.colourStep(out);
                    chain.finish(out);
                    projection.adjust(x,y,out);
                    out[3]=1;
                }
            }
        };
        if(exact)transform(0,last-first);else banded(last-first,transform);
        if(detail)banded(count,[&](int from,int to) {
            for(int row=from;row<to;row++)
                projection.detailRow(strip.data(),stride,last-first,x0-left,start-first+row,width,rgba+size_t(row)*width*4);
        });
        start+=count;rgba+=size_t(count)*width*4;
    }
}
}

void reference(const Frame &frame,const Settings &settings,int y0,int rows,float *rgba) {
    develop(frame,settings,0,y0,-1,rows,rgba,true);
}
void render(const Frame &frame,const Settings &settings,int y0,int rows,float *rgba) {
    develop(frame,settings,0,y0,-1,rows,rgba,false);
}
void renderRegion(const Frame &frame,const Settings &settings,int x,int y,int width,int height,float *rgba) {
    if(width>0)develop(frame,settings,x,y,width,height,rgba,false);
}
}
