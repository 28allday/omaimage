

#pragma once
#include <glib.h>
#include <math.h>
#include <string.h>

#define OMA_PSD_DUOTONE_SPEC_SIZE 524
#define OMA_PSD_DUOTONE_INKS 4
#define OMA_PSD_DUOTONE_CURVE_POINTS 13
#define OMA_PSD_DUOTONE_OVERPRINTS 11
#define OMA_PSD_DUOTONE_RESOURCE_ALT 1066
#define OMA_PSD_DUOTONE_DOT_GAIN 0.20

enum {
  OMA_PSD_DUOTONE_RGB=0,OMA_PSD_DUOTONE_HSB=1,OMA_PSD_DUOTONE_CMYK=2,
  OMA_PSD_DUOTONE_LAB=7,OMA_PSD_DUOTONE_GREY=8,OMA_PSD_DUOTONE_UNSET=-1
};

typedef struct {
  gint16 space;
  guint16 v[4];
} OmaPsdDuotoneColour;

typedef struct {
  guint16 version,count;
  OmaPsdDuotoneColour ink[OMA_PSD_DUOTONE_INKS];
  gchar name[OMA_PSD_DUOTONE_INKS][64];  /* NUL-terminated, bytes as stored */
  gint16 curve[OMA_PSD_DUOTONE_INKS][OMA_PSD_DUOTONE_CURVE_POINTS];
  gint16 curve_tail[OMA_PSD_DUOTONE_INKS];
  gint16 dot_gain;
  OmaPsdDuotoneColour overprint[OMA_PSD_DUOTONE_OVERPRINTS];
} OmaPsdDuotoneSpec;

typedef struct {
  guint count,entries;
  gboolean has_lab[OMA_PSD_DUOTONE_INKS];
  double ink_lab[OMA_PSD_DUOTONE_INKS][3];
  guint8 table[256][3];  /* L*255/100, a+128, b+128 per grey code */
} OmaPsdDuotoneAlt;

/* Working RGB: XYZ (D50) -> linear RGB matrix and encoding. gamma <= 0
 * selects the sRGB curve. */
typedef struct {
  double from_xyz[3][3],to_xyz[3][3];
  double gamma;
} OmaPsdDuotoneRgb;

typedef struct {
  guint count;
  gboolean resolved;  /* FALSE: a colour-book ink without resource 1066 */
  double trc[256];    /* Y of grey code j (dot gain table) */
  int npts[OMA_PSD_DUOTONE_INKS];
  double x[OMA_PSD_DUOTONE_INKS][OMA_PSD_DUOTONE_CURVE_POINTS];
  double y[OMA_PSD_DUOTONE_INKS][OMA_PSD_DUOTONE_CURVE_POINTS];
  double m[OMA_PSD_DUOTONE_INKS][OMA_PSD_DUOTONE_CURVE_POINTS];
  double colour[1<<OMA_PSD_DUOTONE_INKS][3];  /* XYZ D50 per ink-subset bitmask */
} OmaPsdDuotoneRender;

static const int oma_psd_duotone_curve_x[OMA_PSD_DUOTONE_CURVE_POINTS]=
  {0,5,10,20,30,40,50,60,70,80,90,95,100};
/* Overprint slot -> ink-subset bitmask (bit i = ink i). */
static const guint8 oma_psd_duotone_slot_mask[3][OMA_PSD_DUOTONE_OVERPRINTS]={
  {3},
  {3,5,6,7},
  {3,5,6,7,9,10,12,11,13,14,15}};
static const double oma_psd_duotone_d50[3]={0.9642,1.0,0.8249};
/* U.S. Web Coated (SWOP) v2 solids C, M, Y, K as PSD reports them in
 * resource 1066; only for the approximate CMYK fallback. */
static const double oma_psd_duotone_swop[4][3]={
  {62.35,-44.16,-50.16},{52.05,80.6,-7.05},{94.97,-6.45,95.5},{12.36,1.97,0.11}};

