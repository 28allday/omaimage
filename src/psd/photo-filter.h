

#pragma once
#include <glib.h>
#include <math.h>
#include <string.h>

#define OMA_PSD_PHOTO_FILTER_SIZE 20
#define OMA_PSD_PHOTO_FILTER_TAIL_MAX 32

enum { OMA_PSD_PHFL_SPACE_RGB=0,OMA_PSD_PHFL_SPACE_HSB=1,OMA_PSD_PHFL_SPACE_LAB=7 };

typedef struct {
  guint16 version;           /* 2, or 3 (carried only) */
  guint16 space;             /* v2 colour space */
  guint16 components[4];     /* v2 raw words (Lab ones are signed) */
  guint32 xyz[3];            /* v3 raw words */
  guint32 density;
  guint8 luminosity;         /* raw byte */
  guint16 tail_size;
  guint8 tail[OMA_PSD_PHOTO_FILTER_TAIL_MAX];  /* pad and beyond, verbatim */
} OmaPsdPhotoFilter;

/* A document RGB space: colourants (columns = R, G, B in XYZ D50) and its
 * TRC: gamma > 0 for a plain gamma curve, 0 for the sRGB curve. */
typedef struct {
  double rgb_to_xyz[3][3];
  double gamma;
} OmaPsdRgbSpace;

#define OMA_PSD_RGB_SPACE_SRGB {{{0.4360747,0.3850649,0.1430804},\
  {0.2225045,0.7168786,0.0606169},{0.0139322,0.0971045,0.7141733}},0.0}

/* the reference editor’s TRC tables for the integer pipeline: linear (1/32768) at the
 * 15-bit codes 8i, and the encoded value (0..1) at the linear values 8i. */
typedef struct {
  double gamma;              /* 0: the sRGB curve */
  double dec[4097];
  double enc[4097];
} OmaPsdPhflTrc;

typedef struct {
  double k[3][3];            /* linear RGB -> filtered linear RGB */
  double gamma;
  gboolean preserve;
  gboolean codes8;           /* 8-bit document: the reference editor’s 8-bit path */
  /* the reference editor’s integer pipeline (oma_psd_photo_filter_pixel8 / _pixel15) */
  gint32 scale[3];           /* filter scale per X, Y, Z, 1/32768 */
  double forward[3][3];      /* linear -> normalised XYZ (1/32768) */
  double inverse[3][3];
  const OmaPsdPhflTrc *trc;
  double lin8[256];          /* linear value of each 8-bit code */
} OmaPsdPhotoFilterPrep;

static inline guint32
oma_psd_phfl_u32(const guint8 *p)
{
  return ((guint32)p[0]<<24)|((guint32)p[1]<<16)|((guint32)p[2]<<8)|p[3];
}

static inline void
oma_psd_phfl_put32(guint8 *p,guint32 v)
{
  p[0]=v>>24;p[1]=(v>>16)&0xff;p[2]=(v>>8)&0xff;p[3]=v&0xff;
}

static inline gsize
oma_psd_photo_filter_core_size(guint16 version)
{
  return version==3 ? 19 : 17;
}

static inline gboolean
oma_psd_photo_filter_parse(const void *data,gsize size,OmaPsdPhotoFilter *r)
{
  const guint8 *p=data;
  if(!p || !r || size<2)return FALSE;
  memset(r,0,sizeof *r);
  r->version=(guint16)((p[0]<<8)|p[1]);
  if(r->version!=2 && r->version!=3)return FALSE;
  const gsize core=oma_psd_photo_filter_core_size(r->version);
  if(size<core || size-core>OMA_PSD_PHOTO_FILTER_TAIL_MAX)return FALSE;
  const guint8 *q;
  if(r->version==2) {
    r->space=(guint16)((p[2]<<8)|p[3]);
    for(int i=0;i<4;i++)r->components[i]=(guint16)((p[4+2*i]<<8)|p[5+2*i]);
    q=p+12;
  } else {
    for(int i=0;i<3;i++)r->xyz[i]=oma_psd_phfl_u32(p+2+4*i);
    q=p+14;
  }
  r->density=oma_psd_phfl_u32(q);r->luminosity=q[4];
  r->tail_size=(guint16)(size-core);memcpy(r->tail,p+core,r->tail_size);
  return TRUE;
}

