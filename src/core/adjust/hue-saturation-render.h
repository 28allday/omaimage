

#pragma once
#include <math.h>
#include "hue-saturation.h"

#define OMA_HS_N 4096
#define OMA_HS_TURN (6*OMA_HS_N)

static inline double oma_hs_round(double x) { return floor(x+0.5); }
static inline int oma_hs_mod(int a,int m) { const int r=a%m; return r<0 ? r+m:r; }

static inline void
oma_hs_parts(const int c[3],int *hue,int *mx,int *mn)
{
  *mx=MAX(c[0],MAX(c[1],c[2]));*mn=MIN(c[0],MIN(c[1],c[2]));
  const int d=*mx-*mn,o=c[0]+c[1]+c[2]-*mx-*mn-*mn;
  const int q=(int)oma_hs_round((double)o*OMA_HS_N/MAX(d,1));
  int sector;
  if(*mx==c[0])sector=c[1]>=c[2] ? 0:5;
  else if(*mx==c[1])sector=c[2]>=c[0] ? 2:1;
  else sector=c[0]>=c[1] ? 4:3;
  *hue=d ? oma_hs_mod(sector*OMA_HS_N+(sector%2==0 ? q:OMA_HS_N-q),OMA_HS_TURN):0;
}

static inline void
oma_hs_rebuild(int hue,int mx,int mn,int out[3])
{
  hue=oma_hs_mod(hue,OMA_HS_TURN);
  const int d=mx-mn,sector=hue/OMA_HS_N,f=hue%OMA_HS_N;
  const int rise=mn+(int)oma_hs_round((double)f*d/OMA_HS_N);
  const int fall=mn+(int)oma_hs_round((double)(OMA_HS_N-f)*d/OMA_HS_N);
  static const int table[6][3]={{0,1,2},{3,0,2},{2,0,1},{2,3,0},{1,2,0},{0,2,3}};
  const int value[4]={mx,rise,mn,fall};   /* 0 max, 1 rise, 2 min, 3 fall */
  for(int k=0;k<3;k++)out[k]=value[table[sector][k]];
}

static inline int
oma_hs_slider_units(int v)
{
  return 16*(int)oma_hs_round((double)v*1536.0/359.0);
}

static inline double
oma_hs_range_weight(int hue,const OmaPsdHueSatRange *g)
{
  int b[4]={oma_hs_slider_units(g->begin_ramp),oma_hs_slider_units(g->begin_sustain),
            oma_hs_slider_units(g->end_sustain),oma_hs_slider_units(g->end_ramp)};
  int s1=oma_hs_mod(b[1]-b[0],OMA_HS_TURN),s2=oma_hs_mod(b[2]-b[1],OMA_HS_TURN),s3=oma_hs_mod(b[3]-b[2],OMA_HS_TURN);
  if(s1>OMA_HS_TURN/2) {b[1]=b[0];s1=0;s2=oma_hs_mod(b[2]-b[1],OMA_HS_TURN);}
  if(s3>OMA_HS_TURN/2)s3=0;
  if(s1==0) {b[0]=b[1]-16;s1=16;}
  if(s3==0)s3=16;
  const int x=oma_hs_mod(hue-b[0],OMA_HS_TURN);
  if(x<s1)return (double)x/s1;
  if(x<=s1+s2)return 1.0;
  const int y=x-s1-s2;
  return y>0 && y<s3 ? 1.0-(double)y/s3:0.0;
}

static inline double
oma_hs_hsl_s(double mx,double mn,double t)
{
  const double s=mx+mn;
  if(mx==mn)return 0.0;
  return s<=t ? (mx-mn)/s:(mx-mn)/(2*t-s);
}

static inline double
oma_hs_lighten(double c,double light,double t)
{
  return light>0 ? c+(t-c)*light/100.0:c*(100.0+light)/100.0;
}

/* ---- 8-bit path ----------------------------------------------------- */

#define OMA_HS8_TURN 1530

