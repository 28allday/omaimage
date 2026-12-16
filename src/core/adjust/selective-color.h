

#pragma once
#include "model-common.h"
#include <math.h>
#include <string.h>

#define OMA_PSD_SELECTIVE_COLOR_SIZE 84
#define OMA_PSD_SELECTIVE_COLOR_TAIL_MAX 64
#define OMA_PSD_SELECTIVE_COLOR_RANGES 9

enum {
  OMA_PSD_SELC_REDS,OMA_PSD_SELC_YELLOWS,OMA_PSD_SELC_GREENS,OMA_PSD_SELC_CYANS,
  OMA_PSD_SELC_BLUES,OMA_PSD_SELC_MAGENTAS,OMA_PSD_SELC_WHITES,
  OMA_PSD_SELC_NEUTRALS,OMA_PSD_SELC_BLACKS,
};

typedef struct {
  uint16_t version,method;
  int16_t record0[4];                                 /* unused entry, raw */
  int16_t ranges[OMA_PSD_SELECTIVE_COLOR_RANGES][4];  /* C, M, Y, K percent */
  uint16_t tail_size;
  uint8_t tail[OMA_PSD_SELECTIVE_COLOR_TAIL_MAX];     /* verbatim */
} OmaPsdSelectiveColor;

typedef struct {
  bool absolute,active[OMA_PSD_SELECTIVE_COLOR_RANGES];
  int levels;
  double q[OMA_PSD_SELECTIVE_COLOR_RANGES][3];
} OmaPsdSelectiveColorPrep;

static inline int16_t
oma_psd_selc_s16(const uint8_t *p)
{
  return (int16_t)(uint16_t)((p[0]<<8)|p[1]);
}

static inline void
oma_psd_selc_put16(uint8_t *p,uint16_t v)
{
  p[0]=v>>8;p[1]=v&0xff;
}

static inline bool
oma_psd_selective_color_parse(const void *data,std::size_t size,OmaPsdSelectiveColor *r)
{
  const uint8_t *p=static_cast<const uint8_t *>(data);
  if(!p || !r || size<OMA_PSD_SELECTIVE_COLOR_SIZE ||
     size-OMA_PSD_SELECTIVE_COLOR_SIZE>OMA_PSD_SELECTIVE_COLOR_TAIL_MAX)return false;
  memset(r,0,sizeof *r);
  r->version=(uint16_t)oma_psd_selc_s16(p);r->method=(uint16_t)oma_psd_selc_s16(p+2);
  if(r->version!=1)return false;
  for(int i=0;i<4;i++)r->record0[i]=oma_psd_selc_s16(p+4+2*i);
  for(int n=0;n<OMA_PSD_SELECTIVE_COLOR_RANGES;n++)
    for(int i=0;i<4;i++)r->ranges[n][i]=oma_psd_selc_s16(p+12+8*n+2*i);
  r->tail_size=(uint16_t)(size-OMA_PSD_SELECTIVE_COLOR_SIZE);
  memcpy(r->tail,p+OMA_PSD_SELECTIVE_COLOR_SIZE,r->tail_size);
  return true;
}

static inline std::size_t
oma_psd_selective_color_size(const OmaPsdSelectiveColor *r)
{
  return OMA_PSD_SELECTIVE_COLOR_SIZE+r->tail_size;
}

/* Writes oma_psd_selective_color_size() bytes; returns that size. */
static inline std::size_t
oma_psd_selective_color_serialize(const OmaPsdSelectiveColor *r,uint8_t *out)
{
  oma_psd_selc_put16(out,r->version);oma_psd_selc_put16(out+2,r->method);
  for(int i=0;i<4;i++)oma_psd_selc_put16(out+4+2*i,(uint16_t)r->record0[i]);
  for(int n=0;n<OMA_PSD_SELECTIVE_COLOR_RANGES;n++)
    for(int i=0;i<4;i++)oma_psd_selc_put16(out+12+8*n+2*i,(uint16_t)r->ranges[n][i]);
  memcpy(out+OMA_PSD_SELECTIVE_COLOR_SIZE,r->tail,r->tail_size);
  return oma_psd_selective_color_size(r);
}