static inline gsize
oma_psd_photo_filter_size(const OmaPsdPhotoFilter *r)
{
  return oma_psd_photo_filter_core_size(r->version)+r->tail_size;
}

static inline gsize
oma_psd_photo_filter_serialize(const OmaPsdPhotoFilter *r,guint8 *out)
{
  guint8 *q;
  out[0]=r->version>>8;out[1]=r->version&0xff;
  if(r->version==3) {
    for(int i=0;i<3;i++)oma_psd_phfl_put32(out+2+4*i,r->xyz[i]);
    q=out+14;
  } else {
    out[2]=r->space>>8;out[3]=r->space&0xff;
    for(int i=0;i<4;i++){out[4+2*i]=r->components[i]>>8;out[5+2*i]=r->components[i]&0xff;}
    q=out+12;
  }
  oma_psd_phfl_put32(q,r->density);q[4]=r->luminosity;
  memcpy(out+oma_psd_photo_filter_core_size(r->version),r->tail,r->tail_size);
  return oma_psd_photo_filter_size(r);
}

/* A record The reference writer writes and this model renders. */
static inline gboolean
oma_psd_photo_filter_valid(const OmaPsdPhotoFilter *r)
{
  return r->version==2 && r->density<=100 &&
         (r->space==OMA_PSD_PHFL_SPACE_LAB || r->space==OMA_PSD_PHFL_SPACE_RGB ||
          r->space==OMA_PSD_PHFL_SPACE_HSB);
}

/* What the reference editor’s Save rewrites without a colour conversion: the
 * luminosity byte becomes 0/1 and the pad bytes zeros. */
static inline void
oma_psd_photo_filter_normalize(OmaPsdPhotoFilter *r)
{
  r->luminosity=r->luminosity!=0;
  memset(r->tail,0,r->tail_size);
}

static inline gboolean
oma_psd_photo_filter_get_lab(const OmaPsdPhotoFilter *r,double lab[3])
{
  if(r->version!=2 || r->space!=OMA_PSD_PHFL_SPACE_LAB)return FALSE;
  for(int i=0;i<3;i++)lab[i]=(gint16)r->components[i]/100.0;
  return TRUE;
}

/* the original encoding of a Lab filter colour (v2, space 7). */
static inline void
oma_psd_photo_filter_set_lab(OmaPsdPhotoFilter *r,const double lab[3])
{
  r->version=2;r->space=OMA_PSD_PHFL_SPACE_LAB;
  for(int i=0;i<3;i++)r->components[i]=(guint16)(gint16)lround(lab[i]*100);
  r->components[3]=0;
  if(r->tail_size<3)r->tail_size=3;
}

static inline double
oma_psd_phfl_decode(const OmaPsdRgbSpace *s,double v)
{
  v=MAX(v,0.0);
  if(s->gamma>0)return pow(v,s->gamma);
  return v<=0.04045 ? v/12.92 : pow((v+0.055)/1.055,2.4);
}

static inline double
oma_psd_phfl_encode(double gamma,double v)
{
  v=MAX(v,0.0);
  if(gamma>0)return pow(v,1/gamma);
  return v<=0.0031308 ? v*12.92 : 1.055*pow(v,1/2.4)-0.055;
}

static inline double
oma_psd_phfl_lab_f(double t)
{
  return t*t*t>216.0/24389 ? t*t*t : (116*t-16)/(24389.0/27);
}

static inline gboolean
oma_psd_phfl_invert(const double m[3][3],double out[3][3])
{
  const double det=m[0][0]*(m[1][1]*m[2][2]-m[1][2]*m[2][1])
                  -m[0][1]*(m[1][0]*m[2][2]-m[1][2]*m[2][0])
                  +m[0][2]*(m[1][0]*m[2][1]-m[1][1]*m[2][0]);
  if(fabs(det)<1e-12)return FALSE;
  for(int i=0;i<3;i++)for(int j=0;j<3;j++) {
    const int a=(j+1)%3,b=(j+2)%3,c=(i+1)%3,d=(i+2)%3;
    out[i][j]=(m[a][c]*m[b][d]-m[a][d]*m[b][c])/det;
  }
  return TRUE;
}

