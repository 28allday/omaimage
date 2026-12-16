#pragma once


#include <glib.h>
#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ font */

/* E, the em-box top above the baseline, in font units. has_ideo: the BASE table's
 * horizontal 'ideo' baseline exists (value ideo, usually negative);
 * os2_version/cap_height: the OS/2 table; t_height: yMax of 'T' (used only for OS/2
 * version < 2). */
static inline double
oma_vtype_em_top_units(double upem,gboolean has_ideo,double ideo,
    int os2_version,double cap_height,double t_height)
{
  if(has_ideo)return ideo+upem;
  double cap=os2_version>=2?cap_height:0;
  if(cap<=0)cap=round(t_height/upem*1000.0)/1000.0*upem;
  return (upem+cap)/2.0;
}

/* The first baseline ascent for paragraph type is the height of d rounded to 1/1000 em in
 * font units. */
static inline double
oma_vtype_ascent_units(double upem,double d_height)
{
  return round(d_height/upem*1000.0)/1000.0*upem;
}

/* ----------------------------------------------------------------- glyph */

typedef struct {
  double size;            /* font size, px in text space */
  double advance;         /* horizontal advance at size, px (no tracking) */
  double em_top;          /* E at size, px */
  double ascent;          /* A at size, px (paragraph type, first column) */
  double tracking;        /* 1/1000 em */
  double hscale,vscale;   /* horizontal/vertical scale, 1.0 = 100 % */
  double baseline_shift;  /* px, positive moves the glyph right */
  double leading;         /* explicit leading px, or <= 0 for auto leading */
  double adjust_advance;  /* see INTEGRATION */
  double adjust_x,adjust_y;  /* glyph-space offsets, px (x right, y down);
                             upright glyphs use only adjust_y */
  gboolean rotated;       /* /BaselineDirection 2 */
  gboolean space;         /* U+0020, U+00A0 (Zs) */
} OmaVTypeGlyph;

typedef struct { double xx,yx,xy,yy,x0,y0; } OmaVTypeMatrix;  /* cairo_matrix_t layout:
  X = xx*gx + xy*gy + x0, Y = yx*gx + yy*gy + y0; glyph space y down */

/* Distance along the column taken by the glyph (without tracking).
 * Upright: one em (size*vscale); a space its own width (advance*hscale).
 * Rotated: the horizontal advance (with kerning) * vscale. */
static inline double
oma_vtype_advance(const OmaVTypeGlyph *g)
{
  if(g->rotated)return (g->advance+g->adjust_advance)*g->vscale;
  return (g->space?g->advance*g->hscale:g->size*g->vscale)+g->adjust_advance;
}

static inline double
oma_vtype_tracking(const OmaVTypeGlyph *g)
{
  return g->tracking*g->size/1000.0;
}

/* The glyph matrix for a glyph whose cell starts at cell_top in a column
 * centred at centre.
 * Upright: glyph origin (centre + shift - hscale*advance/2,
 *          cell_top + vscale*E + adjust_y); glyph scaled hscale x vscale.
 * Rotated: the glyph turned 90 degrees clockwise (its top faces +x), its
 *          baseline at x = centre + hscale*(shift + adjust_y_up - (E - size/2))
 *          so the em box is centred on the column; page x scaled by hscale
 *          about the centre, page y (the stream) by vscale. */
static inline void
oma_vtype_glyph_matrix(const OmaVTypeGlyph *g,double centre,double cell_top,OmaVTypeMatrix *m)
{
  if(!g->rotated) {
    m->xx=g->hscale;m->xy=0;m->yx=0;m->yy=g->vscale;
    m->x0=centre+g->baseline_shift-g->hscale*g->advance/2.0;
    m->y0=cell_top+g->vscale*g->em_top+g->adjust_y;
  }else {
    /* glyph (gx, gy down) -> (b - h*gy, cell_top + v*(gx + adjust_x)) */
    const double b=centre+g->hscale*(g->baseline_shift-g->adjust_y-(g->em_top-g->size/2.0));
    m->xx=0;m->xy=-g->hscale;m->yx=g->vscale;m->yy=0;
    m->x0=b;m->y0=cell_top+g->vscale*g->adjust_x;
  }
}

