#pragma once
#include <OpenColorIO/OpenColorIO.h>
#include <lcms2.h>
#include <QElapsedTimer>
#include <QImage>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <thread>
#include <vector>

// Pure display conversion shared by foreground rendering and its benchmark.
// Workers receive an owned snapshot, never an engine buffer or a UI object.
namespace OmaPreview {
struct View {
    const float *rgba;
    int width, height, stride; // stride in floats, including original coverage
    const float *row(int y) const { return rgba + size_t(y) * stride; }
};
struct Request {
    View image;
    OCIO_NAMESPACE::ConstProcessorRcPtr processor;
    OCIO_NAMESPACE::ConstCPUProcessorRcPtr cpu;
    // The size the display will actually ask the GPU for. An edge tile is
    // padded up to the standard tile before it is transformed, so it must be
    // admitted at the padded size, not at its own. Zero means the view's own.
    int admitWidth = 0, admitHeight = 0;
};
struct Scratch { std::vector<float> input, converted; std::vector<uint8_t> bytes; };
// The read-only soft-proof table is shared across bands. Nodes hold display-encoded RGB
// with red varying fastest. The fourth component marks colours outside the device gamut.
// Threshold it at one half after interpolation to keep the warning edge sharp. Inputs are
// clamped to 0..1.
struct ProofLut {
    static constexpr int N = 97;
    std::vector<float> nodes;          // N*N*N*4
    float alarm[3] = {.5f,.5f,.5f};
    bool warn = false;
    void apply(float *rgb, int pixels) const {
        const float *table=nodes.data();
        for(int i=0; i<pixels; ++i, rgb+=3) {
            int base[3]; float f[3];
            for(int c=0; c<3; ++c) {
                const float p=std::clamp(std::isfinite(rgb[c]) ? rgb[c] : 0.f, 0.f, 1.f)*(N-1);
                base[c]=std::min(int(p),N-2); f[c]=p-base[c];
            }
            const auto node=[&](int r,int g,int b) {
                return table+((size_t(base[2]+b)*N+base[1]+g)*N+base[0]+r)*4;
            };
            // tetrahedral: the cell is cut along its grey diagonal, so neutrals
            // interpolate between neutral nodes only
            const float *a,*b; float w0,w1,w2,w3;
            const float fr=f[0],fg=f[1],fb=f[2];
            if(fr>=fg) {
                if(fg>=fb)      {a=node(1,0,0);b=node(1,1,0);w0=1-fr;w1=fr-fg;w2=fg-fb;w3=fb;}
                else if(fr>=fb) {a=node(1,0,0);b=node(1,0,1);w0=1-fr;w1=fr-fb;w2=fb-fg;w3=fg;}
                else            {a=node(0,0,1);b=node(1,0,1);w0=1-fb;w1=fb-fr;w2=fr-fg;w3=fg;}
            } else {
                if(fb>=fg)      {a=node(0,0,1);b=node(0,1,1);w0=1-fb;w1=fb-fg;w2=fg-fr;w3=fr;}
                else if(fb>=fr) {a=node(0,1,0);b=node(0,1,1);w0=1-fg;w1=fg-fb;w2=fb-fr;w3=fr;}
                else            {a=node(0,1,0);b=node(1,1,0);w0=1-fg;w1=fg-fr;w2=fr-fb;w3=fb;}
            }
            const float *lo=node(0,0,0),*hi=node(1,1,1);
            if(warn && w0*lo[3]+w1*a[3]+w2*b[3]+w3*hi[3]>.5f) { rgb[0]=alarm[0];rgb[1]=alarm[1];rgb[2]=alarm[2];continue; }
            for(int c=0; c<3; ++c)rgb[c]=w0*lo[c]+w1*a[c]+w2*b[c]+w3*hi[c];
        }
    }
};
// Optional soft proof, applied to display-referred straight RGB after the
// view transform and before coverage is premultiplied. Null means none.
// The calibration worker never receives one, so a benchmark still compares
// the same work on both sides.
struct Proof {
    const ProofLut *lut = nullptr;
    bool active() const { return lut && !lut->nodes.empty(); }
    void apply(float *rgb, int pixels) const { if(active()) lut->apply(rgb, pixels); }
};
inline bool cancelled(const std::atomic_bool *cancel) { return cancel && cancel->load(); }
// Clamping to 0..1 makes half-up rounding equivalent to rounding halfway cases away from
// zero. Map non-finite inputs to zero and keep the loop vectorisable.
// NOLINTNEXTLINE(bugprone-incorrect-roundings)
inline int byte(float v) { return int(std::clamp(std::isfinite(v) ? v : 0.f, 0.f, 1.f) * 255.f + .5f); }
inline float coverage(float a) { return std::clamp(std::isfinite(a) ? a : 0.f, 0.f, 1.f); }
inline QRgb pixel(const float *rgb, float a) {
    return qRgba(byte(std::clamp(rgb[0],0.f,1.f)*a), byte(std::clamp(rgb[1],0.f,1.f)*a),
                 byte(std::clamp(rgb[2],0.f,1.f)*a), byte(a));
}
// Rows are independent, so a large conversion is split into bands that run
// on their own threads and joined before this returns. The calibration
// worker measures the same function, so a GPU verdict is always judged
// against the CPU the display would otherwise use. OMA_PREVIEW_THREADS
// caps the number of worker threads.
inline int threads(int height, int width) {
    static const int automatic = [] {
        const char *env = std::getenv("OMA_PREVIEW_THREADS");
        const int n = env ? std::atoi(env) : 0;
        if (n > 0) return std::min(n, 64);
        const unsigned hw = std::thread::hardware_concurrency();
        return hw ? int(std::min(hw, 32u)) : 1;
    }();
    const int limit = automatic;
    if (limit <= 1 || qint64(width) * height < 65536) return 1;
    // at least 32 rows per band; below that the thread costs more than it
    // saves, and a 1024-row tile can still use every thread this box has
    return std::max(1, std::min(limit, height / 32));
}
// Runs rows(yBegin, yEnd) over every band on its own thread and joins them.
// serial forces one band. If a thread cannot be created the remaining bands
// run on the calling thread: slower, never wrong.
template<class Rows>
bool banded(int height, int width, bool serial, Rows rows) {
    const int bands=serial ? 1 : threads(height,width);
    if(bands<=1)return rows(0,height);
    std::vector<std::thread> pool; pool.reserve(bands-1);
    std::vector<char> ok(bands,1);
    const int step=(height+bands-1)/bands;
    int b=1;
    try {
        for(; b<bands; ++b) {
            const int yBegin=b*step, yEnd=std::min(height,yBegin+step);
            if(yBegin>=yEnd)break;
            pool.emplace_back([&ok,&rows,b,yBegin,yEnd] { ok[b]=rows(yBegin,yEnd); });
        }
    } catch(const std::system_error &) {
        for(; b<bands; ++b) {
            const int yBegin=b*step, yEnd=std::min(height,yBegin+step);
            if(yBegin<yEnd)ok[b]=rows(yBegin,yEnd);
        }
    }
    ok[0]=rows(0,std::min(height,step));
    for(auto &t : pool)t.join();
    return std::all_of(ok.begin(),ok.end(),[](char v) {return v!=0;});
}
inline bool cpuRows(View source, const OCIO_NAMESPACE::ConstCPUProcessorRcPtr &processor,
                    uchar *bits, qsizetype bytesPerLine, int x0, int y0, int yBegin, int yEnd,
                    const std::atomic_bool *cancel, const Proof *proof) {
    std::vector<float> rgb(size_t(source.width)*3);
    for(int y=yBegin; y<yEnd; ++y) {
        if(cancelled(cancel))return false;
        const auto *row=source.row(y);
        for(int x=0; x<source.width; ++x)for(int c=0; c<3; ++c)
            rgb[x*3+c]=std::isfinite(row[x*4+c]) ? row[x*4+c] : 0;
        OCIO_NAMESPACE::PackedImageDesc desc(rgb.data(),source.width,1,3); processor->apply(desc);
        if(proof)proof->apply(rgb.data(),source.width);
        auto *dest=reinterpret_cast<QRgb *>(bits+qsizetype(y+y0)*bytesPerLine)+x0;
        for(int x=0; x<source.width; ++x)dest[x]=pixel(rgb.data()+x*3,coverage(row[x*4+3]));
    }
    return true;
}
inline bool cpu(View source, const OCIO_NAMESPACE::ConstCPUProcessorRcPtr &processor,
                QImage &out, int x0=0, int y0=0, const std::atomic_bool *cancel=nullptr,
                const Proof *proof=nullptr) {
    // bits() detaches once, here, before any band touches the image
    uchar *bits=out.bits(); const qsizetype bpl=out.bytesPerLine();
    // The proof is a read-only table (see ProofLut), so a proofed render is
    // banded like any other.
    return banded(source.height,source.width,false,[&](int yBegin,int yEnd) {
        return cpuRows(source,processor,bits,bpl,x0,y0,yBegin,yEnd,cancel,proof);
    });
}
inline bool prepare(View source, Scratch &scratch, const std::atomic_bool *cancel=nullptr) {
    scratch.input.resize(size_t(source.width)*source.height*4);
    scratch.converted.resize(scratch.input.size());
    for(int y=0; y<source.height; ++y) {
        if(cancelled(cancel))return false;
        const auto *row=source.row(y); auto *dest=scratch.input.data()+size_t(y)*source.width*4;
        for(int x=0; x<source.width; ++x) {
            for(int c=0; c<3; ++c)dest[x*4+c]=std::isfinite(row[x*4+c]) ? row[x*4+c] : 0;
            // Coverage rides along for the engine's display packing; its
            // colour operation feeds OCIO the RGB-only zero alpha itself.
            dest[x*4+3]=coverage(row[x*4+3]);
        }
    }
    return true;
}
// The engine packs display bytes itself (BGRA, coverage-premultiplied, the
// same byte as pixel() above): the download is a quarter of the float one
// and the pack loop is gone. Rows land in the image with one copy each.
template<class Transform>
bool gpuPacked(View source, Scratch &scratch, Transform transform, QImage &out,
               int x0=0, int y0=0, const std::atomic_bool *cancel=nullptr, qint64 *packNanos=nullptr) {
    if(!prepare(source,scratch,cancel) || cancelled(cancel))return false;
    scratch.bytes.resize(size_t(source.width)*source.height*4);
    if(!transform(scratch.input.data(),scratch.bytes.data()))return false;
    QElapsedTimer packTimer; if(packNanos)packTimer.start();
    uchar *bits=out.bits(); const qsizetype bpl=out.bytesPerLine();
    for(int y=0; y<source.height; ++y) {
        if(cancelled(cancel))return false;
        std::memcpy(bits+qsizetype(y+y0)*bpl+qsizetype(x0)*4,scratch.bytes.data()+size_t(y)*source.width*4,size_t(source.width)*4);
    }
    if(packNanos)*packNanos+=packTimer.nsecsElapsed();
    return true;
}
template<class Transform>
bool gpu(View source, Scratch &scratch, Transform transform, QImage &out,
         int x0=0, int y0=0, const std::atomic_bool *cancel=nullptr,
         const Proof *proof=nullptr, qint64 *packNanos=nullptr) {
    if(!prepare(source,scratch,cancel) || cancelled(cancel) ||
       !transform(scratch.input.data(),scratch.converted.data()))return false;
    QElapsedTimer packTimer; if(packNanos)packTimer.start();
    // The GPU leaves RGBA interleaved; proofing is RGB-only, so it runs on a
    // packed copy of the row rather than in place. Rows are independent, so
    // the pack is banded like the CPU conversion, proofed or not.
    uchar *bits=out.bits(); const qsizetype bpl=out.bytesPerLine();
    const bool proofing=proof && proof->active();
    auto packRows=[&](int yBegin,int yEnd) {
        std::vector<float> proofed;
        if(proofing)proofed.resize(size_t(source.width)*3);
        for(int y=yBegin; y<yEnd; ++y) {
            if(cancelled(cancel))return false;
            auto *dest=reinterpret_cast<QRgb *>(bits+qsizetype(y+y0)*bpl)+x0;
            const auto *row=source.row(y), *converted=scratch.converted.data()+size_t(y)*source.width*4;
            if(proofing) {
                for(int x=0; x<source.width; ++x)for(int c=0; c<3; ++c)proofed[x*3+c]=converted[x*4+c];
                proof->apply(proofed.data(),source.width);
                for(int x=0; x<source.width; ++x)dest[x]=pixel(proofed.data()+x*3,coverage(row[x*4+3]));
            } else {
                for(int x=0; x<source.width; ++x)dest[x]=pixel(converted+x*4,coverage(row[x*4+3]));
            }
        }
        return true;
    };
    if(!banded(source.height,source.width,false,packRows))return false;
    if(packNanos)*packNanos+=packTimer.nsecsElapsed();
    return true;
}
}