/* Filter colour as XYZ relative to the space's white (D50). */
static inline gboolean
oma_psd_photo_filter_colour(const OmaPsdPhotoFilter *r,const OmaPsdRgbSpace *s,double f[3])
{
  if(r->version!=2)return FALSE;
  if(r->space==OMA_PSD_PHFL_SPACE_LAB) {
    double lab[3];oma_psd_photo_filter_get_lab(r,lab);
    const double fy=(lab[0]+16)/116,fx=fy+lab[1]/500,fz=fy-lab[2]/200;
    f[0]=oma_psd_phfl_lab_f(fx);f[2]=oma_psd_phfl_lab_f(fz);
    f[1]=lab[0]>8 ? fy*fy*fy : lab[0]/(24389.0/27);
    return TRUE;
  }
  double rgb[3];
  if(r->space==OMA_PSD_PHFL_SPACE_RGB) {
    for(int i=0;i<3;i++)rgb[i]=r->components[i]/65535.0;
  } else if(r->space==OMA_PSD_PHFL_SPACE_HSB) {
    const double h=fmod(r->components[0]/65535.0*6,6),sat=r->components[1]/65535.0,
                 br=r->components[2]/65535.0,fr=h-floor(h);
    const double p=br*(1-sat),q=br*(1-sat*fr),t=br*(1-sat*(1-fr));
    const double tab[6][3]={{br,t,p},{q,br,p},{p,br,t},{p,q,br},{t,p,br},{br,p,q}};
    memcpy(rgb,tab[(int)floor(h)%6],sizeof rgb);
  } else return FALSE;
  for(int i=0;i<3;i++) {
    double x=0,w=0;
    for(int j=0;j<3;j++){x+=s->rgb_to_xyz[i][j]*oma_psd_phfl_decode(s,rgb[j]);w+=s->rgb_to_xyz[i][j];}
    f[i]=x/w;
  }
  return TRUE;
}

/* ---- the reference editor’s integer pipeline (8-bit documents) -------------------- */

static inline gint64
oma_psd_phfl_floordiv(gint64 a,gint64 b)   /* b > 0 */
{
  return a>=0 ? a/b : -((-a+b-1)/b);
}

/* numpy.interp on an increasing table: fp at xp, linear in between. */
static inline double
oma_psd_phfl_interp(double x,const double *xp,const double *fp,int n)
{
  if(x<=xp[0])return fp[0];
  if(x>=xp[n-1])return fp[n-1];
  int lo=0,hi=n-1;
  while(hi-lo>1){const int mid=(lo+hi)/2;if(xp[mid]<=x)lo=mid;else hi=mid;}
  return (fp[lo+1]-fp[lo])/(xp[lo+1]-xp[lo])*(x-xp[lo])+fp[lo];
}

static inline void
oma_psd_phfl_build_trc(OmaPsdPhflTrc *t,double gamma)
{
  t->gamma=gamma;
  if(gamma>0) {
    for(int i=0;i<=4096;i++){t->dec[i]=pow(i/4096.0,gamma)*32768;t->enc[i]=pow(i/4096.0,1/gamma);}
    return;
  }
  /* sRGB IEC61966-2.1: the profile's 1024-entry curv */
  double xs[1024],curv[1024];
  for(int j=0;j<1024;j++) {
    const double v=j/1023.0;
    xs[j]=v;
    curv[j]=floor((v<=0.04045 ? v/12.92 : pow((v+0.055)/1.055,2.4))*65535+0.5)/65535;
  }
  for(int i=0;i<=4096;i++) {
    t->dec[i]=oma_psd_phfl_interp(i/4096.0,xs,curv,1024)*32768;
    t->enc[i]=oma_psd_phfl_interp(i/4096.0,curv,xs,1024);
  }
}

