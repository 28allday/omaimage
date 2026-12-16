

#ifndef OMA_PSD_FRAME_MOVE_H
#define OMA_PSD_FRAME_MOVE_H

#include <glib.h>
#include <math.h>
#include <string.h>

#define OMA_FRAME_MOVE_ERROR (g_quark_from_static_string("oma-frame-move-error"))

/* ------------------------------------------------------------------ */
/* descriptor tree with byte offsets (big-endian action descriptors)    */

typedef struct OmaFmNode OmaFmNode;
struct OmaFmNode {
  gchar *key;        /* item key (string ID or 4-char code), NULL in lists */
  char type[5];      /* Objc VlLs doub UntF UnFl long ... */
  gchar *cls;        /* Objc class ID */
  gsize start;       /* first byte of the item (its key; the type in lists) */
  gsize val;         /* first byte after the 4-char type */
  gsize count_off;   /* Objc: offset of the item count */
  gsize end;         /* one past the item */
  double num;        /* doub, UntF (first value of UnFl), long, bool */
  char unit[5];      /* UntF / UnFl unit */
  guint32 n_values;  /* UnFl value count */
  GPtrArray *kids;   /* Objc items, VlLs entries */
};

typedef struct { const guint8 *p; gsize n, o; int depth; gboolean bad; } OmaFmReader;

static inline void
oma_fm_node_free(OmaFmNode *node)
{
  if (!node) return;
  g_free(node->key); g_free(node->cls);
  if (node->kids) g_ptr_array_unref(node->kids);
  g_free(node);
}

static inline gboolean oma_fm_need(OmaFmReader *r, gsize k) { if (r->bad || r->o > r->n || r->n - r->o < k) { r->bad = TRUE; return FALSE; } return TRUE; }
static inline guint32 oma_fm_be32(const guint8 *q) { return (guint32)q[0] << 24 | (guint32)q[1] << 16 | (guint32)q[2] << 8 | q[3]; }
static inline guint32 oma_fm_u32(OmaFmReader *r) { if (!oma_fm_need(r, 4)) return 0; guint32 v = oma_fm_be32(r->p + r->o); r->o += 4; return v; }
static inline void oma_fm_skip(OmaFmReader *r, gsize k) { if (oma_fm_need(r, k)) r->o += k; }

static inline double
oma_fm_get_f64(const guint8 *q)
{
  guint64 v = (guint64)oma_fm_be32(q) << 32 | oma_fm_be32(q + 4);
  double d; memcpy(&d, &v, 8); return d;
}

static inline void
oma_fm_put_f64(guint8 *q, double d)
{
  guint64 v; memcpy(&v, &d, 8);
  for (int i = 0; i < 8; i++) q[i] = (guint8)(v >> (56 - 8 * i));
}

static inline void
oma_fm_put_u32(guint8 *q, guint32 v)
{
  q[0] = (guint8)(v >> 24); q[1] = (guint8)(v >> 16); q[2] = (guint8)(v >> 8); q[3] = (guint8)v;
}

static inline gchar *
oma_fm_idkey(OmaFmReader *r)
{
  guint32 len = oma_fm_u32(r);
  if (r->bad) return NULL;
  if (len == 0) len = 4;
  if (len > 4096 || !oma_fm_need(r, len)) { r->bad = TRUE; return NULL; }
  gchar *s = g_strndup((const gchar *)r->p + r->o, len); r->o += len; return s;
}

static inline void
oma_fm_skip_ustr(OmaFmReader *r)
{
  guint32 len = oma_fm_u32(r);
  if (len > (1u << 24)) { r->bad = TRUE; return; }
  oma_fm_skip(r, (gsize)len * 2);
}

static inline OmaFmNode *oma_fm_item(OmaFmReader *r, gchar *key, gsize start);

