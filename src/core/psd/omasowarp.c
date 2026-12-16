

#include "omasowarp.h"
#include "../text/text-warp.h"

#include <math.h>
#include <string.h>

#define SO_TOL_TANGENT 0.5      /* px: mean offset of the inner control points along the chord */
#define SO_TOL_OFFSET 1.0       /* px: inner control point offset from its third of the chord, along or across */
#define SO_TOL_TWIST 2.0        /* px: twist (max norm) of one control quad that asks for a split */
#define SO_MAX_SPLITS 14        /* binary splits per direction */
#define SO_SCALE (1 << 16)      /* dyadic cell coordinates: parameter = value / SO_SCALE */
#define SO_MAX_LEAVES 200000
#define SO_MAX_LEVEL 15
#define SO_MARGIN 3             /* px around a triangle searched for its edge pixels */
#define SO_MAX_PATCHES 100      /* split warps: patches per direction */
#define SO_MAX_TRIS 4000000
#define SO_BAND 2                /* px: bounds grown for outline bands */
#define SO_ON_EDGE 1e-5          /* px: a centre this close to a triangle's edge lies on it */

struct _OmaSoQuilt {
  int cols, rows;               /* mesh points per row / column: 3 m + 1, 3 n + 1 */
  double *pts;                  /* cols * rows x,y pairs, placement space, row-major */
  double *bu, *bv;              /* m + 1 / n + 1 patch boundaries in 0..1 */
};

typedef struct { int u0, u1, v0, v1; } SoCell;

/* one visited cell, in the reference editor’s depth-first order */
typedef struct {
  SoCell c;
  char split;                   /* 0 leaf, 'u', 'v' */
  guint8 flat;
} SoVisit;

typedef struct {
  double M[4][4][2];            /* document-space bicubic patch, M[row v][column u] */
  GArray *leaves;               /* SoCell */
  GArray *visits;               /* SoVisit */
  gboolean overflow;
} SoTess;

/* ------------------------------------------------------------- geometry */

static gboolean
so_solve(double A[8][9])
{
  for(int c=0;c<8;c++) {
    int p=c;
    for(int r=c+1;r<8;r++)if(fabs(A[r][c])>fabs(A[p][c]))p=r;
    if(!(fabs(A[p][c])>1e-300))return FALSE;
    if(p!=c)for(int k=0;k<9;k++){double t=A[c][k];A[c][k]=A[p][k];A[p][k]=t;}
    for(int r=0;r<8;r++) {
      if(r==c)continue;
      const double f=A[r][c]/A[c][c];
      if(f!=0)for(int k=c;k<9;k++)A[r][k]-=f*A[c][k];
    }
  }
  for(int r=0;r<8;r++)A[r][8]/=A[r][r];
  return TRUE;
}

/* H with H(src[i]) = dst[i], 4 points. */
static gboolean
so_homography(const double src[4][2], const double dst[4][2], double H[9])
{
  double A[8][9];
  for(int i=0;i<4;i++) {
    const double x=src[i][0],y=src[i][1],X=dst[i][0],Y=dst[i][1];
    const double r0[9]={x,y,1,0,0,0,-X*x,-X*y,X},r1[9]={0,0,0,x,y,1,-Y*x,-Y*y,Y};
    memcpy(A[2*i],r0,sizeof r0);memcpy(A[2*i+1],r1,sizeof r1);
  }
  if(!so_solve(A))return FALSE;
  for(int i=0;i<8;i++)H[i]=A[i][8];
  H[8]=1;
  for(int i=0;i<9;i++)if(!isfinite(H[i]))return FALSE;
  return TRUE;
}

static void
so_elevate(double pts[4][2], int count)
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

static gboolean
so_doc_mesh(const OmaSoWarp *w, const double corners[8], double M[4][4][2])
{
  if(!w || !corners || w->nu<2 || w->nu>4 || w->nv<2 || w->nv>4)return FALSE;
  double L=INFINITY,T=INFINITY,R=-INFINITY,B=-INFINITY;
  for(int k=0;k<w->nu*w->nv;k++) {
    const double x=w->net[k][0],y=w->net[k][1];
    if(!isfinite(x) || !isfinite(y))return FALSE;
    L=MIN(L,x);R=MAX(R,x);T=MIN(T,y);B=MAX(B,y);
  }
  for(int k=0;k<8;k++)if(!isfinite(corners[k]))return FALSE;
  if(!(R-L>1e-9) || !(B-T>1e-9))return FALSE;
  const double src[4][2]={{L,T},{R,T},{R,B},{L,B}};
  const double dst[4][2]={{corners[0],corners[1]},{corners[2],corners[3]},{corners[4],corners[5]},{corners[6],corners[7]}};
  double H[9];
  if(!so_homography(src,dst,H))return FALSE;
  double P[4][4][2],G[4][4][2];
  for(int j=0;j<w->nv;j++)for(int i=0;i<w->nu;i++) {
    const double x=w->net[j*w->nu+i][0],y=w->net[j*w->nu+i][1];
    const double d=H[6]*x+H[7]*y+H[8];
    if(!(fabs(d)>1e-12))return FALSE;
    P[j][i][0]=(H[0]*x+H[1]*y+H[2])/d;P[j][i][1]=(H[3]*x+H[4]*y+H[5])/d;
  }
  for(int j=0;j<w->nv;j++) {
    double row[4][2]={{0}};
    for(int i=0;i<w->nu;i++){row[i][0]=P[j][i][0];row[i][1]=P[j][i][1];}
    so_elevate(row,w->nu);
    memcpy(G[j],row,sizeof row);
  }
  for(int i=0;i<4;i++) {
    double col[4][2]={{0}};
    for(int j=0;j<w->nv;j++){col[j][0]=G[j][i][0];col[j][1]=G[j][i][1];}
    so_elevate(col,w->nv);
    for(int j=0;j<4;j++){M[j][i][0]=col[j][0];M[j][i][1]=col[j][1];}
  }
  for(int j=0;j<4;j++)for(int i=0;i<4;i++)
    if(!isfinite(M[j][i][0]) || !isfinite(M[j][i][1]))return FALSE;
  return TRUE;
}

/* Cubic (4 control points) restricted to [a, b] by blossoming. */
static void
so_restrict(const double P[4][2], double a, double b, double out[4][2])
{
  const double ts[4][3]={{a,a,a},{a,a,b},{a,b,b},{b,b,b}};
  for(int o=0;o<4;o++) {
    double Q[4][2];
    memcpy(Q,P,sizeof Q);
    for(int s=0;s<3;s++) {
      const double t=ts[o][s];
      for(int i=0;i<3-s;i++)for(int k=0;k<2;k++)Q[i][k]=(1-t)*Q[i][k]+t*Q[i+1][k];
    }
    out[o][0]=Q[0][0];out[o][1]=Q[0][1];
  }
}