static inline guint16
oma_psd_duotone_u16(const guint8 *p)
{
  return (guint16)((p[0]<<8)|p[1]);
}

static inline gint16
oma_psd_duotone_s16(const guint8 *p)
{
  return (gint16)oma_psd_duotone_u16(p);
}

static inline void
oma_psd_duotone_read_colour(const guint8 *p,OmaPsdDuotoneColour *c)
{
  c->space=oma_psd_duotone_s16(p);
  for(int i=0;i<4;i++)c->v[i]=oma_psd_duotone_u16(p+2+2*i);
}

/* FALSE when the data is short or PSD would refuse to open it. */
static inline gboolean
oma_psd_duotone_parse(const void *data,gsize size,OmaPsdDuotoneSpec *s)
{
  const guint8 *p=(const guint8 *)data;
  if(!p || !s || size<OMA_PSD_DUOTONE_SPEC_SIZE)return FALSE;
  memset(s,0,sizeof *s);
  s->version=oma_psd_duotone_u16(p);s->count=oma_psd_duotone_u16(p+2);
  if(s->version!=1 || s->count<1 || s->count>OMA_PSD_DUOTONE_INKS)return FALSE;
  for(int i=0;i<OMA_PSD_DUOTONE_INKS;i++) {
    oma_psd_duotone_read_colour(p+4+10*i,&s->ink[i]);
    const guint8 *n=p+44+64*i;const int len=MIN((int)n[0],63);
    memcpy(s->name[i],n+1,len);s->name[i][len]=0;
    for(int j=0;j<OMA_PSD_DUOTONE_CURVE_POINTS;j++)
      s->curve[i][j]=oma_psd_duotone_s16(p+300+28*i+2*j);
    s->curve_tail[i]=oma_psd_duotone_s16(p+300+28*i+26);
  }
  s->dot_gain=oma_psd_duotone_s16(p+412);
  for(int j=0;j<OMA_PSD_DUOTONE_OVERPRINTS;j++)oma_psd_duotone_read_colour(p+414+10*j,&s->overprint[j]);
  for(int i=0;i<s->count;i++) {
    const gint16 *cv=s->curve[i];
    if(cv[0]<0 || cv[OMA_PSD_DUOTONE_CURVE_POINTS-1]<0)return FALSE;
    for(int j=0;j<OMA_PSD_DUOTONE_CURVE_POINTS;j++)if(cv[j]<-1 || cv[j]>1000)return FALSE;
  }
  return TRUE;
}

static inline gboolean
oma_psd_duotone_alt_parse(const void *data,gsize size,OmaPsdDuotoneAlt *a)
{
  const guint8 *p=(const guint8 *)data;
  if(!p || !a || size<4)return FALSE;
  memset(a,0,sizeof *a);
  const guint n=oma_psd_duotone_u16(p+2);
  if(oma_psd_duotone_u16(p)!=1 || n<1 || n>OMA_PSD_DUOTONE_INKS || size<4+10*(gsize)n+2)return FALSE;
  a->count=n;
  for(guint i=0;i<n;i++) {
    OmaPsdDuotoneColour c;oma_psd_duotone_read_colour(p+4+10*i,&c);
    if(c.space==OMA_PSD_DUOTONE_LAB) {
      a->has_lab[i]=TRUE;a->ink_lab[i][0]=c.v[0]/100.0;
      a->ink_lab[i][1]=(gint16)c.v[1]/100.0;a->ink_lab[i][2]=(gint16)c.v[2]/100.0;
    }
  }
  const gsize o=4+10*(gsize)n;
  a->entries=oma_psd_duotone_u16(p+o);
  if(a->entries>256 || size<o+2+3*(gsize)a->entries)return FALSE;
  memcpy(a->table,p+o+2,3*(gsize)a->entries);
  return TRUE;
}

/* ---- colour ---- */

static inline double
oma_psd_duotone_finv(double t)
{
  return t>6.0/29?t*t*t:3*(6.0/29)*(6.0/29)*(t-4.0/29);
}

