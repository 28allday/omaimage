

#ifndef OMA_PSD_TEXT_WARP_H
#define OMA_PSD_TEXT_WARP_H

#include <glib.h>
#include <math.h>
#include <string.h>

typedef enum {
  OMA_TEXT_WARP_NONE = 0,
  OMA_TEXT_WARP_ARC,
  OMA_TEXT_WARP_ARC_LOWER,
  OMA_TEXT_WARP_ARC_UPPER,
  OMA_TEXT_WARP_ARCH,
  OMA_TEXT_WARP_BULGE,
  OMA_TEXT_WARP_SHELL_LOWER,
  OMA_TEXT_WARP_SHELL_UPPER,
  OMA_TEXT_WARP_FLAG,
  OMA_TEXT_WARP_WAVE,
  OMA_TEXT_WARP_FISH,
  OMA_TEXT_WARP_RISE,
  OMA_TEXT_WARP_FISHEYE,
  OMA_TEXT_WARP_INFLATE,
  OMA_TEXT_WARP_SQUEEZE,
  OMA_TEXT_WARP_TWIST,
  OMA_TEXT_WARP_CUSTOM,   /* Smart Object envelopes only; not a text preset */
  OMA_TEXT_WARP_UNKNOWN
} OmaTextWarpStyle;

static const char *const oma_text_warp_ids[] = {
  "warpNone", "warpArc", "warpArcLower", "warpArcUpper", "warpArch",
  "warpBulge", "warpShellLower", "warpShellUpper", "warpFlag", "warpWave",
  "warpFish", "warpRise", "warpFisheye", "warpInflate", "warpSqueeze",
  "warpTwist", "warpCustom"
};

/* Style from its descriptor ID. "warpFishEye" is accepted as Fisheye for
 * convenience, but PSD itself only knows "warpFisheye". */
static inline OmaTextWarpStyle
oma_text_warp_style_from_id(const char *id)
{
  if(!id)return OMA_TEXT_WARP_UNKNOWN;
  for(int i=0;i<(int)G_N_ELEMENTS(oma_text_warp_ids);i++)
    if(!strcmp(id,oma_text_warp_ids[i]))return (OmaTextWarpStyle)i;
  if(!strcmp(id,"warpFishEye"))return OMA_TEXT_WARP_FISHEYE;
  return OMA_TEXT_WARP_UNKNOWN;
}

static inline const char *
oma_text_warp_style_id(OmaTextWarpStyle style)
{
  return (int)style>=0 && (int)style<(int)G_N_ELEMENTS(oma_text_warp_ids)?oma_text_warp_ids[style]:NULL;
}

/* A control net in its own order: p[row v][column u]. */
typedef struct {
  int nu,nv;
  double p[4][4][2];
} OmaTextWarpNet;

static inline void
oma_text_warp__straight(double row[4][2],double L,double R,double y)
{
  for(int i=0;i<4;i++){row[i][0]=L+(R-L)*i/3.0;row[i][1]=y;}
}

/* Single-cubic circular arc through (L,y), (R,y), half-angle t >= 0,
 * bulging toward smaller y when up. place: the reference editor’s centre placement
 * (only differs beyond 90 degrees). */
static inline void
oma_text_warp__arc_edge(double row[4][2],double L,double R,double y,double t,gboolean up,gboolean place)
{
  if(t==0){oma_text_warp__straight(row,L,R,y);return;}
  const double W=R-L,sn=sin(t),cs=cos(t),ks=2.0*W/3.0*tan(t/2.0),kc=ks*cs/sn,s=up?-1.0:1.0;
  if(place) {
    const double h=W/2.0*cs/sn;
    y-=s*(fabs(h)-h);
  }
  row[0][0]=L;row[0][1]=y;
  row[1][0]=L+kc;row[1][1]=y+s*ks;
  row[2][0]=R-kc;row[2][1]=y+s*ks;
  row[3][0]=R;row[3][1]=y;
}