static void
so_subpatch(const double M[4][4][2], double u0, double u1, double v0, double v1, double S[4][4][2])
{
  double A[4][4][2];
  for(int j=0;j<4;j++)so_restrict(M[j],u0,u1,A[j]);
  for(int i=0;i<4;i++) {
    double col[4][2],out[4][2];
    for(int j=0;j<4;j++){col[j][0]=A[j][i][0];col[j][1]=A[j][i][1];}
    so_restrict((const double (*)[2])col,v0,v1,out);
    for(int j=0;j<4;j++){S[j][i][0]=out[j][0];S[j][i][1]=out[j][1];}
  }
}

static void
so_surface(const double M[4][4][2], double u, double v, double p[2])
{
  const double su=1-u,sv=1-v;
  const double wu[4]={su*su*su,3*su*su*u,3*su*u*u,u*u*u},wv[4]={sv*sv*sv,3*sv*sv*v,3*sv*v*v,v*v*v};
  p[0]=p[1]=0;
  for(int j=0;j<4;j++)for(int i=0;i<4;i++){p[0]+=wv[j]*wu[i]*M[j][i][0];p[1]+=wv[j]*wu[i]*M[j][i][1];}
}

/* ------------------------------------------------------------ tessellate */

static double
so_curve_err(const double r[4][2])
{
  double t[2]={r[3][0]-r[0][0],r[3][1]-r[0][1]};
  const double n=hypot(t[0],t[1]);
  if(n>1e-12){t[0]/=n;t[1]/=n;}else{t[0]=1;t[1]=0;}
  const double d1[2]={r[1][0]-(2*r[0][0]+r[3][0])/3,r[1][1]-(2*r[0][1]+r[3][1])/3};
  const double d2[2]={r[2][0]-(r[0][0]+2*r[3][0])/3,r[2][1]-(r[0][1]+2*r[3][1])/3};
  const double nn[2]={-t[1],t[0]};
  const double mean=fabs((d1[0]+d2[0])*t[0]+(d1[1]+d2[1])*t[1])/2/SO_TOL_TANGENT;
  const double along=MAX(fabs(d1[0]*t[0]+d1[1]*t[1]),fabs(d2[0]*t[0]+d2[1]*t[1]))/SO_TOL_OFFSET;
  const double across=MAX(fabs(d1[0]*nn[0]+d1[1]*nn[1]),fabs(d2[0]*nn[0]+d2[1]*nn[1]))/SO_TOL_OFFSET;
  return MAX(mean,MAX(along,across));
}

/* Twist of one control quad, max norm in the frame of the cell's first
 * control row (along its chord and across it); the same as the x / y max
 * norm for unrotated nets, and what splits arc50 under a strong perspective
 * quad in the reference implementation (batch 08 arc50-id: 0.164 -> 0.009 px rms). */
static double
so_quad_twist(const double S[4][4][2], int j, int i, const double f[2])
{
  const double x=S[j][i][0]-S[j][i+1][0]-S[j+1][i][0]+S[j+1][i+1][0];
  const double y=S[j][i][1]-S[j][i+1][1]-S[j+1][i][1]+S[j+1][i+1][1];
  return MAX(fabs(x*f[0]+y*f[1]),fabs(y*f[0]-x*f[1]));
}



static void
so_cell_tests(const double M[4][4][2], SoCell c, double *eu, double *ev, double *tu, double *tv, guint8 *flat)
{
  double S[4][4][2];
  so_subpatch(M,(double)c.u0/SO_SCALE,(double)c.u1/SO_SCALE,(double)c.v0/SO_SCALE,(double)c.v1/SO_SCALE,S);
  double a=0,b=0,x=0,y=0,er[4],ec[4];
  for(int j=0;j<4;j++){er[j]=so_curve_err((const double (*)[2])S[j]);a=MAX(a,er[j]);}
  for(int i=0;i<4;i++) {
    double col[4][2];
    for(int j=0;j<4;j++){col[j][0]=S[j][i][0];col[j][1]=S[j][i][1];}
    ec[i]=so_curve_err((const double (*)[2])col);
    b=MAX(b,ec[i]);
  }
  double fr[2]={S[0][3][0]-S[0][0][0],S[0][3][1]-S[0][0][1]};
  const double lr=hypot(fr[0],fr[1]);
  if(lr>1e-12){fr[0]/=lr;fr[1]/=lr;}else{fr[0]=1;fr[1]=0;}
  for(int k=0;k<3;k++){x=MAX(x,so_quad_twist((const double (*)[4][2])S,k,0,fr));y=MAX(y,so_quad_twist((const double (*)[4][2])S,0,k,fr));}
  *eu=a;*ev=b;*tu=x;*tv=y;
  *flat=(er[0]<=1 ? 1 : 0)|(er[3]<=1 ? 2 : 0)|(ec[0]<=1 ? 4 : 0)|(ec[3]<=1 ? 8 : 0);
}

/* pu / pv: a u / v need handed down by the parent. */
static void
so_rec(SoTess *t, SoCell c, gboolean pu, gboolean pv)
{
  if(t->overflow)return;
  double eu,ev,tu,tv;
  guint8 flat;
  so_cell_tests((const double (*)[4][2])t->M,c,&eu,&ev,&tu,&tv,&flat);
  gboolean su=eu>1 || tu>SO_TOL_TWIST || pu, sv=ev>1 || tv>SO_TOL_TWIST || pv;
  if(c.u1-c.u0<=(SO_SCALE>>SO_MAX_SPLITS))su=FALSE;
  if(c.v1-c.v0<=(SO_SCALE>>SO_MAX_SPLITS))sv=FALSE;
  /* both needed: split v and hand the u need down, unless the u need was
   * itself handed down (and v was not): then split u and hand v down */
  const char split=su && sv ? (pu && !pv ? 'u' : 'v') : su ? 'u' : sv ? 'v' : 0;
  const gboolean hand=su && sv;
  if(t->visits->len>=4*SO_MAX_LEAVES){t->overflow=TRUE;return;}
  const SoVisit vis={c,split,flat};
  g_array_append_val(t->visits,vis);
  if(!split) {
    if(t->leaves->len>=SO_MAX_LEAVES){t->overflow=TRUE;return;}
    g_array_append_val(t->leaves,c);
    return;
  }
  const int um=(c.u0+c.u1)/2,vm=(c.v0+c.v1)/2;
  if(split=='u') {
    so_rec(t,(SoCell){c.u0,um,c.v0,c.v1},FALSE,hand);
    so_rec(t,(SoCell){um,c.u1,c.v0,c.v1},FALSE,hand);
  } else {
    so_rec(t,(SoCell){c.u0,c.u1,c.v0,vm},hand,FALSE);
    so_rec(t,(SoCell){c.u0,c.u1,vm,c.v1},hand,FALSE);
  }
}

/* ------------------------------------------------------------ triangles */

typedef struct {
  double p[3][2];               /* document */
  double q[3][2];               /* u, v */
} SoTri;