static inline double
oma_psd_duotone_f(double t)
{
  return t>(6.0/29)*(6.0/29)*(6.0/29)?cbrt(t):t/(3*(6.0/29)*(6.0/29))+4.0/29;
}

static inline void
oma_psd_duotone_lab_to_xyz(const double lab[3],double xyz[3])
{
  const double fy=(lab[0]+16)/116;
  xyz[0]=oma_psd_duotone_finv(fy+lab[1]/500)*oma_psd_duotone_d50[0];
  xyz[1]=oma_psd_duotone_finv(fy)*oma_psd_duotone_d50[1];
  xyz[2]=oma_psd_duotone_finv(fy-lab[2]/200)*oma_psd_duotone_d50[2];
}

static inline void
oma_psd_duotone_xyz_to_lab(const double xyz[3],double lab[3])
{
  const double fx=oma_psd_duotone_f(MAX(xyz[0],0)/oma_psd_duotone_d50[0]);
  const double fy=oma_psd_duotone_f(MAX(xyz[1],0)/oma_psd_duotone_d50[1]);
  const double fz=oma_psd_duotone_f(MAX(xyz[2],0)/oma_psd_duotone_d50[2]);
  lab[0]=116*fy-16;lab[1]=500*(fx-fy);lab[2]=200*(fy-fz);
}

static inline void
oma_psd_duotone_invert3(const double m[3][3],double r[3][3])
{
  const double d=m[0][0]*(m[1][1]*m[2][2]-m[1][2]*m[2][1])-m[0][1]*(m[1][0]*m[2][2]-m[1][2]*m[2][0])+
                 m[0][2]*(m[1][0]*m[2][1]-m[1][1]*m[2][0]);
  r[0][0]=(m[1][1]*m[2][2]-m[1][2]*m[2][1])/d;r[0][1]=(m[0][2]*m[2][1]-m[0][1]*m[2][2])/d;
  r[0][2]=(m[0][1]*m[1][2]-m[0][2]*m[1][1])/d;r[1][0]=(m[1][2]*m[2][0]-m[1][0]*m[2][2])/d;
  r[1][1]=(m[0][0]*m[2][2]-m[0][2]*m[2][0])/d;r[1][2]=(m[0][2]*m[1][0]-m[0][0]*m[1][2])/d;
  r[2][0]=(m[1][0]*m[2][1]-m[1][1]*m[2][0])/d;r[2][1]=(m[0][1]*m[2][0]-m[0][0]*m[2][1])/d;
  r[2][2]=(m[0][0]*m[1][1]-m[0][1]*m[1][0])/d;
}

/* to_xyz rows: X, Y, Z; columns: the D50-adapted R, G, B colourants. */
static inline void
oma_psd_duotone_rgb_init(OmaPsdDuotoneRgb *s,const double to_xyz[3][3],double gamma)
{
  memcpy(s->to_xyz,to_xyz,sizeof s->to_xyz);
  oma_psd_duotone_invert3(to_xyz,s->from_xyz);
  s->gamma=gamma;
}

/* sRGB IEC61966-2.1 colourants in s15.16 format. */
static inline void
oma_psd_duotone_rgb_srgb(OmaPsdDuotoneRgb *s)
{
  static const double m[3][3]={{0.436065673828125,0.3851470947265625,0.14306640625},
                               {0.2224884033203125,0.7168731689453125,0.06060791015625},
                               {0.013916015625,0.097076416015625,0.7140960693359375}};
  oma_psd_duotone_rgb_init(s,m,0);
}

/* Apply the same rule to RGB (1998) and ROMM RGB. */
static inline void
oma_psd_duotone_rgb_rgb98(OmaPsdDuotoneRgb *s)
{
  static const double m[3][3]={{0.6097559,0.2052401,0.1492240},{0.3111242,0.6256560,0.0632197},
                               {0.0194811,0.0608902,0.7448387}};
  oma_psd_duotone_rgb_init(s,m,563.0/256);
}