/* class + items of an Objc whose name starts at r->o */
static inline void
oma_fm_desc_body(OmaFmReader *r, OmaFmNode *node)
{
  node->kids = g_ptr_array_new_with_free_func((GDestroyNotify)oma_fm_node_free);
  if (++r->depth > 64) { r->bad = TRUE; r->depth--; return; }
  oma_fm_skip_ustr(r);
  node->cls = oma_fm_idkey(r);
  node->count_off = r->o;
  guint32 count = oma_fm_u32(r);
  for (guint32 i = 0; i < count && !r->bad; i++) {
    const gsize start = r->o;
    gchar *k = oma_fm_idkey(r);
    if (r->bad) { g_free(k); break; }
    OmaFmNode *kid = oma_fm_item(r, k, start);
    if (kid) g_ptr_array_add(node->kids, kid);
  }
  r->depth--;
}

static inline OmaFmNode *
oma_fm_item(OmaFmReader *r, gchar *key, gsize start)
{
  if (!oma_fm_need(r, 4)) { g_free(key); return NULL; }
  OmaFmNode *node = g_new0(OmaFmNode, 1);
  node->key = key; node->start = start;
  memcpy(node->type, r->p + r->o, 4); r->o += 4;
  node->val = r->o;
  const char *t = node->type;
  if (!strcmp(t, "Objc") || !strcmp(t, "GlbO")) {
    oma_fm_desc_body(r, node);
  } else if (!strcmp(t, "VlLs")) {
    guint32 count = oma_fm_u32(r);
    node->kids = g_ptr_array_new_with_free_func((GDestroyNotify)oma_fm_node_free);
    if (++r->depth > 64) r->bad = TRUE;
    for (guint32 i = 0; i < count && !r->bad; i++) {
      OmaFmNode *kid = oma_fm_item(r, NULL, r->o);
      if (kid) g_ptr_array_add(node->kids, kid);
    }
    r->depth--;
  } else if (!strcmp(t, "doub")) {
    if (oma_fm_need(r, 8)) { node->num = oma_fm_get_f64(r->p + r->o); r->o += 8; }
  } else if (!strcmp(t, "UntF")) {
    if (oma_fm_need(r, 12)) { memcpy(node->unit, r->p + r->o, 4); node->num = oma_fm_get_f64(r->p + r->o + 4); r->o += 12; }
  } else if (!strcmp(t, "UnFl")) {
    if (oma_fm_need(r, 8)) {
      memcpy(node->unit, r->p + r->o, 4);
      node->n_values = oma_fm_be32(r->p + r->o + 4); r->o += 8;
      if (node->n_values > (1u << 20) || !oma_fm_need(r, (gsize)node->n_values * 8)) r->bad = TRUE;
      else { if (node->n_values) node->num = oma_fm_get_f64(r->p + r->o); r->o += (gsize)node->n_values * 8; }
    }
  } else if (!strcmp(t, "TEXT")) oma_fm_skip_ustr(r);
  else if (!strcmp(t, "enum")) { g_free(oma_fm_idkey(r)); g_free(oma_fm_idkey(r)); }
  else if (!strcmp(t, "long")) node->num = (gint32)oma_fm_u32(r);
  else if (!strcmp(t, "comp")) oma_fm_skip(r, 8);
  else if (!strcmp(t, "bool")) { if (oma_fm_need(r, 1)) node->num = r->p[r->o++] != 0; }
  else if (!strcmp(t, "type") || !strcmp(t, "GlbC")) { oma_fm_skip_ustr(r); g_free(oma_fm_idkey(r)); }
  else if (!strcmp(t, "alis") || !strcmp(t, "tdta") || !strcmp(t, "Pth ")) { guint32 len = oma_fm_u32(r); oma_fm_skip(r, len); }
  else if (!strcmp(t, "obj ")) {
    guint32 count = oma_fm_u32(r);
    for (guint32 i = 0; i < count && !r->bad; i++) {
      if (!oma_fm_need(r, 4)) break;
      char rt[5] = { 0 }; memcpy(rt, r->p + r->o, 4); r->o += 4;
      if (!strcmp(rt, "prop")) { oma_fm_skip_ustr(r); g_free(oma_fm_idkey(r)); g_free(oma_fm_idkey(r)); }
      else if (!strcmp(rt, "Clss")) { oma_fm_skip_ustr(r); g_free(oma_fm_idkey(r)); }
      else if (!strcmp(rt, "Enmr")) { oma_fm_skip_ustr(r); g_free(oma_fm_idkey(r)); g_free(oma_fm_idkey(r)); g_free(oma_fm_idkey(r)); }
      else if (!strcmp(rt, "rele")) { oma_fm_skip_ustr(r); g_free(oma_fm_idkey(r)); oma_fm_skip(r, 4); }
      else if (!strcmp(rt, "Idnt") || !strcmp(rt, "indx")) oma_fm_skip(r, 4);
      else if (!strcmp(rt, "name")) { oma_fm_skip_ustr(r); g_free(oma_fm_idkey(r)); oma_fm_skip_ustr(r); }
      else r->bad = TRUE;
    }
  } else r->bad = TRUE;   /* ObAr and unknown types: refuse rather than guess */
  node->end = r->o;
  return node;
}

