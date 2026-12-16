

#ifndef OMA_PSD_PATH_TYPE_H
#define OMA_PSD_PATH_TYPE_H

#include <glib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ constants */

enum { OMA_PATH_TYPE_POINT = 0, OMA_PATH_TYPE_BOX = 1, OMA_PATH_TYPE_PATH = 2,
       OMA_PATH_TYPE_UNKNOWN = -1 };
/* detection strength */
enum { OMA_PATH_TYPE_BY_TXT2 = 3, OMA_PATH_TYPE_BY_KEYS = 2, OMA_PATH_TYPE_BY_BOUNDS = 1,
       OMA_PATH_TYPE_BY_ENGINE = 0 };
/* PathTypeData /2 (ActionManager pathTypeAlignment, 27.x names) */
enum {
  OMA_PATH_TYPE_ALIGN_BASELINE = -1,        /* /11/2 absent ("HorizontalOrCenter") */
  OMA_PATH_TYPE_ALIGN_ASCENDER = 0,
  OMA_PATH_TYPE_ALIGN_DESCENDER = 1,
  OMA_PATH_TYPE_ALIGN_CENTER = 2,           /* "HorizontalOrBaseline": em-box centre */
  OMA_PATH_TYPE_ALIGN_CAP_HEIGHT = 4,
  OMA_PATH_TYPE_ALIGN_EMBOX_TOP = 5,
  OMA_PATH_TYPE_ALIGN_EMBOX_CENTER = 6,
  OMA_PATH_TYPE_ALIGN_EMBOX_BOTTOM = 7
};
/* PathTypeData /1 */
enum { OMA_PATH_TYPE_RAINBOW = 0, OMA_PATH_TYPE_SKEW = 1, OMA_PATH_TYPE_RIBBON = 2,
       OMA_PATH_TYPE_STAIR_STEP = 3, OMA_PATH_TYPE_GRAVITY = 4 };

#define OMA_PATH_TYPE_TANGENT_CLAMP 0.01

/* ------------------------------------------------------------ TySh walk */

typedef struct { const uint8_t *d; size_t n, pos; int bad; } OmaPtReader;

static inline uint32_t
oma_pt_u32(OmaPtReader *r)
{
  if (r->bad || r->n - r->pos < 4 || r->pos > r->n) { r->bad = 1; return 0; }
  const uint8_t *p = r->d + r->pos; r->pos += 4;
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline const uint8_t *
oma_pt_take(OmaPtReader *r, size_t k)
{
  if (r->bad || k > r->n - r->pos) { r->bad = 1; return NULL; }
  const uint8_t *p = r->d + r->pos; r->pos += k; return p;
}

/* descriptor id: length 0 = 4-byte char id, else that many bytes */
static inline const uint8_t *
oma_pt_id(OmaPtReader *r, uint32_t *len)
{
  uint32_t k = oma_pt_u32(r);
  if (k == 0) k = 4;
  if (k > 4096) { r->bad = 1; return NULL; }
  *len = k;
  return oma_pt_take(r, k);
}

static inline void
oma_pt_ustr(OmaPtReader *r)
{
  uint32_t k = oma_pt_u32(r);
  if (k > 16u * 1024u * 1024u) { r->bad = 1; return; }
  oma_pt_take(r, (size_t)k * 2);
}

static inline void oma_pt_skip_desc(OmaPtReader *r, int depth);

static inline void
oma_pt_skip_item(OmaPtReader *r, const uint8_t *t, int depth)
{
  uint32_t k = 0, n = 0;
  if (r->bad || !t || depth > 32) { r->bad = 1; return; }
  if (!memcmp(t, "Objc", 4) || !memcmp(t, "GlbO", 4)) { oma_pt_skip_desc(r, depth + 1); return; }
  if (!memcmp(t, "VlLs", 4)) {
    n = oma_pt_u32(r);
    for (uint32_t i = 0; i < n && !r->bad; i++) oma_pt_skip_item(r, oma_pt_take(r, 4), depth + 1);
    return;
  }
  if (!memcmp(t, "doub", 4)) { oma_pt_take(r, 8); return; }
  if (!memcmp(t, "UntF", 4)) { oma_pt_take(r, 12); return; }
  if (!memcmp(t, "UnFl", 4)) { oma_pt_take(r, 4); n = oma_pt_u32(r); oma_pt_take(r, (size_t)n * 8); return; }
  if (!memcmp(t, "TEXT", 4)) { oma_pt_ustr(r); return; }
  if (!memcmp(t, "enum", 4)) { oma_pt_id(r, &k); oma_pt_id(r, &k); return; }
  if (!memcmp(t, "long", 4)) { oma_pt_take(r, 4); return; }
  if (!memcmp(t, "comp", 4)) { oma_pt_take(r, 8); return; }
  if (!memcmp(t, "bool", 4)) { oma_pt_take(r, 1); return; }
  if (!memcmp(t, "type", 4) || !memcmp(t, "GlbC", 4)) { oma_pt_ustr(r); oma_pt_id(r, &k); return; }
  if (!memcmp(t, "alis", 4) || !memcmp(t, "tdta", 4) || !memcmp(t, "Pth ", 4)) {
    n = oma_pt_u32(r); oma_pt_take(r, n); return;
  }
  r->bad = 1;    /* 'obj ' references and unknown types: refuse */
}

static inline void
oma_pt_skip_desc(OmaPtReader *r, int depth)
{
  uint32_t k = 0;
  oma_pt_ustr(r);
  oma_pt_id(r, &k);
  uint32_t n = oma_pt_u32(r);
  if (n > 65536) { r->bad = 1; return; }
  for (uint32_t i = 0; i < n && !r->bad; i++) {
    oma_pt_id(r, &k);
    oma_pt_skip_item(r, oma_pt_take(r, 4), depth);
  }
}

typedef struct {
  double transform[6];          /* xx xy yx yy tx ty */
  gboolean has_txpt, has_txpr;  /* 27.x path-type-only keys */
  int32_t text_index;
  const uint8_t *engine;        /* EngineData text inside the TySh bytes */
  size_t engine_size;
  size_t trailer_offset;        /* the four float32 after the warp descriptor */
  float trailer[4];
} OmaPathTypeTySh;

static inline double
oma_pt_be_double(const uint8_t *p)
{
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) v = v << 8 | p[i];
  double d; memcpy(&d, &v, 8); return d;
}