static inline void
oma_psd_duotone_rgb_prophoto(OmaPsdDuotoneRgb *s)
{
  static const double m[3][3]={{0.7976749,0.1351917,0.0313534},{0.2880402,0.7118741,0.0000857},
                               {0.0,0.0,0.8252100}};
  oma_psd_duotone_rgb_init(s,m,1.8);
}

static inline double
oma_psd_duotone_encode(const OmaPsdDuotoneRgb *s,double v)
{
  v=CLAMP(v,0.0,1.0);
  if(s->gamma>0)return pow(v,1.0/s->gamma);
  return v<=0.0031308?12.92*v:1.055*pow(v,1.0/2.4)-0.055;
}

static inline double
oma_psd_duotone_decode(const OmaPsdDuotoneRgb *s,double v)
{
  v=CLAMP(v,0.0,1.0);
  if(s->gamma>0)return pow(v,s->gamma);
  return v<=0.04045?v/12.92:pow((v+0.055)/1.055,2.4);
}

/* Lab D50 -> encoded working RGB 0..1 (relative colorimetric, linear clip). */
static inline void
oma_psd_duotone_lab_to_rgb(const OmaPsdDuotoneRgb *s,const double lab[3],double rgb[3])
{
  double xyz[3];oma_psd_duotone_lab_to_xyz(lab,xyz);
  for(int c=0;c<3;c++)
    rgb[c]=oma_psd_duotone_encode(s,s->from_xyz[c][0]*xyz[0]+s->from_xyz[c][1]*xyz[1]+s->from_xyz[c][2]*xyz[2]);
}

/* the reference editor’s built-in "Dot Gain <gain>" grey TRC (exact for 20 %). */
static inline void
oma_psd_duotone_trc_table(double gain,double trc[256])
{
  const double g=log(0.5-gain)/log(0.5);
  for(int j=0;j<256;j++)trc[j]=MAX(16.0*j,round(65535*pow(j/255.0,g)))/65535;
}

/* Grey device value v (0 black .. 1 white) -> Y. */
static inline double
oma_psd_duotone_trc(const double trc[256],double v)
{
  v=CLAMP(v,0.0,1.0)*255;
  const int j=MIN((int)v,254);
  return trc[j]+(trc[j+1]-trc[j])*(v-j);
}

/* Mixing used by the duotone and by the approximate CMYK fallback: n inks
 * with effective areas a[], subset colours col[mask] in XYZ. */
static inline void
oma_psd_duotone_mix(guint n,const double *a,const double col[][3],double xyz[3])
{
  xyz[0]=xyz[1]=xyz[2]=0;
  for(guint mask=0;mask<(1u<<n);mask++) {
    double w=1;
    for(guint i=0;i<n;i++)w*=(mask>>i&1)?a[i]:1-a[i];
    for(int c=0;c<3;c++)xyz[c]+=w*col[mask][c];
  }
}

static inline void
oma_psd_duotone_auto_overprints(guint n,double col[][3])
{
  for(guint mask=3;mask<(1u<<n);mask++) {
    if(!(mask&(mask-1)))continue;
    for(int c=0;c<3;c++) {
      double v=oma_psd_duotone_d50[c];
      for(guint i=0;i<n;i++)if(mask>>i&1)v*=col[1u<<i][c]/oma_psd_duotone_d50[c];
      col[mask][c]=v;
    }
  }
}

static inline void
oma_psd_duotone_cmyk_to_lab(const double trc[256],const double cmyk[4],double lab[3])
{
  double col[16][3],a[4],xyz[3];
  for(int c=0;c<3;c++)col[0][c]=oma_psd_duotone_d50[c];
  for(int i=0;i<4;i++) {
    oma_psd_duotone_lab_to_xyz(oma_psd_duotone_swop[i],col[1<<i]);
    a[i]=1-oma_psd_duotone_trc(trc,1-cmyk[i]);
  }
  oma_psd_duotone_auto_overprints(4,col);
  oma_psd_duotone_mix(4,a,(const double(*)[3])col,xyz);
  oma_psd_duotone_xyz_to_lab(xyz,lab);
}

