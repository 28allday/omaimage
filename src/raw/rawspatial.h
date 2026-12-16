#pragma once
#include "rawframe.h"
#include <array>
#include <tuple>

namespace omaraw {

// Store the actual Lensfun calibration sampled at the file's focal length
// and aperture. Reopening must work even on a machine without this profile.
struct Calibration {
    static constexpr int side=33;
    using Node=std::array<float,7>; // normalized R, G and B (x,y), linear gain
    std::vector<Node> grid;
    std::string name;
    bool valid() const;
    bool operator==(const Calibration &o) const {return grid==o.grid && name==o.name;}
};
std::vector<std::string> lensProfiles(const Frame &frame,const std::string &search);
Calibration calibrate(const Frame &frame,const std::string &name);

struct LocalMask {
    // Two points on the uncropped sensor image. A radial mask runs from
    // centre to perimeter, a linear gradient from full effect to none.
    bool radial=true,invert=false;
    double x=0,y=0,endX=1,endY=1,feather=75;
    double exposure=0,contrast=0,saturation=0,warmth=0;
    auto fields() const {return std::tie(radial,invert,x,y,endX,endY,feather,exposure,contrast,saturation,warmth);}
    bool operator==(const LocalMask &o) const {return fields()==o.fields();}
};

struct Spatial {
    int turns=0;
    double angle=0,left=0,top=0,right=0,bottom=0; // trims in percent of oriented picture
    double distortion=0,vignette=0,redFringe=0,blueFringe=0;
    Calibration lens;
    double sharpen=0,radius=1,masking=0,lumaNoise=0,colourNoise=0;
    static constexpr int maxMasks=16;
    std::vector<LocalMask> masks;
    void clamp();
    auto fields() const {return std::tie(turns,angle,left,top,right,bottom,distortion,vignette,redFringe,blueFringe,lens,
        sharpen,radius,masking,lumaNoise,colourNoise,masks);}
    bool operator==(const Spatial &o) const {return fields()==o.fields();}
    bool detail() const {return sharpen || lumaNoise || colourNoise;}
};

struct Point {double x,y;};
class Projection {
    const Frame &frame;
    const Spatial &s;
    int x0,y0;
    double a,b,c,d,dx,dy;
    bool optics;
    Calibration::Node map(double x,double y) const;
public:
    int width,height;
    bool identity;
    Projection(const Frame &f,const Spatial &spatial);
    Point original(double u,double v) const;
    void sample(int x,int y,uint16_t *rgb) const;
    double coverage(const LocalMask &mask,Point p) const;
    void adjust(int x,int y,float *rgba) const;
    void detailRow(const float *input,int stride,int rows,int start,int y,int count,float *out) const;
};

}