/* Colorize hue code (0..1529) per hue byte h * 256 / 360. */
static const uint16_t oma_hs8_colorize_hue[256]={
  0,7,14,21,28,34,40,47,53,59,65,71,76,82,88,93,
  99,104,110,115,121,126,132,137,142,148,153,159,165,170,176,182,
  187,193,199,205,211,218,224,231,237,244,255,255,266,273,279,286,
  292,299,305,311,317,323,328,334,340,345,351,357,362,368,373,378,
  384,389,395,400,406,411,417,422,428,434,439,445,451,457,463,470,
  476,482,489,496,503,510,510,517,524,531,538,544,550,557,563,569,
  575,581,586,592,598,603,609,614,620,625,631,636,642,647,652,658,
  663,669,675,680,686,692,697,703,709,715,721,728,734,741,747,754,
  765,776,783,789,796,802,809,815,821,827,833,838,844,850,855,861,
  867,872,878,883,888,894,899,905,910,916,921,927,932,938,944,949,
  955,961,967,973,980,986,992,999,1006,1013,1020,1020,1027,1034,1041,1048,
  1054,1060,1067,1073,1079,1085,1091,1096,1102,1108,1113,1119,1124,1130,1135,1141,
  1146,1152,1157,1162,1168,1173,1179,1185,1190,1196,1202,1207,1213,1219,1225,1231,
  1238,1244,1251,1257,1264,1275,1275,1286,1293,1299,1306,1312,1319,1325,1331,1337,
  1343,1348,1354,1360,1365,1371,1377,1382,1388,1393,1398,1404,1409,1415,1420,1426,
  1431,1437,1442,1448,1454,1459,1465,1471,1477,1483,1490,1496,1502,1509,1516,1523
};

static inline int oma_hs8_floordiv(int a,int b) { const int q=a/b; return (a%b!=0 && ((a<0)!=(b<0))) ? q-1:q; }

/* Hue code, max and min of an 8-bit pixel. */
static inline void
oma_hs8_parts(const int c[3],int *hue,int *mx,int *mn)
{
  const int r=c[0],g=c[1],b=c[2];
  *mx=MAX(r,MAX(g,b));*mn=MIN(r,MIN(g,b));
  const int d=*mx-*mn,o=r+g+b-*mx-*mn-*mn;
  if(!d){*hue=0;return;}
  const int q=(2*o*255+d)/(2*d);
  int sector;
  if(r>g && r>=b)sector=g>=b ? 0:5;          /* R=G>B is sector 1, */
  else if(g>=r && g>b)sector=b>=r ? 2:1;     /* G=B>R 3, R=B>G 5   */
  else sector=r>=g ? 4:3;
  *hue=sector*255+(sector%2==0 ? q:255-q);
}

static inline void
oma_hs8_rebuild(int hue,int mx,int mn,int out[3])
{
  hue=oma_hs_mod(hue,OMA_HS8_TURN);
  const int d=mx-mn,sector=hue/255,f=hue%255;
  const int rise=mn+((f*d+127)>>8),fall=mn+(((255-f)*d+127)>>8);
  static const int table[6][3]={{0,1,2},{3,0,2},{2,0,1},{2,3,0},{1,2,0},{0,2,3}};
  const int value[4]={mx,rise,mn,fall};
  for(int k=0;k<3;k++)out[k]=value[table[sector][k]];
}

/* Master (and Colorize) lightness on one 8-bit code. */
static inline int
oma_hs8_light(int c,int l)
{
  const int k=255*l/100;                      /* toward zero */
  const int n=k>=0 ? 255*c+(255-c)*k:c*(255+k);
  return (2*n+255)/510;
}

static inline int oma_hs8_breakpoint(int v) { return (2*v*1529+359)/718; }

/* Where a hue code falls in a range: 0 outside, 1 rising (n/d), 2 sustain,
 * 3 falling (1 - n/d). */
static inline int
oma_hs8_range_part(int hue,const OmaPsdHueSatRange *g,int *n,int *d)
{
  int b[4]={oma_hs8_breakpoint(g->begin_ramp),oma_hs8_breakpoint(g->begin_sustain),
            oma_hs8_breakpoint(g->end_sustain),oma_hs8_breakpoint(g->end_ramp)};
  const int T=OMA_HS8_TURN;
  int s1=oma_hs_mod(b[1]-b[0],T),s2=oma_hs_mod(b[2]-b[1],T),s3=oma_hs_mod(b[3]-b[2],T);
  if(s1>T/2){b[1]=b[0];s1=0;s2=oma_hs_mod(b[2]-b[1],T);}
  if(s3>T/2)s3=0;
  const int x=oma_hs_mod(hue-b[0],T),y=x-s1-s2;
  if(s1 && x<s1){*n=x;*d=s1;return 1;}
  if(x>=s1 && x<=s1+s2)return 2;
  if(s3 && y>0 && y<s3){*n=y;*d=s3;return 3;}
  return 0;
}