static inline float
oma_pt_be_float(const uint8_t *p)
{
  uint32_t v = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
  float f; memcpy(&f, &v, 4); return f;
}

/* Walk a TySh payload: transform, the text descriptor's top-level keys
 * (TxPT, TxPR, TextIndex, EngineData) and the trailer. The trailer is read
 * right after the warp descriptor, never as "the last 16 bytes" (PSD
 * pads the record to a multiple of four). */
static inline gboolean
oma_path_type_tysh_read(const uint8_t *data, size_t size, OmaPathTypeTySh *out)
{
  memset(out, 0, sizeof *out);
  out->text_index = -1;
  if (!data || size < 56 || data[0] != 0 || data[1] != 1) return FALSE;
  for (int i = 0; i < 6; i++) out->transform[i] = oma_pt_be_double(data + 2 + 8 * i);
  OmaPtReader r = { data, size, 50, 0 };
  if (!oma_pt_take(&r, 2) || oma_pt_u32(&r) != 16) return FALSE;
  uint32_t k = 0;
  oma_pt_ustr(&r); oma_pt_id(&r, &k);
  uint32_t n = oma_pt_u32(&r);
  if (r.bad || n > 4096) return FALSE;
  for (uint32_t i = 0; i < n && !r.bad; i++) {
    const uint8_t *id = oma_pt_id(&r, &k);
    const uint8_t *t = oma_pt_take(&r, 4);
    if (r.bad) return FALSE;
    if (k == 4 && !memcmp(id, "TxPT", 4)) out->has_txpt = TRUE;
    if (k == 4 && !memcmp(id, "TxPR", 4)) out->has_txpr = TRUE;
    if (k == 9 && !memcmp(id, "TextIndex", 9) && !memcmp(t, "long", 4)) {
      const uint8_t *p = oma_pt_take(&r, 4);
      if (!p) return FALSE;
      out->text_index = (int32_t)((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]);
      continue;
    }
    if (k == 10 && !memcmp(id, "EngineData", 10) && !memcmp(t, "tdta", 4)) {
      uint32_t len = oma_pt_u32(&r);
      const uint8_t *p = oma_pt_take(&r, len);
      if (!p) return FALSE;
      out->engine = p; out->engine_size = len;
      continue;
    }
    oma_pt_skip_item(&r, t, 1);
  }
  /* warp: version u16, descriptor version u32, descriptor */
  if (!oma_pt_take(&r, 2) || oma_pt_u32(&r) != 16) return FALSE;
  oma_pt_skip_desc(&r, 1);
  if (r.bad || size - r.pos < 16) return FALSE;
  out->trailer_offset = r.pos;
  for (int i = 0; i < 4; i++) out->trailer[i] = oma_pt_be_float(data + r.pos + 4 * i);
  return TRUE;
}

/* ------------------------------------------------------------ EngineData / Txt2 */

/* Minimal reader for the PostScript-like syntax shared by EngineData and
 * Txt2: << /key value >>, [ ... ], (strings with \ escapes), /names,
 * numbers, true/false. Positions are byte offsets into buf. */