/* Arc's two rows: m[0] top, m[1] bottom. */
static inline void
oma_text_warp__arc_rows(double m[2][4][2],double L,double T,double R,double B,double b)
{
  const double t=fabs(b)*G_PI/2.0,W=R-L,H=B-T;
  if(b==0){oma_text_warp__straight(m[0],L,R,T);oma_text_warp__straight(m[1],L,R,B);return;}
  const double sn=sin(t),cs=cos(t),r=W/2.0/sn,cx=(L+R)/2.0,cy=B+r*cs,k=(r+H)/r,ho=(r+H)*cs;
  double truebot[4][2];
  oma_text_warp__arc_edge(m[1],L,R,B,t,TRUE,TRUE);
  oma_text_warp__arc_edge(truebot,L,R,B,t,TRUE,FALSE);
  for(int i=0;i<4;i++) {
    m[0][i][0]=cx+(truebot[i][0]-cx)*k;
    m[0][i][1]=cy+(truebot[i][1]-cy)*k+fabs(ho)-ho;
  }
  if(b<0)
    for(int i=0;i<4;i++) {
      const double tx=m[0][i][0],ty=m[0][i][1];
      m[0][i][0]=m[1][i][0];m[0][i][1]=T+B-m[1][i][1];
      m[1][i][0]=tx;m[1][i][1]=T+B-ty;
    }
}

/* Offsets of a Shell's second row ends (column 0, column 3) from the arc
 * row's ends, for ShellUpper with b > 0. */
static inline void
oma_text_warp__shell_offsets(double o[2][2],double L,double T,double R,double B,double b)
{
  const double t=fabs(b)*G_PI/2.0,sn=sin(t),cs=cos(t),W=R-L,H=B-T;
  const double k=W/2.0+H*sn>0?1.0:-1.0;
  o[0][0]=k*sn*H/3.0;o[0][1]=k*cs*H/3.0;
  o[1][0]=-k*sn*H/3.0;o[1][1]=k*cs*H/3.0;
}