/* A version-16 descriptor at data[off..): the root node, or NULL. */
static inline OmaFmNode *
oma_fm_parse_versioned(const guint8 *data, gsize len, gsize off)
{
  OmaFmReader r = { data, len, off, 0, FALSE };
  if (oma_fm_u32(&r) != 16) return NULL;
  OmaFmNode *root = g_new0(OmaFmNode, 1);
  root->start = off; memcpy(root->type, "Objc", 5); root->val = r.o;
  oma_fm_desc_body(&r, root);
  root->end = r.o;
  if (r.bad) { oma_fm_node_free(root); return NULL; }
  return root;
}

static inline const OmaFmNode *
oma_fm_get(const OmaFmNode *node, const char *key)
{
  if (!node || !node->kids) return NULL;
  for (guint i = 0; i < node->kids->len; i++) {
    const OmaFmNode *k = g_ptr_array_index(node->kids, i);
    if (k->key && !strcmp(k->key, key)) return k;
  }
  return NULL;
}

static inline gboolean oma_fm_is(const char *s, const char *want) { return s && !strcmp(s, want); }

/* ------------------------------------------------------------------ */
/* moving coordinates inside frgb and vogk descriptors                  */

/* Add d to a numeric item in place (doub, UntF #Pxl, UnFl #Pxl). */
static inline gboolean
oma_fm_add(guint8 *body, const OmaFmNode *n, double d, GError **error)
{
  if (!strcmp(n->type, "doub")) { oma_fm_put_f64(body + n->val, n->num + d); return TRUE; }
  if (!strcmp(n->type, "UntF") || !strcmp(n->type, "UnFl")) {
    if (memcmp(n->unit, "#Pxl", 4)) {
      g_set_error(error, OMA_FRAME_MOVE_ERROR, 2, "coordinate '%s' in unit '%.4s', not pixels", n->key ? n->key : "", n->unit);
      return FALSE;
    }
    if (!strcmp(n->type, "UntF")) { oma_fm_put_f64(body + n->val + 4, n->num + d); return TRUE; }
    for (guint32 i = 0; i < n->n_values; i++) {
      guint8 *q = body + n->val + 8 + (gsize)i * 8;
      oma_fm_put_f64(q, oma_fm_get_f64(q) + d);
    }
    return TRUE;
  }
  g_set_error(error, OMA_FRAME_MOVE_ERROR, 2, "coordinate '%s' of type '%s'", n->key ? n->key : "", n->type);
  return FALSE;
}

