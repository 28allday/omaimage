

#ifndef OMA_PSD_FRAME_STROKE_H
#define OMA_PSD_FRAME_STROKE_H

#include <glib.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

/* ------------------------------------------------------------------ */
/* descriptor reader (big-endian PSD action descriptors)          */

typedef struct OmaFsNode OmaFsNode;
struct OmaFsNode {
  gchar *key;        /* item key (string ID or 4-char code, spaces kept) */
  char type[5];      /* Objc VlLs doub UntF TEXT enum long comp bool ... */
  double num;        /* doub, UntF, long, comp, bool */
  gchar *str;        /* UntF unit, enum value, TEXT (UTF-8), Objc class */
  gchar *str2;       /* enum type */
  GPtrArray *kids;   /* Objc items, VlLs entries (key NULL) */
};

typedef struct { const guint8 *p; gsize n, o; int depth; gboolean bad; } OmaFsReader;

static inline void
oma_fs_node_free(OmaFsNode *node)
{
  if (!node) return;
  g_free(node->key); g_free(node->str); g_free(node->str2);
  if (node->kids) g_ptr_array_unref(node->kids);
  g_free(node);
}

static inline gboolean oma_fs_need(OmaFsReader *r, gsize k) { if (r->bad || r->o > r->n || r->n - r->o < k) { r->bad = TRUE; return FALSE; } return TRUE; }
static inline guint32 oma_fs_u32(OmaFsReader *r) { if (!oma_fs_need(r, 4)) return 0; const guint8 *q = r->p + r->o; r->o += 4; return (guint32)q[0] << 24 | (guint32)q[1] << 16 | (guint32)q[2] << 8 | q[3]; }
static inline guint64 oma_fs_u64(OmaFsReader *r) { guint64 hi = oma_fs_u32(r); return hi << 32 | oma_fs_u32(r); }
static inline double oma_fs_f64(OmaFsReader *r) { guint64 v = oma_fs_u64(r); double d; memcpy(&d, &v, 8); return d; }
static inline void oma_fs_skip(OmaFsReader *r, gsize k) { if (oma_fs_need(r, k)) r->o += k; }

static inline gchar *
oma_fs_key4(OmaFsReader *r)
{
  if (!oma_fs_need(r, 4)) return NULL;
  gchar *s = g_strndup((const gchar *)r->p + r->o, 4); r->o += 4; return s;
}

static inline gchar *
oma_fs_idkey(OmaFsReader *r)
{
  guint32 len = oma_fs_u32(r);
  if (r->bad) return NULL;
  if (len == 0) len = 4;
  if (len > 4096 || !oma_fs_need(r, len)) { r->bad = TRUE; return NULL; }
  gchar *s = g_strndup((const gchar *)r->p + r->o, len); r->o += len; return s;
}

static inline gchar *
oma_fs_ustr(OmaFsReader *r)
{
  guint32 len = oma_fs_u32(r);
  if (r->bad) return NULL;
  if (len > (1u << 20) || !oma_fs_need(r, (gsize)len * 2)) { r->bad = TRUE; return NULL; }
  gunichar2 *u = g_new0(gunichar2, (gsize)len + 1);
  for (guint32 i = 0; i < len; i++) u[i] = (gunichar2)(r->p[r->o + 2 * i] << 8 | r->p[r->o + 2 * i + 1]);
  r->o += (gsize)len * 2;
  glong n = len; while (n > 0 && u[n - 1] == 0) n--;
  gchar *s = g_utf16_to_utf8(u, n, NULL, NULL, NULL);
  g_free(u);
  return s ? s : g_strdup("");
}

static inline OmaFsNode *oma_fs_item(OmaFsReader *r, gchar *key);

static inline OmaFsNode *
oma_fs_desc(OmaFsReader *r, gchar *key)
{
  OmaFsNode *node = g_new0(OmaFsNode, 1);
  node->key = key; memcpy(node->type, "Objc", 5);
  node->kids = g_ptr_array_new_with_free_func((GDestroyNotify)oma_fs_node_free);
  if (++r->depth > 32) { r->bad = TRUE; r->depth--; return node; }
  g_free(oma_fs_ustr(r));
  node->str = oma_fs_idkey(r);
  guint32 count = oma_fs_u32(r);
  for (guint32 i = 0; i < count && !r->bad; i++) {
    gchar *k = oma_fs_idkey(r);
    if (r->bad) { g_free(k); break; }
    OmaFsNode *kid = oma_fs_item(r, k);
    if (kid) g_ptr_array_add(node->kids, kid);
  }
  r->depth--;
  return node;
}

static inline OmaFsNode *
oma_fs_item(OmaFsReader *r, gchar *key)
{
  gchar *t = oma_fs_key4(r);
  if (!t) { g_free(key); return NULL; }
  OmaFsNode *node;
  if (!strcmp(t, "Objc") || !strcmp(t, "GlbO")) {
    node = oma_fs_desc(r, key);
  } else {
    node = g_new0(OmaFsNode, 1);
    node->key = key; memcpy(node->type, t, 4);
    if (!strcmp(t, "VlLs")) {
      guint32 count = oma_fs_u32(r);
      node->kids = g_ptr_array_new_with_free_func((GDestroyNotify)oma_fs_node_free);
      if (++r->depth > 32) r->bad = TRUE;
      for (guint32 i = 0; i < count && !r->bad; i++) {
        OmaFsNode *kid = oma_fs_item(r, NULL);
        if (kid) g_ptr_array_add(node->kids, kid);
      }
      r->depth--;
    } else if (!strcmp(t, "doub")) node->num = oma_fs_f64(r);
    else if (!strcmp(t, "UntF")) { node->str = oma_fs_key4(r); node->num = oma_fs_f64(r); }
    else if (!strcmp(t, "UnFl")) {
      node->str = oma_fs_key4(r);
      guint32 c = oma_fs_u32(r);
      if (c > (1u << 20)) r->bad = TRUE;
      else { if (c) node->num = oma_fs_f64(r); if (c > 1) oma_fs_skip(r, (gsize)(c - 1) * 8); }
    }
    else if (!strcmp(t, "TEXT")) node->str = oma_fs_ustr(r);
    else if (!strcmp(t, "enum")) { node->str2 = oma_fs_idkey(r); node->str = oma_fs_idkey(r); }
    else if (!strcmp(t, "long")) node->num = (gint32)oma_fs_u32(r);
    else if (!strcmp(t, "comp")) node->num = (double)(gint64)oma_fs_u64(r);
    else if (!strcmp(t, "bool")) { if (oma_fs_need(r, 1)) node->num = r->p[r->o++] != 0; }
    else if (!strcmp(t, "type") || !strcmp(t, "GlbC")) { g_free(oma_fs_ustr(r)); node->str = oma_fs_idkey(r); }
    else if (!strcmp(t, "alis") || !strcmp(t, "tdta")) { guint32 len = oma_fs_u32(r); oma_fs_skip(r, len); }
    else if (!strcmp(t, "obj ")) {
      guint32 count = oma_fs_u32(r);
      for (guint32 i = 0; i < count && !r->bad; i++) {
        gchar *rt = oma_fs_key4(r);
        if (!rt) break;
        if (!strcmp(rt, "prop")) { g_free(oma_fs_ustr(r)); g_free(oma_fs_idkey(r)); g_free(oma_fs_idkey(r)); }
        else if (!strcmp(rt, "Clss")) { g_free(oma_fs_ustr(r)); g_free(oma_fs_idkey(r)); }
        else if (!strcmp(rt, "Enmr")) { g_free(oma_fs_ustr(r)); g_free(oma_fs_idkey(r)); g_free(oma_fs_idkey(r)); g_free(oma_fs_idkey(r)); }
        else if (!strcmp(rt, "rele")) { g_free(oma_fs_ustr(r)); g_free(oma_fs_idkey(r)); oma_fs_skip(r, 4); }
        else if (!strcmp(rt, "Idnt") || !strcmp(rt, "indx")) oma_fs_skip(r, 4);
        else if (!strcmp(rt, "name")) { g_free(oma_fs_ustr(r)); g_free(oma_fs_idkey(r)); g_free(oma_fs_ustr(r)); }
        else r->bad = TRUE;
        g_free(rt);
      }
    } else r->bad = TRUE; /* ObAr and unknown types do not occur in vstk/frgb */
  }
  g_free(t);
  return node;
}

/* A version-16 descriptor at data[0..len): the root Objc node, or NULL. */
static inline OmaFsNode *
oma_fs_parse_versioned(const guint8 *data, gsize len)
{
  OmaFsReader r = { data, len, 0, 0, FALSE };
  if (oma_fs_u32(&r) != 16) return NULL;
  OmaFsNode *root = oma_fs_desc(&r, NULL);
  if (r.bad) { oma_fs_node_free(root); return NULL; }
  return root;
}

static inline const OmaFsNode *
oma_fs_get(const OmaFsNode *node, const char *key)
{
  if (!node || !node->kids) return NULL;
  for (guint i = 0; i < node->kids->len; i++) {
    const OmaFsNode *k = g_ptr_array_index(node->kids, i);
    if (k->key && !strcmp(k->key, key)) return k;
  }
  return NULL;
}

static inline double
oma_fs_num(const OmaFsNode *node, const char *key, double fallback)
{
  const OmaFsNode *k = oma_fs_get(node, key);
  if (!k) return fallback;
  if (!strcmp(k->type, "doub") || !strcmp(k->type, "UntF") || !strcmp(k->type, "long")
      || !strcmp(k->type, "comp") || !strcmp(k->type, "bool") || !strcmp(k->type, "UnFl"))
    return k->num;
  return fallback;
}