typedef struct {
  const double (*M)[4][2];
  GHashTable *mh, *mv;          /* straightened edges: line coordinate -> GArray of (a, b) int pairs */
  GHashTable *hz, *vt;          /* leaf edges, same layout */
  GHashTable *pos;              /* packed vertex -> double[2] as made during the subdivision */
  GHashTable *fin;              /* packed vertex -> double[2] final */
  int depth;
} SoVerts;

static guint64 so_key(int u, int v){return ((guint64)(guint32)u<<32)|(guint32)v;}

static void
so_edge_add(GHashTable *h, int at, int a, int b)
{
  GArray *list=g_hash_table_lookup(h,GINT_TO_POINTER(at+1));
  if(!list){list=g_array_new(FALSE,FALSE,sizeof(int));g_hash_table_insert(h,GINT_TO_POINTER(at+1),list);}
  g_array_append_val(list,a);g_array_append_val(list,b);
}

/* Longest edge of h (along v = const) / w (along u = const) holding (u, v)
 * strictly inside: its endpoints in ea, eb. */
static gboolean
so_longest(GHashTable *h, GHashTable *w, int u, int v, int ea[2], int eb[2])
{
  int best=-1;
  GArray *l=g_hash_table_lookup(h,GINT_TO_POINTER(v+1));
  for(guint k=0;l && k+1<l->len;k+=2) {
    const int a=g_array_index(l,int,k),b=g_array_index(l,int,k+1);
    if(a<u && u<b && b-a>best){best=b-a;ea[0]=a;ea[1]=v;eb[0]=b;eb[1]=v;}
  }
  l=g_hash_table_lookup(w,GINT_TO_POINTER(u+1));
  for(guint k=0;l && k+1<l->len;k+=2) {
    const int a=g_array_index(l,int,k),b=g_array_index(l,int,k+1);
    if(a<v && v<b && b-a>best){best=b-a;ea[0]=u;ea[1]=a;eb[0]=u;eb[1]=b;}
  }
  return best>0;
}

/* Outline vertex: the longest flat dyadic piece of its outline curve holding
 * it strictly inside. */
static gboolean
so_outline_piece(const double M[4][4][2], int u, int v, int ea[2], int eb[2])
{
  const gboolean horiz=(v==0 || v==SO_SCALE) && u>0 && u<SO_SCALE;
  if(!horiz && !((u==0 || u==SO_SCALE) && v>0 && v<SO_SCALE))return FALSE;
  double curve[4][2];
  for(int k=0;k<4;k++) {
    const double *p=horiz ? M[v==0 ? 0 : 3][k] : M[k][u==0 ? 0 : 3];
    curve[k][0]=p[0];curve[k][1]=p[1];
  }
  const int x=horiz ? u : v;
  for(int len=SO_SCALE;len>=1;len/=2) {
    const int a=x/len*len;
    if(!(a<x && x<a+len))continue;
    double r[4][2];
    so_restrict((const double (*)[2])curve,(double)a/SO_SCALE,(double)(a+len)/SO_SCALE,r);
    if(so_curve_err((const double (*)[2])r)<=1) {
      if(horiz){ea[0]=a;ea[1]=v;eb[0]=a+len;eb[1]=v;}
      else{ea[0]=u;ea[1]=a;eb[0]=u;eb[1]=a+len;}
      return TRUE;
    }
  }
  return FALSE;
}

static void
so_project(double q[2], const double A[2], const double B[2])
{
  const double dd[2]={B[0]-A[0],B[1]-A[1]},L2=dd[0]*dd[0]+dd[1]*dd[1];
  if(!(L2>0))return;
  const double f=((q[0]-A[0])*dd[0]+(q[1]-A[1])*dd[1])/L2;
  q[0]=A[0]+dd[0]*f;q[1]=A[1]+dd[1]*f;
}

static gboolean so_on_outline(int u, int v){return u==0 || u==SO_SCALE || v==0 || v==SO_SCALE;}

/* Vertex as made during the subdivision. */
static const double *
so_make(SoVerts *s, int u, int v)
{
  const guint64 key=so_key(u,v);
  double *p=g_hash_table_lookup(s->pos,&key);
  if(p)return p;
  double q[2];
  so_surface(s->M,(double)u/SO_SCALE,(double)v/SO_SCALE,q);
  int ea[2],eb[2];
  const gboolean on=so_on_outline(u,v) ? so_outline_piece(s->M,u,v,ea,eb) : so_longest(s->mh,s->mv,u,v,ea,eb);
  if(on && s->depth<64) {
    s->depth++;
    double A[2],B[2];
    const double *pa=so_make(s,ea[0],ea[1]);A[0]=pa[0];A[1]=pa[1];
    const double *pb=so_make(s,eb[0],eb[1]);B[0]=pb[0];B[1]=pb[1];
    s->depth--;
    so_project(q,A,B);
  }
  p=g_new(double,2);p[0]=q[0];p[1]=q[1];
  guint64 *k=g_new(guint64,1);*k=key;
  g_hash_table_insert(s->pos,k,p);
  return p;
}

/* Final vertex: a T-junction of the mesh goes onto the longest leaf edge
 * holding it, other vertices keep their position. */
static const double *
so_final(SoVerts *s, int u, int v)
{
  const guint64 key=so_key(u,v);
  double *p=g_hash_table_lookup(s->fin,&key);
  if(p)return p;
  double q[2];
  const double *m=so_make(s,u,v);
  q[0]=m[0];q[1]=m[1];
  int ea[2],eb[2];
  if(!so_on_outline(u,v) && so_longest(s->hz,s->vt,u,v,ea,eb) && s->depth<64) {
    s->depth++;
    double A[2],B[2];
    const double *pa=so_final(s,ea[0],ea[1]);A[0]=pa[0];A[1]=pa[1];
    const double *pb=so_final(s,eb[0],eb[1]);B[0]=pb[0];B[1]=pb[1];
    s->depth--;
    so_surface(s->M,(double)u/SO_SCALE,(double)v/SO_SCALE,q);
    so_project(q,A,B);
  }
  p=g_new(double,2);p[0]=q[0];p[1]=q[1];
  guint64 *k=g_new(guint64,1);*k=key;
  g_hash_table_insert(s->fin,k,p);
  return p;
}

static void so_free_array(gpointer a){g_array_free(a,TRUE);}

static GHashTable *so_lines(void){return g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,so_free_array);}

/* Append the triangles of one document-space patch, its (u, v) mapped into
 * [bu0, bu1] x [bv0, bv1]. FALSE on overflow. */