/* The tables for a TRC (gamma > 0, or 0 for sRGB), built once and kept. */
static inline const OmaPsdPhflTrc *
oma_psd_phfl_trc(double gamma)
{
  static OmaPsdPhflTrc *cache[16];
  static GMutex lock;
  const OmaPsdPhflTrc *t=NULL;
  g_mutex_lock(&lock);
  int i=0;
  for(;i<16 && cache[i];i++)if(cache[i]->gamma==gamma){t=cache[i];break;}
  if(!t) {
    OmaPsdPhflTrc *n=g_new(OmaPsdPhflTrc,1);
    oma_psd_phfl_build_trc(n,gamma);
    if(i<16)cache[i]=n;          /* more than 16 TRCs: kept, not cached */
    t=n;
  }
  g_mutex_unlock(&lock);
  return t;
}

/* RGB -> XYZ D50 from xy primaries and white, Bradford-adapted. */
static inline gboolean
oma_psd_phfl_primaries(const double xy[4][2],double m[3][3])
{
  static const double brad[3][3]={{0.8951,0.2664,-0.1614},{-0.7502,1.7135,0.0367},
                                  {0.0389,-0.0685,1.0296}};
  static const double d50[3]={0.9642,1.0,0.8249};
  double p[3][3],pi[3][3],bi[3][3],w[3],s[3],a[3],b[3],t[3][3];
  for(int c=0;c<3;c++) {
    const double x=xy[c][0],y=xy[c][1];
    p[0][c]=x/y;p[1][c]=1;p[2][c]=(1-x-y)/y;
  }
  w[0]=xy[3][0]/xy[3][1];w[1]=1;w[2]=(1-xy[3][0]-xy[3][1])/xy[3][1];
  if(!oma_psd_phfl_invert((const double (*)[3])p,pi) || !oma_psd_phfl_invert(brad,bi))return FALSE;
  for(int i=0;i<3;i++)s[i]=pi[i][0]*w[0]+pi[i][1]*w[1]+pi[i][2]*w[2];
  for(int i=0;i<3;i++) {
    a[i]=brad[i][0]*w[0]+brad[i][1]*w[1]+brad[i][2]*w[2];
    b[i]=brad[i][0]*d50[0]+brad[i][1]*d50[1]+brad[i][2]*d50[2];
  }
  for(int i=0;i<3;i++)for(int j=0;j<3;j++)t[i][j]=bi[i][j]*(b[j]/a[j]);   /* B^-1 diag(b/a) */
  double tb[3][3];
  for(int i=0;i<3;i++)for(int j=0;j<3;j++)tb[i][j]=t[i][0]*brad[0][j]+t[i][1]*brad[1][j]+t[i][2]*brad[2][j];
  for(int i=0;i<3;i++)for(int j=0;j<3;j++)
    m[i][j]=tb[i][0]*p[0][j]*s[j]+tb[i][1]*p[1][j]*s[j]+tb[i][2]*p[2][j]*s[j];
  return TRUE;
}

/* the reference editor’s normalised XYZ matrix for a document space: sRGB and RGB (1998)
 * (recognised by their D50 colourants) from their exact primaries, any
 * other space from its colourants. */
static inline gboolean
oma_psd_phfl_matrices(const OmaPsdRgbSpace *s,double fwd[3][3],double inv[3][3])
{
  static const double known[2][4][2]={
    {{0.64,0.33},{0.30,0.60},{0.15,0.06},{0.3127,0.3290}},   /* sRGB */
    {{0.64,0.33},{0.21,0.71},{0.15,0.06},{0.3127,0.3290}}};  /* RGB (1998) */
  static const double d50q[3]={63190/65536.0,1.0,54061/65536.0};
  static const double rows[3]={1-1.39e-6,1.0,1-1.905e-6};
  double m[3][3];
  memcpy(m,s->rgb_to_xyz,sizeof m);
  for(int k=0;k<2;k++) {
    double e[3][3],diff=0;
    if(!oma_psd_phfl_primaries(known[k],e))continue;
    for(int i=0;i<3;i++)for(int j=0;j<3;j++)diff=MAX(diff,fabs(e[i][j]-s->rgb_to_xyz[i][j]));
    if(diff<2e-3){memcpy(m,e,sizeof m);break;}
  }
  for(int i=0;i<3;i++)for(int j=0;j<3;j++)m[i][j]/=d50q[i];
  if(!oma_psd_phfl_invert((const double (*)[3])m,inv))return FALSE;
  for(int i=0;i<3;i++)for(int j=0;j<3;j++)fwd[i][j]=m[i][j]*rows[i];
  return TRUE;
}