static inline const char *
oma_fs_enum(const OmaFsNode *node, const char *key)
{
  const OmaFsNode *k = oma_fs_get(node, key);
  return k && !strcmp(k->type, "enum") ? k->str : NULL;
}

/* ------------------------------------------------------------------ */
/* parsed stroke, outline and frame                                    */

typedef enum { OMA_FS_ALIGN_INSIDE, OMA_FS_ALIGN_CENTER, OMA_FS_ALIGN_OUTSIDE } OmaFsAlign;
typedef enum { OMA_FS_CAP_BUTT, OMA_FS_CAP_ROUND, OMA_FS_CAP_SQUARE } OmaFsCap;
typedef enum { OMA_FS_JOIN_MITER, OMA_FS_JOIN_ROUND, OMA_FS_JOIN_BEVEL } OmaFsJoin;
typedef enum {
  OMA_FS_CONTENT_SOLID,      /* solidColorLayer with an RGB colour: rendered */
  OMA_FS_CONTENT_GRADIENT,   /* gradientLayer: PSD draws it; not supported here */
  OMA_FS_CONTENT_PATTERN,    /* patternLayer: not supported here */
  OMA_FS_CONTENT_OTHER       /* missing, or a colour that is not RGB */
} OmaFsContent;

#define OMA_FS_MAX_DASH 32

typedef struct {
  gboolean present;          /* a vstk block was found and parsed */
  gboolean enabled;          /* strokeEnabled */
  gboolean fill_enabled;     /* fillEnabled (no effect on frames) */
  double width;              /* stroke width in document pixels */
  double width_value;        /* strokeStyleLineWidth as stored */
  char width_unit[5];        /* "#Pxl" "#Pnt" "#Mlm" ... */
  double dash_offset;        /* document pixels */
  double miter_limit;
  OmaFsCap cap;
  OmaFsJoin join;
  OmaFsAlign align;
  gboolean scale_lock, stroke_adjust;   /* stored; no measurable effect */
  double dash[OMA_FS_MAX_DASH];         /* in units of the width */
  guint n_dash;
  char blend_mode[32];       /* stored string ID; IGNORED by the reference editor for frames */
  double opacity;            /* stored 0..1;       IGNORED by the reference editor for frames */
  OmaFsContent content;
  double rgb[3];             /* 0..1, solid content */
  double resolution;         /* strokeStyleResolution as stored */
} OmaFrameStroke;

typedef struct { double x, y; } OmaFsPt;
typedef struct { OmaFsPt in, anchor, out; } OmaFsKnot;  /* in: handle before, out: after */

typedef enum { OMA_FS_OP_XOR = 0, OMA_FS_OP_ADD = 1, OMA_FS_OP_SUBTRACT = 2, OMA_FS_OP_INTERSECT = 3 } OmaFsOp;

typedef struct {
  OmaFsKnot *knots;
  guint n;
  gboolean closed;
  gboolean starts_component; /* first subpath of a shape component */
  OmaFsOp op;                /* the component's operation */
} OmaFsSubpath;

typedef struct {
  OmaFsSubpath *subs;
  guint n_subs;
  gboolean initial_fill;     /* vsms/vmsk "initial fill" record: start from all-filled */
  guint n_components;
} OmaFsPath;

typedef struct {
  gboolean is_frame;         /* frgb present: PSD draws the stroke */
  int type;                  /* framedGroupType (1/2 rect, 3 ellipse, 4 path) */
  double rect[4];            /* framedGroupRect top, left, bottom, right */
  double path_resolution;    /* framedGroupPathResolution */
  char path_source[5];       /* "frgb" "rect" "elps" "vsms" "vmsk" or "" */
} OmaFrameInfo;

static inline void
oma_fs_path_clear(OmaFsPath *path)
{
  if (!path) return;
  for (guint i = 0; i < path->n_subs; i++) g_free(path->subs[i].knots);
  g_free(path->subs);
  memset(path, 0, sizeof *path);
}

static inline OmaFsSubpath *
oma_fs_path_add(OmaFsPath *path, guint n, gboolean closed, gboolean starts_component, OmaFsOp op)
{
  path->subs = g_renew(OmaFsSubpath, path->subs, path->n_subs + 1);
  OmaFsSubpath *sp = &path->subs[path->n_subs++];
  sp->knots = g_new0(OmaFsKnot, n ? n : 1);
  sp->n = n; sp->closed = closed; sp->starts_component = starts_component; sp->op = op;
  if (starts_component) path->n_components++;
  return sp;
}

static inline double
oma_fs_units_to_px(double v, const char *unit, double res)
{
  if (!unit) return v;
  if (!strcmp(unit, "#Pnt")) return v * res / 72.0;
  if (!strcmp(unit, "#Mlm")) return v * res / 25.4;
  if (!strcmp(unit, "#Rlt")) return v * res / 72.0;   /* "relative" points */
  return v;  /* #Pxl and anything else */
}

static inline gboolean
oma_fs_parse_vstk(const guint8 *body, gsize len, double doc_res, OmaFrameStroke *st)
{
  memset(st, 0, sizeof *st);
  st->miter_limit = 100.0; st->opacity = 1.0; st->align = OMA_FS_ALIGN_INSIDE;
  st->content = OMA_FS_CONTENT_OTHER; g_strlcpy(st->blend_mode, "normal", sizeof st->blend_mode);
  OmaFsNode *d = oma_fs_parse_versioned(body, len);
  if (!d) return FALSE;
  st->present = TRUE;
  st->enabled = oma_fs_num(d, "strokeEnabled", 0) != 0;
  st->fill_enabled = oma_fs_num(d, "fillEnabled", 1) != 0;
  st->resolution = oma_fs_num(d, "strokeStyleResolution", doc_res);
  const OmaFsNode *w = oma_fs_get(d, "strokeStyleLineWidth");
  st->width_value = w ? w->num : 0;
  g_strlcpy(st->width_unit, w && w->str ? w->str : "#Pxl", sizeof st->width_unit);
  st->width = oma_fs_units_to_px(st->width_value, st->width_unit, doc_res);
  const OmaFsNode *o = oma_fs_get(d, "strokeStyleLineDashOffset");
  st->dash_offset = o ? oma_fs_units_to_px(o->num, o->str ? o->str : "#Pnt", doc_res) : 0;
  st->miter_limit = oma_fs_num(d, "strokeStyleMiterLimit", 100.0);
  const char *e = oma_fs_enum(d, "strokeStyleLineCapType");
  st->cap = e && !strcmp(e, "strokeStyleRoundCap") ? OMA_FS_CAP_ROUND
          : e && !strcmp(e, "strokeStyleSquareCap") ? OMA_FS_CAP_SQUARE : OMA_FS_CAP_BUTT;
  e = oma_fs_enum(d, "strokeStyleLineJoinType");
  st->join = e && !strcmp(e, "strokeStyleRoundJoin") ? OMA_FS_JOIN_ROUND
           : e && !strcmp(e, "strokeStyleBevelJoin") ? OMA_FS_JOIN_BEVEL : OMA_FS_JOIN_MITER;
  e = oma_fs_enum(d, "strokeStyleLineAlignment");
  st->align = e && !strcmp(e, "strokeStyleAlignCenter") ? OMA_FS_ALIGN_CENTER
            : e && !strcmp(e, "strokeStyleAlignOutside") ? OMA_FS_ALIGN_OUTSIDE : OMA_FS_ALIGN_INSIDE;
  st->scale_lock = oma_fs_num(d, "strokeStyleScaleLock", 0) != 0;
  st->stroke_adjust = oma_fs_num(d, "strokeStyleStrokeAdjust", 0) != 0;
  const OmaFsNode *ds = oma_fs_get(d, "strokeStyleLineDashSet");
  if (ds && ds->kids)
    for (guint i = 0; i < ds->kids->len && st->n_dash < OMA_FS_MAX_DASH; i++) {
      const OmaFsNode *k = g_ptr_array_index(ds->kids, i);
      st->dash[st->n_dash++] = MAX(0.0, k->num);
    }
  e = oma_fs_enum(d, "strokeStyleBlendMode");
  if (e) g_strlcpy(st->blend_mode, e, sizeof st->blend_mode);
  st->opacity = CLAMP(oma_fs_num(d, "strokeStyleOpacity", 100.0) / 100.0, 0.0, 1.0);
  const OmaFsNode *c = oma_fs_get(d, "strokeStyleContent");
  if (c && c->str) {
    if (!strcmp(c->str, "solidColorLayer")) {
      const OmaFsNode *clr = oma_fs_get(c, "Clr ");
      if (clr && clr->str && !strcmp(clr->str, "RGBC")) {
        st->content = OMA_FS_CONTENT_SOLID;
        st->rgb[0] = CLAMP(oma_fs_num(clr, "Rd  ", 0) / 255.0, 0.0, 1.0);
        st->rgb[1] = CLAMP(oma_fs_num(clr, "Grn ", 0) / 255.0, 0.0, 1.0);
        st->rgb[2] = CLAMP(oma_fs_num(clr, "Bl  ", 0) / 255.0, 0.0, 1.0);
      }
    } else if (!strcmp(c->str, "gradientLayer")) st->content = OMA_FS_CONTENT_GRADIENT;
    else if (!strcmp(c->str, "patternLayer")) st->content = OMA_FS_CONTENT_PATTERN;
  }
  oma_fs_node_free(d);
  return TRUE;
}