static inline gboolean
oma_fm_is_rect_class(const char *cls)
{
  return oma_fm_is(cls, "classFloatRect") || oma_fm_is(cls, "unitRect") || oma_fm_is(cls, "Rctn");
}

/* Every point (class Pnt: Hrzn/Vrtc), rectangle (Top/Left/Btom/Rght) and
 * transform (Trnf: tx/ty) under node moves by (dx, dy). */
static inline gboolean
oma_fm_translate_tree(guint8 *body, const OmaFmNode *node, double dx, double dy, GError **error)
{
  if (!node->kids) return TRUE;
  const gboolean is_obj = !strcmp(node->type, "Objc") || !strcmp(node->type, "GlbO");
  const gboolean pnt = is_obj && oma_fm_is(node->cls, "Pnt ");
  const gboolean rect = is_obj && oma_fm_is_rect_class(node->cls);
  const gboolean trnf = is_obj && oma_fm_is(node->cls, "Trnf");
  for (guint i = 0; i < node->kids->len; i++) {
    const OmaFmNode *k = g_ptr_array_index(node->kids, i);
    double d = 0; gboolean move = FALSE;
    if (k->key) {
      if (pnt && !strcmp(k->key, "Hrzn")) { d = dx; move = TRUE; }
      else if (pnt && !strcmp(k->key, "Vrtc")) { d = dy; move = TRUE; }
      else if (rect && (!strcmp(k->key, "Top ") || !strcmp(k->key, "Btom"))) { d = dy; move = TRUE; }
      else if (rect && (!strcmp(k->key, "Left") || !strcmp(k->key, "Rght"))) { d = dx; move = TRUE; }
      else if (trnf && !strcmp(k->key, "tx")) { d = dx; move = TRUE; }
      else if (trnf && !strcmp(k->key, "ty")) { d = dy; move = TRUE; }
    }
    if (move) { if (!oma_fm_add(body, k, d, error)) return FALSE; }
    else if (k->kids && !oma_fm_translate_tree(body, k, dx, dy, error)) return FALSE;
  }
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* frgb path knots (for re-deriving the vector mask)                    */

typedef struct { double v[6]; } OmaFmKnot;   /* in.y in.x anchor.y anchor.x out.y out.x */

static inline gboolean
oma_fm_pnt(const OmaFmNode *p, double *x, double *y)
{
  const OmaFmNode *h = oma_fm_get(p, "Hrzn"), *v = oma_fm_get(p, "Vrtc");
  if (!h || !v) return FALSE;
  *x = h->num; *y = v->num;
  return TRUE;
}

/* the knots of framedGroupPath in document pixels, or NULL */
static inline GArray *
oma_fm_frgb_knots(const OmaFmNode *frgb)
{
  const OmaFmNode *comps = oma_fm_get(oma_fm_get(frgb, "framedGroupPath"), "pathComponents");
  if (!comps || !comps->kids) return NULL;
  GArray *out = g_array_new(FALSE, FALSE, sizeof(OmaFmKnot));
  for (guint c = 0; c < comps->kids->len; c++) {
    const OmaFmNode *subs = oma_fm_get(g_ptr_array_index(comps->kids, c), "SbpL");
    if (!subs || !subs->kids) continue;
    for (guint s = 0; s < subs->kids->len; s++) {
      const OmaFmNode *pts = oma_fm_get(g_ptr_array_index(subs->kids, s), "Pts ");
      if (!pts || !pts->kids) continue;
      for (guint i = 0; i < pts->kids->len; i++) {
        const OmaFmNode *pt = g_ptr_array_index(pts->kids, i);
        OmaFmKnot k; double ax, ay;
        if (!oma_fm_pnt(oma_fm_get(pt, "Anch"), &ax, &ay)) { g_array_free(out, TRUE); return NULL; }
        double bx = ax, by = ay, fx = ax, fy = ay;
        const OmaFmNode *b = oma_fm_get(pt, "Bwd "), *f = oma_fm_get(pt, "Fwd ");
        if (b && !oma_fm_pnt(b, &bx, &by)) { g_array_free(out, TRUE); return NULL; }
        if (f && !oma_fm_pnt(f, &fx, &fy)) { g_array_free(out, TRUE); return NULL; }
        k.v[0] = by; k.v[1] = bx; k.v[2] = ay; k.v[3] = ax; k.v[4] = fy; k.v[5] = fx;
        g_array_append_val(out, k);
      }
    }
  }
  return out;
}

/* round(v / size * 2^24) as The reference writer writes it; FALSE when out of range */
static inline gboolean
oma_fm_fixed(double v, double size, gint32 *out)
{
  const double e = v / size * 16777216.0;
  const double r = e < 0 ? -floor(-e + 0.5) : floor(e + 0.5);
  if (!(r >= -2147483648.0 && r <= 2147483647.0)) return FALSE;
  *out = (gint32)r;
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* vector mask records                                                  */

static inline gboolean
oma_fm_vector_mask(guint8 *body, gsize len, double dx, double dy, double doc_w, double doc_h,
                   const GArray *old_knots, const GArray *new_knots, gboolean link_corners, GError **error)
{
  if (len < 8) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 3, "vector mask record too short"); return FALSE; }
  /* derive from frgb only when every knot matches its encoding exactly */
  gboolean derive = old_knots && new_knots && old_knots->len == new_knots->len;
  guint n = 0;
  for (gsize pos = 8; pos + 26 <= len; pos += 26) {
    const guint sel = (guint)body[pos] << 8 | body[pos + 1];
    if (sel != 1 && sel != 2 && sel != 4 && sel != 5) continue;
    if (!derive) continue;
    if (n >= old_knots->len) { derive = FALSE; continue; }
    const OmaFmKnot *k = &g_array_index(old_knots, OmaFmKnot, n);
    for (int i = 0; i < 6 && derive; i++) {
      gint32 want;
      if (!oma_fm_fixed(k->v[i], i % 2 ? doc_w : doc_h, &want) ||
          want != (gint32)oma_fm_be32(body + pos + 2 + 4 * i)) derive = FALSE;
    }
    n++;
  }
  if (derive && n != old_knots->len) derive = FALSE;
  n = 0;
  for (gsize pos = 8; pos + 26 <= len; pos += 26) {
    const guint sel = (guint)body[pos] << 8 | body[pos + 1];
    if (sel != 1 && sel != 2 && sel != 4 && sel != 5) continue;
    for (int i = 0; i < 6; i++) {
      const double size = i % 2 ? doc_w : doc_h;
      gint32 v;
      gboolean ok;
      if (derive) ok = oma_fm_fixed(g_array_index(new_knots, OmaFmKnot, n).v[i], size, &v);
      else {
        const double e = (double)(gint32)oma_fm_be32(body + pos + 2 + 4 * i) + (i % 2 ? dx : dy) / size * 16777216.0;
        const double r = e < 0 ? -floor(-e + 0.5) : floor(e + 0.5);
        ok = r >= -2147483648.0 && r <= 2147483647.0;
        v = ok ? (gint32)r : 0;
      }
      if (!ok) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 4, "moved vector mask outside the 8.24 range"); return FALSE; }
      oma_fm_put_u32(body + pos + 2 + 4 * i, (guint32)v);
    }
    if (link_corners && (sel == 2 || sel == 5)) { body[pos] = 0; body[pos + 1] = (guint8)(sel - 1); }
    n++;
  }
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* vogk: the ellipse's missing box corners                              */