static inline size_t
oma_pt_ws(const char *b, size_t n, size_t i)
{
  while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n' || b[i] == 0)) i++;
  return i;
}

static inline int
oma_pt_delim(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0 || c == '<' || c == '>' ||
         c == '[' || c == ']' || c == '(' || c == ')' || c == '/';
}

/* end of the value starting at i (after whitespace); n on error */
static inline size_t
oma_pt_skip_value(const char *b, size_t n, size_t i, int depth)
{
  i = oma_pt_ws(b, n, i);
  if (i >= n || depth > 64) return n;
  if (i + 1 < n && b[i] == '<' && b[i + 1] == '<') {
    i += 2;
    for (;;) {
      i = oma_pt_ws(b, n, i);
      if (i + 1 >= n) return n;
      if (b[i] == '>' && b[i + 1] == '>') return i + 2;
      if (b[i] != '/') return n;
      i = oma_pt_skip_value(b, n, i, depth + 1);              /* key */
      if (i >= n) return n;
      i = oma_pt_skip_value(b, n, i, depth + 1);              /* value */
      if (i >= n) return n;
    }
  }
  if (b[i] == '[') {
    i++;
    for (;;) {
      i = oma_pt_ws(b, n, i);
      if (i >= n) return n;
      if (b[i] == ']') return i + 1;
      i = oma_pt_skip_value(b, n, i, depth + 1);
      if (i >= n) return n;
    }
  }
  if (b[i] == '(') {
    i++;
    while (i < n && b[i] != ')') i += b[i] == '\\' ? 2 : 1;
    return i < n ? i + 1 : n;
  }
  const gboolean name = b[i] == '/';     /* "/" alone is an empty name */
  if (name) i++;
  const size_t s = i;
  while (i < n && !oma_pt_delim(b[i])) i++;
  return i > s || name ? i : n;
}

/* value position of /key in the dictionary starting at i ('<<'), or n */
static inline size_t
oma_pt_dict_get(const char *b, size_t n, size_t i, const char *key)
{
  i = oma_pt_ws(b, n, i);
  if (i + 1 >= n || b[i] != '<' || b[i + 1] != '<') return n;
  i += 2;
  const size_t kl = strlen(key);
  for (;;) {
    i = oma_pt_ws(b, n, i);
    if (i + 1 >= n || (b[i] == '>' && b[i + 1] == '>') || b[i] != '/') return n;
    size_t e = oma_pt_skip_value(b, n, i, 0);
    if (e >= n) return n;
    gboolean hit = e - i - 1 == kl && !memcmp(b + i + 1, key, kl);
    if (hit) return oma_pt_ws(b, n, e);
    i = oma_pt_skip_value(b, n, e, 0);
    if (i >= n) return n;
  }
}

/* value position of element k of the array starting at i ('['), or n */
static inline size_t
oma_pt_array_get(const char *b, size_t n, size_t i, unsigned k)
{
  i = oma_pt_ws(b, n, i);
  if (i >= n || b[i] != '[') return n;
  i++;
  for (unsigned j = 0;; j++) {
    i = oma_pt_ws(b, n, i);
    if (i >= n || b[i] == ']') return n;
    if (j == k) return i;
    i = oma_pt_skip_value(b, n, i, 0);
    if (i >= n) return n;
  }
}

/* Txt2 starts with a bare key/value list (" /98 << ... >> /0 << ... >>") */
static inline size_t
oma_pt_top_get(const char *b, size_t n, const char *key)
{
  size_t i = 0;
  const size_t kl = strlen(key);
  for (;;) {
    i = oma_pt_ws(b, n, i);
    if (i >= n || b[i] != '/') return n;
    size_t e = oma_pt_skip_value(b, n, i, 0);
    if (e >= n) return n;
    if (e - i - 1 == kl && !memcmp(b + i + 1, key, kl)) return oma_pt_ws(b, n, e);
    i = oma_pt_skip_value(b, n, e, 0);
    if (i >= n) return n;
  }
}

/* follow a path like "0/8/0/#3/0/2" ('#k' = array index) from position i */
static inline size_t
oma_pt_walk(const char *b, size_t n, size_t i, const char *path)
{
  char part[64];
  while (*path && i < n) {
    size_t l = strcspn(path, "/");
    if (l == 0 || l >= sizeof part) return n;
    memcpy(part, path, l); part[l] = 0;
    i = part[0] == '#' ? oma_pt_array_get(b, n, i, (unsigned)strtoul(part + 1, NULL, 10))
                       : oma_pt_dict_get(b, n, i, part);
    path += l + (path[l] == '/');
  }
  return i;
}