static inline double
oma_fs_fixed824(const guint8 *p)
{
  gint32 v = (gint32)((guint32)p[0] << 24 | (guint32)p[1] << 16 | (guint32)p[2] << 8 | p[3]);
  return v / 16777216.0;
}

/* vsms/vmsk body: version, flags, then 26-byte path records with 8.24
 * fractions of the document height (first) and width. */
static inline gboolean
oma_fs_parse_vector_mask(const guint8 *body, gsize len, double doc_w, double doc_h, OmaFsPath *path)
{
  if (len < 8) return FALSE;
  gsize pos = 8;
  OmaFsSubpath *cur = NULL; guint want = 0, have = 0;
  while (pos + 26 <= len) {
    const guint8 *r = body + pos; pos += 26;
    const guint sel = (guint)r[0] << 8 | r[1];
    if (sel == 0 || sel == 3) {
      want = (guint)r[2] << 8 | r[3];
      const guint op = (guint)r[4] << 8 | r[5];
      if (want > 1000000) return FALSE;
      /* op 0xFFFF continues the previous component; legacy files (no op)
       * write 0 there: treat as a new component that adds */
      const gboolean cont = op == 0xFFFF && path->n_subs > 0;
      OmaFsOp o = op <= 3 ? (OmaFsOp)op : OMA_FS_OP_ADD;
      if (cont) o = path->subs[path->n_subs - 1].op;
      if (cur) cur->n = have;            /* a short subpath keeps the knots it has */
      cur = oma_fs_path_add(path, want, sel == 0, !cont, o);
      have = 0;
    } else if (sel == 1 || sel == 2 || sel == 4 || sel == 5) {
      if (!cur || have >= want) continue;
      OmaFsKnot *k = &cur->knots[have++];
      k->in.y = oma_fs_fixed824(r + 2) * doc_h;     k->in.x = oma_fs_fixed824(r + 6) * doc_w;
      k->anchor.y = oma_fs_fixed824(r + 10) * doc_h; k->anchor.x = oma_fs_fixed824(r + 14) * doc_w;
      k->out.y = oma_fs_fixed824(r + 18) * doc_h;   k->out.x = oma_fs_fixed824(r + 22) * doc_w;
    } else if (sel == 8) {
      path->initial_fill = ((guint)r[2] << 8 | r[3]) == 1;
    }
  }
  if (cur) cur->n = have;
  return path->n_subs > 0;
}

static inline OmaFsPt
oma_fs_pnt(const OmaFsNode *p, OmaFsPt fallback)
{
  if (!p) return fallback;
  const OmaFsNode *h = oma_fs_get(p, "Hrzn"), *v = oma_fs_get(p, "Vrtc");
  if (!h || !v) return fallback;
  OmaFsPt r = { h->num, v->num };
  return r;
}

static inline OmaFsOp
oma_fs_shape_op(const char *e)
{
  if (!e) return OMA_FS_OP_ADD;
  if (!strcmp(e, "SbtF") || !strcmp(e, "subtract") || !strcmp(e, "Sbtr")) return OMA_FS_OP_SUBTRACT;
  if (!strcmp(e, "Intr") || !strcmp(e, "IntW") || !strcmp(e, "intersect")) return OMA_FS_OP_INTERSECT;
  if (!strcmp(e, "Xor ") || !strcmp(e, "xor")) return OMA_FS_OP_XOR;
  return OMA_FS_OP_ADD;
}

/* frgb framedGroupPath (document pixels) */
static inline gboolean
oma_fs_parse_frgb_path(const OmaFsNode *fp, OmaFsPath *path)
{
  const OmaFsNode *comps = oma_fs_get(fp, "pathComponents");
  if (!comps || !comps->kids) return FALSE;
  for (guint c = 0; c < comps->kids->len; c++) {
    const OmaFsNode *comp = g_ptr_array_index(comps->kids, c);
    const OmaFsOp op = oma_fs_shape_op(oma_fs_enum(comp, "shapeOperation"));
    const OmaFsNode *subs = oma_fs_get(comp, "SbpL");
    if (!subs || !subs->kids) continue;
    for (guint s = 0; s < subs->kids->len; s++) {
      const OmaFsNode *sub = g_ptr_array_index(subs->kids, s);
      const OmaFsNode *pts = oma_fs_get(sub, "Pts ");
      if (!pts || !pts->kids || !pts->kids->len) continue;
      OmaFsSubpath *sp = oma_fs_path_add(path, pts->kids->len, oma_fs_num(sub, "Clsp", 1) != 0, s == 0, op);
      for (guint i = 0; i < pts->kids->len; i++) {
        const OmaFsNode *pt = g_ptr_array_index(pts->kids, i);
        OmaFsPt zero = { 0, 0 };
        OmaFsPt a = oma_fs_pnt(oma_fs_get(pt, "Anch"), zero);
        sp->knots[i].anchor = a;
        sp->knots[i].out = oma_fs_pnt(oma_fs_get(pt, "Fwd "), a);
        sp->knots[i].in = oma_fs_pnt(oma_fs_get(pt, "Bwd "), a);
      }
    }
  }
  return path->n_subs > 0;
}

#define OMA_FS_KAPPA 0.5522847498307936  /* the reference editor’s ellipse handles */

static inline void
oma_fs_path_rect(OmaFsPath *path, double t, double l, double b, double r)
{
  OmaFsSubpath *sp = oma_fs_path_add(path, 4, TRUE, TRUE, OMA_FS_OP_ADD);
  const OmaFsPt p[4] = { { l, t }, { r, t }, { r, b }, { l, b } };
  for (int i = 0; i < 4; i++) sp->knots[i].in = sp->knots[i].anchor = sp->knots[i].out = p[i];
}

/* top, right, bottom, left: the order The reference writer writes for ellipses */
static inline void
oma_fs_path_ellipse(OmaFsPath *path, double t, double l, double b, double r)
{
  OmaFsSubpath *sp = oma_fs_path_add(path, 4, TRUE, TRUE, OMA_FS_OP_ADD);
  const double cx = (l + r) / 2, cy = (t + b) / 2, rx = (r - l) / 2, ry = (b - t) / 2;
  const double kx = OMA_FS_KAPPA * rx, ky = OMA_FS_KAPPA * ry;
  OmaFsKnot k[4] = {
    { { cx - kx, t }, { cx, t }, { cx + kx, t } },
    { { r, cy - ky }, { r, cy }, { r, cy + ky } },
    { { cx + kx, b }, { cx, b }, { cx - kx, b } },
    { { l, cy + ky }, { l, cy }, { l, cy - ky } },
  };
  memcpy(sp->knots, k, sizeof k);
}

/* Parse the vector-source blob. Returns FALSE only when the blob is
 * malformed; check frame->is_frame, stroke->present and stroke->enabled. */
static inline gboolean
oma_frame_stroke_parse(const guint8 *blob, gsize len, double doc_w, double doc_h, double doc_res,
                       OmaFrameStroke *stroke, OmaFsPath *path, OmaFrameInfo *frame, GError **error)
{
  memset(stroke, 0, sizeof *stroke); memset(path, 0, sizeof *path); memset(frame, 0, sizeof *frame);
  stroke->miter_limit = 100; stroke->opacity = 1;
  if (doc_res <= 0) doc_res = 72;
  const guint8 *vstk = NULL, *vsms = NULL, *vmsk = NULL, *frgb = NULL;
  gsize nvstk = 0, nvsms = 0, nvmsk = 0, nfrgb = 0;
  for (gsize pos = 0; pos < len;) {
    if (len - pos < 12 || memcmp(blob + pos, "8BIM", 4)) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "frame stroke: bad block at %" G_GSIZE_FORMAT, pos);
      return FALSE;
    }
    const guint8 *k = blob + pos + 4;
    const guint32 n = (guint32)blob[pos + 8] << 24 | (guint32)blob[pos + 9] << 16 | (guint32)blob[pos + 10] << 8 | blob[pos + 11];
    if ((guint64)n > len - pos - 12) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "frame stroke: truncated block");
      return FALSE;
    }
    const guint8 *b = blob + pos + 12;
    if (!memcmp(k, "vstk", 4)) { vstk = b; nvstk = n; }
    else if (!memcmp(k, "vsms", 4)) { vsms = b; nvsms = n; }
    else if (!memcmp(k, "vmsk", 4)) { vmsk = b; nvmsk = n; }
    else if (!memcmp(k, "frgb", 4)) { frgb = b; nfrgb = n; }
    pos += 12 + (gsize)n + (n & 1);
  }
  if (vstk && !oma_fs_parse_vstk(vstk, nvstk, doc_res, stroke)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "frame stroke: vstk descriptor unreadable");
    return FALSE;
  }
  if (frgb) {
    OmaFsNode *f = oma_fs_parse_versioned(frgb, nfrgb);
    if (!f) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "frame stroke: frgb descriptor unreadable");
      return FALSE;
    }
    frame->is_frame = TRUE;
    frame->type = (int)oma_fs_num(f, "framedGroupType", 1);   /* missing reads back as 1 */
    if (frame->type <= 0 || frame->type >= 5) frame->type = 4;
    frame->path_resolution = oma_fs_num(f, "framedGroupPathResolution", doc_res);
    const OmaFsNode *rc = oma_fs_get(f, "framedGroupRect");
    gboolean have_rect = rc != NULL;
    if (rc) {
      frame->rect[0] = oma_fs_num(rc, "Top ", 0); frame->rect[1] = oma_fs_num(rc, "Left", 0);
      frame->rect[2] = oma_fs_num(rc, "Btom", 0); frame->rect[3] = oma_fs_num(rc, "Rght", 0);
    }
    if ((frame->type == 1 || frame->type == 2) && have_rect) {
      oma_fs_path_rect(path, frame->rect[0], frame->rect[1], frame->rect[2], frame->rect[3]);
      g_strlcpy(frame->path_source, "rect", sizeof frame->path_source);
    } else if (frame->type == 3 && have_rect) {
      oma_fs_path_ellipse(path, frame->rect[0], frame->rect[1], frame->rect[2], frame->rect[3]);
      g_strlcpy(frame->path_source, "elps", sizeof frame->path_source);
    } else {
      const OmaFsNode *fp = oma_fs_get(f, "framedGroupPath");
      if (fp && oma_fs_parse_frgb_path(fp, path)) g_strlcpy(frame->path_source, "frgb", sizeof frame->path_source);
      else oma_fs_path_clear(path);
    }
    oma_fs_node_free(f);
  }
  if (path->n_subs == 0) {
    if (vsms && oma_fs_parse_vector_mask(vsms, nvsms, doc_w, doc_h, path)) g_strlcpy(frame->path_source, "vsms", sizeof frame->path_source);
    else { oma_fs_path_clear(path); if (vmsk && oma_fs_parse_vector_mask(vmsk, nvmsk, doc_w, doc_h, path)) g_strlcpy(frame->path_source, "vmsk", sizeof frame->path_source); }
  }
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* flattening                                                          */