/* An integer per-range amount spread over the range's ramps. */
static inline int
oma_hs8_range_amount(int part,int n,int d,int a)
{
  if(part==2)return a;
  if(part!=1 && part!=3)return 0;
  const int m=(2*n*ABS(a)+d)/(2*d),r=a<0 ? -m:m;
  return part==1 ? r:a-r;
}

static inline int
oma_hs8_hue_units(int h)
{
  if(h>=0)return (17*h+2)/4;
  const int a=-h;
  return a>60 ? -((17*a+2)/4-1):-((17*a+1)/4);
}

static inline int
oma_hs8_light_units(int l)
{
  return l>=0 ? (l*8192+50)/100:-((-l*8192+50)/100-1);
}

/* Saturation factor in 1/256. */
static inline int
oma_hs8_kfix(int s)
{
  if(s>0) {
    const int q=254*s/100;
    return q>=255 ? 32768:MIN(65280/(255-q),32768);
  }
  return 256-(256*-s)/100;
}

static inline void
oma_hs8_colorize(const OmaPsdHueSat *r,const int in[3],int out[3])
{
  const int mx=MAX(in[0],MAX(in[1],in[2])),mn=MIN(in[0],MIN(in[1],in[2]));
  const int lp=oma_hs8_light((mx+mn)>>1,CLAMP(r->colorize_amount.lightness,-100,100));
  const int s8=255*CLAMP(r->colorize_amount.saturation,0,100)/100,num=MIN(lp,255-lp)*s8;
  const int x=MIN(lp+(2*num+254)/508,255),y=MAX(x-2*num/254,0);
  const int code=oma_hs8_colorize_hue[oma_hs_mod(r->colorize_amount.hue,360)*256/360];
  const int sector=code/255,f=code%255,q=sector%2==0 ? f:255-f;
  const int mid=y+(2*q*(x-y)+255)/510;
  static const int table[6][3]={{0,1,2},{1,0,2},{2,0,1},{2,1,0},{1,2,0},{0,2,1}};
  const int value[3]={x,mid,y};
  for(int k=0;k<3;k++)out[k]=value[table[sector][k]];
}

/* One pixel of 8-bit codes. */
static inline void
oma_hs_apply8(const OmaPsdHueSat *r,const int in[3],int out[3])
{
  if(r->colorize){oma_hs8_colorize(r,in,out);return;}
  const int mh=CLAMP(r->master.hue,-180,180),ms=CLAMP(r->master.saturation,-100,100),
            ml=CLAMP(r->master.lightness,-100,100);
  int c[3];
  for(int k=0;k<3;k++)c[k]=ml ? oma_hs8_light(CLAMP(in[k],0,255),ml):CLAMP(in[k],0,255);
  int hue,mx,mn;oma_hs8_parts(c,&hue,&mx,&mn);
  const int d=mx-mn,kt=ms ? oma_hs8_kfix(ms):256;
  int shift=0,ksum=0,lsum=0;
  if(d)for(int i=0;i<6;i++) {
    const OmaPsdHueSatRange *g=&r->ranges[i];
    const int h=CLAMP(g->amount.hue,-180,180),s=CLAMP(g->amount.saturation,-100,100),
              l=CLAMP(g->amount.lightness,-100,100);
    if(!h && !s && !l)continue;
    int n=0,dd=1;const int part=oma_hs8_range_part(hue,g,&n,&dd);
    if(!part)continue;
    if(h)shift+=oma_hs8_range_amount(part,n,dd,oma_hs8_hue_units(h));
    if(s)ksum+=oma_hs8_range_amount(part,n,dd,(kt*oma_hs8_kfix(s)+128)/256-kt);
    if(l)lsum+=oma_hs8_range_amount(part,n,dd,oma_hs8_light_units(l));
  }
  lsum=CLAMP(lsum,-8192,8192);
  int x=mx,y=mn;
  if(lsum>0)y=mn+((d*lsum+4096)>>13);
  else if(lsum<0)x=mn+((d*(8192+lsum)+4096)>>13);
  /* saturation: factor k/256 on max - min about (max + min) / 2 */
  const int k=MAX(kt+ksum,0),sum=x+y;
  int dp=(2*(x-y)*k+255)/512;
  if(k>256)dp=MIN(dp,sum<=255 ? sum:510-sum);
  x=(sum+dp)>>1;y=x-dp;
  oma_hs8_rebuild(hue+oma_hs8_floordiv(17*mh+2,4)+shift,CLAMP(x,0,255),CLAMP(y,0,255),out);
}