static inline gboolean
oma_pt_number(const char *b, size_t n, size_t i, double *v)
{
  i = oma_pt_ws(b, n, i);
  size_t e = i;
  while (e < n && !oma_pt_delim(b[e])) e++;
  if (e == i || e - i > 40) return FALSE;
  char tmp[48]; memcpy(tmp, b + i, e - i); tmp[e - i] = 0;
  if (!strcmp(tmp, "true")) { *v = 1; return TRUE; }
  if (!strcmp(tmp, "false")) { *v = 0; return TRUE; }
  char *end = NULL;
  double d = g_ascii_strtod(tmp, &end);
  if (end == tmp || *end || !isfinite(d)) return FALSE;
  *v = d;
  return TRUE;
}

/* numbers of the array at i into out (up to cap); count or -1 */
static inline long
oma_pt_numbers(const char *b, size_t n, size_t i, double *out, size_t cap)
{
  i = oma_pt_ws(b, n, i);
  if (i >= n || b[i] != '[') return -1;
  i++;
  size_t k = 0;
  for (;;) {
    i = oma_pt_ws(b, n, i);
    if (i >= n) return -1;
    if (b[i] == ']') return (long)k;
    double v;
    if (!oma_pt_number(b, n, i, &v)) return -1;
    if (out && k < cap) out[k] = v;
    k++;
    i = oma_pt_skip_value(b, n, i, 0);
  }
}

/* ------------------------------------------------------------ detection */

/* Classify a TySh payload: OMA_PATH_TYPE_PATH / _BOX / _POINT / _UNKNOWN.
 * strength: OMA_PATH_TYPE_BY_KEYS (TxPT/TxPR present: 27.x writes them for
 * path type only), _BY_BOUNDS (cookie ShapeType 1 with BoxBounds not at
 * 0,0: The reference writer writes a paragraph box as [0 0 w h] in text space but path
 * type as the path's stored-space bounds; weak) or _BY_ENGINE. Prefer
 * oma_path_type_frame_kind() when the document has Txt2. */
static inline int
oma_path_type_detect_tysh(const uint8_t *data, size_t size, int *strength)
{
  OmaPathTypeTySh t;
  if (strength) *strength = OMA_PATH_TYPE_BY_ENGINE;
  if (!oma_path_type_tysh_read(data, size, &t)) return OMA_PATH_TYPE_UNKNOWN;
  if (t.has_txpt || t.has_txpr) {
    if (strength) *strength = OMA_PATH_TYPE_BY_KEYS;
    return OMA_PATH_TYPE_PATH;
  }
  if (!t.engine) return OMA_PATH_TYPE_UNKNOWN;
  const char *b = (const char *)t.engine;
  const size_t n = t.engine_size;
  size_t i = 0;
  while (i < n && !(b[i] == '<' && i + 1 < n && b[i + 1] == '<')) i++;
  size_t ck = oma_pt_walk(b, n, i, "EngineDict/Rendered/Shapes/Children/#0/Cookie/Photoshop");
  double st = -1;
  if (ck >= n || !oma_pt_number(b, n, oma_pt_dict_get(b, n, ck, "ShapeType"), &st)) return OMA_PATH_TYPE_UNKNOWN;
  if (st == 0) return OMA_PATH_TYPE_POINT;
  if (st != 1) return OMA_PATH_TYPE_UNKNOWN;
  double bb[4];
  if (oma_pt_numbers(b, n, oma_pt_dict_get(b, n, ck, "BoxBounds"), bb, 4) == 4 &&
      (fabs(bb[0]) > 1e-9 || fabs(bb[1]) > 1e-9)) {
    if (strength) *strength = OMA_PATH_TYPE_BY_BOUNDS;
    return OMA_PATH_TYPE_PATH;
  }
  return OMA_PATH_TYPE_BOX;
}

/* ------------------------------------------------------------ Txt2 frame */

typedef struct {
  int kind;               /* /2/0: 0 point, 1 box, 2 path */
  int orientation;        /* /2/1: 0 horizontal, 2 vertical */
  double matrix[6];       /* /2/2: stored -> text space [a b c d tx ty] */
  double t0, t1;          /* /2/6: TextOnPathTRange (segment index + t) */
  gboolean flip;          /* /2/11/0 */
  int effect;             /* /2/11/1 */
  int align;              /* /2/11/2, OMA_PATH_TYPE_ALIGN_BASELINE if absent */
  gboolean closed;        /* last segment ends on the first point */
  size_t nsegs;
  double *points;         /* 8 doubles per segment: p0 c1 c2 p3 (x y), stored space */
} OmaPathTypeFrame;

static inline void
oma_path_type_frame_clear(OmaPathTypeFrame *f)
{
  g_free(f->points);
  memset(f, 0, sizeof *f);
}