#define OMA_FS_FLAT_TOL 0.05

typedef struct {
  OmaFsPt *p; guint n; guint *anchor_index; guint n_anchors;
  OmaFsPt *tin, *tout;  /* unit tangents of the curve at anchors (joins), else zero */
} OmaFsPoly;

static inline OmaFsPt
oma_fs_unit_dir(double dx, double dy)
{
  const double l = hypot(dx, dy);
  OmaFsPt r = { 0, 0 };
  if (l > 1e-9) { r.x = dx / l; r.y = dy / l; }
  return r;
}

/* tangent directions of a cubic at its start and end */
static inline OmaFsPt
oma_fs_tan_start(OmaFsPt a, OmaFsPt b, OmaFsPt c, OmaFsPt d)
{
  OmaFsPt t = oma_fs_unit_dir(b.x - a.x, b.y - a.y);
  if (t.x == 0 && t.y == 0) t = oma_fs_unit_dir(c.x - a.x, c.y - a.y);
  if (t.x == 0 && t.y == 0) t = oma_fs_unit_dir(d.x - a.x, d.y - a.y);
  return t;
}

static inline guint
oma_fs_cubic_steps(OmaFsPt a, OmaFsPt b, OmaFsPt c, OmaFsPt d)
{
  const double ax = a.x - 2 * b.x + c.x, ay = a.y - 2 * b.y + c.y;
  const double bx = b.x - 2 * c.x + d.x, by = b.y - 2 * c.y + d.y;
  const double dd = MAX(hypot(ax, ay), hypot(bx, by));
  if (dd <= 1e-12) return 1;
  const double n = sqrt(0.75 * dd / OMA_FS_FLAT_TOL);
  if (n <= 1) return 1;
  guint k = (guint)ceil(log2(n) - 1e-12);
  if (k > 12) k = 12;
  return 1u << k;
}

static inline void
oma_fs_poly_push(GArray *pts, double x, double y)
{
  if (pts->len) {
    const OmaFsPt *l = &g_array_index(pts, OmaFsPt, pts->len - 1);
    if (fabs(l->x - x) < 1e-9 && fabs(l->y - y) < 1e-9) return;
  }
  OmaFsPt p = { x, y };
  g_array_append_val(pts, p);
}

/* Closed or open polyline of one subpath; anchor_index[i] = polyline index of knot i. */
static inline OmaFsPoly
oma_fs_flatten(const OmaFsSubpath *sp)
{
  OmaFsPoly poly = { 0 };
  if (sp->n == 0) return poly;
  GArray *pts = g_array_new(FALSE, FALSE, sizeof(OmaFsPt));
  poly.anchor_index = g_new0(guint, sp->n);
  poly.n_anchors = sp->n;
  oma_fs_poly_push(pts, sp->knots[0].anchor.x, sp->knots[0].anchor.y);
  const guint segs = sp->closed ? sp->n : sp->n - 1;
  for (guint i = 0; i < segs; i++) {
    const OmaFsKnot *ka = &sp->knots[i], *kb = &sp->knots[(i + 1) % sp->n];
    const OmaFsPt a = ka->anchor, b = ka->out, c = kb->in, d = kb->anchor;
    const guint n = oma_fs_cubic_steps(a, b, c, d);
    for (guint j = 1; j <= n; j++) {
      const double t = (double)j / n, u = 1 - t;
      const double w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
      oma_fs_poly_push(pts, w0 * a.x + w1 * b.x + w2 * c.x + w3 * d.x, w0 * a.y + w1 * b.y + w2 * c.y + w3 * d.y);
    }
    if (i + 1 < sp->n) poly.anchor_index[i + 1] = pts->len - 1;
  }
  if (sp->closed && pts->len > 1) {
    const OmaFsPt *f = &g_array_index(pts, OmaFsPt, 0), *l = &g_array_index(pts, OmaFsPt, pts->len - 1);
    if (fabs(f->x - l->x) < 1e-9 && fabs(f->y - l->y) < 1e-9) g_array_set_size(pts, pts->len - 1);
  }
  poly.n = pts->len;
  for (guint i = 0; i < sp->n; i++) if (poly.anchor_index[i] >= poly.n) poly.anchor_index[i] = 0;
  poly.p = (OmaFsPt *)g_array_free(pts, FALSE);
  poly.tin = g_new0(OmaFsPt, poly.n ? poly.n : 1);
  poly.tout = g_new0(OmaFsPt, poly.n ? poly.n : 1);
  for (guint i = 0; i < segs; i++) {
    const OmaFsKnot *ka = &sp->knots[i], *kb = &sp->knots[(i + 1) % sp->n];
    const guint ia = poly.anchor_index[i], ib = poly.anchor_index[(i + 1) % sp->n];
    if (ia == ib) continue;   /* zero-length segment */
    poly.tout[ia] = oma_fs_tan_start(ka->anchor, ka->out, kb->in, kb->anchor);
    const OmaFsPt te = oma_fs_tan_start(kb->anchor, kb->in, ka->out, ka->anchor);
    poly.tin[ib].x = -te.x; poly.tin[ib].y = -te.y;
  }
  return poly;
}

static inline void
oma_fs_poly_clear(OmaFsPoly *p)
{
  g_free(p->p); g_free(p->anchor_index); g_free(p->tin); g_free(p->tout);
  memset(p, 0, sizeof *p);
}

static inline double
oma_fs_poly_area(const OmaFsPoly *p)
{
  double a = 0;
  for (guint i = 0; i < p->n; i++) {
    const OmaFsPt *u = &p->p[i], *v = &p->p[(i + 1) % p->n];
    a += u->x * v->y - v->x * u->y;
  }
  return a / 2;   /* > 0: clockwise on screen (y down) */
}

static inline gboolean
oma_fs_point_in_poly(double x, double y, const OmaFsPoly *p)
{
  gboolean c = FALSE;
  for (guint i = 0, j = p->n - 1; i < p->n; j = i++) {
    const OmaFsPt *a = &p->p[i], *b = &p->p[j];
    if ((a->y > y) != (b->y > y) && x < a->x + (y - a->y) * (b->x - a->x) / (b->y - a->y)) c = !c;
  }
  return c;
}

/* Rotate a closed polyline to start at vertex k, optionally reversing it. */
static inline void
oma_fs_poly_restart(OmaFsPoly *p, guint k, gboolean reverse)
{
  if (p->n < 2) return;
  OmaFsPt *q = g_new(OmaFsPt, p->n), *ti = g_new(OmaFsPt, p->n), *to = g_new(OmaFsPt, p->n);
  for (guint i = 0; i < p->n; i++) {
    const guint j = reverse ? (k + p->n - i) % p->n : (k + i) % p->n;
    q[i] = p->p[j];
    if (reverse) { ti[i].x = -p->tout[j].x; ti[i].y = -p->tout[j].y; to[i].x = -p->tin[j].x; to[i].y = -p->tin[j].y; }
    else { ti[i] = p->tin[j]; to[i] = p->tout[j]; }
  }
  g_free(p->p); p->p = q; g_free(p->tin); p->tin = ti; g_free(p->tout); p->tout = to;
}

/* ------------------------------------------------------------------ */
/* stroke outline: a union of consistently oriented convex polygons    */

typedef struct { double x0, y0, x1, y1; int dir; } OmaFsEdge;   /* y0 < y1 */

typedef struct { GArray *edges; double minx, miny, maxx, maxy; } OmaFsShape;

static inline void
oma_fs_shape_init(OmaFsShape *s)
{
  s->edges = g_array_new(FALSE, FALSE, sizeof(OmaFsEdge));
  s->minx = s->miny = G_MAXDOUBLE; s->maxx = s->maxy = -G_MAXDOUBLE;
}