static inline gboolean
oma_text_warp__native(OmaTextWarpNet *n,OmaTextWarpStyle style,double b,double L,double T,double R,double B)
{
  const double W=R-L,H=B-T,cx=(L+R)/2.0,cy=(T+B)/2.0,t=fabs(b)*G_PI/2.0,d=2.0*b*H;
  memset(n,0,sizeof *n);
  n->nu=4;n->nv=2;
  switch(style) {
  case OMA_TEXT_WARP_ARC: {
    double m[2][4][2];
    oma_text_warp__arc_rows(m,L,T,R,B,b);
    memcpy(n->p[0],m[0],sizeof m[0]);memcpy(n->p[1],m[1],sizeof m[1]);
    return TRUE;
  }
  case OMA_TEXT_WARP_ARC_LOWER:
    oma_text_warp__straight(n->p[0],L,R,T);oma_text_warp__arc_edge(n->p[1],L,R,B,t,b<0,TRUE);return TRUE;
  case OMA_TEXT_WARP_ARC_UPPER:
    oma_text_warp__arc_edge(n->p[0],L,R,T,t,b>0,TRUE);oma_text_warp__straight(n->p[1],L,R,B);return TRUE;
  case OMA_TEXT_WARP_ARCH:
    oma_text_warp__arc_edge(n->p[0],L,R,T,t,b>0,TRUE);oma_text_warp__arc_edge(n->p[1],L,R,B,t,b>0,TRUE);return TRUE;
  case OMA_TEXT_WARP_BULGE:
    oma_text_warp__arc_edge(n->p[0],L,R,T,t,b>0,TRUE);oma_text_warp__arc_edge(n->p[1],L,R,B,t,b<0,TRUE);return TRUE;
  case OMA_TEXT_WARP_FLAG: case OMA_TEXT_WARP_FISH: case OMA_TEXT_WARP_RISE: {
    const double top[3][4]={{T,T-d,T+d,T},{T,T-d,T+d,T},{T+d,T+d,T,T}};
    const double bot[3][4]={{B,B-d,B+d,B},{B,B+d,B-d,B},{B+d,B+d,B,B}};
    const int k=style==OMA_TEXT_WARP_FLAG?0:style==OMA_TEXT_WARP_FISH?1:2;
    for(int i=0;i<4;i++) {
      n->p[0][i][0]=n->p[1][i][0]=L+W*i/3.0;
      n->p[0][i][1]=top[k][i];n->p[1][i][1]=bot[k][i];
    }
    return TRUE;
  }
  case OMA_TEXT_WARP_WAVE: {
    const double mid[4]={cy,cy+d,cy-d,cy};
    n->nv=3;
    oma_text_warp__straight(n->p[0],L,R,T);oma_text_warp__straight(n->p[2],L,R,B);
    for(int i=0;i<4;i++){n->p[1][i][0]=L+W*i/3.0;n->p[1][i][1]=mid[i];}
    return TRUE;
  }
  case OMA_TEXT_WARP_INFLATE: case OMA_TEXT_WARP_SQUEEZE: {
    const double s=style==OMA_TEXT_WARP_INFLATE?1.0:-1.0;
    const double q[3][3][2]={{{L,T},{cx,T-b*H/2.0},{R,T}},
                             {{L-s*b*W/2.0,cy},{cx,cy},{R+s*b*W/2.0,cy}},
                             {{L,B},{cx,B+b*H/2.0},{R,B}}};
    n->nu=n->nv=3;
    for(int j=0;j<3;j++)for(int i=0;i<3;i++){n->p[j][i][0]=q[j][i][0];n->p[j][i][1]=q[j][i][1];}
    return TRUE;
  }
  case OMA_TEXT_WARP_FISHEYE: case OMA_TEXT_WARP_TWIST:
  case OMA_TEXT_WARP_SHELL_LOWER: case OMA_TEXT_WARP_SHELL_UPPER:
    n->nu=n->nv=4;
    for(int j=0;j<4;j++)for(int i=0;i<4;i++){n->p[j][i][0]=L+W*i/3.0;n->p[j][i][1]=T+H*j/3.0;}
    if(style==OMA_TEXT_WARP_FISHEYE) {
      for(int j=1;j<3;j++)for(int i=1;i<3;i++) {
        n->p[j][i][0]=cx+(n->p[j][i][0]-cx)*(1.0+4.0*b);
        n->p[j][i][1]=cy+(n->p[j][i][1]-cy)*(1.0+4.0*b);
      }
    } else if(style==OMA_TEXT_WARP_TWIST) {
      const double a=fabs(b);
      if(b>=0){n->p[1][1][0]+=a*W;n->p[1][2][1]+=a*H;n->p[2][2][0]-=a*W;n->p[2][1][1]-=a*H;}
      else {n->p[1][1][1]+=a*H;n->p[1][2][0]-=a*W;n->p[2][1][0]+=a*W;n->p[2][2][1]-=a*H;}
    } else {
      const gboolean upper=style==OMA_TEXT_WARP_SHELL_UPPER;
      double m[2][4][2],o[2][2];
      oma_text_warp__arc_rows(m,L,T,R,B,upper?b:-b);
      oma_text_warp__shell_offsets(o,L,T,R,B,b);
      const double sx=b>0?1.0:-1.0,sy=upper?1.0:-1.0;
      const int arc=upper?0:3,next=upper?1:2;
      memcpy(n->p[arc],m[upper?0:1],sizeof m[0]);
      for(int k=0;k<2;k++) {
        const int i=k?3:0;
        n->p[next][i][0]=n->p[arc][i][0]+sx*o[k][0];
        n->p[next][i][1]=n->p[arc][i][1]+sy*o[k][1];
      }
    }
    return TRUE;
  default:
    return FALSE;
  }
}

static inline void
oma_text_warp__distort(OmaTextWarpNet *n,double h,double v)
{
  for(int j=0;j<n->nv;j++) {
    const double f=1.0+v*(2.0*j/(n->nv-1)-1.0);
    const double c[2]={(n->p[j][0][0]+n->p[j][n->nu-1][0])/2.0,(n->p[j][0][1]+n->p[j][n->nu-1][1])/2.0};
    for(int i=0;i<n->nu;i++)for(int k=0;k<2;k++)n->p[j][i][k]=c[k]+(n->p[j][i][k]-c[k])*f;
  }
  for(int i=0;i<n->nu;i++) {
    const double f=1.0+h*(2.0*i/(n->nu-1)-1.0);
    const double c[2]={(n->p[0][i][0]+n->p[n->nv-1][i][0])/2.0,(n->p[0][i][1]+n->p[n->nv-1][i][1])/2.0};
    for(int j=0;j<n->nv;j++)for(int k=0;k<2;k++)n->p[j][i][k]=c[k]+(n->p[j][i][k]-c[k])*f;
  }
}

/* the reference editor’s control net in its own order (what a Smart Object stores as
 * warpCustom: points row-major, rows along v), *nu x *nv <= 4 x 4.
 * Same arguments and FALSE cases as oma_text_warp_mesh. */