/* Spec colour record -> Lab. FALSE for unset records and colour books. */
static inline gboolean
oma_psd_duotone_colour_lab(const OmaPsdDuotoneColour *c,const OmaPsdDuotoneRgb *working,
                           const double trc[256],double lab[3])
{
  if(c->space==OMA_PSD_DUOTONE_LAB) {
    lab[0]=c->v[0]/100.0;lab[1]=(gint16)c->v[1]/100.0;lab[2]=(gint16)c->v[2]/100.0;return TRUE;
  }
  if(c->space==OMA_PSD_DUOTONE_RGB || c->space==OMA_PSD_DUOTONE_HSB) {
    double rgb[3],xyz[3];
    if(c->space==OMA_PSD_DUOTONE_RGB)for(int i=0;i<3;i++)rgb[i]=c->v[i]/65535.0;
    else {
      const double h=c->v[0]/65535.0*6,s=c->v[1]/65535.0,b=c->v[2]/65535.0;
      const int i=((int)floor(h))%6;const double f=h-floor(h);
      const double p=b*(1-s),q=b*(1-s*f),t=b*(1-s*(1-f));
      const double tab[6][3]={{b,t,p},{q,b,p},{p,b,t},{p,q,b},{t,p,b},{b,p,q}};
      memcpy(rgb,tab[i],sizeof rgb);
    }
    for(int i=0;i<3;i++)rgb[i]=oma_psd_duotone_decode(working,rgb[i]);
    for(int r=0;r<3;r++)xyz[r]=working->to_xyz[r][0]*rgb[0]+working->to_xyz[r][1]*rgb[1]+working->to_xyz[r][2]*rgb[2];
    oma_psd_duotone_xyz_to_lab(xyz,lab);return TRUE;
  }
  if(c->space==OMA_PSD_DUOTONE_GREY) {
    double xyz[3];const double y=oma_psd_duotone_trc(trc,1-c->v[0]/10000.0);
    for(int i=0;i<3;i++)xyz[i]=oma_psd_duotone_d50[i]*y;
    oma_psd_duotone_xyz_to_lab(xyz,lab);return TRUE;
  }
  if(c->space==OMA_PSD_DUOTONE_CMYK) {
    double cmyk[4];for(int i=0;i<4;i++)cmyk[i]=1-c->v[i]/65535.0;
    oma_psd_duotone_cmyk_to_lab(trc,cmyk,lab);return TRUE;
  }
  return FALSE;
}

/* Natural cubic spline second derivatives (tridiagonal solve). */
static inline void
oma_psd_duotone_spline(int n,const double *x,const double *y,double *m)
{
  double c[OMA_PSD_DUOTONE_CURVE_POINTS],d[OMA_PSD_DUOTONE_CURVE_POINTS];
  m[0]=m[n-1]=0;
  if(n<3)return;
  c[0]=0;d[0]=0;
  for(int i=1;i<n-1;i++) {
    const double h0=x[i]-x[i-1],h1=x[i+1]-x[i];
    const double r=6*((y[i+1]-y[i])/h1-(y[i]-y[i-1])/h0);
    const double den=2*(h0+h1)-h0*c[i-1];
    c[i]=h1/den;d[i]=(r-h0*d[i-1])/den;
  }
  for(int i=n-2;i>=1;i--)m[i]=d[i]-c[i]*m[i+1];
}

static inline double
oma_psd_duotone_curve_eval(const OmaPsdDuotoneRender *r,guint ink,double k)
{
  const int n=r->npts[ink];const double *x=r->x[ink],*y=r->y[ink],*m=r->m[ink];
  int j=0;
  while(j<n-2 && k>=x[j+1])j++;
  const double h=x[j+1]-x[j],t=k-x[j];
  const double slope=(y[j+1]-y[j])/h-h*(2*m[j]+m[j+1])/6;
  const double v=y[j]+slope*t+m[j]/2*t*t+(m[j+1]-m[j])/(6*h)*t*t*t;
  return CLAMP(v,0.0,1.0);
}