static inline double
oma_psd_phfl_y_of_l(double l)
{
  return l>8 ? pow((l+16)/116,3.0) : l/(24389.0/27);
}

/* the reference editor’s L15 -> Y table (nodes every 8, values in 1/32768). */
static inline double
oma_psd_phfl_table_y(gint64 l15)
{
  const gint64 i=oma_psd_phfl_floordiv(l15,8);
  const double t0=floor(oma_psd_phfl_y_of_l((double)(i*8)/327.68)*32768+0.5),
               t1=floor(oma_psd_phfl_y_of_l((double)((i+1)*8)/327.68)*32768+0.5);
  return t0+(t1-t0)/8*(double)(l15-i*8);
}

/* The filter scale S (1/32768) per X, Y, Z from Lab and density percent. */
static inline void
oma_psd_phfl_scale15(const double lab[3],guint32 density,gint32 out[3])
{
  const gint64 l15=(gint64)floor(lab[0]*327.68+0.5),a15=(gint64)floor(lab[1]*128+0.5),
               b15=(gint64)floor(lab[2]*128+0.5);
  const gint64 l[3]={l15+a15*59392/100000,l15,l15-b15*14848/10000};
  const gint64 d=((gint64)MIN(density,100u)*32768+50)/100;
  for(int k=0;k<3;k++) {
    const gint64 f=(gint64)CLAMP(floor(oma_psd_phfl_table_y(l[k])+0.5),0.0,65535.0);
    out[k]=(gint32)(32768-oma_psd_phfl_floordiv(d*(32768-f)+16384,32768));
  }
}

/* The filter colour as Lab: Lab records as stored, RGB / HSB through s. */
static inline gboolean
oma_psd_phfl_lab(const OmaPsdPhotoFilter *r,const OmaPsdRgbSpace *s,double lab[3])
{
  if(oma_psd_photo_filter_get_lab(r,lab))return TRUE;
  double f[3],t[3];
  if(!oma_psd_photo_filter_colour(r,s,f))return FALSE;
  for(int i=0;i<3;i++)t[i]=f[i]>216.0/24389 ? cbrt(f[i]) : (24389.0/27*f[i]+16)/116;
  lab[0]=116*t[1]-16;lab[1]=500*(t[0]-t[1]);lab[2]=200*(t[1]-t[2]);
  return TRUE;
}

static inline gboolean
oma_psd_phfl_prepare_int(const OmaPsdPhotoFilter *r,const OmaPsdRgbSpace *s,
                         OmaPsdPhotoFilterPrep *prep)
{
  double lab[3];
  if(!oma_psd_phfl_lab(r,s,lab) || !oma_psd_phfl_matrices(s,prep->forward,prep->inverse))return FALSE;
  oma_psd_phfl_scale15(lab,r->density,prep->scale);
  prep->trc=oma_psd_phfl_trc(s->gamma>0 ? s->gamma : 0.0);
  for(int c=0;c<256;c++) {
    const int v=(c*65536+255)/510,i=v>>3;
    prep->lin8[c]=i>=4096 ? prep->trc->dec[4096]
                 : (prep->trc->dec[i+1]-prep->trc->dec[i])/8.0*(v-8*i)+prep->trc->dec[i];
  }
  return TRUE;
}