static gboolean
so_build_patch(const double M[4][4][2], double bu0, double bu1, double bv0, double bv1, GArray *tris)
{
  SoTess t;
  memcpy(t.M,M,sizeof t.M);
  t.leaves=g_array_new(FALSE,FALSE,sizeof(SoCell));
  t.visits=g_array_new(FALSE,FALSE,sizeof(SoVisit));
  t.overflow=FALSE;
  so_rec(&t,(SoCell){0,SO_SCALE,0,SO_SCALE},FALSE,FALSE);
  if(t.overflow || tris->len+2*(gsize)t.leaves->len>SO_MAX_TRIS){g_array_free(t.leaves,TRUE);g_array_free(t.visits,TRUE);return FALSE;}
  SoVerts s={(const double (*)[4][2])t.M,so_lines(),so_lines(),so_lines(),so_lines(),
             g_hash_table_new_full(g_int64_hash,g_int64_equal,g_free,g_free),
             g_hash_table_new_full(g_int64_hash,g_int64_equal,g_free,g_free),0};
  so_make(&s,0,0);so_make(&s,SO_SCALE,0);so_make(&s,SO_SCALE,SO_SCALE);so_make(&s,0,SO_SCALE);
  /* the subdivision, replayed: a visited cell straightens its top / bottom
   * edge when it is not split in u and that edge's control row is flat, its
   * left / right edge when it is not split in v and that control column is
   * flat; the split then makes its new vertices */
  for(guint k=0;k<t.visits->len;k++) {
    const SoVisit *vis=&g_array_index(t.visits,SoVisit,k);
    const SoCell c=vis->c;
    if(vis->split!='u') {
      if(vis->flat&1)so_edge_add(s.mh,c.v0,c.u0,c.u1);
      if(vis->flat&2)so_edge_add(s.mh,c.v1,c.u0,c.u1);
    }
    if(vis->split!='v') {
      if(vis->flat&4)so_edge_add(s.mv,c.u0,c.v0,c.v1);
      if(vis->flat&8)so_edge_add(s.mv,c.u1,c.v0,c.v1);
    }
    const int um=(c.u0+c.u1)/2,vm=(c.v0+c.v1)/2;
    if(vis->split=='u'){so_make(&s,um,c.v0);so_make(&s,um,c.v1);}
    else if(vis->split=='v'){so_make(&s,c.u0,vm);so_make(&s,c.u1,vm);}
  }
  for(guint k=0;k<t.leaves->len;k++) {
    const SoCell c=g_array_index(t.leaves,SoCell,k);
    so_edge_add(s.hz,c.v0,c.u0,c.u1);so_edge_add(s.hz,c.v1,c.u0,c.u1);
    so_edge_add(s.vt,c.u0,c.v0,c.v1);so_edge_add(s.vt,c.u1,c.v0,c.v1);
  }
  for(guint k=0;k<t.leaves->len;k++) {
    const SoCell c=g_array_index(t.leaves,SoCell,k);
    const int V[4][2]={{c.u0,c.v0},{c.u1,c.v0},{c.u1,c.v1},{c.u0,c.v1}};
    const int idx[2][3]={{0,1,2},{0,2,3}};
    for(int h=0;h<2;h++) {
      SoTri tr;
      for(int e=0;e<3;e++) {
        const int *vv=V[idx[h][e]];
        const double *p=so_final(&s,vv[0],vv[1]);
        tr.p[e][0]=p[0];tr.p[e][1]=p[1];
        tr.q[e][0]=bu0+(bu1-bu0)*vv[0]/SO_SCALE;tr.q[e][1]=bv0+(bv1-bv0)*vv[1]/SO_SCALE;
      }
      g_array_append_val(tris,tr);
    }
  }
  g_hash_table_destroy(s.mh);g_hash_table_destroy(s.mv);g_hash_table_destroy(s.hz);g_hash_table_destroy(s.vt);
  g_hash_table_destroy(s.pos);g_hash_table_destroy(s.fin);
  g_array_free(t.leaves,TRUE);g_array_free(t.visits,TRUE);
  return TRUE;
}

/* Split warp: every mesh point mapped by the homography (bounding box of
 * all points) -> corners, then each patch on its own. */
static GArray *
so_build_quilt(const OmaSoQuilt *q, const double corners[8])
{
  if(!q || !corners)return NULL;
  const int np=q->cols*q->rows,m=(q->cols-1)/3,n=(q->rows-1)/3;
  double L=INFINITY,T=INFINITY,R=-INFINITY,B=-INFINITY;
  for(int k=0;k<np;k++) {
    const double x=q->pts[2*k],y=q->pts[2*k+1];
    L=MIN(L,x);R=MAX(R,x);T=MIN(T,y);B=MAX(B,y);
  }
  for(int k=0;k<8;k++)if(!isfinite(corners[k]))return NULL;
  if(!(R-L>1e-9) || !(B-T>1e-9))return NULL;
  const double src[4][2]={{L,T},{R,T},{R,B},{L,B}};
  const double dst[4][2]={{corners[0],corners[1]},{corners[2],corners[3]},{corners[4],corners[5]},{corners[6],corners[7]}};
  double H[9];
  if(!so_homography(src,dst,H))return NULL;
  double *D=g_try_new(double,(gsize)np*2);
  if(!D)return NULL;
  gboolean ok=TRUE;
  for(int k=0;ok && k<np;k++) {
    const double x=q->pts[2*k],y=q->pts[2*k+1],d=H[6]*x+H[7]*y+H[8];
    if(!(fabs(d)>1e-12)){ok=FALSE;break;}
    D[2*k]=(H[0]*x+H[1]*y+H[2])/d;D[2*k+1]=(H[3]*x+H[4]*y+H[5])/d;
    if(!isfinite(D[2*k]) || !isfinite(D[2*k+1]))ok=FALSE;
  }
  GArray *tris=ok ? g_array_new(FALSE,FALSE,sizeof(SoTri)) : NULL;
  for(int j=0;ok && j<n;j++)for(int i=0;ok && i<m;i++) {
    double M[4][4][2];
    for(int a=0;a<4;a++)for(int b=0;b<4;b++) {
      const gsize k=(gsize)(3*j+a)*q->cols+3*i+b;
      M[a][b][0]=D[2*k];M[a][b][1]=D[2*k+1];
    }
    ok=so_build_patch((const double (*)[4][2])M,q->bu[i],q->bu[i+1],q->bv[j],q->bv[j+1],tris);
  }
  g_free(D);
  if(!ok && tris){g_array_free(tris,TRUE);tris=NULL;}
  return tris;
}

/* Triangles of the warp at these corners, or NULL. */
static GArray *
so_build(const OmaSoWarp *warp, const double corners[8])
{
  if(!warp || !corners)return NULL;
  double M[4][4][2];
  if(!so_doc_mesh(warp,corners,M))return NULL;
  GArray *tris=g_array_new(FALSE,FALSE,sizeof(SoTri));
  if(!so_build_patch((const double (*)[4][2])M,0,1,0,1,tris)){g_array_free(tris,TRUE);return NULL;}
  return tris;
}

/* ------------------------------------------------------------ public API */