static inline void
oma_fs_shape_edge(OmaFsShape *s, double x0, double y0, double x1, double y1)
{
  if (y0 == y1) return;
  OmaFsEdge e;
  if (y0 < y1) { e.x0 = x0; e.y0 = y0; e.x1 = x1; e.y1 = y1; e.dir = 1; }
  else { e.x0 = x1; e.y0 = y1; e.x1 = x0; e.y1 = y0; e.dir = -1; }
  g_array_append_val(s->edges, e);
  s->minx = MIN(s->minx, MIN(x0, x1)); s->maxx = MAX(s->maxx, MAX(x0, x1));
  s->miny = MIN(s->miny, MIN(y0, y1)); s->maxy = MAX(s->maxy, MAX(y0, y1));
}

/* Add a polygon; force_positive orients it so that unions add up. */
static inline void
oma_fs_shape_poly(OmaFsShape *s, const OmaFsPt *p, guint n, gboolean force_positive)
{
  if (n < 3) return;
  double a = 0;
  for (guint i = 0; i < n; i++) a += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
  const gboolean flip = force_positive && a < 0;
  for (guint i = 0; i < n; i++) {
    const OmaFsPt *u = &p[i], *v = &p[(i + 1) % n];
    if (flip) oma_fs_shape_edge(s, v->x, v->y, u->x, u->y);
    else oma_fs_shape_edge(s, u->x, u->y, v->x, v->y);
  }
}

static inline void
oma_fs_shape_disc(OmaFsShape *s, double cx, double cy, double r)
{
  if (r <= 0) return;
  const double tol = 0.002;
  guint n = (guint)ceil(G_PI / acos(MAX(-1.0, 1 - tol / r)));
  n = CLAMP(n, 8u, 4096u);
  OmaFsPt *p = g_new(OmaFsPt, n);
  for (guint i = 0; i < n; i++) { const double t = 2 * G_PI * i / n; p[i].x = cx + r * cos(t); p[i].y = cy + r * sin(t); }
  oma_fs_shape_poly(s, p, n, TRUE);
  g_free(p);
}

static inline void
oma_fs_shape_quad(OmaFsShape *s, OmaFsPt a, OmaFsPt b, double h)
{
  const double dx = b.x - a.x, dy = b.y - a.y, L = hypot(dx, dy);
  if (L <= 0) return;
  const double nx = -dy / L * h, ny = dx / L * h;
  OmaFsPt q[4] = { { a.x + nx, a.y + ny }, { b.x + nx, b.y + ny }, { b.x - nx, b.y - ny }, { a.x - nx, a.y - ny } };
  oma_fs_shape_poly(s, q, 4, TRUE);
}

/* Join at v between incoming direction (u0) and outgoing (u1), half width h. */
static inline void
oma_fs_shape_join(OmaFsShape *s, OmaFsPt v, double u0x, double u0y, double u1x, double u1y,
                  double h, OmaFsJoin join, double miter_limit)
{
  const double cr = u0x * u1y - u0y * u1x, dot = u0x * u1x + u0y * u1y;
  if (fabs(cr) < 1e-12 && dot > 0) return;           /* straight on */
  /* outer side: opposite to the turn */
  const double sg = cr > 0 ? -1 : 1;
  const double n0x = -u0y * sg, n0y = u0x * sg, n1x = -u1y * sg, n1y = u1x * sg;
  const OmaFsPt A = { v.x + n0x * h, v.y + n0y * h }, B = { v.x + n1x * h, v.y + n1y * h };
  if (join == OMA_FS_JOIN_ROUND) {
    double a0 = atan2(n0y, n0x), a1 = atan2(n1y, n1x), da = a1 - a0;
    while (da > G_PI) da -= 2 * G_PI;
    while (da < -G_PI) da += 2 * G_PI;
    const double tol = 0.002;
    guint n = (guint)ceil(fabs(da) / (2 * acos(MAX(-1.0, 1 - tol / MAX(h, 1e-9)))));
    n = CLAMP(n, 1u, 2048u);
    OmaFsPt *p = g_new(OmaFsPt, n + 2);
    p[0] = v;
    for (guint i = 0; i <= n; i++) { const double t = a0 + da * i / n; p[i + 1].x = v.x + h * cos(t); p[i + 1].y = v.y + h * sin(t); }
    oma_fs_shape_poly(s, p, n + 2, TRUE);
    g_free(p);
    return;
  }
  const double theta = acos(CLAMP(-dot, -1.0, 1.0));     /* interior angle between the segments */
  const double ratio = 1.0 / sin(MAX(theta, 1e-12) / 2);
  if (join == OMA_FS_JOIN_MITER && ratio <= miter_limit && fabs(cr) > 1e-12) {
    double bx = n0x + n1x, by = n0y + n1y; const double bl = hypot(bx, by);
    bx /= bl; by /= bl;
    const double m = h * ratio;
    OmaFsPt q[4] = { v, A, { v.x + bx * m, v.y + by * m }, B };
    oma_fs_shape_poly(s, q, 4, TRUE);
    return;
  }
  OmaFsPt q[3] = { v, A, B };
  oma_fs_shape_poly(s, q, 3, TRUE);
}

/* stroke parameters for geometry */
typedef struct {
  double h;            /* half width of the drawn band (w/2 centre, w inside/outside) */
  double cap_h;        /* half of the nominal width (caps) */
  double cap_shift;    /* round caps: centre offset along (-ty, tx) of the travel direction */
  OmaFsJoin join; OmaFsCap cap; double miter_limit;
} OmaFsGeom;

/* A cap at point p pointing along (ux, uy), away from the dash. */
static inline void
oma_fs_shape_cap(OmaFsShape *s, const OmaFsGeom *g, OmaFsPt p, double ux, double uy)
{
  if (g->cap == OMA_FS_CAP_SQUARE) {
    const OmaFsPt e = { p.x + ux * g->cap_h, p.y + uy * g->cap_h };
    oma_fs_shape_quad(s, p, e, g->h);
  } else if (g->cap == OMA_FS_CAP_ROUND) {
    oma_fs_shape_disc(s, p.x, p.y, g->cap_h);
  }
}

/* round cap with an offset centre (inside/outside) */
static inline void
oma_fs_shape_round_cap(OmaFsShape *s, const OmaFsGeom *g, OmaFsPt p, double tx, double ty)
{
  /* (tx, ty): travel direction; visible side normal = (-ty, tx) * sign(cap_shift) */
  const double nx = -ty, ny = tx;
  oma_fs_shape_disc(s, p.x + nx * g->cap_shift, p.y + ny * g->cap_shift, g->cap_h);
}

/* Emit an open polyline piece q[0..n) with caps; join_end: add the join at
 * the last point toward direction (ex, ey). */
static inline void
oma_fs_emit_piece(OmaFsShape *s, const OmaFsGeom *g, const OmaFsPt *q, guint n,
                  gboolean join_end, double ex, double ey)
{
  if (n == 0) return;
  /* direction at start and end */
  double sx = 0, sy = 0, tx = 0, ty = 0;
  for (guint i = 1; i < n; i++) { const double dx = q[i].x - q[0].x, dy = q[i].y - q[0].y, L = hypot(dx, dy); if (L > 1e-12) { sx = dx / L; sy = dy / L; break; } }
  for (guint i = n - 1; i > 0; i--) { const double dx = q[n - 1].x - q[i - 1].x, dy = q[n - 1].y - q[i - 1].y, L = hypot(dx, dy); if (L > 1e-12) { tx = dx / L; ty = dy / L; break; } }
  for (guint i = 0; i + 1 < n; i++) oma_fs_shape_quad(s, q[i], q[i + 1], g->h);
  for (guint i = 1; i + 1 < n; i++) {
    const double ax = q[i].x - q[i - 1].x, ay = q[i].y - q[i - 1].y, bx = q[i + 1].x - q[i].x, by = q[i + 1].y - q[i].y;
    const double la = hypot(ax, ay), lb = hypot(bx, by);
    if (la > 1e-12 && lb > 1e-12) oma_fs_shape_join(s, q[i], ax / la, ay / la, bx / lb, by / lb, g->h, g->join, g->miter_limit);
  }
  if (join_end && (tx != 0 || ty != 0)) oma_fs_shape_join(s, q[n - 1], tx, ty, ex, ey, g->h, g->join, g->miter_limit);
  if (g->cap == OMA_FS_CAP_BUTT) return;
  if (sx == 0 && sy == 0) { sx = ex; sy = ey; }       /* zero-length dash: use the path direction */
  if (tx == 0 && ty == 0) { tx = sx; ty = sy; }
  if (sx == 0 && sy == 0) return;
  if (g->cap == OMA_FS_CAP_ROUND) {
    oma_fs_shape_round_cap(s, g, q[0], sx, sy);
    oma_fs_shape_round_cap(s, g, q[n - 1], tx, ty);
  } else {
    oma_fs_shape_cap(s, g, q[0], -sx, -sy);
    if (!join_end) oma_fs_shape_cap(s, g, q[n - 1], tx, ty);
  }
}

