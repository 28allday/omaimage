

#pragma once
#include <glib.h>
#include <string.h>

#define OMA_PSD_HUE_SAT_LEGACY_SIZE 100
#define OMA_PSD_HUE_SAT_SIZE 192
#define OMA_PSD_HUE_SAT_TAIL_SIZE 56

typedef struct { gint16 hue,saturation,lightness; } OmaPsdHueSatHsl;

typedef struct {
  gint16 begin_ramp,begin_sustain,end_sustain,end_ramp;
  OmaPsdHueSatHsl amount;
} OmaPsdHueSatRange;

typedef struct {
  guint16 version;
  guint8 colorize,pad;            /* raw bytes, carried */
  OmaPsdHueSatHsl colorize_amount,master;
  OmaPsdHueSatRange ranges[6];
  gboolean modern;                /* the 92 bytes after byte 100 exist */
  OmaPsdHueSatHsl original_colors[6];
  guint8 tail[OMA_PSD_HUE_SAT_TAIL_SIZE]; /* seven doubles, verbatim bytes */
} OmaPsdHueSat;

static inline gint16
oma_psd_hue_sat_s16(const guint8 *p)
{
  return (gint16)(guint16)((p[0]<<8)|p[1]);
}

static inline void
oma_psd_hue_sat_put16(guint8 *p,gint16 value)
{
  const guint16 v=(guint16)value;p[0]=v>>8;p[1]=v&0xff;
}

static inline void
oma_psd_hue_sat_hsl_read(const guint8 *p,OmaPsdHueSatHsl *hsl)
{
  hsl->hue=oma_psd_hue_sat_s16(p);hsl->saturation=oma_psd_hue_sat_s16(p+2);
  hsl->lightness=oma_psd_hue_sat_s16(p+4);
}

static inline void
oma_psd_hue_sat_hsl_write(guint8 *p,const OmaPsdHueSatHsl *hsl)
{
  oma_psd_hue_sat_put16(p,hsl->hue);oma_psd_hue_sat_put16(p+2,hsl->saturation);
  oma_psd_hue_sat_put16(p+4,hsl->lightness);
}

/* Structural decode of a 100- or 192-byte record. Values are not checked
 * here; call oma_psd_hue_sat_valid before trusting them. */
static inline gboolean
oma_psd_hue_sat_parse(const void *data,gsize size,OmaPsdHueSat *out)
{
  /* The 136-byte legacy record omits the seven OriginalColors doubles. Upgrade it on save. */
  if(!data || !out ||
     (size!=OMA_PSD_HUE_SAT_LEGACY_SIZE && size!=OMA_PSD_HUE_SAT_SIZE &&
      size!=OMA_PSD_HUE_SAT_LEGACY_SIZE+36))return FALSE;
  const guint8 *p=data;OmaPsdHueSat r;memset(&r,0,sizeof r);
  r.version=(guint16)((p[0]<<8)|p[1]);
  if(r.version!=2)return FALSE;
  r.colorize=p[2];r.pad=p[3];
  oma_psd_hue_sat_hsl_read(p+4,&r.colorize_amount);
  oma_psd_hue_sat_hsl_read(p+10,&r.master);
  for(int i=0;i<6;i++) {
    const guint8 *q=p+16+14*i;OmaPsdHueSatRange *g=r.ranges+i;
    g->begin_ramp=oma_psd_hue_sat_s16(q);g->begin_sustain=oma_psd_hue_sat_s16(q+2);
    g->end_sustain=oma_psd_hue_sat_s16(q+4);g->end_ramp=oma_psd_hue_sat_s16(q+6);
    oma_psd_hue_sat_hsl_read(q+8,&g->amount);
  }
  r.modern=size==OMA_PSD_HUE_SAT_SIZE;
  if(size>OMA_PSD_HUE_SAT_LEGACY_SIZE)
    for(int i=0;i<6;i++)oma_psd_hue_sat_hsl_read(p+100+6*i,r.original_colors+i);
  if(r.modern)memcpy(r.tail,p+136,OMA_PSD_HUE_SAT_TAIL_SIZE);
  *out=r;return TRUE;
}

/* Byte-exact inverse of parse. `out` must hold OMA_PSD_HUE_SAT_SIZE bytes;
 * the written length (100 or 192) is returned. */
static inline gsize
oma_psd_hue_sat_serialize(const OmaPsdHueSat *r,guint8 *out)
{
  if(!r || !out)return 0;
  out[0]=r->version>>8;out[1]=r->version&0xff;out[2]=r->colorize;out[3]=r->pad;
  oma_psd_hue_sat_hsl_write(out+4,&r->colorize_amount);
  oma_psd_hue_sat_hsl_write(out+10,&r->master);
  for(int i=0;i<6;i++) {
    guint8 *q=out+16+14*i;const OmaPsdHueSatRange *g=r->ranges+i;
    oma_psd_hue_sat_put16(q,g->begin_ramp);oma_psd_hue_sat_put16(q+2,g->begin_sustain);
    oma_psd_hue_sat_put16(q+4,g->end_sustain);oma_psd_hue_sat_put16(q+6,g->end_ramp);
    oma_psd_hue_sat_hsl_write(q+8,&g->amount);
  }
  if(!r->modern)return OMA_PSD_HUE_SAT_LEGACY_SIZE;
  for(int i=0;i<6;i++)oma_psd_hue_sat_hsl_write(out+100+6*i,r->original_colors+i);
  memcpy(out+136,r->tail,OMA_PSD_HUE_SAT_TAIL_SIZE);
  return OMA_PSD_HUE_SAT_SIZE;
}