/* ---------------------------------------------------------------- column */

typedef enum { OMA_VTYPE_TOP=0, OMA_VTYPE_CENTER=1, OMA_VTYPE_BOTTOM=2 } OmaVTypeAlign;
/* the reference editor’s paragraph align left/center/right = top/centre/bottom. */

/* Column length used for alignment: the sum of advance + tracking without
 * the last glyph's tracking. Paragraph type ignores trailing spaces (they
 * hang); point type counts them. */
static inline double
oma_vtype_column_length(const OmaVTypeGlyph *g,guint n,gboolean point)
{
  if(!point)while(n && g[n-1].space)n--;
  double length=0;
  for(guint i=0;i<n;i++)length+=oma_vtype_advance(&g[i])+oma_vtype_tracking(&g[i]);
  return n?length-oma_vtype_tracking(&g[n-1]):0;
}

/* Where the first cell starts: point type relative to the origin, paragraph
 * type relative to the frame top (box_height = H). */
static inline double
oma_vtype_column_start(double length,OmaVTypeAlign align,gboolean point,double box_height)
{
  const double room=point?0:box_height;
  return align==OMA_VTYPE_CENTER?(room-length)/2.0:align==OMA_VTYPE_BOTTOM?room-length:0;
}

/* Column size S (largest size) and leading (auto: auto_ratio*S, the reference editor’s
 * 1.2; explicit: the largest explicit leading). An empty column passes its
 * paragraph terminator's style as its only glyph with n = 0 via empty_style. */
static inline void
oma_vtype_column_metrics(const OmaVTypeGlyph *g,guint n,const OmaVTypeGlyph *empty_style,
    double auto_ratio,double *size,double *leading)
{
  double s=0,l=0;
  if(!n){g=empty_style;n=1;}
  for(guint i=0;i<n;i++) {
    s=MAX(s,g[i].size);
    l=MAX(l,g[i].leading>0?g[i].leading:auto_ratio*g[i].size);
  }
  *size=s;*leading=l;
}

/* Column centres run right to left. The first column: point type 0;
 * paragraph type W - S/2 + (E - A) of the column's largest glyph (its em
 * box overhangs the frame's right edge by E - A, as horizontal type's first
 * line overhangs the frame top). Next columns: the right em-box edges of
 * neighbouring columns are the previous column's leading apart. */
static inline double
oma_vtype_first_centre(gboolean point,double box_width,double size,double em_top,double ascent)
{
  return point?0:box_width-size/2.0+(em_top-ascent);
}

static inline double
oma_vtype_next_centre(double centre,double size,double leading,double next_size)
{
  return centre+size/2.0-leading-next_size/2.0;
}

/* Greedy paragraph-type check used for line breaking: does the column
 * still fit H with this many glyphs (trailing spaces hang)? */
static inline gboolean
oma_vtype_wrap_fits(const OmaVTypeGlyph *g,guint n,double box_height)
{
  return oma_vtype_column_length(g,n,FALSE)<=box_height+1e-6;
}

/* Lay out all glyphs. column_ends[j] = index one past column j's last
 * glyph (columns may be empty; then empty_styles[j] gives the size and
 * leading of the column's paragraph terminator, else it may be NULL).
 * Writes one matrix per glyph and, when not NULL, each column's centre and
 * start. Returns FALSE on bad input. */