/* frame index of story text_index (Txt2 /1/1[text_index]/1/0[0]/0) */
static inline gboolean
oma_path_type_story_frame(const char *txt2, size_t n, unsigned text_index, unsigned *frame_index)
{
  char path[64];
  snprintf(path, sizeof path, "1/#%u/1/0/#0/0", text_index);
  size_t i = oma_pt_walk(txt2, n, oma_pt_top_get(txt2, n, "1"), path);
  double v;
  if (i >= n || !oma_pt_number(txt2, n, i, &v) || v < 0 || v > 1e6 || v != floor(v)) return FALSE;
  *frame_index = (unsigned)v;
  return TRUE;
}

/* Parse frame frame_index of Txt2 (/0/8/0[frame_index]/0). */
static inline gboolean
oma_path_type_frame_parse(const char *txt2, size_t n, unsigned frame_index, OmaPathTypeFrame *out)
{
  memset(out, 0, sizeof *out);
  out->align = OMA_PATH_TYPE_ALIGN_BASELINE;
  out->matrix[0] = out->matrix[3] = 1;
  char path[64];
  snprintf(path, sizeof path, "8/0/#%u/0", frame_index);
  size_t fr = oma_pt_walk(txt2, n, oma_pt_top_get(txt2, n, "0"), path);
  if (fr >= n) return FALSE;
  size_t data = oma_pt_dict_get(txt2, n, fr, "2");
  double v;
  if (data < n) {
    if (oma_pt_number(txt2, n, oma_pt_dict_get(txt2, n, data, "0"), &v)) out->kind = (int)v;
    if (oma_pt_number(txt2, n, oma_pt_dict_get(txt2, n, data, "1"), &v)) out->orientation = (int)v;
    size_t m = oma_pt_dict_get(txt2, n, data, "2");
    if (m < n && oma_pt_numbers(txt2, n, m, out->matrix, 6) != 6) return FALSE;
    double tr[2];
    size_t r = oma_pt_dict_get(txt2, n, data, "6");
    if (r < n && oma_pt_numbers(txt2, n, r, tr, 2) == 2) { out->t0 = tr[0]; out->t1 = tr[1]; }
    size_t ptd = oma_pt_dict_get(txt2, n, data, "11");
    if (ptd < n) {
      if (oma_pt_number(txt2, n, oma_pt_dict_get(txt2, n, ptd, "0"), &v)) out->flip = v != 0;
      if (oma_pt_number(txt2, n, oma_pt_dict_get(txt2, n, ptd, "1"), &v)) out->effect = (int)v;
      if (oma_pt_number(txt2, n, oma_pt_dict_get(txt2, n, ptd, "2"), &v)) out->align = (int)v;
    }
  }
  size_t bz = oma_pt_walk(txt2, n, fr, "1/0");
  if (bz < n) {
    long cnt = oma_pt_numbers(txt2, n, bz, NULL, 0);
    if (cnt < 0 || cnt % 8 || cnt > 8L * 100000) return FALSE;
    out->nsegs = (size_t)cnt / 8;
    out->points = g_new0(double, cnt ? cnt : 1);
    oma_pt_numbers(txt2, n, bz, out->points, (size_t)cnt);
    if (out->nsegs > 1) {
      const double *p = out->points, *q = out->points + 8 * (out->nsegs - 1) + 6;
      out->closed = fabs(p[0] - q[0]) < 1e-6 && fabs(p[1] - q[1]) < 1e-6;
    }
  }
  return TRUE;
}

/* Frame kind for a TySh TextIndex (the authoritative detection). */
static inline int
oma_path_type_frame_kind(const char *txt2, size_t n, unsigned text_index)
{
  unsigned fi;
  OmaPathTypeFrame f;
  if (!oma_path_type_story_frame(txt2, n, text_index, &fi) || !oma_path_type_frame_parse(txt2, n, fi, &f))
    return OMA_PATH_TYPE_UNKNOWN;
  int k = f.kind;
  oma_path_type_frame_clear(&f);
  return k;
}

/* stored -> text space, in place (x' = a x + c y + tx, y' = b x + d y + ty) */
static inline void
oma_path_type_frame_to_text(OmaPathTypeFrame *f)
{
  const double *m = f->matrix;
  for (size_t i = 0; i < f->nsegs * 4; i++) {
    double x = f->points[2 * i], y = f->points[2 * i + 1];
    f->points[2 * i] = m[0] * x + m[2] * y + m[4];
    f->points[2 * i + 1] = m[1] * x + m[3] * y + m[5];
  }
}

/* ------------------------------------------------------------ geometry */

static inline void
oma_pt_bez(const double *s, double t, double *x, double *y)
{
  const double u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
  *x = a * s[0] + b * s[2] + c * s[4] + d * s[6];
  *y = a * s[1] + b * s[3] + c * s[5] + d * s[7];
}