static inline void
oma_fm_put_key(GByteArray *b, const char *key)
{
  guint8 q[4]; const gsize n = strlen(key);
  if (n == 4) { oma_fm_put_u32(q, 0); g_byte_array_append(b, q, 4); }
  else { oma_fm_put_u32(q, (guint32)n); g_byte_array_append(b, q, 4); }
  g_byte_array_append(b, (const guint8 *)key, (guint)n);
}

static inline void
oma_fm_put_obj_head(GByteArray *b, const char *cls, guint32 count)
{
  static const guint8 name[6] = { 0, 0, 0, 1, 0, 0 };   /* empty name: one NUL */
  guint8 q[4];
  g_byte_array_append(b, (const guint8 *)"Objc", 4);
  g_byte_array_append(b, name, 6);
  oma_fm_put_key(b, cls);
  oma_fm_put_u32(q, count); g_byte_array_append(b, q, 4);
}

static inline void
oma_fm_put_corner(GByteArray *b, const char *key, double x, double y)
{
  guint8 q[8];
  oma_fm_put_key(b, key);
  oma_fm_put_obj_head(b, "Pnt ", 2);
  oma_fm_put_key(b, "Hrzn"); g_byte_array_append(b, (const guint8 *)"doub", 4); oma_fm_put_f64(q, x); g_byte_array_append(b, q, 8);
  oma_fm_put_key(b, "Vrtc"); g_byte_array_append(b, (const guint8 *)"doub", 4); oma_fm_put_f64(q, y); g_byte_array_append(b, q, 8);
}