static inline gboolean
oma_vtype_layout(const OmaVTypeGlyph *g,const guint *column_ends,guint columns,
    const OmaVTypeGlyph *empty_styles,gboolean point,double box_width,double box_height,
    OmaVTypeAlign align,double auto_ratio,OmaVTypeMatrix *out,double *centres,double *starts)
{
  double centre=0,prev_size=0,prev_leading=0;guint begin=0;
  for(guint j=0;j<columns;j++) {
    const guint end=column_ends[j];
    if(end<begin)return FALSE;
    const guint n=end-begin;const OmaVTypeGlyph *col=g+begin;
    if(!n && !empty_styles)return FALSE;
    double size,leading;
    oma_vtype_column_metrics(col,n,empty_styles?&empty_styles[j]:NULL,auto_ratio,&size,&leading);
    if(!j) {
      const OmaVTypeGlyph *big=n?col:&empty_styles[j];
      for(guint i=0;i<n;i++)if(col[i].size>big->size)big=&col[i];
      centre=oma_vtype_first_centre(point,box_width,size,big->em_top,big->ascent);
    }else centre=oma_vtype_next_centre(centre,prev_size,prev_leading,size);
    double y=oma_vtype_column_start(oma_vtype_column_length(col,n,point),align,point,box_height);
    if(centres)centres[j]=centre;
    if(starts)starts[j]=y;
    for(guint i=0;i<n;i++) {
      oma_vtype_glyph_matrix(&col[i],centre,y,&out[begin+i]);
      y+=oma_vtype_advance(&col[i])+oma_vtype_tracking(&col[i]);
    }
    prev_size=size;prev_leading=leading;begin=end;
  }
  return TRUE;
}

/* The text descriptor's 'bounds' (left, top, right, bottom in text space; also the TySh
 * trailer when the layer is warped): the union of every glyph's em cell [centre + shift -+
 * size*hscale/2] x [cell, cell + advance], every glyph's ink box (ink: left, top, right,
 * bottom in TEXT space, from the glyph matrix; NULL to skip all, left > right for a glyph
 * without ink such as a space) and, for paragraph type, the frame [0, 0, W, H]. */
static inline void
oma_vtype_bounds(const OmaVTypeGlyph *g,const OmaVTypeMatrix *m,const double *centres,
    const guint *column_ends,guint columns,const double (*ink)[4],gboolean point,
    double box_width,double box_height,double bounds[4])
{
  bounds[0]=bounds[1]=INFINITY;bounds[2]=bounds[3]=-INFINITY;
  if(!point){bounds[0]=bounds[1]=0;bounds[2]=box_width;bounds[3]=box_height;}
  guint begin=0;
  for(guint j=0;j<columns;j++) {
    for(guint i=begin;i<column_ends[j];i++) {
      const double half=g[i].size*g[i].hscale/2.0,c=centres[j]+g[i].baseline_shift;
      /* the cell top is recovered from the matrix */
      const double top=g[i].rotated?m[i].y0-g[i].vscale*g[i].adjust_x:
          m[i].y0-g[i].vscale*g[i].em_top-g[i].adjust_y;
      bounds[0]=MIN(bounds[0],c-half);bounds[2]=MAX(bounds[2],c+half);
      bounds[1]=MIN(bounds[1],top);bounds[3]=MAX(bounds[3],top+oma_vtype_advance(&g[i]));
      if(ink && ink[i][0]<=ink[i][2] && ink[i][1]<=ink[i][3]) {   /* empty box: no ink */
        bounds[0]=MIN(bounds[0],ink[i][0]);bounds[1]=MIN(bounds[1],ink[i][1]);
        bounds[2]=MAX(bounds[2],ink[i][2]);bounds[3]=MAX(bounds[3],ink[i][3]);
      }
    }
    begin=column_ends[j];
  }
}

/* EngineData values. */
#define OMA_VTYPE_WRITING_DIRECTION 2
#define OMA_VTYPE_PROCESSION 1
#define OMA_VTYPE_BASELINE_UPRIGHT 1
#define OMA_VTYPE_BASELINE_ROTATED 2

/* Rewrite the /Rendered block of an EngineData text written for horizontal
 * type: /WritingDirection 0 -> 2 and /Procession 0 -> 1 after /Rendered.
 * Returns the number of values changed (3 for one shape), or -1 if there is
 * no /Rendered. Tokens are matched whole; strings are not looked into
 * because the /Rendered block holds none. */
/* memmem: EngineData holds NUL bytes inside its UTF-16 strings. */
static inline gssize
oma_vtype_find(const char *hay,gsize size,gsize from,const char *needle)
{
  const gsize n=strlen(needle);
  for(gsize i=from;i+n<=size;i++)if(hay[i]==needle[0] && !memcmp(hay+i,needle,n))return (gssize)i;
  return -1;
}