/* The filter (no Preserve Luminosity) on linear values, to 15-bit codes. */
static inline void
oma_psd_phfl_filter15(const OmaPsdPhotoFilterPrep *prep,const double lin[3],int out[3])
{
  gint64 x2[3];
  for(int j=0;j<3;j++) {
    const gint64 x=(gint64)floor(lin[0]*prep->forward[j][0]+lin[1]*prep->forward[j][1]+
                                 lin[2]*prep->forward[j][2]+0.5);
    x2[j]=MAX(oma_psd_phfl_floordiv(x*prep->scale[j]+16384,32768),0);
  }
  const OmaPsdPhflTrc *t=prep->trc;
  for(int k=0;k<3;k++) {
    const double l=CLAMP(x2[0]*prep->inverse[k][0]+x2[1]*prep->inverse[k][1]+
                         x2[2]*prep->inverse[k][2],0.0,32768.0);
    double e;
    if(t->gamma>0 && l<128)e=pow(l/32768,1/t->gamma);
    else if(l>=32768)e=t->enc[4096];
    else {
      const int i=(int)floor(l/8);
      e=(t->enc[i+1]-t->enc[i])/8.0*(l-8.0*i)+t->enc[i];
    }
    out[k]=(int)floor(e*32768+0.5);
  }
}

/* the reference editor’s Luminosity blend on integer codes 0..top: c takes the
 * luminosity of o (8-bit: also the reference editor’s Luminosity blend mode). */
static inline int
oma_psd_phfl_lum14(const int c[3])
{
  return (4915*c[0]+9667*c[1]+1802*c[2]+8192)>>14;
}

static inline void
oma_psd_phfl_set_lum_int(int c[3],const int o[3],int top,int high_bits)
{
  const int l=oma_psd_phfl_lum14(o),d=l-oma_psd_phfl_lum14(c);
  for(int i=0;i<3;i++)c[i]+=d;
  const int n=MIN(c[0],MIN(c[1],c[2]));
  if(n<0) {
    const double k=(double)l/(l-n);
    for(int i=0;i<3;i++)c[i]=l+(int)trunc((double)(c[i]-l)*k+0.5);
  }
  const int x=MAX(c[0],MAX(c[1],c[2]));
  if(x>top) {
    double k=(double)(top-l)/(x-l);
    if(high_bits)k=ceil(k*(1<<high_bits))/(1<<high_bits);
    for(int i=0;i<3;i++)c[i]=l+(int)trunc((double)(c[i]-l)*k+0.5);
  }
  for(int i=0;i<3;i++)c[i]=CLAMP(c[i],0,top);
}

static inline gboolean
oma_psd_photo_filter_prepare(const OmaPsdPhotoFilter *r,const OmaPsdRgbSpace *s,
                             OmaPsdPhotoFilterPrep *prep)
{
  double f[3],inv[3][3];
  if(!oma_psd_photo_filter_colour(r,s,f) || !oma_psd_phfl_invert(s->rgb_to_xyz,inv))return FALSE;
  const double d=r->density/100.0;
  double sc[3];
  for(int i=0;i<3;i++)sc[i]=1-d+d*f[i];
  for(int i=0;i<3;i++)for(int j=0;j<3;j++) {
    double v=0;
    for(int c=0;c<3;c++)v+=inv[i][c]*sc[c]*s->rgb_to_xyz[c][j];
    prep->k[i][j]=v;
  }
  prep->gamma=s->gamma;prep->preserve=r->luminosity!=0;prep->codes8=FALSE;
  return oma_psd_phfl_prepare_int(r,s,prep);
}

/* prepare() for a document of the given depth (8 or 16; anything but 8,
 * including 0 for unknown, keeps the 16-bit / float path). */
static inline gboolean
oma_psd_photo_filter_prepare_depth(const OmaPsdPhotoFilter *r,const OmaPsdRgbSpace *s,
                                   int depth,OmaPsdPhotoFilterPrep *prep)
{
  if(!oma_psd_photo_filter_prepare(r,s,prep))return FALSE;
  prep->codes8=depth==8;
  return TRUE;
}

static inline double
oma_psd_phfl_lum(const double c[3])
{
  return 0.3*c[0]+0.59*c[1]+0.11*c[2];
}

/* the reference editor’s Luminosity blend: SetLum + ClipColor. */
static inline void
oma_psd_phfl_set_lum(double c[3],double target)
{
  const double d=target-oma_psd_phfl_lum(c);
  for(int i=0;i<3;i++)c[i]+=d;
  const double l=oma_psd_phfl_lum(c),n=MIN(c[0],MIN(c[1],c[2])),x=MAX(c[0],MAX(c[1],c[2]));
  if(n<0)for(int i=0;i<3;i++)c[i]=l+(c[i]-l)*l/(l-n);
  if(x>1)for(int i=0;i<3;i++)c[i]=l+(c[i]-l)*(1-l)/(x-l);
}