/* an ellipse entry (keyOriginType 5) without box corners whose Trnf has
 * no rotation or shear: PSD adds the corners on a move */
static inline gboolean
oma_fm_needs_corners(const OmaFmNode *e)
{
  const OmaFmNode *type = oma_fm_get(e, "keyOriginType"), *bbox = oma_fm_get(e, "keyOriginShapeBBox");
  const OmaFmNode *tr = oma_fm_get(e, "Trnf");
  if (strcmp(e->type, "Objc") || !type || strcmp(type->type, "long") || type->num != 5 ||
      oma_fm_get(e, "keyOriginBoxCorners") || !bbox || !bbox->kids)
    return FALSE;
  if (tr) {
    const OmaFmNode *xy = oma_fm_get(tr, "xy"), *yx = oma_fm_get(tr, "yx");
    if (!xy || !yx || xy->num != 0 || yx->num != 0) return FALSE;
  }
  return oma_fm_get(bbox, "Top ") && oma_fm_get(bbox, "Left") && oma_fm_get(bbox, "Btom") && oma_fm_get(bbox, "Rght");
}

/* body = the moved vogk body: a new body with keyOriginBoxCorners inserted
 * into every entry oma_fm_needs_corners() accepts, or NULL when none does
 * (or the body does not parse) */
static inline GByteArray *
oma_fm_vogk_corners(const guint8 *body, gsize len)
{
  if (len < 8) return NULL;
  OmaFmNode *root = oma_fm_parse_versioned(body, len, 4);
  if (!root) return NULL;
  const OmaFmNode *list = oma_fm_get(root, "keyDescriptorList");
  GByteArray *out = NULL;
  gsize copied = 0, inserted = 0;
  for (guint i = 0; list && list->kids && i < list->kids->len; i++) {
    const OmaFmNode *e = g_ptr_array_index(list->kids, i);
    if (!oma_fm_needs_corners(e)) continue;
    const OmaFmNode *bbox = oma_fm_get(e, "keyOriginShapeBBox");
    const double t = oma_fm_get(bbox, "Top ")->num, l = oma_fm_get(bbox, "Left")->num;
    const double b = oma_fm_get(bbox, "Btom")->num, r = oma_fm_get(bbox, "Rght")->num;
    /* after Trnf, else before keyOriginIndex, else at the end */
    const OmaFmNode *tr = oma_fm_get(e, "Trnf"), *idx = oma_fm_get(e, "keyOriginIndex");
    const gsize at = tr ? tr->end : idx ? idx->start : e->end;
    if (!out) out = g_byte_array_new();
    g_byte_array_append(out, body + copied, (guint)(at - copied));
    copied = at;
    guint8 *count = out->data + e->count_off + inserted;   /* the entry's item count */
    oma_fm_put_u32(count, oma_fm_be32(count) + 1);
    const guint before = out->len;
    oma_fm_put_key(out, "keyOriginBoxCorners");
    oma_fm_put_obj_head(out, "null", 4);
    oma_fm_put_corner(out, "rectangleCornerA", l, t);
    oma_fm_put_corner(out, "rectangleCornerB", r, t);
    oma_fm_put_corner(out, "rectangleCornerC", r, b);
    oma_fm_put_corner(out, "rectangleCornerD", l, b);
    inserted += out->len - before;
  }
  if (out) {
    /* PSD pads a tagged block's data to 4 bytes inside its length:
     * re-pad the grown descriptor the same way */
    g_byte_array_append(out, body + copied, (guint)(root->end - copied));
    while (out->len % 4) { const guint8 z = 0; g_byte_array_append(out, &z, 1); }
  }
  oma_fm_node_free(root);
  return out;
}