/* Closed polyline without dashes: every segment and every join. */
static inline void
oma_fs_emit_closed(OmaFsShape *s, const OmaFsGeom *g, const OmaFsPoly *p)
{
  const guint n = p->n;
  if (n < 2) return;
  for (guint i = 0; i < n; i++) oma_fs_shape_quad(s, p->p[i], p->p[(i + 1) % n], g->h);
  for (guint i = 0; i < n; i++) {
    const OmaFsPt *a = &p->p[(i + n - 1) % n], *v = &p->p[i], *b = &p->p[(i + 1) % n];
    const double ax = v->x - a->x, ay = v->y - a->y, bx = b->x - v->x, by = b->y - v->y;
    const double la = hypot(ax, ay), lb = hypot(bx, by);
    if (la <= 1e-12 || lb <= 1e-12) continue;
    const OmaFsPt ti = p->tin ? p->tin[i] : (OmaFsPt){ 0, 0 }, to = p->tout ? p->tout[i] : (OmaFsPt){ 0, 0 };
    if ((ti.x != 0 || ti.y != 0) && (to.x != 0 || to.y != 0)) {
      /* an anchor: PSD joins the curve's tangents; the chord bevel fills the seam */
      oma_fs_shape_join(s, *v, ti.x, ti.y, to.x, to.y, g->h, g->join, g->miter_limit);
      oma_fs_shape_join(s, *v, ax / la, ay / la, bx / lb, by / lb, g->h, OMA_FS_JOIN_BEVEL, g->miter_limit);
    } else oma_fs_shape_join(s, *v, ax / la, ay / la, bx / lb, by / lb, g->h, g->join, g->miter_limit);
  }
}

/* Dash a closed (or open) polyline starting at its vertex 0. phase: pattern
 * position (px) at the start. pat/npat in px. through_start: a dash running
 * through the closing point is one dash (centre); otherwise (inside /
 * outside) the dashes are cut there, as on an open path. */
static inline void
oma_fs_emit_dashed(OmaFsShape *s, const OmaFsGeom *g, const OmaFsPoly *p, gboolean closed,
                   const double *pat, guint npat, double phase, gboolean through_start)
{
  const guint n = p->n;
  if (n < 2) return;
  double period = 0;
  for (guint i = 0; i < npat; i++) period += pat[i];
  if (period <= 1e-9) {          /* all-zero pattern: PSD draws nothing visible */
    return;
  }
  const guint nseg = closed ? n : n - 1;
  /* segment lengths and cumulative arc length */
  double *cum = g_new(double, nseg + 1);
  cum[0] = 0;
  for (guint i = 0; i < nseg; i++) {
    const OmaFsPt *a = &p->p[i], *b = &p->p[(i + 1) % n];
    cum[i + 1] = cum[i] + hypot(b->x - a->x, b->y - a->y);
  }
  const double L = cum[nseg];
  if (L <= 1e-12) { g_free(cum); return; }
  /* dash intervals [a, b] in arc length */
  GArray *iv = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  double pos = fmod(phase, period); if (pos < 0) pos += period;
  guint k = 0;
  if (pos > 0) while (pos >= pat[k]) { pos -= pat[k]; k = (k + 1) % npat; }
  /* now at index k with 'pos' consumed in that entry */
  double sarc = -pos;
  const double eps = 1e-9 * MAX(1.0, L);
  if (L / period > 1e6) { g_free(cum); g_array_free(iv, TRUE); return; }  /* absurd pattern */
  for (guint guard = 0; sarc <= L + eps && guard < 4000000; guard++) {
    const double len = pat[k];
    if (k % 2 == 0) {
      double iv2[2] = { sarc, sarc + len };
      /* on a closed path a dash starting at the end is the first one again */
      if (iv2[1] >= -eps && (closed ? iv2[0] < L - eps : iv2[0] <= L + eps)) g_array_append_val(iv, iv2);
    }
    sarc += len; k = (k + 1) % npat;
  }
  /* walk each interval */
  GArray *q = g_array_new(FALSE, FALSE, sizeof(OmaFsPt));
  const guint ni = iv->len;
  double (*ivs)[2] = (double (*)[2])iv->data;
  /* merging across the closing point: first interval starts <= 0 and last ends >= L */
  gboolean merge = closed && through_start && ni >= 2 && ivs[0][0] < eps && ivs[ni - 1][1] > L - eps && ivs[ni - 1][0] < L - eps && ivs[0][1] > eps;
  for (guint d = 0; d < ni; d++) {
    if (merge && d == 0) continue;
    double a = ivs[d][0], b = ivs[d][1];
    gboolean wrap = merge && d == ni - 1;
    double b2 = wrap ? ivs[0][1] : 0;
    if (a < 0) a = 0;
    if (!wrap && b > L) b = L;
    g_array_set_size(q, 0);
    /* locate start segment: largest i with cum[i] <= a */
    guint i = 0;
    while (i + 1 < nseg && cum[i + 1] <= a) i++;
    OmaFsPt pa;
    { const OmaFsPt *u = &p->p[i], *v = &p->p[(i + 1) % n]; const double sl = cum[i + 1] - cum[i];
      const double t = sl > 0 ? (a - cum[i]) / sl : 0; pa.x = u->x + (v->x - u->x) * t; pa.y = u->y + (v->y - u->y) * t; }
    g_array_append_val(q, pa);
    /* vertices strictly after a and up to b (vertex s == a excluded, s == b included) */
    double end = wrap ? L + b2 : b;
    guint seg = i;
    double base = 0;     /* arc offset for wrapped laps */
    gboolean join_end = FALSE; double ex = 0, ey = 0;
    for (guint guard = 0; guard < 4 * nseg + 8; guard++) {
      const double vs = base + cum[seg + 1];          /* arc length of vertex seg+1 */
      if (vs > end + eps) break;
      if (vs <= a + eps && base == 0) { seg++; if (seg >= nseg) { if (!closed) break; seg = 0; base += L; } continue; }
      const OmaFsPt *v = &p->p[(seg + 1) % n];
      if (fabs(vs - end) <= eps) {
        /* dash ends exactly on this vertex: draw the join toward the next segment */
        g_array_append_val(q, *v);
        guint nxt = seg + 1;
        if (nxt >= nseg) { if (closed && through_start) nxt = 0; else nxt = G_MAXUINT; }
        if (nxt != G_MAXUINT) {
          const OmaFsPt *w = &p->p[(nxt + 1) % n];
          const double dx = w->x - v->x, dy = w->y - v->y, l = hypot(dx, dy);
          if (l > 1e-12) { join_end = TRUE; ex = dx / l; ey = dy / l; }
        }
        seg = G_MAXUINT; break;
      }
      g_array_append_val(q, *v);
      seg++;
      if (seg >= nseg) { if (!closed) { seg = G_MAXUINT; break; } seg = 0; base += L; }
    }
    if (seg != G_MAXUINT) {
      /* end point inside segment seg */
      const double e2 = end - base;
      const OmaFsPt *u = &p->p[seg], *v = &p->p[(seg + 1) % n]; const double sl = cum[seg + 1] - cum[seg];
      const double t = sl > 0 ? CLAMP((e2 - cum[seg]) / sl, 0.0, 1.0) : 0;
      OmaFsPt pe = { u->x + (v->x - u->x) * t, u->y + (v->y - u->y) * t };
      g_array_append_val(q, pe);
    }
    if (q->len == 1 || (fabs(b - a) < eps && !wrap)) {
      /* zero-length dash: direction of the segment it lies on */
      const OmaFsPt *u = &p->p[i], *v = &p->p[(i + 1) % n];
      const double dx = v->x - u->x, dy = v->y - u->y, l = hypot(dx, dy);
      OmaFsPt only = g_array_index(q, OmaFsPt, 0);
      g_array_set_size(q, 1); g_array_index(q, OmaFsPt, 0) = only;
      oma_fs_emit_piece(s, g, &only, 1, FALSE, l > 0 ? dx / l : 1, l > 0 ? dy / l : 0);
      continue;
    }
    oma_fs_emit_piece(s, g, (const OmaFsPt *)q->data, q->len, join_end, ex, ey);
  }
  g_array_free(q, TRUE);
  g_array_free(iv, TRUE);
  g_free(cum);
}

/* ------------------------------------------------------------------ */
/* sampler: 17 x 15 points per pixel, nonzero, ties to below/right     */

#define OMA_FS_SX 17
#define OMA_FS_SY 15

typedef struct { const OmaFsEdge *e; guint n; guint next; GArray *active; } OmaFsScan;

static inline int oma_fs_edge_cmp(const void *a, const void *b)
{
  const double ya = ((const OmaFsEdge *)a)->y0, yb = ((const OmaFsEdge *)b)->y0;
  return ya < yb ? -1 : ya > yb ? 1 : 0;
}

/* sorts the edges by their top */
static inline void
oma_fs_scan_init(OmaFsScan *sc, GArray *edges)
{
  if (edges->len) qsort(edges->data, edges->len, sizeof(OmaFsEdge), oma_fs_edge_cmp);
  sc->e = (const OmaFsEdge *)edges->data; sc->n = edges->len;
  sc->next = 0;
  sc->active = g_array_new(FALSE, FALSE, sizeof(guint));
}

static inline void
oma_fs_scan_free(OmaFsScan *sc)
{
  g_array_free(sc->active, TRUE);
}

typedef struct { double x; int dir; } OmaFsCross;

static inline int oma_fs_cross_cmp(const void *a, const void *b)
{
  const double xa = ((const OmaFsCross *)a)->x, xb = ((const OmaFsCross *)b)->x;
  return xa < xb ? -1 : xa > xb ? 1 : 0;
}

/* Samples sit a hair above / left of their nominal place, so a sample
 * exactly on an edge belongs to the region below / right of it. */
#define OMA_FS_TIE 1e-6