static inline int
oma_vtype_engine_rendered(GString *engine)
{
  const gssize rendered=oma_vtype_find(engine->str,engine->len,0,"/Rendered");
  if(rendered<0)return -1;
  gsize at=(gsize)rendered;int changed=0;
  static const struct { const char *from,*to; } swaps[]={
    {"/WritingDirection 0","/WritingDirection 2"},{"/Procession 0","/Procession 1"}};
  while(at<engine->len) {
    gsize best=G_MAXSIZE;guint which=0;
    for(guint k=0;k<G_N_ELEMENTS(swaps);k++) {
      const gsize n=strlen(swaps[k].from);
      gssize hit=oma_vtype_find(engine->str,engine->len,at,swaps[k].from);
      /* whole token: "/Procession 0" must not match "/Procession 0.5" or 01 */
      while(hit>=0 && (gsize)hit+n<engine->len &&
          (g_ascii_isdigit(engine->str[hit+n]) || engine->str[hit+n]=='.'))
        hit=oma_vtype_find(engine->str,engine->len,(gsize)hit+1,swaps[k].from);
      if(hit>=0 && (gsize)hit<best){best=(gsize)hit;which=k;}
    }
    if(best==G_MAXSIZE)break;
    const gsize n=strlen(swaps[which].from);
    g_string_overwrite_len(engine,best,swaps[which].to,n);
    changed++;at=best+n;
  }
  return changed;
}

/* Insert the vertical flag into one Txt2 frame record as the reference editor and
 * OmaImage write it (" << /0 << ... /2 << [/0 1] /6 [...] ... >> ... >> >>"): the geometry
 * dictionary is the value of /2 inside the frame's /0 dictionary. The flag
 * goes after /0 1 when present (the reference editor’s key order), else first.
 * Returns FALSE if the geometry dictionary is not found or already has /1. */
static inline gboolean
oma_vtype_txt2_frame(GString *frame)
{
  int depth=0;gsize i=0;const gsize n=frame->len;const char *s=frame->str;
  while(i<n) {
    if(s[i]=='(') {           /* skip a literal string with escapes */
      int nest=1;i++;
      while(i<n && nest){if(s[i]=='\\')i++;else if(s[i]=='(')nest++;else if(s[i]==')')nest--;i++;}
      continue;
    }
    if(i+1<n && s[i]=='<' && s[i+1]=='<'){depth++;i+=2;continue;}
    if(i+1<n && s[i]=='>' && s[i+1]=='>'){depth--;i+=2;continue;}
    if(depth==2 && s[i]=='/' && i+2<n && s[i+1]=='2' && (s[i+2]==' ' || s[i+2]=='<')) {
      gsize j=i+2;
      while(j<n && s[j]==' ')j++;
      if(j+1>=n || s[j]!='<' || s[j+1]!='<')return FALSE;
      j+=2;
      /* already flagged? look for a /1 key at this dictionary's own level */
      int level=0;
      for(gsize q=j;q<n;q++) {
        if(s[q]=='(') {int nest=1;q++;while(q<n && nest){if(s[q]=='\\')q++;else if(s[q]=='(')nest++;else if(s[q]==')')nest--;q++;}q--;continue;}
        if(q+1<n && s[q]=='<' && s[q+1]=='<'){level++;q++;continue;}
        if(q+1<n && s[q]=='>' && s[q+1]=='>'){if(!level)break;level--;q++;continue;}
        if(s[q]=='[')level++;
        else if(s[q]==']')level--;
        else if(!level && s[q]=='/' && q+2<n && s[q+1]=='1' && (s[q+2]==' ' || s[q+2]=='<' || s[q+2]=='['))return FALSE;
      }
      gsize k=j;while(k<n && s[k]==' ')k++;
      if(k+4<n && !strncmp(s+k,"/0 ",3)) {
        gsize v=k+3;while(v<n && g_ascii_isdigit(s[v]))v++;
        g_string_insert(frame,v," /1 2");return TRUE;
      }
      g_string_insert(frame,j," /1 2");return TRUE;
    }
    i++;
  }
  return FALSE;
}