/* ------------------------------------------------------------------ */
/* the blob                                                             */

typedef struct { char key[5]; gsize head, body; guint32 len; } OmaFmBlock;

static inline GArray *
oma_fm_blocks(const guint8 *blob, gsize len, GError **error)
{
  GArray *out = g_array_new(FALSE, FALSE, sizeof(OmaFmBlock));
  for (gsize pos = 0; pos < len;) {
    if (len - pos < 12 || memcmp(blob + pos, "8BIM", 4)) {
      g_set_error(error, OMA_FRAME_MOVE_ERROR, 1, "malformed record block at byte %" G_GSIZE_FORMAT, pos);
      g_array_free(out, TRUE); return NULL;
    }
    OmaFmBlock b; memset(&b, 0, sizeof b);
    memcpy(b.key, blob + pos + 4, 4);
    b.head = pos; b.body = pos + 12; b.len = oma_fm_be32(blob + pos + 8);
    const guint64 total = 12 + (guint64)b.len + (b.len & 1);
    if (total > len - pos) {
      g_set_error(error, OMA_FRAME_MOVE_ERROR, 1, "record block '%s' runs past the end", b.key);
      g_array_free(out, TRUE); return NULL;
    }
    g_array_append_val(out, b);
    pos += (gsize)total;
  }
  return out;
}

/* Is there a live rectangle (keyOriginType 1, not invalidated)? */
static inline gboolean
oma_fm_live_rect(const OmaFmNode *vogk)
{
  const OmaFmNode *list = oma_fm_get(vogk, "keyDescriptorList");
  if (!list || !list->kids || list->kids->len != 1) return FALSE;
  const OmaFmNode *e = g_ptr_array_index(list->kids, 0);
  const OmaFmNode *type = oma_fm_get(e, "keyOriginType"), *inv = oma_fm_get(e, "keyShapeInvalidated");
  return type && !strcmp(type->type, "long") && type->num == 1 && !(inv && inv->num != 0);
}