static inline void
oma_pt_dbez(const double *s, double t, double *x, double *y)
{
  const double u = 1 - t;
  *x = 3 * u * u * (s[2] - s[0]) + 6 * u * t * (s[4] - s[2]) + 3 * t * t * (s[6] - s[4]);
  *y = 3 * u * u * (s[3] - s[1]) + 6 * u * t * (s[5] - s[3]) + 3 * t * t * (s[7] - s[5]);
}

/* arc length of segment s over [t0, t1]: 8 x 10-point Gauss-Legendre */
static inline double
oma_pt_seg_length(const double *s, double t0, double t1)
{
  static const double x[5] = { 0.1488743389816312, 0.4333953941292472, 0.6794095682990244,
                               0.8650633666889845, 0.9739065285171717 };
  static const double w[5] = { 0.2955242247147529, 0.2692667193099963, 0.2190863625159820,
                               0.1494513491505806, 0.0666713443086881 };
  double tot = 0;
  for (int k = 0; k < 8; k++) {
    const double a = t0 + (t1 - t0) * k / 8, b = t0 + (t1 - t0) * (k + 1) / 8, h = (b - a) / 2, c = (a + b) / 2;
    for (int j = 0; j < 5; j++)
      for (int sg = -1; sg <= 1; sg += 2) {
        double dx, dy;
        oma_pt_dbez(s, c + sg * h * x[j], &dx, &dy);
        tot += h * w[j] * hypot(dx, dy);
      }
  }
  return tot;
}

typedef struct {
  const double *points;   /* 8 doubles per segment, TEXT space */
  size_t nsegs;
  gboolean closed;
  double *cum;            /* caller array of nsegs + 1: arc length at segment starts */
  double length;
} OmaPathTypeGeom;

static inline void
oma_path_type_geom_init(OmaPathTypeGeom *g, const double *points, size_t nsegs, gboolean closed, double *cum)
{
  g->points = points; g->nsegs = nsegs; g->closed = closed; g->cum = cum;
  cum[0] = 0;
  for (size_t i = 0; i < nsegs; i++) cum[i + 1] = cum[i] + oma_pt_seg_length(points + 8 * i, 0, 1);
  g->length = cum[nsegs];
}

/* arc length at TRange parameter T (segment index + t); closed paths wrap */
static inline double
oma_path_type_geom_s_of_t(const OmaPathTypeGeom *g, double T)
{
  const double n = (double)g->nsegs;
  double laps = 0;
  if (g->nsegs == 0) return 0;
  if (g->closed) { laps = floor(T / n); T -= laps * n; }
  if (T < 0) T = 0;
  size_t i = (size_t)floor(T);
  if (i >= g->nsegs) i = g->nsegs - 1;
  return laps * g->length + g->cum[i] + oma_pt_seg_length(g->points + 8 * i, 0, T - (double)i);
}

/* point and unit direction at arc length s. Direction = derivative at the
 * segment parameter clamped to [0.01, 0.99]; open paths continue straight
 * beyond their ends. */
static inline void
oma_path_type_geom_at(const OmaPathTypeGeom *g, double s, double *px, double *py, double *tx, double *ty)
{
  const double c = OMA_PATH_TYPE_TANGENT_CLAMP;
  if (g->nsegs == 0) { *px = *py = *ty = 0; *tx = 1; return; }
  if (g->closed && g->length > 0) s = fmod(fmod(s, g->length) + g->length, g->length);
  if (!g->closed && (s <= 0 || s >= g->length)) {
    const gboolean start = s <= 0;
    const double *seg = g->points + 8 * (start ? 0 : g->nsegs - 1);
    double dx, dy;
    oma_pt_dbez(seg, start ? c : 1 - c, &dx, &dy);
    double l = hypot(dx, dy);
    if (l < 1e-12) { dx = seg[6] - seg[0]; dy = seg[7] - seg[1]; l = hypot(dx, dy); }
    if (l < 1e-12) { dx = 1; dy = 0; l = 1; }
    dx /= l; dy /= l;
    const double e = start ? s : s - g->length;
    *px = (start ? seg[0] : seg[6]) + dx * e; *py = (start ? seg[1] : seg[7]) + dy * e;
    *tx = dx; *ty = dy;
    return;
  }
  size_t i = 0;
  while (i + 1 < g->nsegs && g->cum[i + 1] <= s) i++;
  const double *seg = g->points + 8 * i, rem = s - g->cum[i], len = g->cum[i + 1] - g->cum[i];
  double t = len > 0 ? rem / len : 0, lo = 0, hi = 1;
  for (int it = 0; it < 40; it++) {          /* Newton with bisection fallback */
    const double f = oma_pt_seg_length(seg, 0, t) - rem;
    if (fabs(f) < 1e-10) break;
    if (f > 0) hi = t; else lo = t;
    double dx, dy;
    oma_pt_dbez(seg, t, &dx, &dy);
    const double sp = hypot(dx, dy), tn = sp > 1e-12 ? t - f / sp : (lo + hi) / 2;
    t = tn > lo && tn < hi ? tn : (lo + hi) / 2;
  }
  oma_pt_bez(seg, t, px, py);
  double dx, dy;
  oma_pt_dbez(seg, t < c ? c : t > 1 - c ? 1 - c : t, &dx, &dy);
  double l = hypot(dx, dy);
  if (l < 1e-12) { dx = seg[6] - seg[0]; dy = seg[7] - seg[1]; l = hypot(dx, dy); }
  *tx = l > 0 ? dx / l : 1; *ty = l > 0 ? dy / l : 0;
}