gboolean
oma_so_warp_mesh_from_record(const char *style_id, double bend, double hdist, double vdist,
                             gboolean vertical, const double bounds[4], int u_order, int v_order,
                             const double *mesh_points, int n_points, OmaSoWarp *out)
{
  if(!out || !style_id)return FALSE;
  memset(out,0,sizeof *out);
  const OmaTextWarpStyle style=oma_text_warp_style_from_id(style_id);
  if(style==OMA_TEXT_WARP_CUSTOM) {
    if(u_order<2 || u_order>4 || v_order<2 || v_order>4 || !mesh_points || n_points!=u_order*v_order)return FALSE;
    for(int k=0;k<n_points;k++) {
      if(!isfinite(mesh_points[2*k]) || !isfinite(mesh_points[2*k+1]))return FALSE;
      out->net[k][0]=mesh_points[2*k];out->net[k][1]=mesh_points[2*k+1];
    }
    out->nu=u_order;out->nv=v_order;
    return TRUE;
  }
  if(style<=OMA_TEXT_WARP_NONE || style>=OMA_TEXT_WARP_CUSTOM || !bounds)return FALSE;
  int nu=0,nv=0;
  double pts[16][2];
  if(!oma_text_warp_net(style,bend,hdist,vdist,vertical,bounds[0],bounds[1],bounds[2],bounds[3],&nu,&nv,pts))
    return FALSE;
  out->nu=nu;out->nv=nv;
  memcpy(out->net,pts,sizeof pts);
  return TRUE;
}

static gboolean
so_slices(const double *s, int ns, int patches, double *out)
{
  if(ns==0) {
    for(int k=0;k<=patches;k++)out[k]=(double)k/patches;
    return TRUE;
  }
  if(!s || ns!=patches+1)return FALSE;
  for(int k=0;k<ns;k++)if(!isfinite(s[k]) || (k && !(s[k]>s[k-1])))return FALSE;
  const double span=s[ns-1]-s[0];
  if(!(span>1e-9))return FALSE;
  for(int k=0;k<ns;k++)out[k]=(s[k]-s[0])/span;
  out[0]=0;out[ns-1]=1;
  return TRUE;
}

OmaSoQuilt *
oma_so_quilt_from_record(int cols, int rows, const double *mesh_points, int n_points,
                         const double *slice_x, int n_slice_x,
                         const double *slice_y, int n_slice_y)
{
  if(cols<4 || rows<4 || (cols-1)%3 || (rows-1)%3 || !mesh_points)return NULL;
  const int m=(cols-1)/3,n=(rows-1)/3;
  if(m>SO_MAX_PATCHES || n>SO_MAX_PATCHES || n_points!=cols*rows)return NULL;
  for(int k=0;k<2*n_points;k++)if(!isfinite(mesh_points[k]))return NULL;
  OmaSoQuilt *q=g_new0(OmaSoQuilt,1);
  q->cols=cols;q->rows=rows;
  q->pts=g_memdup2(mesh_points,sizeof(double)*2*(gsize)n_points);
  q->bu=g_new(double,m+1);q->bv=g_new(double,n+1);
  if(!so_slices(slice_x,n_slice_x,m,q->bu) || !so_slices(slice_y,n_slice_y,n,q->bv)){oma_so_quilt_free(q);return NULL;}
  return q;
}

void
oma_so_quilt_free(OmaSoQuilt *q)
{
  if(!q)return;
  g_free(q->pts);g_free(q->bu);g_free(q->bv);g_free(q);
}

#define SO_QUILT_MAGIC "OMASOQ01"

static void so_put_le64(guint8 *p, double v){guint64 b;memcpy(&b,&v,8);b=GUINT64_TO_LE(b);memcpy(p,&b,8);}
static double so_get_le64(const guint8 *p){guint64 b;memcpy(&b,p,8);b=GUINT64_FROM_LE(b);double v;memcpy(&v,&b,8);return v;}

guint8 *
oma_so_quilt_serialize(const OmaSoQuilt *q, gsize *size)
{
  if(!q || !size)return NULL;
  const int m=(q->cols-1)/3,n=(q->rows-1)/3,np=q->cols*q->rows;
  const gsize nd=(gsize)2*np+m+1+n+1;
  guint8 *b=g_malloc(16+8*nd),*p=b+16;
  memcpy(b,SO_QUILT_MAGIC,8);
  const guint32 c=GUINT32_TO_LE((guint32)q->cols),r=GUINT32_TO_LE((guint32)q->rows);
  memcpy(b+8,&c,4);memcpy(b+12,&r,4);
  for(int k=0;k<2*np;k++,p+=8)so_put_le64(p,q->pts[k]);
  for(int k=0;k<=m;k++,p+=8)so_put_le64(p,q->bu[k]);
  for(int k=0;k<=n;k++,p+=8)so_put_le64(p,q->bv[k]);
  *size=16+8*nd;
  return b;
}

OmaSoQuilt *
oma_so_quilt_deserialize(const void *data, gsize size)
{
  const guint8 *b=data;
  if(!b || size<16 || memcmp(b,SO_QUILT_MAGIC,8))return NULL;
  guint32 c,r;memcpy(&c,b+8,4);memcpy(&r,b+12,4);c=GUINT32_FROM_LE(c);r=GUINT32_FROM_LE(r);
  if(c<4 || r<4 || (c-1)%3 || (r-1)%3 || (c-1)/3>SO_MAX_PATCHES || (r-1)/3>SO_MAX_PATCHES)return NULL;
  const int m=(c-1)/3,n=(r-1)/3,np=(int)(c*r);
  if(size!=16+8*((gsize)2*np+m+1+n+1))return NULL;
  const guint8 *p=b+16;
  double *pts=g_new(double,2*(gsize)np),bu[SO_MAX_PATCHES+1],bv[SO_MAX_PATCHES+1];
  for(int k=0;k<2*np;k++,p+=8)pts[k]=so_get_le64(p);
  for(int k=0;k<=m;k++,p+=8)bu[k]=so_get_le64(p);
  for(int k=0;k<=n;k++,p+=8)bv[k]=so_get_le64(p);
  OmaSoQuilt *q=oma_so_quilt_from_record((int)c,(int)r,pts,np,bu,m+1,bv,n+1);
  g_free(pts);
  return q;
}

static void
so_tri_box(const SoTri *t, double box[4])
{
  double x0=INFINITY,x1=-INFINITY,y0=INFINITY,y1=-INFINITY;
  for(int e=0;e<3;e++){x0=MIN(x0,t->p[e][0]);x1=MAX(x1,t->p[e][0]);y0=MIN(y0,t->p[e][1]);y1=MAX(y1,t->p[e][1]);}
  box[0]=floor(x0+1e-6);box[1]=floor(y0+1e-6);box[2]=ceil(x1-1e-6);box[3]=ceil(y1-1e-6);
}