/* false when PSD would drop the adjustment. */
static inline bool
oma_psd_selective_color_valid(const OmaPsdSelectiveColor *r)
{
  if(r->version!=1)return false;
  for(int n=0;n<OMA_PSD_SELECTIVE_COLOR_RANGES;n++)
    for(int i=0;i<4;i++)if(r->ranges[n][i]<-100 || r->ranges[n][i]>100)return false;
  return true;
}

/* What the reference editor’s Save rewrites: the unused entry 0 becomes zeros. */
static inline void
oma_psd_selective_color_normalize(OmaPsdSelectiveColor *r)
{
  memset(r->record0,0,sizeof r->record0);
}

/* levels: 255 for an 8-bit document, 0 for 16-bit (and float). */
static inline void
oma_psd_selective_color_prepare(const OmaPsdSelectiveColor *r,int levels,
                                OmaPsdSelectiveColorPrep *prep)
{
  memset(prep,0,sizeof *prep);
  prep->absolute=r->method!=0;prep->levels=levels;
  for(int n=0;n<OMA_PSD_SELECTIVE_COLOR_RANGES;n++) {
    const int16_t *v=r->ranges[n];
    prep->active[n]=v[0] || v[1] || v[2] || v[3];
    const int k=CLAMP(v[3],-100,100);
    for(int i=0;i<3;i++) {
      const int c=CLAMP(v[i],-100,100);
      const int p=(2*(100+c)*(100+k)+100)/200;          /* whole percent */
      if(prep->absolute) {
        const int n100=100-p,a=ABS(n100),t=(2*255*a+100)/200;
        prep->q[n][i]=(n100<0 ? -t : t)/255.0;
      } else if(p<=100) {
        prep->q[n][i]=((2*255*p+100)/200)/255.0;
      } else {
        prep->q[n][i]=255.0/((2*25500+p)/(2*p));
      }
    }
  }
}

static inline void
oma_psd_selective_color_weights(const double v[3],double w[OMA_PSD_SELECTIVE_COLOR_RANGES])
{
  const double r=v[0],g=v[1],b=v[2];
  const double mx=MAX(r,MAX(g,b)),mn=MIN(r,MIN(g,b)),md=r+g+b-mx-mn;
  memset(w,0,sizeof(double)*OMA_PSD_SELECTIVE_COLOR_RANGES);
  if(r>=MAX(g,b))w[OMA_PSD_SELC_REDS]=mx-md;
  else if(g>=b)w[OMA_PSD_SELC_GREENS]=mx-md;
  else w[OMA_PSD_SELC_BLUES]=mx-md;
  if(r<=MIN(g,b))w[OMA_PSD_SELC_CYANS]=md-mn;
  else if(g<=b)w[OMA_PSD_SELC_MAGENTAS]=md-mn;
  else w[OMA_PSD_SELC_YELLOWS]=md-mn;
  if(mn>0.5)w[OMA_PSD_SELC_WHITES]=2*(mn-0.5);
  if(mx<0.5)w[OMA_PSD_SELC_BLACKS]=2*(0.5-mx);
  w[OMA_PSD_SELC_NEUTRALS]=1-(fabs(mx-0.5)+fabs(mn-0.5));
}

/* One pixel of encoded RGB, 0..1. in and out may alias. */
static inline void
oma_psd_selective_color_pixel(const OmaPsdSelectiveColorPrep *prep,const float in[3],float out[3])
{
  double v[3],w[OMA_PSD_SELECTIVE_COLOR_RANGES],d[3]={0,0,0};
  for(int i=0;i<3;i++)v[i]=CLAMP((double)in[i],0.0,1.0);
  oma_psd_selective_color_weights(v,w);
  for(int n=0;n<OMA_PSD_SELECTIVE_COLOR_RANGES;n++) {
    if(!prep->active[n] || w[n]<=0)continue;
    for(int i=0;i<3;i++) {
      double t=prep->absolute ? prep->q[n][i] : (1-v[i])*(1-prep->q[n][i]);
      if(!prep->absolute && prep->levels)t=floor(t*prep->levels+0.5)/prep->levels;
      d[i]+=w[n]*CLAMP(t,-v[i],1-v[i]);
    }
  }
  for(int i=0;i<3;i++)out[i]=(float)CLAMP(v[i]+d[i],0.0,1.0);
}