static inline gboolean
oma_text_warp_net(OmaTextWarpStyle style,double bend,double hdist,double vdist,gboolean vertical,
                  double left,double top,double right,double bottom,int *nu,int *nv,double points[16][2])
{
  OmaTextWarpNet n;
  if(style<=OMA_TEXT_WARP_NONE || style>=OMA_TEXT_WARP_CUSTOM)return FALSE;
  if(bend==0 && hdist==0 && vdist==0)return FALSE;
  if(!(right>left) || !(bottom>top) || !isfinite(bend) || !isfinite(hdist) || !isfinite(vdist))return FALSE;
  const double b=bend/100.0;
  if(vertical && style!=OMA_TEXT_WARP_TWIST) {
    OmaTextWarpNet t;
    if(!oma_text_warp__native(&t,style,b,top,left,bottom,right))return FALSE;
    memset(&n,0,sizeof n);
    n.nu=t.nv;n.nv=t.nu;
    for(int j=0;j<n.nv;j++)for(int i=0;i<n.nu;i++){n.p[j][i][0]=t.p[i][j][1];n.p[j][i][1]=t.p[i][j][0];}
  } else if(!oma_text_warp__native(&n,style,b,left,top,right,bottom))
    return FALSE;
  oma_text_warp__distort(&n,hdist/100.0,vdist/100.0);
  for(int j=0;j<n.nv;j++)for(int i=0;i<n.nu;i++) {
    if(!isfinite(n.p[j][i][0]) || !isfinite(n.p[j][i][1]))return FALSE;
    points[j*n.nu+i][0]=n.p[j][i][0];points[j*n.nu+i][1]=n.p[j][i][1];
  }
  *nu=n.nu;*nv=n.nv;
  return TRUE;
}

/* Raise one row or column of Bezier points from degree count-1 to 3. */
static inline void
oma_text_warp__elevate(double pts[4][2],int count)
{
  for(int n=count-1;n<3;n++) {
    double q[4][2]={{0}};
    q[0][0]=pts[0][0];q[0][1]=pts[0][1];
    for(int i=1;i<=n;i++)
      for(int k=0;k<2;k++)q[i][k]=(double)i/(n+1)*pts[i-1][k]+(1.0-(double)i/(n+1))*pts[i][k];
    q[n+1][0]=pts[n][0];q[n+1][1]=pts[n][1];
    memcpy(pts,q,sizeof q);
  }
}

/* The warp as a 4x4 cubic mesh over the bounds (text space). FALSE: no
 * warp to apply (see above); mesh is then left untouched. */
static inline gboolean
oma_text_warp_mesh(OmaTextWarpStyle style,double bend,double hdist,double vdist,gboolean vertical,
                   double left,double top,double right,double bottom,double mesh[16][2])
{
  int nu,nv;
  double pts[16][2],g[4][4][2],line[4][2];
  if(!oma_text_warp_net(style,bend,hdist,vdist,vertical,left,top,right,bottom,&nu,&nv,pts))return FALSE;
  for(int j=0;j<nv;j++) {
    for(int i=0;i<nu;i++){line[i][0]=pts[j*nu+i][0];line[i][1]=pts[j*nu+i][1];}
    oma_text_warp__elevate(line,nu);
    memcpy(g[j],line,sizeof line);
  }
  for(int i=0;i<4;i++) {
    for(int j=0;j<nv;j++){line[j][0]=g[j][i][0];line[j][1]=g[j][i][1];}
    oma_text_warp__elevate(line,nv);
    for(int j=0;j<4;j++){mesh[4*j+i][0]=line[j][0];mesh[4*j+i][1]=line[j][1];}
  }
  return TRUE;
}

static inline void
oma_text_warp__bernstein(double t,double w[4],double dw[4])
{
  const double s=1.0-t;
  w[0]=s*s*s;w[1]=3.0*s*s*t;w[2]=3.0*s*t*t;w[3]=t*t*t;
  if(dw){dw[0]=-3.0*s*s;dw[1]=3.0*s*(s-2.0*t);dw[2]=3.0*t*(2.0*s-t);dw[3]=3.0*t*t;}
}