static gboolean
so_tris_bounds(GArray *tris, int box[4])
{
  if(!tris)return FALSE;
  double b[4]={INFINITY,INFINITY,-INFINITY,-INFINITY};
  for(guint k=0;k<tris->len;k++) {
    double t[4];so_tri_box(&g_array_index(tris,SoTri,k),t);
    b[0]=MIN(b[0],t[0]);b[1]=MIN(b[1],t[1]);b[2]=MAX(b[2],t[2]);b[3]=MAX(b[3],t[3]);
  }
  g_array_free(tris,TRUE);
  if(!(b[2]>b[0]) || !(b[3]>b[1]) || b[0]<G_MININT/2 || b[1]<G_MININT/2 || b[2]>G_MAXINT/2 || b[3]>G_MAXINT/2)
    return FALSE;
  /* outline bands of minified triangles reach past the mesh (faint pixels
   * where split-warp patches meet on the outline, perspective corners) */
  box[0]=(int)b[0]-SO_BAND;box[1]=(int)b[1]-SO_BAND;box[2]=(int)b[2]+SO_BAND;box[3]=(int)b[3]+SO_BAND;
  return TRUE;
}

gboolean
oma_so_warp_bounds(const OmaSoWarp *warp, const double corners[8], int box[4])
{
  return box && so_tris_bounds(so_build(warp,corners),box);
}

gboolean
oma_so_quilt_bounds(const OmaSoQuilt *quilt, const double corners[8], int box[4])
{
  return box && so_tris_bounds(so_build_quilt(quilt,corners),box);
}

static int
so_tris_out(GArray *tris, double **triangles)
{
  if(!tris)return -1;
  const int n=tris->len;
  if(triangles) {
    *triangles=g_new(double,(gsize)n*12);
    for(int k=0;k<n;k++) {
      const SoTri *t=&g_array_index(tris,SoTri,k);
      for(int e=0;e<3;e++) {
        (*triangles)[k*12+2*e]=t->p[e][0];(*triangles)[k*12+2*e+1]=t->p[e][1];
        (*triangles)[k*12+6+2*e]=t->q[e][0];(*triangles)[k*12+6+2*e+1]=t->q[e][1];
      }
    }
  }
  g_array_free(tris,TRUE);
  return n;
}

int
oma_so_warp_triangles(const OmaSoWarp *warp, const double corners[8], double **triangles)
{
  return so_tris_out(so_build(warp,corners),triangles);
}

int
oma_so_quilt_triangles(const OmaSoQuilt *quilt, const double corners[8], double **triangles)
{
  return so_tris_out(so_build_quilt(quilt,corners),triangles);
}

typedef struct { int w, h; float *px; } SoLevel;

static void
so_bilinear(const SoLevel *l, double x, double y, float out[4])
{
  const double fx0=floor(x),fy0=floor(y);
  out[0]=out[1]=out[2]=out[3]=0;
  if(!(fx0>-2 && fy0>-2 && fx0<l->w+1 && fy0<l->h+1))return;
  const int x0=(int)fx0,y0=(int)fy0;
  const double fx=x-fx0,fy=y-fy0;
  const double wts[4]={(1-fx)*(1-fy),fx*(1-fy),(1-fx)*fy,fx*fy};
  const int xs[4]={x0,x0+1,x0,x0+1},ys[4]={y0,y0,y0+1,y0+1};
  double acc[4]={0,0,0,0};
  for(int k=0;k<4;k++) {
    if(xs[k]<0 || ys[k]<0 || xs[k]>=l->w || ys[k]>=l->h)continue;
    const float *p=l->px+((gsize)ys[k]*l->w+xs[k])*4;
    for(int c=0;c<4;c++)acc[c]+=wts[k]*p[c];
  }
  for(int c=0;c<4;c++)out[c]=(float)acc[c];
}

typedef struct {
  int c;                           /* 0: edge at u = val, 1: at v = val */
  double val, lo, hi;              /* the other parameter's range along the edge */
  double scale;                    /* document px per source px across the edge */
  double xlo, ylo, xhi, yhi;       /* document endpoints at lo / hi */
} SoEdge;

typedef struct {
  double ax,ay,bx,by,det,x0,y0;    /* edge vectors from vertex 0 */
  double box[4];
  double eps;                      /* SO_ON_EDGE as a barycentric margin */
  int level;
  int hlevel[2];                   /* mip level of the upper / lower half */
  double ymid;                     /* y of the middle vertex: the halves meet there */
  int nedge;                       /* edges on the outline */
  SoEdge edge[3];
} SoRast;

/* Barycentric (s, t) of document point X, Y in triangle q. */
static void
so_bary(const SoRast *q, double X, double Y, double *s, double *t)
{
  X-=q->x0;Y-=q->y0;
  *s=(X*q->by-Y*q->bx)/q->det;*t=(q->ax*Y-q->ay*X)/q->det;
}

/* Mip level of a pixel centre at document y Y: PSD draws a triangle as
 * two halves split at its middle vertex's y, each with its own level. */
static int so_level(const SoRast *q, double Y){return q->hlevel[Y<=q->ymid+1e-6 ? 0 : 1];}

/* Minimum barycentric coordinate of document point X, Y. A centre on a
 * horizontal edge belongs to the triangle below it only (the reference editor’s rows),
 * a centre on any other edge to the triangles on both sides. */
static double
so_minbary(const SoRast *q, double X, double Y)
{
  double s,t;
  so_bary(q,X,Y,&s,&t);
  const double b[3]={1-s-t,s,t};
  const double mn=MIN(b[0],MIN(b[1],b[2]));
  if(mn>=-q->eps && mn<=q->eps) {
    const double vy[3]={q->y0,q->y0+q->ay,q->y0+q->by};
    for(int e=0;e<3;e++) {
      const int i=(e+1)%3,j=(e+2)%3;
      if(fabs(b[e])<=q->eps && fabs(vy[i]-vy[j])<=1e-9 && vy[e]<vy[i])return -1;
    }
  }
  return mn;
}

/* Outline coverage of a point at parameters u, v: min over the triangle's
 * outline edges of 0.5 + d max(1, scale), d = signed distance to the edge in
 * pixels of the triangle's mip level (+ inside), so a minified triangle's
 * band reaches 2^level source px past the outline (the reference editor’s faint pixels
 * at split-warp seams); *band: on or beyond an edge (d <= 1e-5), coverage
 * > 0 and the other parameter within the edge's closed range. */
static double
so_coverage(const SoRast *q, double u, double v, double X, double Y, int sw, int sh, gboolean *band)
{
  double g=INFINITY;
  *band=FALSE;
  for(int e=0;e<q->nedge;e++) {
    const SoEdge *ed=&q->edge[e];
    const double p=ed->c ? v : u,o=ed->c ? u : v,nn=ed->c ? sh : sw;
    const double d=ldexp((ed->val==0 ? p : 1-p)*nn,-so_level(q,Y));
    const double ge=0.5+d*MAX(1.0,ed->scale);
    g=MIN(g,ge);
    if(!(d<=1e-5 && ge>0 && o>=ed->lo-1e-9 && o<=ed->hi+1e-9))continue;
    /* past an end of the edge, on the horizontal line through its vertex:
     * only the triangle below that line draws (rows, as above) */
    if((o<=ed->lo+1e-9 && fabs(Y-ed->ylo)<1e-6 && fabs(X-ed->xlo)>1e-6 && ed->yhi<ed->ylo) ||
       (o>=ed->hi-1e-9 && fabs(Y-ed->yhi)<1e-6 && fabs(X-ed->xhi)>1e-6 && ed->ylo<ed->yhi))continue;
    *band=TRUE;
  }
  return g;
}