static inline int
oma_psd_phfl_lum8(const int c[3])
{
  return oma_psd_phfl_lum14(c);
}

/* Superseded ClipColor step of the earlier 8-bit fit; kept for callers. */
static inline int
oma_psd_phfl_clip_scale8(int c,int l,int num,int den)
{
  const gint64 k=((gint64)num*32768+den-1)/den,v=(gint64)(c-l)*k+16384;   /* num, den > 0 */
  return l+(int)(v<0 ? -(-v/32768):v/32768);
}

static inline void
oma_psd_phfl_set_lum8(int c[3],const int o[3])
{
  oma_psd_phfl_set_lum_int(c,o,255,13);
}

/* One pixel of 15-bit codes (0..32768) through the reference editor’s 16-bit integer
 * pipeline, Preserve Luminosity in 15 bits. */
static inline void
oma_psd_photo_filter_pixel15(const OmaPsdPhotoFilterPrep *prep,const int in[3],int out[3])
{
  const OmaPsdPhflTrc *t=prep->trc;
  double lin[3];int o[3],c[3];
  for(int k=0;k<3;k++) {
    const int v=o[k]=CLAMP(in[k],0,32768),i=v>>3;
    lin[k]=i>=4096 ? t->dec[4096] : (t->dec[i+1]-t->dec[i])/8.0*(v-8*i)+t->dec[i];
  }
  oma_psd_phfl_filter15(prep,lin,c);
  if(prep->preserve)oma_psd_phfl_set_lum_int(c,o,32768,0);
  for(int k=0;k<3;k++)out[k]=c[k];
}

/* One pixel of 8-bit codes (the reference editor’s 8-bit path, whatever prep->codes8). */
static inline void
oma_psd_photo_filter_pixel8(const OmaPsdPhotoFilterPrep *prep,const OmaPsdRgbSpace *s,
                            const guint8 in[3],guint8 out[3])
{
  int o[3],c[3];double lin[3];
  (void)s;
  for(int i=0;i<3;i++){o[i]=in[i];lin[i]=prep->lin8[in[i]];}
  oma_psd_phfl_filter15(prep,lin,c);
  for(int i=0;i<3;i++)c[i]=(c[i]*255+16384)>>15;
  if(prep->preserve)oma_psd_phfl_set_lum8(c,o);
  for(int i=0;i<3;i++)out[i]=(guint8)c[i];
}

/* One pixel of encoded RGB, 0..1, in the space given to prepare(). With
 * prep->codes8 the values are taken as 8-bit codes (round(v * 255)) and
 * the result is an 8-bit code / 255. */
static inline void
oma_psd_photo_filter_pixel(const OmaPsdPhotoFilterPrep *prep,const OmaPsdRgbSpace *s,
                           const float in[3],float out[3])
{
  if(prep->codes8) {
    guint8 b[3];
    for(int i=0;i<3;i++)b[i]=(guint8)floor(CLAMP((double)in[i],0.0,1.0)*255+0.5);
    oma_psd_photo_filter_pixel8(prep,s,b,b);
    for(int i=0;i<3;i++)out[i]=(float)(b[i]/255.0);
    return;
  }
  double v[3],lin[3],c[3];
  for(int i=0;i<3;i++){v[i]=CLAMP((double)in[i],0.0,1.0);lin[i]=oma_psd_phfl_decode(s,v[i]);}
  for(int i=0;i<3;i++) {
    const double y=prep->k[i][0]*lin[0]+prep->k[i][1]*lin[1]+prep->k[i][2]*lin[2];
    c[i]=oma_psd_phfl_encode(prep->gamma,CLAMP(y,0.0,1.0));
  }
  if(prep->preserve)oma_psd_phfl_set_lum(c,oma_psd_phfl_lum(v));
  for(int i=0;i<3;i++)out[i]=(float)CLAMP(c[i],0.0,1.0);
}
