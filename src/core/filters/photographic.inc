// Straight linear RGB. Keep negative values and highlight detail on float layers.
inline float photoLuma(const float *p) {
    return .2126f*p[0] + .7152f*p[1] + .0722f*p[2];
}

bool light(const std::vector<double> &v, std::vector<float> &rgba, Rect &, const Rect &, int, std::string *) {
    const float gain = std::exp2(v[0]);
    const float contrast = v[1]*.01, highlights = v[2]*.01, shadows = v[3]*.01;
    const float whites = v[4]*.01, blacks = v[5]*.01;
    for (std::size_t i=0; i<rgba.size(); i+=4) {
        float *p = rgba.data()+i;
        if (p[3]<=0) continue;
        const float y = std::clamp(gain*photoLuma(p),0.f,1.f);
        const float t = std::sqrt(y), low = 1-t;
        // Soft overlapping ranges in perceptual lightness. The end stops can
        // lift pure black or pull white down even when the midtones are fixed.
        const float delta = contrast*(y-.18f)*t*low*2 +
            (highlights*t + shadows*low)*t*low*.6f +
            whites*y*y*.35f + blacks*low*low*low*.08f;
        for (int c=0; c<3; ++c) p[c] = p[c]*gain + delta;
    }
    return true;
}

bool clarityDehaze(const std::vector<double> &v, std::vector<float> &rgba, Rect &rect, const Rect &, int, std::string *) {
    if ((!v[0] && !v[1]) || rect.empty()) return true;
    const int w=rect.w, h=rect.h, radius=int(v[2]);
    const float clarity=v[0]*.01, dehaze=v[1]*.01;
    // Rolling sums keep the cost independent of radius. Ignore hidden RGB in
    // transparent pixels, including at the boundary of a cut-out.
    struct Sum {
        double weight=0, luma=0, dark=0;
        void add(const Sum &part, double sign) {
            weight+=part.weight*sign;
            luma+=part.luma*sign;
            dark+=part.dark*sign;
        }
    };
    struct Surround { float luma, veil; };
    std::vector<Sum> columns(w);
    std::vector<Surround> local(std::size_t(w)*h);
    auto row = [&](int y, double sign) {
        if (y<0 || y>=h) return;
        const float *p = rgba.data()+std::size_t(y)*w*4;
        for (auto &column : columns) {
            const double a = std::clamp(p[3],0.f,1.f)*sign;
            column.weight+=a;
            column.luma+=a*photoLuma(p);
            column.dark+=a*std::clamp(std::min({p[0],p[1],p[2]}),0.f,1.f);
            p+=4;
        }
    };
    for (int y=0; y<radius; ++y) row(y,1);
    for (int y=0; y<h; ++y) {
        row(y-radius-1,-1);
        row(y+radius,1);
        Sum sum;
        for (int x=0; x<std::min(w,radius); ++x) sum.add(columns[x],1);
        for (int x=0; x<w; ++x) {
            if (x>radius) sum.add(columns[x-radius-1],-1);
            if (x+radius<w) sum.add(columns[x+radius],1);
            const double weight=std::max(1e-8,sum.weight);
            local[std::size_t(y)*w+x]={float(sum.luma/weight),float(sum.dark/weight)};
        }
    }
    for (std::size_t i=0; i<local.size(); ++i) {
        float *p=rgba.data()+4*i;
        if (p[3]<=0) continue;
        const float y=photoLuma(p), t=std::clamp(y,0.f,1.f);
        const float detail=clarity*(y-local[i].luma)*4*t*(1-t);
        // Estimate the neutral veil from the local dark channel and limit
        // amplification to 2x. Negative Dehaze blends back toward airlight.
        const float veil=dehaze>0 ? dehaze*std::clamp(local[i].veil*.8f,0.f,.5f) : dehaze*.5f;
        for (int c=0; c<3; ++c) p[c]=(p[c]+detail-veil)/(1-veil);
    }
    return true;
}

// A lattice anchored to canvas coordinates keeps the texture stable when
// previews, Apply, and action playback split the layer into different bands.
float grainNoise(int x, int y, uint32_t seed) {
    uint32_t n=uint32_t(x)*0x9e3779b1u ^ uint32_t(y)*0x85ebca77u ^ seed*0xc2b2ae3du;
    n^=n>>16; n*=0x7feb352du; n^=n>>15; n*=0x846ca68bu; n^=n>>16;
    return float(n>>8)*(2.f/16777216.f)-1;
}

bool grain(const std::vector<double> &v, std::vector<float> &rgba, Rect &rect, const Rect &, int, std::string *) {
    if (!v[0]) return true;
    const float amount=v[0]*.0015, size=v[1], roughness=v[2]*.01;
    const uint32_t seed=uint32_t(v[3]);
    for (int y=0; y<rect.h; ++y) for (int x=0; x<rect.w; ++x) {
        float *p=rgba.data()+4*(std::size_t(y)*rect.w+x);
        if (p[3]<=0) continue;
        const int u=rect.x+x, w=rect.y+y;
        const float fx=u/size, fy=w/size;
        const int ix=int(std::floor(fx)), iy=int(std::floor(fy));
        auto noiseRow=[&](int j) { return std::lerp(grainNoise(ix,j,seed),grainNoise(ix+1,j,seed),fx-ix); };
        const float coarse=std::lerp(noiseRow(iy),noiseRow(iy+1),fy-iy);
        const float noise=std::lerp(coarse,grainNoise(u,w,seed+1),roughness*.65f);
        const float delta=amount*noise*std::sqrt(std::clamp(photoLuma(p),.01f,1.f));
        for (int c=0; c<3; ++c) p[c]+=delta;
    }
    return true;
}