/* One pixel of integer codes on scale t. */
static inline void
oma_hs_apply(const OmaPsdHueSat *r,const int in[3],int out[3],int t)
{
  if(t==255){oma_hs_apply8(r,in,out);return;}
  int hue,mx,mn;oma_hs_parts(in,&hue,&mx,&mn);
  if(r->colorize) {
    const double l=oma_hs_lighten((mx+mn)/2.0,r->colorize_amount.lightness,t);
    const double s=CLAMP(r->colorize_amount.saturation,0,100)/100.0;
    const double half=l<=t/2.0 ? s*l:s*(t-l);
    const int x=CLAMP((int)oma_hs_round(l+half),0,t),y=CLAMP((int)oma_hs_round(l-half),0,t);
    const int hc=oma_hs_mod((int)oma_hs_round(oma_hs_mod(r->colorize_amount.hue,360)*(double)OMA_HS_TURN/360.0),OMA_HS_TURN);
    oma_hs_rebuild(hc,x,y,out);return;
  }
  const double mh=r->master.hue,ms=r->master.saturation,ml=r->master.lightness;
  double rh=0,rk=0,rl=0;
  for(int i=0;i<6;i++) {
    const OmaPsdHueSatRange *g=&r->ranges[i];
    if(!g->amount.hue && !g->amount.saturation && !g->amount.lightness)continue;
    const double w=mx==mn ? 0.0:oma_hs_range_weight(hue,g);
    rh+=w*g->amount.hue;rl+=w*g->amount.lightness;
    double k;
    if(g->amount.saturation>0) {
      const double q=floor(2.55*g->amount.saturation);
      k=q<255 ? MIN(255.0/(255.0-q),128.0):128.0;
    } else k=1.0+g->amount.saturation/100.0;
    rk+=w*(k-1.0);
  }
  const int hue2=hue+(int)oma_hs_round((mh+rh)*OMA_HS_TURN/360.0);
  double x=mx,y=mn;
  /* master lightness */
  x=oma_hs_lighten(x,ml,t);y=oma_hs_lighten(y,ml,t);
  /* range lightness: toward the pixel's own max or min */
  if(rl<0)x=y+(x-y)*(1.0+rl/100.0);
  else if(rl>0)y=y+(x-y)*rl/100.0;
  /* master saturation */
  {
    const double l=(x+y)/2,s=oma_hs_hsl_s(x,y,t);
    double k;
    if(ms>0) {
      const double qv=floor(2.55*ms);
      k=qv>=255 ? INFINITY:255.0/(255.0-MIN(qv,254));
      k=MIN(k,s>0 ? 1.0/s:1.0);
    } else k=1.0+ms/100.0;
    x=l+(x-l)*k;y=l+(y-l)*k;
  }
  /* range saturation */
  if(rk!=0) {
    const double l=(x+y)/2,s=oma_hs_hsl_s(x,y,t);
    double k=1.0+rk;
    k=k>1.0 ? MIN(k,s>0 ? 1.0/MAX(s,1e-12):1.0):MAX(k,0.0);
    x=l+(x-l)*k;y=l+(y-l)*k;
  }
  oma_hs_rebuild(hue2,CLAMP((int)oma_hs_round(x),0,t),CLAMP((int)oma_hs_round(y),0,t),out);
}