/* Spans [a, b) of the nonzero region on sample row y (increasing calls). */
static inline void
oma_fs_scan_spans(OmaFsScan *sc, double y, GArray *cross, GArray *spans)
{
  g_array_set_size(spans, 0);
  /* edges active when y0 <= y < y1 */
  while (sc->next < sc->n && sc->e[sc->next].y0 <= y) { g_array_append_val(sc->active, sc->next); sc->next++; }
  g_array_set_size(cross, 0);
  for (guint i = 0; i < sc->active->len;) {
    const guint id = g_array_index(sc->active, guint, i);
    const OmaFsEdge *e = &sc->e[id];
    if (e->y1 <= y) { g_array_remove_index_fast(sc->active, i); continue; }
    if (e->y0 <= y && y < e->y1) {
      OmaFsCross c = { e->x0 + (y - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0), e->dir };
      g_array_append_val(cross, c);
    }
    i++;
  }
  if (!cross->len) return;
  qsort(cross->data, cross->len, sizeof(OmaFsCross), oma_fs_cross_cmp);
  int w = 0; double start = 0;
  for (guint i = 0; i < cross->len; i++) {
    const OmaFsCross *c = &g_array_index(cross, OmaFsCross, i);
    const int nw = w + c->dir;
    if (w == 0 && nw != 0) start = c->x;
    else if (w != 0 && nw == 0) { double sp[2] = { start, c->x }; if (sp[1] > sp[0]) g_array_append_val(spans, sp); }
    w = nw;
  }
}

/* boolean ops on sorted span lists */
static inline void
oma_fs_spans_op(const GArray *a, const GArray *b, OmaFsOp op, GArray *out)
{
  /* sweep over all boundaries */
  g_array_set_size(out, 0);
  guint i = 0, j = 0; gboolean ina = FALSE, inb = FALSE;
  const double (*A)[2] = (const double (*)[2])a->data, (*B)[2] = (const double (*)[2])b->data;
  double start = 0; gboolean inside = FALSE;
  while (TRUE) {
    double xa = G_MAXDOUBLE, xb = G_MAXDOUBLE;
    if (i < 2 * a->len) xa = A[i / 2][i % 2];
    if (j < 2 * b->len) xb = B[j / 2][j % 2];
    if (xa == G_MAXDOUBLE && xb == G_MAXDOUBLE) break;
    const double x = MIN(xa, xb);
    if (xa == x) { ina = !ina; i++; }
    if (xb == x) { inb = !inb; j++; }
    gboolean now;
    switch (op) {
    case OMA_FS_OP_ADD: now = ina || inb; break;
    case OMA_FS_OP_SUBTRACT: now = ina && !inb; break;
    case OMA_FS_OP_INTERSECT: now = ina && inb; break;
    default: now = ina != inb; break;
    }
    if (now && !inside) start = x;
    else if (!now && inside && x > start) { double sp[2] = { start, x }; g_array_append_val(out, sp); }
    inside = now;
  }
}

/* add the samples of spans [a, b) on one sample row to per-pixel counts */
static inline void
oma_fs_accumulate(const GArray *spans, int x0, int w, int *cnt, int *diff)
{
  for (guint i = 0; i < spans->len; i++) {
    const double *sp = &g_array_index(spans, double, 2 * i);
    /* sample g sits at x = (g + 0.5) / 17 - TIE; a <= x < b */
    double glo_d = ceil((sp[0] + OMA_FS_TIE) * OMA_FS_SX - 0.5), ghi_d = ceil((sp[1] + OMA_FS_TIE) * OMA_FS_SX - 0.5) - 1;
    const double lim_lo = (double)x0 * OMA_FS_SX, lim_hi = (double)(x0 + w) * OMA_FS_SX - 1;
    if (glo_d < lim_lo) glo_d = lim_lo;
    if (ghi_d > lim_hi) ghi_d = lim_hi;
    if (ghi_d < glo_d) continue;
    const gint64 glo = (gint64)glo_d - (gint64)x0 * OMA_FS_SX, ghi = (gint64)ghi_d - (gint64)x0 * OMA_FS_SX;
    const gint64 p0 = glo / OMA_FS_SX, p1 = ghi / OMA_FS_SX;
    if (p0 == p1) { cnt[p0] += (int)(ghi - glo + 1); continue; }
    cnt[p0] += (int)(OMA_FS_SX * (p0 + 1) - glo);
    cnt[p1] += (int)(ghi - OMA_FS_SX * p1 + 1);
    if (p1 > p0 + 1) { diff[p0 + 1] += OMA_FS_SX; diff[p1] -= OMA_FS_SX; }
  }
}

/* ------------------------------------------------------------------ */
/* building the stroke                                                 */

typedef struct {
  OmaFsShape stroke;
  OmaFsShape *fill;       /* one per component */
  OmaFsOp *fill_op;
  guint n_fill;
  gboolean initial_fill;
  OmaFsAlign align;
  double bounds[4];       /* x0 y0 x1 y1 of the visible stroke (conservative) */
} OmaFsBuilt;

static inline void
oma_fs_built_free(OmaFsBuilt *b)
{
  if (b->stroke.edges) g_array_free(b->stroke.edges, TRUE);
  for (guint i = 0; i < b->n_fill; i++) g_array_free(b->fill[i].edges, TRUE);
  g_free(b->fill); g_free(b->fill_op);
  memset(b, 0, sizeof *b);
}

static inline gboolean
oma_fs_build(const OmaFrameStroke *st, const OmaFsPath *path, OmaFsBuilt *out)
{
  memset(out, 0, sizeof *out);
  if (!st->present || !path->n_subs || !(st->width > 0)) return FALSE;
  const double w = st->width;
  OmaFsGeom g;
  g.join = st->join; g.cap = st->cap; g.miter_limit = st->miter_limit;
  g.cap_h = w / 2;
  g.h = st->align == OMA_FS_ALIGN_CENTER ? w / 2 : w;
  g.cap_shift = 0;
  out->align = st->align;
  oma_fs_shape_init(&out->stroke);

  OmaFsPoly *polys = g_new0(OmaFsPoly, path->n_subs);
  for (guint i = 0; i < path->n_subs; i++) polys[i] = oma_fs_flatten(&path->subs[i]);

  /* fill regions per component (for inside / outside) */
  if (st->align != OMA_FS_ALIGN_CENTER) {
    out->fill = g_new0(OmaFsShape, path->n_components ? path->n_components : 1);
    out->fill_op = g_new0(OmaFsOp, path->n_components ? path->n_components : 1);
    out->initial_fill = path->initial_fill;
    int c = -1;
    for (guint i = 0; i < path->n_subs; i++) {
      if (path->subs[i].starts_component || c < 0) {
        c++;
        if ((guint)c >= MAX(path->n_components, 1u)) break;
        oma_fs_shape_init(&out->fill[c]); out->fill_op[c] = path->subs[i].op; out->n_fill = c + 1;
      }
      if (polys[i].n >= 3) oma_fs_shape_poly(&out->fill[c], polys[i].p, polys[i].n, FALSE);
    }
  }

  const gboolean dashed = st->n_dash > 0;
  double pat[OMA_FS_MAX_DASH + 1]; guint npat = 0;
  if (dashed) {
    for (guint i = 0; i < st->n_dash; i++) pat[npat++] = st->dash[i] * w;
    if (npat % 2) { for (guint i = 0; i < st->n_dash; i++) if (npat < OMA_FS_MAX_DASH) pat[npat++] = st->dash[i] * w; }
  }
  double carry = st->dash_offset;
  for (guint i = 0; i < path->n_subs; i++) {
    OmaFsPoly *p = &polys[i];
    const OmaFsSubpath *sp = &path->subs[i];
    if (p->n < 2) continue;
    if (!dashed) {
      if (sp->closed) oma_fs_emit_closed(&out->stroke, &g, p);
      else oma_fs_emit_piece(&out->stroke, &g, p->p, p->n, FALSE, 0, 0);
      continue;
    }
    gboolean closed = sp->closed;
    if (st->align == OMA_FS_ALIGN_CENTER) {
      /* anchor 0, or the last anchor when the path has several components */
      guint k = path->n_components > 1 ? p->anchor_index[sp->n - 1] : 0;
      if (closed && k) oma_fs_poly_restart(p, k, FALSE);
      oma_fs_emit_dashed(&out->stroke, &g, p, closed, pat, npat, st->dash_offset, TRUE);
    } else {
      if (closed && p->n >= 3) {
        /* hole: inside an odd number of other contours */
        int depth = 0;
        for (guint j = 0; j < path->n_subs; j++)
          if (j != i && polys[j].n >= 3 && oma_fs_point_in_poly(p->p[0].x, p->p[0].y, &polys[j])) depth++;
        const gboolean hole = depth % 2 == 1;
        const double area = oma_fs_poly_area(p);
        const gboolean reverse = hole ? area > 0 : area < 0;
        /* start anchor: lowest (largest y, then x) for outer, highest (smallest y, then x) for holes */
        guint best = 0;
        for (guint a = 1; a < sp->n; a++) {
          const OmaFsPt *A = &sp->knots[a].anchor, *B = &sp->knots[best].anchor;
          const double dy = A->y - B->y;   /* equal within 1e-4 px: a tie */
          if (!hole ? (dy > 1e-4 || (fabs(dy) <= 1e-4 && A->x > B->x)) : (dy < -1e-4 || (fabs(dy) <= 1e-4 && A->x < B->x))) best = a;
        }
        oma_fs_poly_restart(p, p->anchor_index[best], reverse);
      }
      /* the band is on the right of travel for a clockwise outer contour
       * (inside) — round caps sit on the band centre */
      g.cap_shift = 0;
      OmaFsGeom g2 = g;
      const double area2 = closed && p->n >= 3 ? oma_fs_poly_area(p) : 1;
      /* (-ty, tx) points into a clockwise (area > 0, y down) contour:
       * round caps sit on the visible band, w/2 from the path */
      const double sgn = area2 > 0 ? 1 : -1;
      g2.cap_shift = (st->align == OMA_FS_ALIGN_INSIDE ? w / 2 : -w / 2) * sgn;
      oma_fs_emit_dashed(&out->stroke, &g2, p, closed, pat, npat, carry, FALSE);
      double L = 0;
      for (guint j = 0; j + 1 < p->n + (closed ? 1u : 0u); j++) { const OmaFsPt *a = &p->p[j], *b = &p->p[(j + 1) % p->n]; L += hypot(b->x - a->x, b->y - a->y); }
      carry += L;
    }
  }
  for (guint i = 0; i < path->n_subs; i++) oma_fs_poly_clear(&polys[i]);
  g_free(polys);
  if (!out->stroke.edges->len) return FALSE;
  out->bounds[0] = out->stroke.minx; out->bounds[1] = out->stroke.miny;
  out->bounds[2] = out->stroke.maxx; out->bounds[3] = out->stroke.maxy;
  return TRUE;
}