static inline gboolean
oma_psd_hue_sat_amount_valid(const OmaPsdHueSatHsl *a)
{
  return a->hue>=-180 && a->hue<=180 && a->saturation>=-100 && a->saturation<=100 &&
      a->lightness>=-100 && a->lightness<=100;
}

/* Bounds PSD enforces on open. Failing records make it drop the
 * adjustment. Colorize amounts and OriginalColors are not checked: PSD
 * normalizes or carries them. */
static inline gboolean
oma_psd_hue_sat_valid(const OmaPsdHueSat *r)
{
  if(!r || r->version!=2 || !oma_psd_hue_sat_amount_valid(&r->master))return FALSE;
  for(int i=0;i<6;i++) {
    const OmaPsdHueSatRange *g=r->ranges+i;
    const gint16 s[4]={g->begin_ramp,g->begin_sustain,g->end_sustain,g->end_ramp};
    for(int k=0;k<4;k++)if(s[k]<0 || s[k]>360)return FALSE;
    if(!oma_psd_hue_sat_amount_valid(&g->amount))return FALSE;
  }
  return TRUE;
}

/* Colorize hue as PSD stores it: wrapped into -179..180. */
static inline gint16
oma_psd_hue_sat_wrap_hue(gint value)
{
  gint h=((value%360)+360)%360;
  return (gint16)(h>180 ? h-360 : h);
}

/* the reference editor’s Save normalization of an accepted record: colorize byte 0/1, pad
 * 0, wrapped colorize hue, and, while colorize is on, saturation at most 100 and lightness
 * within -100..100. Saturation -100..-1 was kept; values below -100 are left alone. */
static inline void
oma_psd_hue_sat_normalize(OmaPsdHueSat *r)
{
  r->colorize=r->colorize?1:0;r->pad=0;
  r->colorize_amount.hue=oma_psd_hue_sat_wrap_hue(r->colorize_amount.hue);
  if(r->colorize) {
    if(r->colorize_amount.saturation>100)r->colorize_amount.saturation=100;
    r->colorize_amount.lightness=CLAMP(r->colorize_amount.lightness,-100,100);
  }
}

/* OriginalColors hue: midpoint of the sustain band, walking forward from
 * beginSustain, rounded half up and taken modulo 360 (41..100 -> 71,
 * 341..20 -> 1). */
static inline gint16
oma_psd_hue_sat_range_centre(const OmaPsdHueSatRange *g)
{
  gint b=g->begin_sustain,e=g->end_sustain;
  if(e<b)e+=360;
  return (gint16)(((b+e+1)/2)%360);
}

/* What every PSD edit writes: six (centre, 100, 50) OriginalColors.
 * A legacy record becomes modern with seven NaN doubles. An existing tail
 * is carried unchanged. */
static inline void
oma_psd_hue_sat_refresh_original_colors(OmaPsdHueSat *r)
{
  static const guint8 nan_be[8]={0x7f,0xf8,0,0,0,0,0,0};
  if(!r->modern) {
    for(int i=0;i<7;i++)memcpy(r->tail+8*i,nan_be,8);
    r->modern=TRUE;
  }
  for(int i=0;i<6;i++) {
    r->original_colors[i].hue=oma_psd_hue_sat_range_centre(r->ranges+i);
    r->original_colors[i].saturation=100;r->original_colors[i].lightness=50;
  }
}

/* Default Hue/Saturation adjustment record. */
static inline void
oma_psd_hue_sat_default(OmaPsdHueSat *r)
{
  static const gint16 sliders[6][4]={
    {315,345,15,45},{15,45,75,105},{75,105,135,165},
    {135,165,195,225},{195,225,255,285},{255,285,315,345}};
  memset(r,0,sizeof *r);r->version=2;r->colorize_amount.saturation=25;
  for(int i=0;i<6;i++) {
    r->ranges[i].begin_ramp=sliders[i][0];r->ranges[i].begin_sustain=sliders[i][1];
    r->ranges[i].end_sustain=sliders[i][2];r->ranges[i].end_ramp=sliders[i][3];
  }
  oma_psd_hue_sat_refresh_original_colors(r);
}

/* Whether a range edits pixels. Master and ranges are inert while colorize
 * is on. */
static inline gboolean
oma_psd_hue_sat_range_active(const OmaPsdHueSatRange *g)
{
  return g->amount.hue || g->amount.saturation || g->amount.lightness;
}