/* Point of the mesh at (u, v), both 0..1 over the bounds. */
static inline void
oma_text_warp_point(const double mesh[16][2],double u,double v,double *x,double *y)
{
  double wu[4],wv[4],sx=0,sy=0;
  oma_text_warp__bernstein(u,wu,NULL);oma_text_warp__bernstein(v,wv,NULL);
  for(int j=0;j<4;j++)for(int i=0;i<4;i++){sx+=wv[j]*wu[i]*mesh[4*j+i][0];sy+=wv[j]*wu[i]*mesh[4*j+i][1];}
  *x=sx;*y=sy;
}

/* Point and partial derivatives d/du, d/dv at (u, v). */
static inline void
oma_text_warp_derivatives(const double mesh[16][2],double u,double v,double p[2],double du[2],double dv[2])
{
  double wu[4],wv[4],dwu[4],dwv[4];
  oma_text_warp__bernstein(u,wu,dwu);oma_text_warp__bernstein(v,wv,dwv);
  for(int k=0;k<2;k++) {
    p[k]=du[k]=dv[k]=0;
    for(int j=0;j<4;j++)for(int i=0;i<4;i++) {
      const double c=mesh[4*j+i][k];
      p[k]+=wv[j]*wu[i]*c;du[k]+=wv[j]*dwu[i]*c;dv[k]+=dwv[j]*wu[i]*c;
    }
  }
}

/* Map a text-space point (inside or outside the bounds) through the mesh. */
static inline void
oma_text_warp_map(const double mesh[16][2],double left,double top,double right,double bottom,
                  double tx,double ty,double *x,double *y)
{
  oma_text_warp_point(mesh,(tx-left)/(right-left),(ty-top)/(bottom-top),x,y);
}

/* (u, v) whose image is (x, y): the nearest of a 17 x 17 sample of the
 * mesh, refined by Newton. TRUE when it converged (residual below 1e-9 of
 * the mesh size). A point outside the warped shape may still converge to
 * u or v outside 0..1; a folded mesh has several answers. */
static inline gboolean
oma_text_warp_inverse(const double mesh[16][2],double x,double y,double *u,double *v)
{
  double best=INFINITY,su=0.5,sv=0.5,size=0;
  for(int i=1;i<16;i++)size=MAX(size,fabs(mesh[i][0]-mesh[0][0])+fabs(mesh[i][1]-mesh[0][1]));
  for(int j=0;j<=16;j++)for(int i=0;i<=16;i++) {
    double px,py;
    oma_text_warp_point(mesh,i/16.0,j/16.0,&px,&py);
    const double d=(px-x)*(px-x)+(py-y)*(py-y);
    if(d<best){best=d;su=i/16.0;sv=j/16.0;}
  }
  for(int it=0;it<50;it++) {
    double p[2],du[2],dv[2];
    oma_text_warp_derivatives(mesh,su,sv,p,du,dv);
    const double rx=x-p[0],ry=y-p[1];
    if(hypot(rx,ry)<=1e-9*MAX(size,1.0)){*u=su;*v=sv;return TRUE;}
    const double det=du[0]*dv[1]-du[1]*dv[0];
    if(det==0 || !isfinite(det))break;
    double eu=(rx*dv[1]-ry*dv[0])/det,ev=(du[0]*ry-du[1]*rx)/det;
    /* damp huge steps from near-singular starts */
    const double step=hypot(eu,ev);
    if(step>0.5){eu*=0.5/step;ev*=0.5/step;}
    su+=eu;sv+=ev;
  }
  *u=su;*v=sv;
  return FALSE;
}

#define OMA_TEXT_WARP_SPLIT_TOLERANCE 0.2

/* One warped cubic for an outline segment. in: p0, c1, c2, p3 in text
 * space (a straight line has c1 == p0 and c2 == p3); out: q0, d1, d2, q3.
 * Use oma_text_warp_outline_segment to also get the reference editor’s splitting. */
