#include "segment.h"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <cstdio>
#include <vector>

int oma_segment_mask(const unsigned char *rgb,const unsigned char *labels,
                     int width,int height,unsigned char *result,
                     int (*progress)(double,void *),void *user) {
    if(!rgb || !labels || !result || width<2 || height<2 ||
       static_cast<size_t>(width)*height>2048u*2048u)return 1;
    // OpenCV's RNG is thread-local. Restore its state for unrelated operations.
    const auto rng=cv::theRNG().state;
    struct Restore { uint64_t state; ~Restore(){cv::theRNG().state=state;} } restore{rng};
    try {
        cv::theRNG().state=0x6f6d61;
        const cv::Mat image(height,width,CV_8UC3,const_cast<unsigned char *>(rgb));
        cv::Mat mask=cv::Mat(height,width,CV_8UC1,const_cast<unsigned char *>(labels)).clone();
        int foreground=0,background=0;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            const auto v=mask.at<unsigned char>(y,x);
            if(v>3)return 1;
            if(v&1)++foreground;else ++background;
        }
        if(foreground<5 || background<5)return 1;
        cv::Mat bgModel,fgModel;
        for(int iteration=0;iteration<4;++iteration) {
            if(progress && progress(iteration/4.0,user))return 2;
            cv::grabCut(image,mask,cv::Rect(),bgModel,fgModel,1,
                        iteration ? cv::GC_EVAL : cv::GC_INIT_WITH_MASK);
        }
        if(progress && progress(1.0,user))return 2;
        cv::Mat binary(height,width,CV_8UC1,result);
        bool seeded=false;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            result[y*width+x]=(mask.at<unsigned char>(y,x)&1)?255:0;
            seeded|=labels[y*width+x]==cv::GC_FGD;
        }
        // A foreground brush grows the region it touches, rather than also
        // selecting disconnected objects with the same colour distribution.
        if(seeded) {
            cv::Mat components;
            const int count=cv::connectedComponents(binary,components,8,CV_32S);
            std::vector<bool> touched(count,false);
            for(int y=0;y<height;++y)for(int x=0;x<width;++x)
                if(labels[y*width+x]==cv::GC_FGD)touched[components.at<int>(y,x)]=true;
            touched[0]=false;
            for(int y=0;y<height;++y)for(int x=0;x<width;++x)
                if(!touched[components.at<int>(y,x)])result[y*width+x]=0;
        }
        return 0;
    } catch(const cv::Exception &error) {
        fprintf(stderr,"selection: segmentation failed: %s\n",error.what());return 1;
    } catch(const std::exception &error) {
        fprintf(stderr,"selection: segmentation failed: %s\n",error.what());return 1;
    }
}
