#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "psd-blendif-byte.h"

/* Integer-size PSD shadow blur. Keep both triangle numerators exact, then round once,
 * after BOTH axes. Rounding each pass produces different edge pixels. Caller supplies
 * width*height uint64_t scratch samples. Input and output may alias. No allocation;
 * O(width*height), including wide radii. */
static inline int oma_psd_shadow_byte_blur(const uint8_t *input,uint8_t *output,
                                   int width,int height,unsigned radius,uint64_t *scratch)
{
  if(!input || !output || width<=0 || height<=0 || radius>1000 ||
     (size_t)width>SIZE_MAX/(size_t)height/sizeof(uint64_t))return 0;
  const size_t count=(size_t)width*height;
  if(!radius) {memmove(output,input,count);return 1;}
  if(!scratch)return 0;
  const int r=(int)radius;
  const uint64_t square=(uint64_t)radius*radius,denominator=square*square;
  for(int y=0;y<height;y++) {
    const uint8_t *row=input+(size_t)y*width;
    int64_t total=(int64_t)r*row[0],left=row[0],right=0;
    for(int k=1;k<r && k<width;k++)total+=(int64_t)(r-k)*row[k];
    for(int k=1;k<=r && k<width;k++)right+=row[k];
    for(int x=0;x<width;x++) {
      scratch[(size_t)y*width+x]=(uint64_t)total;
      total+=right-left;
      const int64_t next=(int64_t)x+1,leaving=(int64_t)x-r+1,entering=(int64_t)x+r+1;
      left+=(next<width ? row[next]:0)-(leaving>=0 ? row[leaving]:0);
      right+=(entering<width ? row[entering]:0)-(next<width ? row[next]:0);
    }
  }
  for(int x=0;x<width;x++) {
    int64_t total=(int64_t)r*scratch[x],left=scratch[x],right=0;
    for(int k=1;k<r && k<height;k++)total+=(int64_t)(r-k)*scratch[(size_t)k*width+x];
    for(int k=1;k<=r && k<height;k++)right+=scratch[(size_t)k*width+x];
    for(int y=0;y<height;y++) {
      output[(size_t)y*width+x]=(uint8_t)(((uint64_t)total+denominator/2)/denominator);
      total+=right-left;
      const int64_t next=(int64_t)y+1,leaving=(int64_t)y-r+1,entering=(int64_t)y+r+1;
      left+=(next<height ? (int64_t)scratch[(size_t)next*width+x]:0)-
            (leaving>=0 ? (int64_t)scratch[(size_t)leaving*width+x]:0);
      right+=(entering<height ? (int64_t)scratch[(size_t)entering*width+x]:0)-
             (next<height ? (int64_t)scratch[(size_t)next*width+x]:0);
    }
  }
  return 1;
}

/* With knockout, Fill fades source colour against the ORIGINAL backdrop,
 * then original source coverage puts that colour over the styled backdrop.
 * Reducing shadow alpha instead loses the independent rounded colour stages. */
static inline void oma_psd_shadow_byte_paint_opaque(const uint8_t source[4],const uint8_t backdrop[4],
                                            const uint8_t shadowed[4],unsigned fill,int knockout,
                                            uint8_t output[4])
{
  const unsigned alpha=oma_blendif_byte_multiply(source[3],fill);
  for(unsigned c=0;c<3;c++) {
    if(knockout) {
      unsigned paint=oma_blendif_byte_mix(backdrop[c],source[c],fill);
      output[c]=oma_blendif_byte_mix(shadowed[c],paint,source[3]);
    } else output[c]=oma_blendif_byte_mix(shadowed[c],source[c],alpha);
  }
  output[3]=255;
}

/* A styled group's source range fades RGB before the preserved group alpha.
 * Its underlying ranges and layer opacity fade the completed result last. */
static inline void oma_psd_shadow_byte_group_opaque(const uint8_t source[4],const uint8_t backdrop[4],
                                            const uint8_t shadowed[4],const uint8_t *ranges,unsigned count,
                                            unsigned opacity,uint8_t output[4])
{
  const unsigned source_mask=oma_blendif_byte_mask(source,ranges,count,0);
  const unsigned mix=oma_blendif_byte_multiply(opacity,oma_blendif_byte_mask(backdrop,ranges,count,1));
  for(unsigned c=0;c<3;c++) {
    const unsigned paint=oma_blendif_byte_mix(backdrop[c],source[c],source_mask);
    const unsigned first=oma_blendif_byte_mix(shadowed[c],paint,source[3]);
    output[c]=oma_blendif_byte_mix(backdrop[c],first,mix);
  }
  output[3]=255;
}