static inline void
oma_text_warp_segment(const double mesh[16][2],double left,double top,double right,double bottom,
                      const double in[4][2],double out[4][2])
{
  double c[4][2],a[2],b[2];
  memcpy(c,in,sizeof c);
  if(c[1][0]==c[0][0] && c[1][1]==c[0][1] && c[2][0]==c[3][0] && c[2][1]==c[3][1])
    for(int k=0;k<2;k++){c[1][k]=c[0][k]+(c[3][k]-c[0][k])/3.0;c[2][k]=c[3][k]-(c[3][k]-c[0][k])/3.0;}
  oma_text_warp_map(mesh,left,top,right,bottom,c[0][0],c[0][1],&out[0][0],&out[0][1]);
  oma_text_warp_map(mesh,left,top,right,bottom,c[3][0],c[3][1],&out[3][0],&out[3][1]);
  for(int s=1;s<=2;s++) {
    const double t=s/3.0,w0=(1-t)*(1-t)*(1-t),w1=3*(1-t)*(1-t)*t,w2=3*(1-t)*t*t,w3=t*t*t;
    double *dst=s==1?a:b;
    oma_text_warp_map(mesh,left,top,right,bottom,
                      w0*c[0][0]+w1*c[1][0]+w2*c[2][0]+w3*c[3][0],
                      w0*c[0][1]+w1*c[1][1]+w2*c[2][1]+w3*c[3][1],&dst[0],&dst[1]);
  }
  /* B(1/3) = (8 q0 + 12 d1 + 6 d2 + q3) / 27, B(2/3) = (q0 + 6 d1 + 12 d2 + 8 q3) / 27 */
  for(int k=0;k<2;k++) {
    const double r1=27*a[k]-8*out[0][k]-out[3][k],r2=27*b[k]-out[0][k]-8*out[3][k];
    out[1][k]=(2*r1-r2)/18.0;out[2][k]=(2*r2-r1)/18.0;
  }
}

static inline int
oma_text_warp__outline(const double mesh[16][2],double left,double top,double right,double bottom,
                       const double in[4][2],double (*out)[4][2],int max,int depth)
{
  double c[4][2],w[4][2],mid[2],fit[2];
  memcpy(c,in,sizeof c);
  if(c[1][0]==c[0][0] && c[1][1]==c[0][1] && c[2][0]==c[3][0] && c[2][1]==c[3][1])
    for(int k=0;k<2;k++){c[1][k]=c[0][k]+(c[3][k]-c[0][k])/3.0;c[2][k]=c[3][k]-(c[3][k]-c[0][k])/3.0;}
  oma_text_warp_segment(mesh,left,top,right,bottom,(const double (*)[2])c,w);
  oma_text_warp_map(mesh,left,top,right,bottom,(c[0][0]+3*c[1][0]+3*c[2][0]+c[3][0])/8.0,
                    (c[0][1]+3*c[1][1]+3*c[2][1]+c[3][1])/8.0,&mid[0],&mid[1]);
  for(int k=0;k<2;k++)fit[k]=(w[0][k]+3*w[1][k]+3*w[2][k]+w[3][k])/8.0;
  if(depth>0 && hypot(mid[0]-fit[0],mid[1]-fit[1])>OMA_TEXT_WARP_SPLIT_TOLERANCE) {
    double a[4][2],b[4][2];
    for(int k=0;k<2;k++) {
      const double ab=(c[0][k]+c[1][k])/2,bc=(c[1][k]+c[2][k])/2,cd=(c[2][k]+c[3][k])/2,
                   abc=(ab+bc)/2,bcd=(bc+cd)/2,m=(abc+bcd)/2;
      a[0][k]=c[0][k];a[1][k]=ab;a[2][k]=abc;a[3][k]=m;
      b[0][k]=m;b[1][k]=bcd;b[2][k]=cd;b[3][k]=c[3][k];
    }
    const int n=oma_text_warp__outline(mesh,left,top,right,bottom,(const double (*)[2])a,out,max,depth-1);
    if(n<0)return -1;
    const int m=oma_text_warp__outline(mesh,left,top,right,bottom,(const double (*)[2])b,out+n,max-n,depth-1);
    return m<0?-1:n+m;
  }
  if(max<1)return -1;
  memcpy(out[0],w,sizeof w);
  return 1;
}

/* the reference editor’s warped outline segment: one cubic, or more where PSD
 * splits (see the integration note). Writes up to max cubics q0 d1 d2 q3
 * to out and returns how many, or -1 if max is too small (16 is always
 * enough: splitting stops after 4 halvings; PSD was only ever seen to
 * split once). */
static inline int
oma_text_warp_outline_segment(const double mesh[16][2],double left,double top,double right,double bottom,
                              const double in[4][2],double (*out)[4][2],int max)
{
  return oma_text_warp__outline(mesh,left,top,right,bottom,in,out,max,4);
}

#endif