/* Integer bounds (x, y, w, h) containing every pixel the stroke can touch. */
static inline gboolean
oma_frame_stroke_bounds(const OmaFrameStroke *st, const OmaFsPath *path, int rect[4])
{
  OmaFsBuilt b;
  memset(rect, 0, 4 * sizeof(int));
  if (!oma_fs_build(st, path, &b)) { oma_fs_built_free(&b); return FALSE; }
  const int x0 = (int)floor(b.bounds[0]) - 1, y0 = (int)floor(b.bounds[1]) - 1;
  const int x1 = (int)ceil(b.bounds[2]) + 1, y1 = (int)ceil(b.bounds[3]) + 1;
  rect[0] = x0; rect[1] = y0; rect[2] = x1 - x0; rect[3] = y1 - y0;
  oma_fs_built_free(&b);
  return TRUE;
}

/* 8-bit coverage (number of covered samples, 0..255) for the document
 * pixel rectangle (x, y, w, h); cov row stride in bytes. */
static inline gboolean
oma_frame_stroke_coverage(const OmaFrameStroke *st, const OmaFsPath *path,
                          int x, int y, int w, int h, guint8 *cov, int stride)
{
  for (int r = 0; r < h; r++) memset(cov + (gsize)r * stride, 0, (gsize)w);
  if (w <= 0 || h <= 0) return FALSE;
  OmaFsBuilt b;
  if (!oma_fs_build(st, path, &b)) { oma_fs_built_free(&b); return FALSE; }
  OmaFsScan sscan; oma_fs_scan_init(&sscan, b.stroke.edges);
  OmaFsScan *fscan = b.n_fill ? g_new0(OmaFsScan, b.n_fill) : NULL;
  for (guint i = 0; i < b.n_fill; i++) oma_fs_scan_init(&fscan[i], b.fill[i].edges);
  GArray *cross = g_array_new(FALSE, FALSE, sizeof(OmaFsCross));
  GArray *sspans = g_array_new(FALSE, FALSE, sizeof(double) * 2), *fsp = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  GArray *acc = g_array_new(FALSE, FALSE, sizeof(double) * 2), *tmp = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  GArray *res = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  int *cnt = g_new0(int, w + 1), *diff = g_new0(int, w + 2);
  const int ylo = MAX(y, (int)floor(b.bounds[1]) - 1), yhi = MIN(y + h, (int)ceil(b.bounds[3]) + 1);
  for (int py = ylo; py < yhi; py++) {
    memset(cnt, 0, sizeof(int) * (w + 1)); memset(diff, 0, sizeof(int) * (w + 2));
    gboolean any = FALSE;
    for (int k = 0; k < OMA_FS_SY; k++) {
      const double sy = py + (k + 0.5) / OMA_FS_SY - OMA_FS_TIE;
      oma_fs_scan_spans(&sscan, sy, cross, sspans);
      if (b.align != OMA_FS_ALIGN_CENTER) {
        /* filled region of the path: components combined by their ops */
        g_array_set_size(acc, 0);
        if (b.initial_fill) { double all[2] = { -1e9, 1e9 }; g_array_append_val(acc, all); }
        for (guint c = 0; c < b.n_fill; c++) {
          oma_fs_scan_spans(&fscan[c], sy, cross, fsp);
          const OmaFsOp op = c == 0 && !b.initial_fill && b.fill_op[c] != OMA_FS_OP_SUBTRACT ? OMA_FS_OP_ADD : b.fill_op[c];
          oma_fs_spans_op(acc, fsp, op, tmp);
          GArray *sw = acc; acc = tmp; tmp = sw;
        }
        oma_fs_spans_op(sspans, acc, b.align == OMA_FS_ALIGN_INSIDE ? OMA_FS_OP_INTERSECT : OMA_FS_OP_SUBTRACT, res);
        if (res->len) { oma_fs_accumulate(res, x, w, cnt, diff); any = TRUE; }
      } else if (sspans->len) { oma_fs_accumulate(sspans, x, w, cnt, diff); any = TRUE; }
    }
    if (!any) continue;
    guint8 *row = cov + (gsize)(py - y) * stride;
    int run = 0;
    for (int i = 0; i < w; i++) { run += diff[i]; const int v = cnt[i] + run; row[i] = (guint8)CLAMP(v, 0, 255); }
  }
  g_free(cnt); g_free(diff);
  g_array_free(cross, TRUE); g_array_free(sspans, TRUE); g_array_free(fsp, TRUE);
  g_array_free(acc, TRUE); g_array_free(tmp, TRUE); g_array_free(res, TRUE);
  oma_fs_scan_free(&sscan);
  for (guint i = 0; i < b.n_fill; i++) oma_fs_scan_free(&fscan[i]);
  g_free(fscan);
  oma_fs_built_free(&b);
  return TRUE;
}

/* Premultiplied RGBA float for (x, y, w, h): colour * coverage / 255,
 * alpha coverage / 255 (stroke opacity is ignored for
 * frames). stride in floats. Non-solid content renders black and returns
 * FALSE so the caller can keep the reference editor’s pixels instead. */
static inline gboolean
oma_frame_stroke_render(const OmaFrameStroke *st, const OmaFsPath *path,
                        int x, int y, int w, int h, float *rgba, int stride)
{
  if (w <= 0 || h <= 0) return FALSE;
  guint8 *cov = g_new0(guint8, (gsize)w * h);
  const gboolean ok = oma_frame_stroke_coverage(st, path, x, y, w, h, cov, w);
  const gboolean solid = st->content == OMA_FS_CONTENT_SOLID;
  for (int r = 0; r < h; r++) {
    float *o = rgba + (gsize)r * stride;
    for (int i = 0; i < w; i++) {
      const float a = cov[(gsize)r * w + i] / 255.0f;
      o[4 * i + 0] = solid ? (float)st->rgb[0] * a : 0;
      o[4 * i + 1] = solid ? (float)st->rgb[1] * a : 0;
      o[4 * i + 2] = solid ? (float)st->rgb[2] * a : 0;
      o[4 * i + 3] = a;
    }
  }
  g_free(cov);
  return ok && solid;
}

#ifdef CAIRO_H
/* With <cairo.h> included first: the stroke as an ARGB32 (premultiplied)
 * image surface covering rect (x, y, w, h, filled in), or NULL when there is
 * nothing to draw. Non-solid content gives a black stroke (see render). */
static inline cairo_surface_t *
oma_frame_stroke_surface(const OmaFrameStroke *st, const OmaFsPath *path, int rect[4])
{
  if (!oma_frame_stroke_bounds(st, path, rect) || rect[2] <= 0 || rect[3] <= 0) return NULL;
  cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, rect[2], rect[3]);
  if (cairo_surface_status(cs) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(cs); return NULL; }
  guint8 *cov = g_new0(guint8, (gsize)rect[2] * rect[3]);
  oma_frame_stroke_coverage(st, path, rect[0], rect[1], rect[2], rect[3], cov, rect[2]);
  cairo_surface_flush(cs);
  guint8 *data = cairo_image_surface_get_data(cs);
  const int stride = cairo_image_surface_get_stride(cs);
  const gboolean solid = st->content == OMA_FS_CONTENT_SOLID;
  for (int y = 0; y < rect[3]; y++)
    for (int x = 0; x < rect[2]; x++) {
      const guint a = cov[(gsize)y * rect[2] + x];
      guint32 px = (guint32)a << 24;
      if (solid)
        for (int c = 0; c < 3; c++)
          px |= (guint32)lrint(st->rgb[c] * a) << (16 - 8 * c);
      *(guint32 *)(data + (gsize)y * stride + 4 * x) = px;
    }
  cairo_surface_mark_dirty(cs);
  g_free(cov);
  return cs;
}
#endif

/* Is there a stroke PSD would draw? */
static inline gboolean
oma_frame_stroke_visible(const OmaFrameStroke *st, const OmaFsPath *path, const OmaFrameInfo *fi)
{
  return fi->is_frame && st->present && st->enabled && st->width > 0 && path->n_subs > 0;
}

#endif /* OMA_PSD_FRAME_STROKE_H */