static inline GBytes *
oma_frame_records_translate(const guint8 *blob, gsize len, int dx, int dy, int doc_w, int doc_h, GError **error)
{
  g_return_val_if_fail(error == NULL || *error == NULL, NULL);
  if (!blob || !len) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 1, "no records"); return NULL; }
  if (doc_w <= 0 || doc_h <= 0) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 1, "bad document size"); return NULL; }
  GArray *blocks = oma_fm_blocks(blob, len, error);
  if (!blocks) return NULL;
  if (!dx && !dy) { g_array_free(blocks, TRUE); return g_bytes_new(blob, len); }   /* no move, no rewrite */
  guint8 *work = g_memdup2(blob, len);
  const double fx = dx, fy = dy;
  OmaFmNode *frgb = NULL, *vogk = NULL;
  GArray *old_knots = NULL, *new_knots = NULL;
  gboolean ok = TRUE;
  int n_frgb = 0, n_vogk = 0;
  for (guint i = 0; i < blocks->len && ok; i++) {
    const OmaFmBlock *b = &g_array_index(blocks, OmaFmBlock, i);
    if (!strcmp(b->key, "frgb")) n_frgb++;
    if (!strcmp(b->key, "vogk")) n_vogk++;
  }
  if (n_frgb > 1 || n_vogk > 1) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 1, "repeated frgb or vogk block"); ok = FALSE; }
  /* 1. frgb and vogk descriptors: parse, keep the old path, move in place */
  for (guint i = 0; i < blocks->len && ok; i++) {
    const OmaFmBlock *b = &g_array_index(blocks, OmaFmBlock, i);
    if (!strcmp(b->key, "frgb")) {
      frgb = oma_fm_parse_versioned(work + b->body, b->len, 0);
      if (!frgb || !oma_fm_is(frgb->cls, "framedGroup")) {
        g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 2, "frgb does not parse");
        ok = FALSE; break;
      }
      old_knots = oma_fm_frgb_knots(frgb);
      ok = oma_fm_translate_tree(work + b->body, frgb, fx, fy, error);
      if (ok) {   /* the moved path, as written */
        oma_fm_node_free(frgb);
        frgb = oma_fm_parse_versioned(work + b->body, b->len, 0);
        new_knots = frgb ? oma_fm_frgb_knots(frgb) : NULL;
      }
    } else if (!strcmp(b->key, "vogk")) {
      if (b->len < 8) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 2, "vogk too short"); ok = FALSE; break; }
      vogk = oma_fm_parse_versioned(work + b->body, b->len, 4);
      if (!vogk) { g_set_error_literal(error, OMA_FRAME_MOVE_ERROR, 2, "vogk does not parse"); ok = FALSE; break; }
      ok = oma_fm_translate_tree(work + b->body, vogk, fx, fy, error);
    }
  }
  /* 2. vector masks, from the moved frgb path when they match it */
  const gboolean link = vogk && oma_fm_live_rect(vogk);
  for (guint i = 0; i < blocks->len && ok; i++) {
    const OmaFmBlock *b = &g_array_index(blocks, OmaFmBlock, i);
    if (!strcmp(b->key, "vsms") || !strcmp(b->key, "vmsk"))
      ok = oma_fm_vector_mask(work + b->body, b->len, fx, fy, doc_w, doc_h, old_knots, new_knots, link, error);
  }
  /* 3. assemble; vogk may grow (ellipse box corners) */
  GByteArray *out = NULL;
  if (ok) {
    out = g_byte_array_sized_new((guint)len + 512);
    for (guint i = 0; i < blocks->len; i++) {
      const OmaFmBlock *b = &g_array_index(blocks, OmaFmBlock, i);
      GByteArray *grown = !strcmp(b->key, "vogk") ? oma_fm_vogk_corners(work + b->body, b->len) : NULL;
      if (!grown) {
        g_byte_array_append(out, work + b->head, 12 + b->len + (b->len & 1));
        continue;
      }
      guint8 head[12];
      memcpy(head, "8BIMvogk", 8); oma_fm_put_u32(head + 8, grown->len);
      g_byte_array_append(out, head, 12);
      g_byte_array_append(out, grown->data, grown->len);
      if (grown->len & 1) { const guint8 z = 0; g_byte_array_append(out, &z, 1); }
      g_byte_array_unref(grown);
    }
  }
  oma_fm_node_free(frgb); oma_fm_node_free(vogk);
  if (old_knots) g_array_free(old_knots, TRUE);
  if (new_knots) g_array_free(new_knots, TRUE);
  g_array_free(blocks, TRUE);
  g_free(work);
  return out ? g_byte_array_free_to_bytes(out) : NULL;
}

#endif /* OMA_PSD_FRAME_MOVE_H */
