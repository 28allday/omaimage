#pragma once
#include <stdint.h>
#include <math.h>

/* 8-bit Blend If counts both ends of each split interval. Truncate range masks and round
 * mask products and colour composition to the nearest byte. The Normal path assumes an
 * opaque backdrop. */
/* A converted endpoint can lie slightly outside [0,1] while still rounding
 * to the same stored byte. Reject values whose rounded code is out of range,
 * not otherwise valid black/white values perturbed by colour conversion. */
static inline int oma_blendif_byte_quantize(float value,uint8_t *output)
{
  if(!isfinite(value))return 0;
  const float code=floorf(value*255+.5f);
  if(code<0 || code>255)return 0;
  *output=(uint8_t)code;return 1;
}

static inline unsigned oma_blendif_byte_multiply(unsigned a,unsigned b)
{ return (a*b+127)/255; }

static inline unsigned oma_blendif_byte_mix(unsigned base,unsigned layer,unsigned alpha)
{ return (base*(255-alpha)+layer*alpha+127)/255; }

/* A byte blend over partial coverage first mixes the mode result with the
 * backdrop by source alpha, then normalizes against the rounded union alpha.
 * The isolated Screen child in the retained groups constrains this order. */
static inline void oma_blendif_byte_over(const uint8_t source[4],const uint8_t backdrop[4],
                                  const uint8_t blend[3],uint8_t output[4])
{
  const unsigned alpha=source[3]+backdrop[3]-oma_blendif_byte_multiply(source[3],backdrop[3]);
  const unsigned weight=alpha ? (backdrop[3]*255+alpha/2)/alpha:0;
  for(unsigned c=0;c<3;c++) {
    const unsigned first=oma_blendif_byte_mix(backdrop[c],blend[c],source[3]);
    output[c]=alpha ? oma_blendif_byte_mix(source[c],first,weight):0;
  }
  output[3]=alpha;
}

static inline unsigned oma_blendif_byte_ramp(unsigned value,const uint8_t r[4])
{
  unsigned low=255,high=255;
  if(value<r[0] || value>r[3])return 0;
  if(r[1]>r[0] && value<r[1])low=255*(value-r[0]+1)/(r[1]-r[0]+1);
  if(r[3]>r[2] && value>r[2])high=255*(r[3]-value+1)/(r[3]-r[2]+1);
  return low<high ? low:high;
}

static inline unsigned oma_blendif_byte_mask(const uint8_t pixel[4],const uint8_t *ranges,
                                      unsigned count,unsigned underlying)
{
  unsigned mask=255;
  if(count>4)count=4;
  for(unsigned c=0;c<count;c++) {
    const unsigned value=c ? pixel[c-1] : (30*pixel[0]+59*pixel[1]+11*pixel[2]+50)/100;
    mask=oma_blendif_byte_multiply(mask,oma_blendif_byte_ramp(value,ranges+8*c+(underlying ? 4:0)));
  }
  return mask;
}

static inline void oma_blendif_byte_normal_opaque(const uint8_t source[4],const uint8_t backdrop[4],
                                          const uint8_t *ranges,unsigned count,
                                          unsigned opacity,uint8_t output[4])
{
  const unsigned source_alpha=oma_blendif_byte_multiply(source[3],oma_blendif_byte_mask(source,ranges,count,0));
  const unsigned mix=oma_blendif_byte_multiply(opacity,oma_blendif_byte_mask(backdrop,ranges,count,1));
  for(unsigned c=0;c<3;c++) {
    const unsigned first=oma_blendif_byte_mix(backdrop[c],source[c],source_alpha);
    output[c]=oma_blendif_byte_mix(backdrop[c],first,mix);
  }
  output[3]=255;
}

/* An isolated group's source fade precedes its transparency in colour space.
 * Fusing these two rounded mixes into one alpha multiplication loses a byte. */
static inline void oma_blendif_byte_group_opaque(const uint8_t source[4],const uint8_t backdrop[4],
                                         const uint8_t *ranges,unsigned count,
                                         unsigned opacity,uint8_t output[4])
{
  const unsigned source_mask=oma_blendif_byte_mask(source,ranges,count,0);
  const unsigned mix=oma_blendif_byte_multiply(opacity,oma_blendif_byte_mask(backdrop,ranges,count,1));
  for(unsigned c=0;c<3;c++) {
    const unsigned ranged=oma_blendif_byte_mix(backdrop[c],source[c],source_mask);
    const unsigned first=oma_blendif_byte_mix(backdrop[c],ranged,source[3]);
    output[c]=oma_blendif_byte_mix(backdrop[c],first,mix);
  }
  output[3]=255;
}