/* tight bounds of a cubic chain (curve extremes, not the control hull) */
static inline void
oma_path_type_bbox(const double *points, size_t nsegs, double *l, double *t, double *r, double *b)
{
  *l = *t = INFINITY; *r = *b = -INFINITY;
  for (size_t i = 0; i < nsegs; i++) {
    const double *s = points + 8 * i;
    double ts[6] = { 0, 1 };
    int nt = 2;
    for (int k = 0; k < 2; k++) {
      const double p0 = s[k], p1 = s[2 + k], p2 = s[4 + k], p3 = s[6 + k];
      const double A = -p0 + 3 * p1 - 3 * p2 + p3, B = 2 * (p0 - 2 * p1 + p2), C = p1 - p0;
      if (fabs(A) > 1e-12) {
        const double disc = B * B - 4 * A * C;
        if (disc >= 0) {
          const double q = sqrt(disc);
          ts[nt++] = (-B + q) / (2 * A); ts[nt++] = (-B - q) / (2 * A);
        }
      } else if (fabs(B) > 1e-12) ts[nt++] = -C / B;
    }
    for (int j = 0; j < nt; j++) {
      if (ts[j] < 0 || ts[j] > 1) continue;
      double x, y;
      oma_pt_bez(s, ts[j], &x, &y);
      if (x < *l) *l = x;
      if (x > *r) *r = x;
      if (y < *t) *t = y;
      if (y > *b) *b = y;
    }
  }
}

/* ------------------------------------------------------------ layout */

/* Baseline offset for PathTypeData /2 alignment. Positive y moves the baseline below the
 * path. Ascent and descent are Txt2 glyph run /12 and /13. Use font size for em and OS/2
 * cap height for cap_height. */
static inline double
oma_path_type_align_shift(int align, double ascent, double descent, double em, double cap_height)
{
  switch (align) {
  case OMA_PATH_TYPE_ALIGN_ASCENDER: case OMA_PATH_TYPE_ALIGN_EMBOX_TOP: return ascent;
  case OMA_PATH_TYPE_ALIGN_DESCENDER: return -descent;
  case OMA_PATH_TYPE_ALIGN_CAP_HEIGHT: return cap_height;
  case OMA_PATH_TYPE_ALIGN_CENTER: case OMA_PATH_TYPE_ALIGN_EMBOX_CENTER: return ascent - em / 2;
  case OMA_PATH_TYPE_ALIGN_EMBOX_BOTTOM: return ascent - em;
  default: return 0;
  }
}

typedef struct {
  double px, py;          /* point on the path (text space) */
  double tx, ty;          /* unit direction the glyph's x axis takes */
  double ox, oy;          /* local offset added before rotation: (-w/2, a - b) */
} OmaPathTypeGlyph;

enum { OMA_PATH_TYPE_LEFT = 0, OMA_PATH_TYPE_CENTER_JUSTIFY = 1, OMA_PATH_TYPE_RIGHT = 2 };

/* Place n glyphs. pens[i]: pen x in the composed line; widths[i]: font
 * advance without kerning/tracking; line_width: for centre/right; shift:
 * oma_path_type_align_shift(); bshift: per-glyph baseline shift (+ up) or
 * NULL; flip: PathTypeData /0 (lay out on the reversed path from t1). */
static inline void
oma_path_type_place(const OmaPathTypeGeom *g, double t0, double t1, gboolean flip, int justification,
                    double line_width, double shift, size_t n, const double *pens, const double *widths,
                    const double *bshift, OmaPathTypeGlyph *out)
{
  const double s0 = oma_path_type_geom_s_of_t(g, t0), s1 = oma_path_type_geom_s_of_t(g, t1);
  const double L = s1 - s0;
  const double j = justification == OMA_PATH_TYPE_CENTER_JUSTIFY ? (L - line_width) / 2 :
                   justification == OMA_PATH_TYPE_RIGHT ? L - line_width : 0;
  const double start = flip ? g->length - s1 : s0;
  for (size_t i = 0; i < n; i++) {
    double s = start + j + pens[i] + widths[i] / 2, px, py, tx, ty;
    oma_path_type_geom_at(g, flip ? g->length - s : s, &px, &py, &tx, &ty);
    if (flip) { tx = -tx; ty = -ty; }
    out[i].px = px; out[i].py = py; out[i].tx = tx; out[i].ty = ty;
    out[i].ox = -widths[i] / 2;
    out[i].oy = shift - (bshift ? bshift[i] : 0);
  }
}