/* Triangle k's premultiplied sample at document point X, Y, alpha limited
 * by its outline coverage (colour keeps its unpremultiplied value). */
static void
so_shade(const SoRast *q, const SoTri *t, const SoLevel *lv, int sw, int sh, double X, double Y, float out[4])
{
  double s,tt;
  so_bary(q,X,Y,&s,&tt);
  const double u=t->q[0][0]+s*(t->q[1][0]-t->q[0][0])+tt*(t->q[2][0]-t->q[0][0]);
  const double v=t->q[0][1]+s*(t->q[1][1]-t->q[0][1])+tt*(t->q[2][1]-t->q[0][1]);
  const int k=so_level(q,Y);
  const double f=ldexp(1.0,k);
  so_bilinear(&lv[k],(u*sw)/f-0.5,(v*sh)/f-0.5,out);
  gboolean band;
  const double g=CLAMP(so_coverage(q,u,v,X,Y,sw,sh,&band),0.0,1.0);
  if(q->nedge && g<out[3] && out[3]>0) {
    const float a=(float)(g/out[3]);
    for(int c=0;c<4;c++)out[c]*=a;
  }
}

/* Rasterize (takes tris). */
static gboolean
so_render(GArray *tris, const float *src, int sw, int sh, float *dst, int dx, int dy, int dw, int dh)
{
  if(!tris)return FALSE;
  if(!src || !dst || sw<1 || sh<1 || dw<1 || dh<1 || (gsize)dw*dh>(G_MAXSIZE/16)/sizeof(float)) {
    g_array_free(tris,TRUE);
    return FALSE;
  }
  const int n=tris->len;
  SoRast *r=g_try_new0(SoRast,MAX(n,1));
  double *best=g_try_new(double,(gsize)dw*dh);
  int *owner=g_try_new(int,(gsize)dw*dh);
  guint8 *drawn=g_try_new(guint8,(gsize)dw*dh);
  SoLevel lv[SO_MAX_LEVEL+1];
  memset(lv,0,sizeof lv);
  gboolean ok=r && best && owner && drawn;
  int top=0;
  for(int k=0;ok && k<n;k++) {
    const SoTri *t=&g_array_index(tris,SoTri,k);
    SoRast *q=&r[k];
    q->x0=t->p[0][0];q->y0=t->p[0][1];
    q->ax=t->p[1][0]-t->p[0][0];q->ay=t->p[1][1]-t->p[0][1];
    q->bx=t->p[2][0]-t->p[0][0];q->by=t->p[2][1]-t->p[0][1];
    q->det=q->ax*q->by-q->ay*q->bx;
    so_tri_box(t,q->box);
    if(q->det!=0) {
      const double l=MAX(hypot(q->ax,q->ay),MAX(hypot(q->bx,q->by),hypot(q->bx-q->ax,q->by-q->ay)));
      q->eps=SO_ON_EDGE*l/fabs(q->det);
      /* source pixels per document pixel */
      const double du1=t->q[1][0]-t->q[0][0],du2=t->q[2][0]-t->q[0][0];
      const double dv1=t->q[1][1]-t->q[0][1],dv2=t->q[2][1]-t->q[0][1];
      const double jxx=(du1*q->by-du2*q->ay)/q->det*sw,jyx=(dv1*q->by-dv2*q->ay)/q->det*sh;
      const double jxy=(du2*q->ax-du1*q->bx)/q->det*sw,jyy=(dv2*q->ax-dv1*q->bx)/q->det*sh;
      const double rho=hypot(jxx,jyx);   /* along the scanline */
      int k2=rho>0 ? (int)floor(log2(rho)) : 0;
      q->level=CLAMP(k2,0,SO_MAX_LEVEL);
      /* each half (split at the middle vertex's y) also takes the source
       * travelled per step of its span edges along their major axis, the
       * smaller of its two edges: what picks the reference editor’s levels under a
       * perspective quad */
      int o[3]={0,1,2};
      for(int a=0;a<3;a++)for(int b=a+1;b<3;b++)if(t->p[o[b]][1]<t->p[o[a]][1]){const int s=o[a];o[a]=o[b];o[b]=s;}
      const double *A=t->p[o[0]],*B=t->p[o[1]],*C=t->p[o[2]];
      q->ymid=B[1];
      for(int h=0;h<2;h++) {
        const double *ea[2]={A,h ? B : A},*eb[2]={C,h ? C : B};
        double m=rho;
        for(int e=0;e<2;e++) {
          const double ex=eb[e][0]-ea[e][0],ey=eb[e][1]-ea[e][1],den=MAX(fabs(ex),fabs(ey));
          if(!(den>1e-12)){m=rho;break;}
          const double st=hypot(jxx*ex+jxy*ey,jyx*ex+jyy*ey)/den;
          m=e ? MIN(m,st) : st;
        }
        const double r=MAX(rho,m);
        const int k3=r>0 ? (int)floor(log2(r)) : 0;
        q->hlevel[h]=CLAMP(k3,0,SO_MAX_LEVEL);
        top=MAX(top,q->hlevel[h]);
      }
      /* outline edges: two vertices with u (or v) = 0 (or 1); their scale
       * from the parameter -> document map A = Dp Dq^-1 */
      const double dq=du1*dv2-du2*dv1;
      for(int c=0;dq!=0 && c<2;c++)for(int vi=0;vi<2;vi++) {
        int on[3],m=0;
        for(int e=0;e<3;e++)if(fabs(t->q[e][c]-vi)<1e-12)on[m++]=e;
        if(m<2 || q->nedge>=3)continue;
        SoEdge *ed=&q->edge[q->nedge++];
        ed->c=c;ed->val=vi;ed->lo=INFINITY;ed->hi=-INFINITY;
        for(int e=0;e<m;e++){ed->lo=MIN(ed->lo,t->q[on[e]][1-c]);ed->hi=MAX(ed->hi,t->q[on[e]][1-c]);}
        for(int e=0;e<m;e++) {
          if(t->q[on[e]][1-c]==ed->lo){ed->xlo=t->p[on[e]][0];ed->ylo=t->p[on[e]][1];}
          if(t->q[on[e]][1-c]==ed->hi){ed->xhi=t->p[on[e]][0];ed->yhi=t->p[on[e]][1];}
        }
        /* column c of A: document derivative per unit parameter c */
        const double ic0=c==0 ? dv2/dq : -du2/dq,ic1=c==0 ? -dv1/dq : du1/dq;
        const double Ax=q->ax*ic0+q->bx*ic1,Ay=q->ay*ic0+q->by*ic1;
        ed->scale=hypot(Ax,Ay)/(c==0 ? sw : sh);
      }
    }
  }
  /* mip levels: 2 x 2 box reductions, odd sizes padded transparent */
  lv[0].w=sw;lv[0].h=sh;lv[0].px=(float*)src;
  for(int k=1;ok && k<=top;k++) {
    const SoLevel *a=&lv[k-1];
    SoLevel *b=&lv[k];
    b->w=(a->w+1)/2;b->h=(a->h+1)/2;
    b->px=g_try_new(float,(gsize)b->w*b->h*4);
    if(!b->px){ok=FALSE;break;}
    for(int y=0;y<b->h;y++)for(int x=0;x<b->w;x++)for(int c=0;c<4;c++) {
      double s=0;
      for(int j=0;j<2;j++)for(int i=0;i<2;i++) {
        const int xx=2*x+i,yy=2*y+j;
        if(xx<a->w && yy<a->h)s+=a->px[((gsize)yy*a->w+xx)*4+c];
      }
      b->px[((gsize)y*b->w+x)*4+c]=(float)(s/4);
    }
  }
  if(ok) {
    /* where the mesh folds over itself a back-facing triangle wins */
    double area=0;
    for(int k=0;k<n;k++)area+=r[k].det;
    for(gsize i=0;i<(gsize)dw*dh;i++){best[i]=-INFINITY;owner[i]=-1;}
    for(int k=0;k<n;k++) {
      const SoRast *q=&r[k];
      if(q->det==0)continue;
      const gboolean back=(q->det>0)!=(area>0);
      const int x0=MAX(dx,(int)MAX(q->box[0]-SO_MARGIN,(double)G_MININT/2)),x1=MIN(dx+dw,(int)MIN(q->box[2]+SO_MARGIN,(double)G_MAXINT/2));
      const int y0=MAX(dy,(int)MAX(q->box[1]-SO_MARGIN,(double)G_MININT/2)),y1=MIN(dy+dh,(int)MIN(q->box[3]+SO_MARGIN,(double)G_MAXINT/2));
      for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++) {
        double mn=so_minbary(q,x+0.5,y+0.5);
        if(back && mn>=-q->eps)mn+=4;   /* above any front-facing score (<= 1/3) */
        const gsize i=(gsize)(y-dy)*dw+(x-dx);
        if(mn>best[i]+1e-12){best[i]=mn;owner[i]=k;}
      }
    }
    /* the triangle holding a pixel's centre draws it (a centre within
     * SO_ON_EDGE of an edge is on it: Rise's slanted outline is drawn twice) */
    for(int y=0;y<dh;y++)for(int x=0;x<dw;x++) {
      const gsize i=(gsize)y*dw+x;
      float *o=dst+i*4;
      o[0]=o[1]=o[2]=o[3]=0;
      drawn[i]=owner[i]>=0 && best[i]>=-r[owner[i]].eps;
      if(drawn[i])so_shade(&r[owner[i]],&g_array_index(tris,SoTri,owner[i]),lv,sw,sh,dx+x+0.5,dy+y+0.5,o);
    }
    /* further draws, composited under in triangle order: other triangles
     * holding the centre (shared edges and vertices) and outline bands */
    for(int k=0;k<n;k++) {
      const SoRast *q=&r[k];
      if(q->det==0)continue;
      const SoTri *t=&g_array_index(tris,SoTri,k);
      const int x0=MAX(dx,(int)MAX(q->box[0]-SO_MARGIN,(double)G_MININT/2)),x1=MIN(dx+dw,(int)MIN(q->box[2]+SO_MARGIN,(double)G_MAXINT/2));
      const int y0=MAX(dy,(int)MAX(q->box[1]-SO_MARGIN,(double)G_MININT/2)),y1=MIN(dy+dh,(int)MIN(q->box[3]+SO_MARGIN,(double)G_MAXINT/2));
      for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++) {
        const gsize i=(gsize)(y-dy)*dw+(x-dx);
        double s,tt;
        so_bary(q,x+0.5,y+0.5,&s,&tt);
        const double mn=so_minbary(q,x+0.5,y+0.5);
        gboolean band=FALSE;
        if(q->nedge) {
          const double u=t->q[0][0]+s*(t->q[1][0]-t->q[0][0])+tt*(t->q[2][0]-t->q[0][0]);
          const double v=t->q[0][1]+s*(t->q[1][1]-t->q[0][1])+tt*(t->q[2][1]-t->q[0][1]);
          so_coverage(q,u,v,x+0.5,y+0.5,sw,sh,&band);
        }
        if(!band && !(owner[i]>=0 && owner[i]!=k && best[i]>=-r[owner[i]].eps && mn>=-q->eps))continue;
        float c[4],*o=dst+i*4;
        so_shade(q,t,lv,sw,sh,x+0.5,y+0.5,c);
        const float rest=1-o[3];
        for(int ch=0;ch<4;ch++)o[ch]+=c[ch]*rest;
        drawn[i]=1;
      }
    }
    /* cracks: a pixel nobody drew extrapolates the triangle it is least
     * outside of when inside that triangle's integer box and inside the
     * mesh's outline (beyond a convex outline vertex PSD draws none) */
    for(int y=0;y<dh;y++)for(int x=0;x<dw;x++) {
      const gsize i=(gsize)y*dw+x;
      const int k=owner[i];
      if(drawn[i] || k<0)continue;
      const SoRast *q=&r[k];
      const double X=dx+x+0.5,Y=dy+y+0.5;
      if(!(X>=q->box[0] && X<q->box[2] && Y>=q->box[1] && Y<q->box[3]))continue;
      const SoTri *t=&g_array_index(tris,SoTri,k);
      double s,tt;
      so_bary(q,X,Y,&s,&tt);
      const double u=t->q[0][0]+s*(t->q[1][0]-t->q[0][0])+tt*(t->q[2][0]-t->q[0][0]);
      const double v=t->q[0][1]+s*(t->q[1][1]-t->q[0][1])+tt*(t->q[2][1]-t->q[0][1]);
      if(u>=0 && u<=1 && v>=0 && v<=1)so_shade(q,t,lv,sw,sh,X,Y,dst+i*4);
    }
  }
  for(int k=1;k<=SO_MAX_LEVEL;k++)g_free(lv[k].px);
  g_free(r);g_free(best);g_free(owner);g_free(drawn);
  g_array_free(tris,TRUE);
  return ok;
}

gboolean
oma_so_warp_render(const OmaSoWarp *warp, const double corners[8], const float *src, int sw, int sh,
                   float *dst, int dx, int dy, int dw, int dh)
{
  return so_render(so_build(warp,corners),src,sw,sh,dst,dx,dy,dw,dh);
}

gboolean
oma_so_quilt_render(const OmaSoQuilt *quilt, const double corners[8], const float *src, int sw, int sh,
                    float *dst, int dx, int dy, int dw, int dh)
{
  return so_render(so_build_quilt(quilt,corners),src,sw,sh,dst,dx,dy,dw,dh);
}
