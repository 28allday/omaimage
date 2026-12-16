

#pragma once
#include <glib.h>
#include <string.h>

#define OMA_PSD_CHANNEL_MIXER_SIZE 44
#define OMA_PSD_CHANNEL_MIXER_TAIL_MAX 64

typedef struct {
  guint16 version,monochrome;
  gint16 rows[4][5];         /* [output][R, G, B, K, constant] percent */
  guint16 tail_size;
  guint8 tail[OMA_PSD_CHANNEL_MIXER_TAIL_MAX];
} OmaPsdChannelMixer;

typedef struct { double w[3][4]; } OmaPsdChannelMixerPrep;  /* R, G, B, const */

static inline gboolean
oma_psd_channel_mixer_parse(const void *data,gsize size,OmaPsdChannelMixer *r)
{
  const guint8 *p=data;
  if(!p || !r || size<OMA_PSD_CHANNEL_MIXER_SIZE ||
     size-OMA_PSD_CHANNEL_MIXER_SIZE>OMA_PSD_CHANNEL_MIXER_TAIL_MAX)return FALSE;
  memset(r,0,sizeof *r);
  r->version=(guint16)((p[0]<<8)|p[1]);r->monochrome=(guint16)((p[2]<<8)|p[3]);
  if(r->version!=1)return FALSE;
  for(int o=0;o<4;o++)for(int i=0;i<5;i++) {
    const guint8 *q=p+4+10*o+2*i;
    r->rows[o][i]=(gint16)(guint16)((q[0]<<8)|q[1]);
  }
  r->tail_size=(guint16)(size-OMA_PSD_CHANNEL_MIXER_SIZE);
  memcpy(r->tail,p+OMA_PSD_CHANNEL_MIXER_SIZE,r->tail_size);
  return TRUE;
}

static inline gsize
oma_psd_channel_mixer_size(const OmaPsdChannelMixer *r)
{
  return OMA_PSD_CHANNEL_MIXER_SIZE+r->tail_size;
}

static inline gsize
oma_psd_channel_mixer_serialize(const OmaPsdChannelMixer *r,guint8 *out)
{
  out[0]=r->version>>8;out[1]=r->version&0xff;
  out[2]=r->monochrome>>8;out[3]=r->monochrome&0xff;
  for(int o=0;o<4;o++)for(int i=0;i<5;i++) {
    const guint16 v=(guint16)r->rows[o][i];guint8 *q=out+4+10*o+2*i;
    q[0]=v>>8;q[1]=v&0xff;
  }
  memcpy(out+OMA_PSD_CHANNEL_MIXER_SIZE,r->tail,r->tail_size);
  return oma_psd_channel_mixer_size(r);
}

/* Valid channel mixer UI ranges. */
static inline gboolean
oma_psd_channel_mixer_valid(const OmaPsdChannelMixer *r)
{
  if(r->version!=1)return FALSE;
  for(int o=0;o<3;o++)for(int i=0;i<5;i++)if(r->rows[o][i]<-200 || r->rows[o][i]>200)return FALSE;
  return TRUE;
}

/* What the reference editor’s Save rewrites: the monochrome word becomes 0/1. */
static inline void
oma_psd_channel_mixer_normalize(OmaPsdChannelMixer *r)
{
  r->monochrome=r->monochrome!=0;
}

static inline double
oma_psd_channel_mixer_weight(gint16 percent)
{
  return ((int)percent*1024/100)/1024.0;   /* C division truncates to 0 */
}

static inline void
oma_psd_channel_mixer_prepare(const OmaPsdChannelMixer *r,OmaPsdChannelMixerPrep *prep)
{
  for(int o=0;o<3;o++) {
    const gint16 *row=r->rows[r->monochrome ? 0 : o];
    prep->w[o][0]=oma_psd_channel_mixer_weight(row[0]);
    prep->w[o][1]=oma_psd_channel_mixer_weight(row[1]);
    prep->w[o][2]=oma_psd_channel_mixer_weight(row[2]);
    prep->w[o][3]=oma_psd_channel_mixer_weight(row[4]);
  }
}

/* One pixel of encoded RGB, 0..1. in and out may alias. */
static inline void
oma_psd_channel_mixer_pixel(const OmaPsdChannelMixerPrep *prep,const float in[3],float out[3])
{
  const double r=in[0],g=in[1],b=in[2];
  for(int o=0;o<3;o++) {
    const double v=prep->w[o][0]*r+prep->w[o][1]*g+prep->w[o][2]*b+prep->w[o][3];
    out[o]=(float)CLAMP(v,0.0,1.0);
  }
}