/* Vertical type on a path (frame /2/1 = 2): call oma_path_type_place() with the column's
 * vertical pens and advances (em for upright glyphs; the glyph's em-box centre sits on the
 * path at pen + advance / 2), then turn each glyph with this: direction = tangent turned
 * -90 degrees, the glyph's horizontal centre and em-box centre (ascent - em/2 above the
 * baseline) on the path. hwidth = the glyph's horizontal advance. */
static inline void
oma_path_type_vertical(OmaPathTypeGlyph *g, double hwidth, double ascent, double em, double bshift)
{
  const double tx = g->tx, ty = g->ty;
  g->tx = ty; g->ty = -tx;
  g->ox = -hwidth / 2;
  g->oy = ascent - em / 2 - bshift;
}

/* glyph-local point (pen origin on the baseline, y down) -> text space */
static inline void
oma_path_type_map(const OmaPathTypeGlyph *g, double gx, double gy, double *x, double *y)
{
  const double u = gx + g->ox, v = gy + g->oy;
  *x = g->px + g->tx * u - g->ty * v;
  *y = g->py + g->ty * u + g->tx * v;
}

/* ------------------------------------------------------------ writing */

static inline void
oma_pt_fmt(GString *s, double v)
{
  char buf[G_ASCII_DTOSTR_BUF_SIZE];
  if (v == 0) v = 0;                         /* no "-0" */
  g_ascii_formatd(buf, sizeof buf, "%.6f", v);
  /* trim trailing zeros but keep one decimal: EngineData integers can mean
   * 16.16 fixed point in some fields, so reals always carry a point */
  char *e = buf + strlen(buf);
  while (e > buf + 1 && e[-1] == '0' && e[-2] != '.') *--e = 0;
  g_string_append(s, buf);
}

/* Txt2 frame entry for type on a path (replaces the story's point frame):
 *   << /0 << /1 << /0 [ points ] >> /2 << /0 2 /2 [ matrix ] /6 [ t0 t1 ]
 *   [/11 << [/0 true] [/2 align] /22 0.025 >>] >> >> >>
 * points: stored space, 8 per segment; matrix: stored -> text space
 * (PSD: translate(-bbox min)); align < 0 and !flip omit /11. */
static inline void
oma_path_type_frame_write(GString *s, const double *points, size_t nsegs, const double matrix[6],
                          double t0, double t1, gboolean flip, int align)
{
  g_string_append(s, "<< /0 << /1 << /0 [ ");
  for (size_t i = 0; i < nsegs * 8; i++) { oma_pt_fmt(s, points[i]); g_string_append_c(s, ' '); }
  g_string_append(s, "] >> /2 << /0 2 /2 [ ");
  for (int i = 0; i < 6; i++) { oma_pt_fmt(s, matrix[i]); g_string_append_c(s, ' '); }
  g_string_append(s, "] /6 [ ");
  oma_pt_fmt(s, t0); g_string_append_c(s, ' '); oma_pt_fmt(s, t1);
  g_string_append(s, " ]");
  if (flip || align >= 0) {
    g_string_append(s, " /11 <<");
    if (flip) g_string_append(s, " /0 true");
    if (align >= 0) g_string_append_printf(s, " /2 %d", align);
    g_string_append(s, " /22 0.025 >>");
  }
  g_string_append(s, " >> >> >>");
}

/* EngineData /Rendered child for path type: replaces "/ShapeType 0 ...
 * /Cookie << <shape-key> << /ShapeType 0 /PointBase [ 0.0 0.0 ] ..." of a
 * point record. Writes the child's ShapeType through the cookie. */
static inline void
oma_path_type_cookie_write(GString *s, double l, double t, double r, double b)
{
  g_string_append(s, "/ShapeType 1 /Procession 0 /Lines << /WritingDirection 0 /Children [ ] >> "
                     "/Cookie << /Photoshop << /ShapeType 1 /BoxBounds [ ");
  oma_pt_fmt(s, l); g_string_append_c(s, ' '); oma_pt_fmt(s, t); g_string_append_c(s, ' ');
  oma_pt_fmt(s, r); g_string_append_c(s, ' '); oma_pt_fmt(s, b);
  g_string_append(s, " ] /Base << /ShapeType 1 /TransformPoint0 [ 1.0 0.0 ] /TransformPoint1 [ 0.0 1.0 ] "
                     "/TransformPoint2 [ 0.0 0.0 ] >> >> >>");
}

#endif
