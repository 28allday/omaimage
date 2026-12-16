

#pragma once
#include "model-common.h"
#include <math.h>
#include <string.h>

#define OMA_PSD_EXPOSURE_SIZE 16
#define OMA_PSD_EXPOSURE_CORE 14
#define OMA_PSD_EXPOSURE_TAIL_MAX 32
#define OMA_PSD_EXPOSURE_LUT 4096
#define OMA_PSD_EXPOSURE_OFFSET_GAIN (1.0-1.0/2048)

typedef struct {
  uint16_t version;
  uint32_t exposure_bits,offset_bits,gamma_bits;   /* IEEE float32 bits */
  uint16_t tail_size;
  uint8_t tail[OMA_PSD_EXPOSURE_TAIL_MAX];
} OmaPsdExposure;

typedef struct {
  bool identity;
  double doc_gamma,scale,offset,inv_gamma;
  float table[OMA_PSD_EXPOSURE_LUT+1];
} OmaPsdExposurePrep;

static inline float
oma_psd_exposure_float(uint32_t bits)
{
  float f;memcpy(&f,&bits,4);return f;
}

static inline uint32_t
oma_psd_exposure_bits(float f)
{
  uint32_t b;memcpy(&b,&f,4);return b;
}

static inline uint32_t
oma_psd_expa_u32(const uint8_t *p)
{
  return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}

static inline void
oma_psd_expa_put32(uint8_t *p,uint32_t v)
{
  p[0]=v>>24;p[1]=(v>>16)&0xff;p[2]=(v>>8)&0xff;p[3]=v&0xff;
}

static inline bool
oma_psd_exposure_parse(const void *data,std::size_t size,OmaPsdExposure *r)
{
  const uint8_t *p=static_cast<const uint8_t *>(data);
  if(!p || !r || size<OMA_PSD_EXPOSURE_CORE ||
     size-OMA_PSD_EXPOSURE_CORE>OMA_PSD_EXPOSURE_TAIL_MAX)return false;
  memset(r,0,sizeof *r);
  r->version=(uint16_t)((p[0]<<8)|p[1]);
  if(r->version!=1)return false;
  r->exposure_bits=oma_psd_expa_u32(p+2);r->offset_bits=oma_psd_expa_u32(p+6);
  r->gamma_bits=oma_psd_expa_u32(p+10);
  r->tail_size=(uint16_t)(size-OMA_PSD_EXPOSURE_CORE);
  memcpy(r->tail,p+OMA_PSD_EXPOSURE_CORE,r->tail_size);
  return true;
}

static inline std::size_t
oma_psd_exposure_size(const OmaPsdExposure *r)
{
  return OMA_PSD_EXPOSURE_CORE+r->tail_size;
}

static inline std::size_t
oma_psd_exposure_serialize(const OmaPsdExposure *r,uint8_t *out)
{
  out[0]=r->version>>8;out[1]=r->version&0xff;
  oma_psd_expa_put32(out+2,r->exposure_bits);oma_psd_expa_put32(out+6,r->offset_bits);
  oma_psd_expa_put32(out+10,r->gamma_bits);
  memcpy(out+OMA_PSD_EXPOSURE_CORE,r->tail,r->tail_size);
  return oma_psd_exposure_size(r);
}

/* Within the ranges The reference writer writes. */
static inline bool
oma_psd_exposure_valid(const OmaPsdExposure *r)
{
  const float e=oma_psd_exposure_float(r->exposure_bits),o=oma_psd_exposure_float(r->offset_bits),
              g=oma_psd_exposure_float(r->gamma_bits);
  return r->version==1 && isfinite(e) && isfinite(o) && isfinite(g) &&
         e>=-20 && e<=20 && o>=-0.5f && o<=0.5f && g>=0.01f && g<=9.99f;
}

/* What the reference editor’s open + Save rewrites: exposure clamped to +-20 and the
 * pad (2 bytes, added when missing) zeroed. */
static inline void
oma_psd_exposure_normalize(OmaPsdExposure *r)
{
  const float e=oma_psd_exposure_float(r->exposure_bits);
  if(e>20)r->exposure_bits=oma_psd_exposure_bits(20.0f);
  if(e<-20)r->exposure_bits=oma_psd_exposure_bits(-20.0f);
  if(r->tail_size<2)r->tail_size=2;
  memset(r->tail,0,r->tail_size);
}

/* doc_gamma: 2.2 for sRGB, else the profile's gamma. false if unusable. */
static inline bool
oma_psd_exposure_prepare(const OmaPsdExposure *r,double doc_gamma,OmaPsdExposurePrep *prep)
{
  const float e=oma_psd_exposure_float(r->exposure_bits),o=oma_psd_exposure_float(r->offset_bits),
              g=oma_psd_exposure_float(r->gamma_bits);
  if(!isfinite(e) || !isfinite(o) || !isfinite(g) || g<=0 || doc_gamma<=0)return false;
  prep->identity=e==0 && o==0 && g==1;
  prep->doc_gamma=doc_gamma;prep->scale=exp2((double)e);
  prep->offset=(double)o*OMA_PSD_EXPOSURE_OFFSET_GAIN;prep->inv_gamma=1.0/(double)g;
  for(int i=0;i<=OMA_PSD_EXPOSURE_LUT;i++)
    prep->table[i]=(float)pow((double)i/OMA_PSD_EXPOSURE_LUT,1.0/doc_gamma);
  return true;
}

static inline void
oma_psd_exposure_pixel(const OmaPsdExposurePrep *prep,const float in[3],float out[3])
{
  for(int c=0;c<3;c++) {
    if(prep->identity){out[c]=in[c];continue;}
    double y=pow(MAX((double)in[c],0.0),prep->doc_gamma)*prep->scale+prep->offset;
    y=CLAMP(pow(MAX(y,0.0),prep->inv_gamma),0.0,1.0);
    const double at=y*OMA_PSD_EXPOSURE_LUT;
    const int i=(int)floor(at);
    out[c]=i>=OMA_PSD_EXPOSURE_LUT ? prep->table[OMA_PSD_EXPOSURE_LUT]
          : (float)(prep->table[i]+(at-i)*(prep->table[i+1]-prep->table[i]));
  }
}