/* working: the document's working RGB (used for RGB/HSB colour records);
 * alt: resource 1066 or NULL (its Lab ink colours win); gain: the working
 * Spot/Gray dot gain, OMA_PSD_DUOTONE_DOT_GAIN by default. */
static inline void
oma_psd_duotone_prepare(const OmaPsdDuotoneSpec *s,const OmaPsdDuotoneAlt *alt,
                        const OmaPsdDuotoneRgb *working,double gain,OmaPsdDuotoneRender *r)
{
  memset(r,0,sizeof *r);
  r->count=s->count;r->resolved=TRUE;
  oma_psd_duotone_trc_table(gain,r->trc);
  for(int c=0;c<3;c++)r->colour[0][c]=oma_psd_duotone_d50[c];
  for(guint i=0;i<s->count;i++) {
    double lab[3]={50,0,0};
    if(alt && alt->count==s->count && alt->has_lab[i])memcpy(lab,alt->ink_lab[i],sizeof lab);
    else if(!oma_psd_duotone_colour_lab(&s->ink[i],working,r->trc,lab)) {
      lab[0]=50;lab[1]=lab[2]=0;r->resolved=FALSE;
    }
    oma_psd_duotone_lab_to_xyz(lab,r->colour[1u<<i]);
    int n=0;
    for(int j=0;j<OMA_PSD_DUOTONE_CURVE_POINTS;j++)if(s->curve[i][j]>=0) {
      r->x[i][n]=oma_psd_duotone_curve_x[j]/100.0;r->y[i][n]=s->curve[i][j]/1000.0;n++;
    }
    r->npts[i]=n;
    oma_psd_duotone_spline(n,r->x[i],r->y[i],r->m[i]);
  }
  oma_psd_duotone_auto_overprints(s->count,r->colour);
  if(s->count>1) {
    const int slots=s->count==2?1:s->count==3?4:11;
    for(int j=0;j<slots;j++) {
      double lab[3];
      if(s->overprint[j].space<0 || !oma_psd_duotone_colour_lab(&s->overprint[j],working,r->trc,lab))continue;
      oma_psd_duotone_lab_to_xyz(lab,r->colour[oma_psd_duotone_slot_mask[s->count-2][j]]);
    }
  }
}

/* grey: 0 black .. 1 white (code/255). */
static inline void
oma_psd_duotone_xyz(const OmaPsdDuotoneRender *r,double grey,double xyz[3])
{
  double a[OMA_PSD_DUOTONE_INKS];
  const double k=1-CLAMP(grey,0.0,1.0);
  for(guint i=0;i<r->count;i++)
    a[i]=1-oma_psd_duotone_trc(r->trc,1-oma_psd_duotone_curve_eval(r,i,k));
  oma_psd_duotone_mix(r->count,a,(const double(*)[3])r->colour,xyz);
}

static inline void
oma_psd_duotone_lab(const OmaPsdDuotoneRender *r,double grey,double lab[3])
{
  double xyz[3];oma_psd_duotone_xyz(r,grey,xyz);oma_psd_duotone_xyz_to_lab(xyz,lab);
}

/* Encoded working RGB, 0..1 per channel. */
static inline void
oma_psd_duotone_rgb(const OmaPsdDuotoneRender *r,const OmaPsdDuotoneRgb *s,double grey,double rgb[3])
{
  double lab[3];oma_psd_duotone_lab(r,grey,lab);oma_psd_duotone_lab_to_rgb(s,lab,rgb);
}

/* Grey code -> 8-bit working RGB (the reference editor’s Mode > RGB without dither). */
static inline void
oma_psd_duotone_lut8(const OmaPsdDuotoneRender *r,const OmaPsdDuotoneRgb *s,guint8 out[256][3])
{
  for(int g=0;g<256;g++) {
    double rgb[3];oma_psd_duotone_rgb(r,s,g/255.0,rgb);
    for(int c=0;c<3;c++)out[g][c]=(guint8)lround(rgb[c]*255);
  }
}
