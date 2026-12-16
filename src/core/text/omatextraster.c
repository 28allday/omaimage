/* PSD Smooth coverage for horizontal SFNT text. Shape at the document's original
 * resolution. Only rasterisation uses a four-times hinted monochrome face; changing the
 * Pango context would also change advances, wrapping and caret positions. Large type
 * retains fractional origins and uses conservative outline coverage instead.
 * Unsupported fonts/decorations/transforms fall back before painting anything. */
#include "omatextraster.h"
#include <hb-ot.h>
#include <pango/pangofc-font.h>
#include <cairo-ft.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include FT_FONT_FORMATS_H
#include FT_TRUETYPE_TABLES_H
#include FT_OUTLINE_H

#define MAX_PIXELS (2 * 1024 * 1024)
#define MAX_GLYPHS 32768

#include "omatextprecision.inc"
#include "omatexttracking.inc"
#include "omatextleading.inc"
#include "omatextalignment.inc"
#include "omatextpoint.inc"

static gboolean bounds (cairo_surface_t *surface, PangoRectangle *rect);

static int
rectangle_shift (cairo_scaled_font_t *font, unsigned long glyph)
{
  /* Rounding an outline to 26.6 before grid fitting can cross a half-pixel
   * boundary. PSD rounds these simple bars from the original scale.
   * Keep the hinted width/thickness, correcting only a proven double-rounding
   * displacement. No character or font identity is involved. */
  FT_Face face = cairo_ft_scaled_font_lock_face (font);
  int shift = 0;
  if (!face) return 0;
  if (!face->size || !face->units_per_EM ||
      FT_Load_Glyph (face, glyph, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP)) goto done;
  FT_Outline *outline = &face->glyph->outline;
  if (face->glyph->format != FT_GLYPH_FORMAT_OUTLINE ||
      outline->n_points != 4 || outline->n_contours != 1) goto done;
  FT_Pos bottom = outline->points[0].y, top = bottom;
  for (int i = 0; i < 4; i++) {
    FT_Vector p = outline->points[i], q = outline->points[(i + 1) % 4];
    if (FT_CURVE_TAG (outline->tags[i]) != FT_CURVE_TAG_ON ||
        (p.x == q.x) == (p.y == q.y)) goto done;
    bottom = MIN (bottom, p.y); top = MAX (top, p.y);
  }
  if (top <= bottom) goto done;
  /* The font's integer-ppem flag also applies to the native hinting scale. */
  TT_Header *head = FT_Get_Sfnt_Table (face, ft_sfnt_head);
  double scale = head && (head->Flags & 8) ?
      face->size->metrics.y_ppem / (double)face->units_per_EM :
      face->size->metrics.y_scale / (65536. * 64);
  double exact = top * scale, quantized = round (exact * 64) / 64.;
  double delta = round (exact) - round (quantized);
  if (fabs (delta) != 1) goto done;
  if (FT_Load_Glyph (face, glyph, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_MONO) ||
      face->glyph->format != FT_GLYPH_FORMAT_OUTLINE ||
      face->glyph->outline.n_points != 4) goto done;
  double hinted = face->glyph->outline.points[0].y / 64.;
  for (int i = 1; i < 4; i++)
    hinted = MAX (hinted, face->glyph->outline.points[i].y / 64.);
  if (hinted == round (quantized)) shift = -(int)delta;
done:
  cairo_ft_scaled_font_unlock_face (font);
  return shift;
}

static gboolean
large_glyph (cairo_t *draw, cairo_t *scratch, const cairo_glyph_t *glyph)
{
  /* Measure relative to the glyph origin, independently of the document's fractional
   * baseline. Place exact half-sample top bearings one sample higher. This includes
   * composite accents and rules; it is a coverage adjustment, never a change to shaping or
   * advances. Reuse a scratch context so path copying stays linear in glyph count. */
  cairo_glyph_t origin = { glyph->index, 0, 0 };
  cairo_new_path (scratch);
  cairo_glyph_path (scratch, &origin, 1);
  double x1, y1, x2, y2;
  cairo_path_extents (scratch, &x1, &y1, &x2, &y2);
  double top = -y1 * 4;
  double dy = glyph->y - (fabs (top - floor (top) - .5) < 1e-7 ? .25 : 0);
  cairo_path_t *path = cairo_copy_path (scratch);
  gboolean ok = !path->status && !cairo_status (scratch);
  if (ok) {
    for (int i = 0; i < path->num_data; i += path->data[i].header.length)
      for (int j = 1; j < path->data[i].header.length; j++) {
        path->data[i+j].point.x += glyph->x;
        path->data[i+j].point.y += dy;
      }
    cairo_append_path (draw, path);
    ok = !cairo_status (draw);
  }
  cairo_path_destroy (path);
  return ok;
}

static gboolean
large_mask (cairo_t *cr, cairo_surface_t *outline, gsize *used, gboolean measuring)
{
  PangoRectangle rect;
  if (!bounds (outline, &rect)) return FALSE;
  if (!rect.width || !rect.height) return TRUE;
  int width = rect.width * 4, height = rect.height * 4;
  gsize area = (gsize)width * height;
  if (area > MAX_PIXELS * 16 - *used) return FALSE;
  *used += area;
  cairo_surface_t *mask = NULL;
  if (!measuring) {
    mask = cairo_image_surface_create (CAIRO_FORMAT_A8, width, height);
    if (cairo_surface_status (mask)) { cairo_surface_destroy (mask); return FALSE; }
    cairo_t *paint = cairo_create (mask);
    cairo_set_source_surface (paint, outline, -rect.x * 4, -rect.y * 4);
    cairo_paint (paint);
    gboolean ok = !cairo_status (paint);
    cairo_destroy (paint);
    if (!ok) { cairo_surface_destroy (mask); return FALSE; }
    cairo_surface_flush (mask);
    unsigned char *data = cairo_image_surface_get_data (mask);
    int stride = cairo_image_surface_get_stride (mask);
    for (int row = 0; row < height; row++) for (int col = 0; col < width; col++)
      data[row * stride + col] = data[row * stride + col] ? 255 : 0;
    cairo_surface_mark_dirty (mask);
  }
  cairo_save (cr);
  cairo_identity_matrix (cr);
  if (measuring) {
    /* Same device bounds, without allocating coverage just to measure it. */
    cairo_rectangle (cr, rect.x * 4, rect.y * 4, width, height);
    cairo_fill (cr);
  } else cairo_mask_surface (cr, mask, rect.x * 4, rect.y * 4);
  cairo_restore (cr);
  if (mask) cairo_surface_destroy (mask);
  return TRUE;
}

gboolean
oma_text_raster_rectangle (cairo_t *cr, double x, double y,
                           double width, double height, gboolean paragraph)
{
  cairo_matrix_t m;
  cairo_get_matrix (cr, &m);
  if (cairo_status (cr) || cairo_get_operator (cr) != CAIRO_OPERATOR_OVER ||
      m.xx != 1 || m.yy != 1 || m.xy || m.yx ||
      !isfinite (x) || !isfinite (y) || !isfinite (width) || !isfinite (height) ||
      width <= 0 || height <= 0 || fabs (x + m.x0) > 1000000 ||
      fabs (y + m.y0) > 1000000 || width > 8000 || height > 8000) return FALSE;
  /* Round thickness before sampling the two edges. */
  double h = round (height * 4) / 4;
  if (!h) return FALSE;
  double edge=(x+m.x0+width)*4;
  int left=round((x+m.x0)*4),right=paragraph?floor(edge)+1:ceil(edge);
  int top = round ((y + m.y0 + (height - h) / 2) * 4), bottom = top + round (h * 4);
  int x1 = floor (left / 4.), y1 = floor (top / 4.);
  int w = ceil (right / 4.) - x1, rows = ceil (bottom / 4.) - y1;
  if (w <= 0 || rows <= 0) return TRUE;
  if ((guint64)w * rows > MAX_PIXELS) return FALSE;
  cairo_surface_t *mask = cairo_image_surface_create (CAIRO_FORMAT_A8, w, rows);
  if (cairo_surface_status (mask)) { cairo_surface_destroy (mask); return FALSE; }
  unsigned char *data = cairo_image_surface_get_data (mask);
  int stride = cairo_image_surface_get_stride (mask);
  for (int row = 0; row < rows; row++) for (int col = 0; col < w; col++) {
    int dx = MAX (0, MIN ((x1 + col + 1) * 4, right) - MAX ((x1 + col) * 4, left));
    int dy = MAX (0, MIN ((y1 + row + 1) * 4, bottom) - MAX ((y1 + row) * 4, top));
    data[row * stride + col] = (dx * dy * 255 + 8) / 16;
  }
  cairo_surface_mark_dirty (mask);
  cairo_mask_surface (cr, mask, x1 - m.x0, y1 - m.y0);
  cairo_surface_destroy (mask);
  return TRUE;
}

static gboolean
supported (PangoLayoutRun *run, gboolean measuring)
{
  PangoFont *font = run->item->analysis.font;
  if (!font || !PANGO_IS_FC_FONT (font) || !PANGO_IS_CAIRO_FONT (font) ||
      run->item->analysis.gravity != PANGO_GRAVITY_SOUTH ||
      (run->item->analysis.level & 1)) return FALSE;
  for (GSList *a = run->item->analysis.extra_attrs; a; a = a->next) {
    PangoAttribute *attr = a->data;
    switch (attr->klass->type) {
    case PANGO_ATTR_BACKGROUND:
    case PANGO_ATTR_BACKGROUND_ALPHA:
    case PANGO_ATTR_SHAPE:
    case PANGO_ATTR_OVERLINE:
      return FALSE;
    case PANGO_ATTR_UNDERLINE:
    case PANGO_ATTR_STRIKETHROUGH:
      if (!measuring && ((PangoAttrInt *)attr)->value) return FALSE;
      break;
    default: break;
    }
  }
  FcPattern *pattern = pango_fc_font_get_pattern (PANGO_FC_FONT (font));
  FcBool embolden = FcFalse;
  FcMatrix *matrix = NULL;
  FcPatternGetBool (pattern, FC_EMBOLDEN, 0, &embolden);
  if (embolden) return FALSE;
  /* PSD character scale is a diagonal face matrix; the scaled font's
   * own matrix carries it into the four-times face (font_at_four). */
  for (int i = 0; FcPatternGetMatrix (pattern, FC_MATRIX, i, &matrix) == FcResultMatch; i++)
    if (!matrix || matrix->xy != 0 || matrix->yx != 0 || !(matrix->xx > 0) || !(matrix->yy > 0)) return FALSE;
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  FT_Face face = pango_fc_font_lock_face (PANGO_FC_FONT (font));
  G_GNUC_END_IGNORE_DEPRECATIONS
  if (!face) return FALSE;
  const char *format = FT_Get_Font_Format (face);
  gboolean ok = FT_IS_SCALABLE (face) && !FT_HAS_MULTIPLE_MASTERS (face) &&
      !FT_HAS_COLOR (face) && format && (!strcmp (format, "TrueType") || !strcmp (format, "CFF"));
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  pango_fc_font_unlock_face (PANGO_FC_FONT (font));
  G_GNUC_END_IGNORE_DEPRECATIONS
  for (int i = 0; ok && i < run->glyphs->num_glyphs; i++)
    if (run->glyphs->glyphs[i].glyph & PANGO_GLYPH_UNKNOWN_FLAG) ok = FALSE;
  return ok;
}

static cairo_scaled_font_t *
font_at_four (PangoFont *font)
{
  cairo_scaled_font_t *original = pango_cairo_font_get_scaled_font (PANGO_CAIRO_FONT (font));
  if (!original || cairo_scaled_font_status (original)) return NULL;
  /* A face inherited from the original context can retain FT_LOAD_NO_HINTING
   * despite new Cairo options. Make a resolved face with explicit options. */
  FcPattern *pattern = FcPatternDuplicate (pango_fc_font_get_pattern (PANGO_FC_FONT (font)));
  if (!pattern) return NULL;
  FcPatternDel (pattern, FC_HINTING); FcPatternAddBool (pattern, FC_HINTING, FcTrue);
  FcPatternDel (pattern, FC_AUTOHINT); FcPatternAddBool (pattern, FC_AUTOHINT, FcFalse);
  FcPatternDel (pattern, FC_HINT_STYLE); FcPatternAddInteger (pattern, FC_HINT_STYLE, FC_HINT_FULL);
  FcPatternDel (pattern, FC_ANTIALIAS); FcPatternAddBool (pattern, FC_ANTIALIAS, FcFalse);
  cairo_font_face_t *face = cairo_ft_font_face_create_for_pattern (pattern);
  FcPatternDestroy (pattern);
  cairo_matrix_t fm, ctm;
  cairo_scaled_font_get_font_matrix (original, &fm);
  if (!isfinite (fm.xx) || !isfinite (fm.yy) || !isfinite (fm.xy) || !isfinite (fm.yx) ||
      fabs (fm.xx) + fabs (fm.xy) > 2048 || fabs (fm.yy) + fabs (fm.yx) > 2048) {
    cairo_font_face_destroy (face); return NULL;
  }
  cairo_matrix_init_scale (&ctm, 4, 4);
  cairo_font_options_t *options = cairo_font_options_create ();
  cairo_font_options_set_hint_style (options, CAIRO_HINT_STYLE_FULL);
  cairo_font_options_set_antialias (options, CAIRO_ANTIALIAS_NONE);
  cairo_scaled_font_t *result = cairo_scaled_font_create (face, &fm, &ctm, options);
  cairo_font_options_destroy (options);
  cairo_font_face_destroy (face);
  if (cairo_scaled_font_status (result)) {
    cairo_scaled_font_destroy (result); return NULL;
  }
  return result;
}


/* the reference editor’s Smooth type samples the hinted four-times outline at sample
 * centres, with no dropout control. Edges follow FreeType's
 * profile convention: a monotonic run of segments includes the samples on
 * both of its ends, so a bar edge exactly on a sample centre stays inked.
 * Inside a run each shared vertex counts once.
 * Isolated quarter turns with exactly representable control deltas can also
 * land on different sides of a sample centre when traversed in reverse. */
typedef struct { double x0, y0, x1, y1; int contour, dir; gboolean closed_end; guint curve; } SampleEdge;
typedef struct {
  double x, y, dx, dy, shift_x, shift_y;
  gboolean horizontal_start;
  int chords;
} SampleQuarterTurn;
typedef struct { GArray *edges, *curves; double cx, cy, sx, sy; int contour; guint curve; } SamplePath;
typedef struct { double x, adjusted; int dir; } SampleCross;
typedef struct { cairo_surface_t *mask; int left, top; } SampleGlyph;

static void
sample_line (SamplePath *p, double x, double y)
{
  SampleEdge e = { p->cx, p->cy, x, y, p->contour, y > p->cy ? 1 : y < p->cy ? -1 : 0, FALSE, p->curve };
  if (e.x0 != e.x1 || e.y0 != e.y1) g_array_append_val (p->edges, e);
  p->cx = x; p->cy = y;
}
static int
sample_move (const FT_Vector *to, void *user)
{
  SamplePath *p = user;
  if (p->cx != p->sx || p->cy != p->sy) sample_line (p, p->sx, p->sy);
  p->contour++;
  p->cx = p->sx = to->x / 64.; p->cy = p->sy = to->y / 64.;
  return 0;
}
static int
sample_line_to (const FT_Vector *to, void *user)
{
  sample_line (user, to->x / 64., to->y / 64.);
  return 0;
}
/* A half-grid tie belongs to the starting side of the directed segment. */
static double
sample_origin_shift (double x, double direction)
{
  const double z = x * 32., low = floor (z), frac = z - low;
  return (low + (frac > .5 || (frac == .5 && direction < 0))) / 32. - x;
}

static double
sample_turn_parameter (const SampleQuarterTurn *turn, double y)
{
  const double f = CLAMP ((y - turn->y) / turn->dy, 0., 1.);
  return turn->horizontal_start ? sqrt (f) : 1. - sqrt (1. - f);
}

static double
sample_turn_x (const SampleQuarterTurn *turn, double t)
{
  const double s = 1. - t;
  return turn->x + turn->dx * (turn->horizontal_start ? 1. - s*s : t*t);
}

static double
sample_turn_y (const SampleQuarterTurn *turn, double t)
{
  const double s = 1. - t;
  return turn->y + turn->dy * (turn->horizontal_start ? t*t : 1. - s*s);
}

static double
sample_turn_crossing (const SampleQuarterTurn *turn, double y, double ordinary)
{
  const double shifted_y = y - turn->shift_y;
  if (shifted_y <= MIN (turn->y, turn->y + turn->dy) ||
      shifted_y >= MAX (turn->y, turn->y + turn->dy)) return ordinary;
  const double anchored = turn->shift_x + sample_turn_x (turn, sample_turn_parameter (turn, shifted_y));
  if (floor (ordinary - .5) == floor (anchored - .5) && ordinary != floor (ordinary) + .5 &&
      anchored != floor (anchored) + .5) return ordinary;

  /* Compare the anchored crossing with one computed as a displacement along
   * a directed chord. Move an edge past a centre only when both agree. */
  const int n = turn->chords;
  const int index = MIN ((int)floor (sample_turn_parameter (turn, y) * n), n-1);
  const double a = (double)index / n, b = (double)(index+1) / n;
  const double ya = sample_turn_y (turn, a), yb = sample_turn_y (turn, b);
  const double xa = sample_turn_x (turn, a), xb = sample_turn_x (turn, b);
  if (yb == ya) return ordinary;
  const double directed = xa + trunc (64. * ((y - ya) / (yb - ya))) / 64. * (xb - xa);
  const double middle = CLAMP (ordinary, MIN (anchored, directed), MAX (anchored, directed));
  return floor (ordinary) == floor (middle) ? middle : ordinary;
}

static int
sample_conic (const FT_Vector *c, const FT_Vector *to, void *user)
{
  SamplePath *p = user;
  const double x0 = p->cx, y0 = p->cy, cx = c->x / 64., cy = c->y / 64., x1 = to->x / 64., y1 = to->y / 64.;
  const double dx = x1 - x0, dy = y1 - y0;
  const gboolean horizontal_start = cy == y0 && cx == x1;
  if (dx != 0 && dy != 0 && (horizontal_start || (cx == x0 && cy == y1)) &&
      dx*32. == trunc (dx*32.) && dy*32. == trunc (dy*32.)) {
    SampleQuarterTurn turn = {x0, y0, dx, dy, sample_origin_shift (x0, dx),
                             sample_origin_shift (y0, dy), horizontal_start, 32};
    if (turn.shift_x != 0 || turn.shift_y != 0) {
      while (turn.chords < 1024 && MAX (fabs (dx), fabs (dy)) > turn.chords * turn.chords / 64.)
        turn.chords *= 2;
      g_array_append_val (p->curves, turn);
      p->curve = p->curves->len;
    }
  }
  for (int i = 1; i <= 64; i++) {
    const double t = i / 64., s = 1 - t;
    sample_line (p, s * s * x0 + 2 * s * t * cx + t * t * x1, s * s * y0 + 2 * s * t * cy + t * t * y1);
  }
  p->curve = 0;
  return 0;
}
static int
sample_cubic (const FT_Vector *c1, const FT_Vector *c2, const FT_Vector *to, void *user)
{
  SamplePath *p = user;
  const double x0 = p->cx, y0 = p->cy, ax = c1->x / 64., ay = c1->y / 64.;
  const double bx = c2->x / 64., by = c2->y / 64., x1 = to->x / 64., y1 = to->y / 64.;
  for (int i = 1; i <= 64; i++) {
    const double t = i / 64., s = 1 - t;
    sample_line (p, s * s * s * x0 + 3 * s * s * t * ax + 3 * s * t * t * bx + t * t * t * x1,
                    s * s * s * y0 + 3 * s * s * t * ay + 3 * s * t * t * by + t * t * t * y1);
  }
  return 0;
}
static int
sample_cross_compare (const void *a, const void *b)
{
  const double d = ((const SampleCross *)a)->x - ((const SampleCross *)b)->x;
  return d < 0 ? -1 : d > 0;
}
static void
sample_glyph_free (gpointer data)
{
  SampleGlyph *g = data;
  if (g->mask) cairo_surface_destroy (g->mask);
  g_free (g);
}

/* The glyph's four-times monochrome samples, positioned from its origin. */
static SampleGlyph *
sample_glyph (cairo_scaled_font_t *font, unsigned long index, gsize *used)
{
  FT_Face face = cairo_ft_scaled_font_lock_face (font);
  if (!face) return NULL;
  SampleGlyph *result = NULL;
  if (FT_Load_Glyph (face, index, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_MONO) ||
      face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) goto done;
  FT_Outline *outline = &face->glyph->outline;
  result = g_new0 (SampleGlyph, 1);
  if (!outline->n_points) goto done;
  FT_BBox box;
  FT_Outline_Get_CBox (outline, &box);
  const int x0 = (int)floor (box.xMin / 64.) - 1, x1 = (int)ceil (box.xMax / 64.) + 1;
  const int y0 = (int)floor (box.yMin / 64.) - 1, y1 = (int)ceil (box.yMax / 64.) + 1;
  const int width = x1 - x0, height = y1 - y0;
  if (width <= 0 || height <= 0 || (gsize)width * height > MAX_PIXELS * 16 - *used) {
    g_clear_pointer (&result, sample_glyph_free); goto done;
  }
  *used += (gsize)width * height;
  SamplePath path = { .edges = g_array_new (FALSE, FALSE, sizeof (SampleEdge)),
                      .curves = g_array_new (FALSE, FALSE, sizeof (SampleQuarterTurn)) };
  const FT_Outline_Funcs funcs = { sample_move, sample_line_to, sample_conic, sample_cubic, 0, 0 };
  if (FT_Outline_Decompose (outline, &funcs, &path)) {
    g_array_free (path.curves, TRUE); g_array_free (path.edges, TRUE); g_clear_pointer (&result, sample_glyph_free); goto done;
  }
  sample_line (&path, path.sx, path.sy);
  /* A segment closes its end when the next one in its contour leaves the
   * monotonic run (turns or is flat). */
  for (guint i = 0; i < path.edges->len; i++) {
    SampleEdge *e = &g_array_index (path.edges, SampleEdge, i);
    guint next = i + 1;
    if (next >= path.edges->len || g_array_index (path.edges, SampleEdge, next).contour != e->contour) {
      next = i;
      while (next > 0 && g_array_index (path.edges, SampleEdge, next - 1).contour == e->contour) next--;
    }
    e->closed_end = g_array_index (path.edges, SampleEdge, next).dir != e->dir;
  }
  unsigned char *ink = g_malloc0 ((gsize)width * height);
  int top = height, bottom = -1, left = width, right = -1;
  GArray *cross = g_array_new (FALSE, FALSE, sizeof (SampleCross));
  for (int row = 0; row < height; row++) {
    const double y = y1 - row - .5;   /* outline y is up */
    g_array_set_size (cross, 0);
    for (guint i = 0; i < path.edges->len; i++) {
      const SampleEdge *e = &g_array_index (path.edges, SampleEdge, i);
      if (!e->dir || y < MIN (e->y0, e->y1) || y > MAX (e->y0, e->y1) ||
          (y == e->y1 && !e->closed_end)) continue;
      const double x = e->x0 + (y - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
      const double adjusted = e->curve ? sample_turn_crossing (&g_array_index (path.curves, SampleQuarterTurn, e->curve-1), y, x) : x;
      const SampleCross c = { x, adjusted, e->dir };
      g_array_append_val (cross, c);
    }
    if (cross->len > 1) qsort (cross->data, cross->len, sizeof (SampleCross), sample_cross_compare);
    /* Two crossings in one cell can bound a thin stroke or cancel winding.
     * Their relative order and coverage come from the original outline. */
    for (guint i = 0; i < cross->len; i++) {
      SampleCross *c = &g_array_index (cross, SampleCross, i);
      if (c->x != c->adjusted &&
          (!i || floor (g_array_index (cross, SampleCross, i-1).x) != floor (c->x)) &&
          (i+1 == cross->len || floor (g_array_index (cross, SampleCross, i+1).x) != floor (c->x)))
        c->x = c->adjusted;
    }
    int winding = 0;
    for (guint i = 0; i + 1 < cross->len; i++) {
      winding += g_array_index (cross, SampleCross, i).dir;
      if (!winding) continue;
      const double a = g_array_index (cross, SampleCross, i).x - x0;
      const double b = g_array_index (cross, SampleCross, i + 1).x - x0;
      for (int col = MAX (0, (int)ceil (a - .5)); col < width && col + .5 <= b; col++) {
        ink[(gsize)row * width + col] = 255;
        top = MIN (top, row); bottom = MAX (bottom, row);
        left = MIN (left, col); right = MAX (right, col);
      }
    }
  }
  g_array_free (cross, TRUE);
  g_array_free (path.curves, TRUE);
  g_array_free (path.edges, TRUE);
  if (bottom >= 0) {
    /* Only lit samples: recorded ink extents decide the layer bounds. */
    result->mask = cairo_image_surface_create (CAIRO_FORMAT_A8, right - left + 1, bottom - top + 1);
    if (cairo_surface_status (result->mask)) {
      g_free (ink); g_clear_pointer (&result, sample_glyph_free); goto done;
    }
    unsigned char *data = cairo_image_surface_get_data (result->mask);
    const int stride = cairo_image_surface_get_stride (result->mask);
    for (int row = top; row <= bottom; row++)
      memcpy (data + (gsize)(row - top) * stride, ink + (gsize)row * width + left, right - left + 1);
    cairo_surface_mark_dirty (result->mask);
    result->left = x0 + left; result->top = top - y1;
  }
  g_free (ink);
done:
  cairo_ft_scaled_font_unlock_face (font);
  return result;
}

double
oma_text_tracking_offset (PangoLayout *layout, PangoLayoutLine *line, PangoLayoutRun *run,
                          OmaTextTracking *state)
{
  if (line != state->line) {
    const char *text = pango_layout_get_text (layout);
    if (!state->cursor || state->cursor > text + line->start_index) {
      state->cursor = text; state->character = 0; state->length = strlen (text);
    }
    while (state->cursor < text + line->start_index && *state->cursor) {
      state->cursor = g_utf8_next_char (state->cursor);
      ++state->character;
    }
    state->line = line;
    state->valid = state->cursor == text + line->start_index &&
        tracking_line_policy (layout, line, state->character, state->length, &state->initial);
  }
  if (!state->valid) return 0;
  return (tracking_before (state->initial) - tracking_before (tracking_units (run))) / (double) PANGO_SCALE;
}

static cairo_surface_t *
record (PangoLayout *layout, double x0, double y0,
        double red, double green, double blue, double alpha, gboolean measuring,
        const OmaTextRasterRule *rules, guint rule_count)
{
  oma_text_leading_attributes (layout);
  oma_text_optical_refresh (layout);
  /* Font descriptions here must refer to an untransformed layout context. */
  const PangoMatrix *m = pango_context_get_matrix (pango_layout_get_context (layout));
  if (m && (m->xx != 1 || m->yy != 1 || m->xy || m->yx)) return NULL;
  PangoRectangle initial;
  pango_layout_get_pixel_extents (layout, &initial, NULL);
  if (initial.width > 8000 || initial.height > 8000 ||
      (guint64)MAX (0, initial.width) * MAX (0, initial.height) > MAX_PIXELS) return NULL;
  cairo_surface_t *surface = cairo_recording_surface_create (CAIRO_CONTENT_COLOR_ALPHA, NULL);
  cairo_t *cr = cairo_create (surface);
  cairo_scale (cr, 4, 4);
  cairo_set_antialias (cr, CAIRO_ANTIALIAS_NONE);
  PangoLayoutIter *it = pango_layout_get_iter (layout);
  guint count = 0, runs = 0;
  gsize masks_used = 0;
  gboolean ok = TRUE;
  PangoLayoutLine *tracking_line = NULL;
  gboolean tracking_valid = FALSE;
  gint initial_tracking = 0, tracking_character = 0;
  const char *tracking_text = pango_layout_get_text (layout), *tracking_cursor = tracking_text;
  const gsize tracking_length = strlen (tracking_text);
  do {
    PangoLayoutRun *run = pango_layout_iter_get_run_readonly (it);
    if (!run) continue;
    if (!oma_text_line_visible (layout, run->item->offset)) continue;
    count += run->glyphs->num_glyphs;
    if (++runs > 4096 || count > MAX_GLYPHS || !supported (run, measuring)) { ok = FALSE; break; }
    cairo_scaled_font_t *font = font_at_four (run->item->analysis.font);
    if (!font) { ok = FALSE; break; }
    double r = red, g = green, b = blue, a = alpha, attr_alpha = -1;
    gboolean colored = FALSE;
    for (GSList *attrs = run->item->analysis.extra_attrs; attrs; attrs = attrs->next) {
      PangoAttribute *attr = attrs->data;
      if (attr->klass->type == PANGO_ATTR_FOREGROUND) {
        PangoColor c = ((PangoAttrColor *)attr)->color;
        r = c.red / 65535.; g = c.green / 65535.; b = c.blue / 65535.;
        colored = TRUE;
      } else if (attr->klass->type == PANGO_ATTR_FOREGROUND_ALPHA)
        attr_alpha = ((PangoAttrInt *)attr)->value / 65535.;
    }
    a = attr_alpha >= 0 ? attr_alpha : colored ? 1 : alpha;
    /* An outlined or unfilled run (the reference editor’s StrokeFlag and FillFlag). */
    OmaTextOutline edge;
    oma_text_run_outline (run, &edge);
    cairo_set_source_rgba (cr, r, g, b, a);
    cairo_set_scaled_font (cr, font);
    PangoRectangle logical;
    pango_layout_iter_get_run_extents (it, NULL, &logical);
    double x = x0 + logical.x / (double)PANGO_SCALE +
        oma_text_alignment_offset (layout, run->item->offset);
    PangoLayoutLine *line = pango_layout_iter_get_line_readonly (it);
    if (line != tracking_line) {
      tracking_line = line;
      while (tracking_cursor < tracking_text + line->start_index) {
        tracking_cursor = g_utf8_next_char (tracking_cursor);
        ++tracking_character;
      }
      tracking_valid = tracking_cursor == tracking_text + line->start_index &&
          tracking_line_policy (layout, line, tracking_character, tracking_length, &initial_tracking);
    }
    if (tracking_valid)
      x += (tracking_before (initial_tracking) - tracking_before (tracking_units (run))) / (double) PANGO_SCALE;
    double y = y0 + pango_layout_iter_get_run_baseline (it) / (double)PANGO_SCALE +
        oma_text_leading_offset (layout, run->item->offset);
    cairo_matrix_t fm;
    cairo_scaled_font_get_font_matrix (font, &fm);
    const gboolean big = fabs (fm.yy) > 100;
    GHashTable *shifts = big ? NULL : g_hash_table_new (g_direct_hash, g_direct_equal);
    GHashTable *samples = big ? NULL : g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, sample_glyph_free);
    const double run_x = x;
    /* One pass fills the glyphs. An outlined run has a second that strokes
     * their outlines, centred on them: before the fill when the outline lies
     * under it, after it otherwise. */
    for (int pass = 0; ok && pass < (edge.width > 0 ? 2 : 1); pass++) {
    const gboolean stroking = edge.width > 0 && (pass == 0) == (edge.under != FALSE);
    if (!stroking && edge.unfilled) continue;
    const gboolean large = big && !stroking;
    x = run_x;
    cairo_surface_t *outline = NULL;
    cairo_t *draw = cr;
    cairo_t *scratch = NULL;
    if (stroking) cairo_new_path (cr);
    if (large) {
      /* Above 100 px, retain fractional origins and count touched high-resolution samples.
       * Compute coverage independently of run colour and opacity. */
      outline = cairo_recording_surface_create (CAIRO_CONTENT_ALPHA, NULL);
      draw = cairo_create (outline);
      cairo_scale (draw, 4, 4);
      cairo_set_antialias (draw, CAIRO_ANTIALIAS_GRAY);
      cairo_set_tolerance (draw, .01);
      cairo_set_source_rgba (draw, 0, 0, 0, 1);
      cairo_set_scaled_font (draw, font);
      scratch = cairo_create (outline);
      cairo_scale (scratch, 4, 4);
      cairo_set_scaled_font (scratch, font);
    }
    GArray *advances=oma_text_precise_advances(layout,run);
    for (int i = 0; i < run->glyphs->num_glyphs; i++) {
      PangoGlyphInfo *info = &run->glyphs->glyphs[i];
      cairo_glyph_t glyph = {
        info->glyph,
        x + info->geometry.x_offset / (double)PANGO_SCALE,
        y + info->geometry.y_offset / (double)PANGO_SCALE
      };
      if (!big) {
        glyph.x = round (glyph.x * 4) / 4;
        glyph.y = round (glyph.y * 4) / 4;
      }
      if (info->glyph != PANGO_GLYPH_EMPTY) {
        gpointer key = GUINT_TO_POINTER (info->glyph);
        if (!big) {
          gpointer cached = g_hash_table_lookup (shifts, key);
          if (!cached) {
            cached = GINT_TO_POINTER (rectangle_shift (font, glyph.index) + 2);
            g_hash_table_insert (shifts, key, cached);
          }
          glyph.y += (GPOINTER_TO_INT (cached) - 2) / 4.;
        }
        if (stroking) cairo_glyph_path (cr, &glyph, 1);
        else if (large) { if (!large_glyph (draw, scratch, &glyph)) { ok = FALSE; break; } }
        else {
          SampleGlyph *samples_at = g_hash_table_lookup (samples, key);
          if (!samples_at) {
            samples_at = sample_glyph (font, glyph.index, &masks_used);
            if (!samples_at) { ok = FALSE; break; }
            g_hash_table_insert (samples, key, samples_at);
          }
          if (samples_at->mask) {
            /* Origins are already whole samples (quarter pixels). */
            cairo_save (draw);
            cairo_identity_matrix (draw);
            cairo_mask_surface (draw, samples_at->mask, round (glyph.x * 4) + samples_at->left,
                                round (glyph.y * 4) + samples_at->top);
            cairo_restore (draw);
          }
        }
      }
      x += advances?g_array_index(advances,double,i):info->geometry.width / (double)PANGO_SCALE;
    }
    g_clear_pointer(&advances,g_array_unref);
    if (large) {
      cairo_fill (draw);
      ok = ok && !cairo_status (draw);
      cairo_destroy (scratch);
      cairo_destroy (draw);
      if (ok) ok = large_mask (cr, outline, &masks_used, measuring);
      cairo_surface_destroy (outline);
    }
    if (stroking) {
      oma_text_outline_stroke (cr, &edge, a);
      cairo_new_path (cr);
      cairo_set_source_rgba (cr, r, g, b, a);
      ok = ok && !cairo_status (cr);
    }
    }
    if (shifts) g_hash_table_unref (shifts);
    if (samples) g_hash_table_unref (samples);
    cairo_scaled_font_destroy (font);
    if (!ok) break;
  } while (pango_layout_iter_next_run (it));
  pango_layout_iter_free (it);
  if (rule_count > 8192) ok = FALSE;
  for (guint i = 0; ok && i < rule_count; i++) {
    const OmaTextRasterRule *rule = &rules[i];
    if (!isfinite (rule->x) || !isfinite (rule->y) ||
        !isfinite (rule->width) || !isfinite (rule->height) ||
        fabs (rule->x + x0) > 1000000 || fabs (rule->y + y0) > 1000000 ||
        rule->width <= 0 || rule->height <= 0 || rule->width > 8000 || rule->height > 8000) {
      ok = FALSE; break;
    }
    double height = round (rule->height * 4) / 4;
    if (!height) { ok = FALSE; break; }
    double left = round ((rule->x + x0) * 4) / 4;
    double edge=(rule->x+x0+rule->width)*4;
    double right = (oma_text_is_paragraph(layout)?floor(edge)+1:ceil(edge))/4;
    double top = round ((rule->y + y0 + (rule->height - height) / 2) * 4) / 4;
    cairo_set_source_rgba (cr, rule->red, rule->green, rule->blue, rule->alpha);
    cairo_rectangle (cr, left, top, right - left, height);
    cairo_fill (cr);
  }
  ok = ok && cairo_status (cr) == CAIRO_STATUS_SUCCESS;
  cairo_destroy (cr);
  if (!ok) { cairo_surface_destroy (surface); return NULL; }
  return surface;
}

static gboolean
bounds (cairo_surface_t *surface, PangoRectangle *rect)
{
  double x, y, w, h;
  cairo_recording_surface_ink_extents (surface, &x, &y, &w, &h);
  if (!isfinite (x) || !isfinite (y) || !isfinite (w) || !isfinite (h) ||
      fabs (x) > 4000000 || fabs (y) > 4000000 || w < 0 || h < 0 ||
      w > 32000 || h > 32000) return FALSE;
  *rect = (PangoRectangle) { floor (x / 4), floor (y / 4),
      ceil ((x + w) / 4) - floor (x / 4), ceil ((y + h) / 4) - floor (y / 4) };
  return (guint64)rect->width * rect->height <= MAX_PIXELS;
}

void
oma_text_raster_extents (PangoLayout *layout, PangoRectangle *ink)
{
  cairo_surface_t *surface = record (layout, 0, 0, 0, 0, 0, 1, TRUE, NULL, 0);
  if (!surface) return;
  PangoRectangle r;
  if (bounds (surface, &r) && r.width > 0 && r.height > 0) {
    /* Native layout uses integer origins. Union with its existing bounds
     * preserves established baseline placement while preventing clipped ink. */
    int x1 = MIN (ink->x, r.x), y1 = MIN (ink->y, r.y);
    int x2 = MAX (ink->x + ink->width, r.x + r.width);
    int y2 = MAX (ink->y + ink->height, r.y + r.height);
    *ink = (PangoRectangle) { x1, y1, x2 - x1, y2 - y1 };
  }
  cairo_surface_destroy (surface);
}

gboolean
oma_text_raster_render_rules (PangoLayout *layout, cairo_t *cr,
                              const OmaTextRasterRule *rules, guint rule_count)
{
  if (rule_count > 8192 || (rule_count && !rules)) return FALSE;
  cairo_matrix_t matrix;
  cairo_get_matrix (cr, &matrix);
  if (cairo_status (cr) || cairo_get_operator (cr) != CAIRO_OPERATOR_OVER ||
      matrix.xx != 1 || matrix.yy != 1 || matrix.xy || matrix.yx) return FALSE;
  double r, g, b, a, x = 0, y = 0;
  if (cairo_pattern_get_rgba (cairo_get_source (cr), &r, &g, &b, &a)) return FALSE;
  if (cairo_has_current_point (cr)) cairo_get_current_point (cr, &x, &y);
  cairo_surface_t *recording = record (layout, x + matrix.x0, y + matrix.y0,
                                      r, g, b, a, FALSE, rules, rule_count);
  if (!recording) return FALSE;
  PangoRectangle rect;
  if (!bounds (recording, &rect)) { cairo_surface_destroy (recording); return FALSE; }
  if (!rect.width || !rect.height) { cairo_surface_destroy (recording); return TRUE; }
  /* Preserve the destination's float precision through coverage reduction. An eight-bit
   * intermediate otherwise quantizes both colour and the sixteenth-pixel coverage before
   * they reach the native float text buffer. */
  gboolean precise = FALSE;
  cairo_format_t format = CAIRO_FORMAT_ARGB32;
#if CAIRO_VERSION >= CAIRO_VERSION_ENCODE(1, 17, 2)
  cairo_surface_t *target = cairo_get_target (cr);
  precise = cairo_surface_get_type (target) == CAIRO_SURFACE_TYPE_IMAGE &&
      cairo_image_surface_get_format (target) == CAIRO_FORMAT_RGBA128F;
  if (precise) format = CAIRO_FORMAT_RGBA128F;
#endif
  /* Limit supersampling storage to MAX_PIXELS pixels. Complete the small
   * surface before painting, so a strip failure still permits atomic fallback. */
  const int strip_rows = precise ? MIN (rect.height, MAX (1, MAX_PIXELS / (rect.width * 16))) : rect.height;
  cairo_surface_t *large = cairo_image_surface_create (format, rect.width * 4, strip_rows * 4);
  cairo_surface_t *small = cairo_image_surface_create (format, rect.width, rect.height);
  gboolean ok = !cairo_surface_status (large) && !cairo_surface_status (small);
  for (int first_row = 0; ok && first_row < rect.height; first_row += strip_rows) {
    const int rows = MIN (strip_rows, rect.height - first_row);
    cairo_t *paint = cairo_create (large);
    if (first_row) {
      cairo_set_operator (paint, CAIRO_OPERATOR_CLEAR);
      cairo_paint (paint);
      cairo_set_operator (paint, CAIRO_OPERATOR_OVER);
    }
    cairo_set_source_surface (paint, recording, -rect.x * 4, -(rect.y + first_row) * 4);
    cairo_paint (paint);
    ok = !cairo_status (paint);
    cairo_destroy (paint);
    if (!ok) break;
    cairo_surface_flush (large);
    const unsigned char *src = cairo_image_surface_get_data (large);
    unsigned char *dst = cairo_image_surface_get_data (small);
    int ss = cairo_image_surface_get_stride (large), ds = cairo_image_surface_get_stride (small);
    for (int row = 0; row < rows; row++) for (int col = 0; col < rect.width; col++)
      for (int channel = 0; channel < 4; channel++) {
        if (precise) {
          float sum = 0;
          for (int j = 0; j < 4; j++) for (int k = 0; k < 4; k++) {
            const float *line = (const float *)(src + (row * 4 + j) * ss);
            sum += line[(col * 4 + k) * 4 + channel];
          }
          float *line = (float *)(dst + (first_row + row) * ds);
          line[col * 4 + channel] = sum / 16;
        } else {
          unsigned sum = 0;
          for (int j = 0; j < 4; j++) for (int k = 0; k < 4; k++)
            sum += src[(row * 4 + j) * ss + (col * 4 + k) * 4 + channel];
          dst[(first_row + row) * ds + col * 4 + channel] = (sum + 8) / 16;
        }
      }
  }
  if (ok) {
    cairo_surface_mark_dirty (small);
    cairo_save (cr);
    cairo_set_source_surface (cr, small, rect.x - matrix.x0, rect.y - matrix.y0);
    cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_NEAREST);
    cairo_paint (cr);
    cairo_restore (cr);
  }
  cairo_surface_destroy (small);
  cairo_surface_destroy (large);
  cairo_surface_destroy (recording);
  return ok;
}

gboolean
oma_text_raster_render (PangoLayout *layout, cairo_t *cr)
{
  return oma_text_raster_render_rules (layout, cr, NULL, 0);
}

/* the reference editor’s character scale (horizontal and vertical, per run) has no Pango
 * attribute. Runs carry it as private variation tags in their font
 * description (Xhsc, Xvsc: never real font axes, which are lower-case or
 * registered upper-case tags). The layout's font map turns them into the
 * face's Fontconfig matrix, which Pango applies to shaping and drawing alike.
 * Leading keeps following the unscaled font size (omatextleading.inc). */
static gboolean
scale_tag (const char *item, const char *tag, double *value)
{
  if (strncmp (item, tag, 4) || item[4] != '=') return FALSE;
  char *end = NULL;
  const double v = g_ascii_strtod (item + 5, &end);
  if (end == item + 5 || (*end && *end != ',') || !isfinite (v) || v < .01 || v > 10) return FALSE;
  *value = v;
  return TRUE;
}

gboolean
oma_text_scale_parse (const char *variations, double *horizontal, double *vertical)
{
  double h = 1, v = 1;
  gboolean found = FALSE;
  for (const char *p = variations; p && *p; ) {
    found |= scale_tag (p, OMA_TEXT_HSCALE_TAG, &h) || scale_tag (p, OMA_TEXT_VSCALE_TAG, &v);
    p = strchr (p, ',');
    if (p) p++;
  }
  if (horizontal) *horizontal = h;
  if (vertical) *vertical = v;
  return found;
}

gchar *
oma_text_variations_public (const char *variations)
{
  if (!variations || !*variations) return NULL;
  GString *s = g_string_new ("");
  gchar **items = g_strsplit (variations, ",", -1);
  for (int i = 0; items[i]; i++) {
    if (!*items[i] || (items[i][0] == 'X' && strlen (items[i]) > 4 && items[i][4] == '=' &&
        (!strncmp (items[i], OMA_TEXT_HSCALE_TAG, 4) || !strncmp (items[i], OMA_TEXT_VSCALE_TAG, 4) ||
         !strncmp (items[i], OMA_TEXT_KERN_TAG, 4) || !strncmp (items[i], OMA_TEXT_PAIR_TAG, 4) ||
         !strncmp (items[i], OMA_TEXT_OUTLINE_TAG, 3) || !strncmp (items[i], OMA_TEXT_UNFILLED_TAG, 4)))) continue;
    if (s->len) g_string_append_c (s, ',');
    g_string_append (s, items[i]);
  }
  g_strfreev (items);
  if (!s->len) { g_string_free (s, TRUE); return NULL; }
  return g_string_free (s, FALSE);
}

/* PSD kerning mode (Txt2 style /11): 0 manual (no font kerning;
 * pair values are separate), 1 metrics (the font's kerning, Pango's default),
 * 2 optical. -1 when the description carries no mode. */
int
oma_text_kern_parse (const char *variations)
{
  for (const char *p = variations; p && *p; ) {
    if (!strncmp (p, OMA_TEXT_KERN_TAG "=", 5) && (p[5] == '0' || p[5] == '1' || p[5] == '2') &&
        (!p[6] || p[6] == ','))
      return p[5] - '0';
    p = strchr (p, ',');
    if (p) p++;
  }
  return -1;
}

gboolean
oma_text_outline_parse (const char *variations, OmaTextOutline *outline)
{
  OmaTextOutline o = { 0 };
  gboolean found = FALSE;
  for (const char *p = variations; p && *p; ) {
    if (p[0] == 'X' && strlen (p) > 5 && p[4] == '=') {
      char *end = NULL;
      const double v = g_ascii_strtod (p + 5, &end);
      const gboolean number = end != p + 5 && (!*end || *end == ',') && isfinite (v);
      if (number && !strncmp (p, OMA_TEXT_OUTLINE_TAG, 4) && v > 0 && v <= 1000) { o.width = v; found = TRUE; }
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_RED_TAG, 4)) o.red = CLAMP (v / 65535., 0, 1);
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_GREEN_TAG, 4)) o.green = CLAMP (v / 65535., 0, 1);
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_BLUE_TAG, 4)) o.blue = CLAMP (v / 65535., 0, 1);
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_UNDER_TAG, 4)) o.under = v == 1;
      else if (number && !strncmp (p, OMA_TEXT_UNFILLED_TAG, 4) && v == 1) { o.unfilled = TRUE; found = TRUE; }
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_JOIN_TAG, 4) && (v == 1 || v == 2)) o.join = (int) v;
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_CAP_TAG, 4) && (v == 1 || v == 2)) o.cap = (int) v;
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_MITER_TAG, 4) && v >= 1 && v <= 1000) o.miter = v;
      else if (number && !strncmp (p, OMA_TEXT_OUTLINE_OFFSET_TAG, 4) && fabs (v) <= 100000) o.offset = v;
      else if (number && !strncmp (p, "Xol", 3) && o.count < OMA_TEXT_DASH_LIMIT &&
               p[3] == OMA_TEXT_DASH_IDS[o.count] && v >= 0 && v <= 100000)
        o.dashes[o.count++] = v;
    }
    p = strchr (p, ',');
    if (p) p++;
  }
  double period = 0;
  for (unsigned i = 0; i < o.count; ++i) period += o.dashes[i];
  if (period < .1) o.count = 0;
  if (outline) *outline = o;
  return found;
}

gboolean
oma_text_run_outline (PangoLayoutRun *run, OmaTextOutline *outline)
{
  FcChar8 *variations = NULL;
  if (PANGO_IS_FC_FONT (run->item->analysis.font) &&
      FcPatternGetString (pango_fc_font_get_pattern (PANGO_FC_FONT (run->item->analysis.font)),
                          FC_FONT_VARIATIONS, 0, &variations) == FcResultMatch)
    return oma_text_outline_parse ((const char *) variations, outline);
  return oma_text_outline_parse (NULL, outline);
}

gboolean
oma_text_layout_outline (PangoLayout *layout, OmaTextOutline *reach)
{
  OmaTextOutline widest = { 0 };
  widest.miter = 4;
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  do
    {
      PangoLayoutRun *run = pango_layout_iter_get_run_readonly (iter);
      OmaTextOutline edge;
      if (!run || !oma_text_run_outline (run, &edge)) continue;
      widest.width = MAX (widest.width, edge.width);
      widest.miter = MAX (widest.miter, edge.miter);
    }
  while (pango_layout_iter_next_run (iter));
  pango_layout_iter_free (iter);
  *reach = widest;
  return widest.width > 0;
}

void
oma_text_outline_stroke (cairo_t *cr, const OmaTextOutline *outline, double alpha)
{
  /* A dashed run must not change the next run's cap or dash pattern.
   * For a solid reach, outlined_extents also needs the pen left set. */
  if (outline->count) {
    cairo_save (cr);
    cairo_set_line_cap (cr, outline->cap == 1 ? CAIRO_LINE_CAP_ROUND : outline->cap == 2 ? CAIRO_LINE_CAP_SQUARE : CAIRO_LINE_CAP_BUTT);
    cairo_set_dash (cr, outline->dashes, outline->count, outline->offset);
  }
  cairo_set_source_rgba (cr, outline->red, outline->green, outline->blue, alpha);
  cairo_set_line_width (cr, outline->width);
  cairo_set_line_join (cr, outline->join == 1 ? CAIRO_LINE_JOIN_ROUND : outline->join == 2 ? CAIRO_LINE_JOIN_BEVEL : CAIRO_LINE_JOIN_MITER);
  cairo_set_miter_limit (cr, outline->miter > 0 ? outline->miter : 4);
  cairo_stroke_preserve (cr);
  if (outline->count) cairo_restore (cr);
}

void
oma_text_outline_paint (cairo_t *cr, const OmaTextOutline *outline, double r, double g, double b, double a)
{
  const gboolean edged = outline && outline->width > 0;
  if (edged && outline->under) oma_text_outline_stroke (cr, outline, a);
  if (!outline || !outline->unfilled)
    {
      cairo_set_source_rgba (cr, r, g, b, a);
      cairo_fill_preserve (cr);
    }
  if (edged && !outline->under) oma_text_outline_stroke (cr, outline, a);
  cairo_new_path (cr);
}

int
oma_text_pair_parse (const char *variations)
{
  for (const char *p = variations; p && *p; ) {
    if (!strncmp (p, OMA_TEXT_PAIR_TAG "=", 5)) {
      char *end = NULL;
      const double v = g_ascii_strtod (p + 5, &end);
      if (end != p + 5 && (!*end || *end == ',') && isfinite (v) && fabs (v) <= 10000 && v == floor (v))
        return (int)v;
      return 0;
    }
    p = strchr (p, ',');
    if (p) p++;
  }
  return 0;
}

void
oma_text_scale_substitute (FcPattern *pattern, gpointer data)
{
  (void)data;
  FcChar8 *variations = NULL;
  double h = 1, v = 1;
  if (FcPatternGetString (pattern, FC_FONT_VARIATIONS, 0, &variations) != FcResultMatch) return;
  /* Manual kerning: the face shapes without its kerning (Pango reads the
   * pattern's features). Optical kerning has no native equivalent yet and
   * draws with the font's metrics kerning; its mode stays on the run. */
  if (oma_text_kern_parse ((const char *)variations) == 0) {
    /* One feature per pattern value: Pango parses each value as a single
     * HarfBuzz feature. */
    FcChar8 *feature = NULL;
    gboolean present = FALSE;
    for (int i = 0; !present && FcPatternGetString (pattern, FC_FONT_FEATURES, i, &feature) == FcResultMatch; i++)
      present = feature && !strcmp ((const char *)feature, "kern=0");
    if (!present) FcPatternAddString (pattern, FC_FONT_FEATURES, (const FcChar8 *)"kern=0");
  }
  if (!oma_text_scale_parse ((const char *)variations, &h, &v) || (h == 1 && v == 1)) return;
  FcMatrix scale, *current = NULL, result;
  FcMatrixInit (&scale);
  scale.xx = h; scale.yy = v;
  if (FcPatternGetMatrix (pattern, FC_MATRIX, 0, &current) == FcResultMatch && current)
    FcMatrixMultiply (&result, current, &scale);
  else result = scale;
  FcPatternDel (pattern, FC_MATRIX);
  FcPatternAddMatrix (pattern, FC_MATRIX, &result);
}




#define OPTICAL_STEPS 512                 /* outline scanlines per em */
#define OPTICAL_CLIP 250.                 /* white clip per scanline (1/1000 em) */
#define OPTICAL_CLOSE 60.                 /* vertical profile closing (1/1000 em) */
#define OPTICAL_LEVEL 18.                 /* vertical tolerance of the smallest gap (1/1000 em) */
#define OPTICAL_APART .45                 /* target per unit of vertical distance, no common scanline */
#define OPTICAL_SLOPE .9                  /* gap per unit of vertical distance beyond the tolerance */
#define OPTICAL_T_REACH 80.               /* how far apart that counts in pairs with T (1/1000 em) */
#define OPTICAL_TABLE_MAGIC "oma-optical-1"

typedef struct {
  int first, count;                       /* scanlines j: y = j * step */
  float *left, *right;                    /* ink extents (font units); NAN = none */
  float *lside, *rside;                   /* closed side depths: left, advance - right */
  float *cone[2];                         /* left extents seen from the reference zones (optical_cone) */
  double advance, xmin, xmax, ymin, ymax;
  gboolean ink;
} OpticalGlyph;

typedef struct {
  GHashTable *glyphs;                     /* glyph -> OpticalGlyph */
  double upem, step;
  double reference[2];                    /* O-O and o-o gaps (font units) */
  double white[2];                        /* their mean clipped white (font units) */
  int zone[2][2];                         /* their scanline range */
  gboolean references;
} OpticalFace;

typedef struct { double x0, y0, x1, y1; } OpticalSegment;
typedef struct { double x, y; GArray *segments; } OpticalPath;

G_LOCK_DEFINE_STATIC (optical);

static void
optical_line (OpticalPath *p, double x, double y)
{
  if (p->segments->len < 262144) {
    OpticalSegment s = { p->x, p->y, x, y };
    g_array_append_val (p->segments, s);
  }
  p->x = x; p->y = y;
}

static int
optical_move_to (const FT_Vector *to, void *user)
{
  OpticalPath *p = user;
  p->x = to->x; p->y = to->y;
  return 0;
}

static int
optical_line_to (const FT_Vector *to, void *user)
{
  optical_line (user, to->x, to->y);
  return 0;
}

static int
optical_conic_to (const FT_Vector *c, const FT_Vector *to, void *user)
{
  OpticalPath *p = user;
  const double x0 = p->x, y0 = p->y;
  for (int i = 1; i <= 16; i++) {
    const double t = i / 16., u = 1 - t;
    optical_line (p, u * u * x0 + 2 * u * t * c->x + t * t * to->x,
                  u * u * y0 + 2 * u * t * c->y + t * t * to->y);
  }
  return 0;
}

static int
optical_cubic_to (const FT_Vector *c1, const FT_Vector *c2, const FT_Vector *to, void *user)
{
  OpticalPath *p = user;
  const double x0 = p->x, y0 = p->y;
  for (int i = 1; i <= 16; i++) {
    const double t = i / 16., u = 1 - t;
    optical_line (p, u * u * u * x0 + 3 * u * u * t * c1->x + 3 * u * t * t * c2->x + t * t * t * to->x,
                  u * u * u * y0 + 3 * u * u * t * c1->y + 3 * u * t * t * c2->y + t * t * t * to->y);
  }
  return 0;
}

static void
optical_glyph_free (gpointer data)
{
  OpticalGlyph *g = data;
  g_free (g->left); g_free (g->right); g_free (g->lside); g_free (g->rside);
  g_free (g->cone[0]); g_free (g->cone[1]); g_free (g);
}

static void
optical_face_free (gpointer data)
{
  OpticalFace *f = data;
  g_hash_table_unref (f->glyphs); g_free (f);
}

/* Morphological closing of a side depth profile along y (radius n
 * scanlines): an erosion then a dilation of the ink, so notches shorter than
 * 2n + 1 scanlines are filled and the glyph's extent is kept. */
static float *
optical_close (const float *depth, int count, int n)
{
  const int size = count + 4 * n;
  const float none = 1e30f;
  float *x = g_new (float, size), *e = g_new (float, size), *out = g_new (float, count);
  for (int i = 0; i < size; i++) {
    const int j = i - 2 * n;
    x[i] = j >= 0 && j < count && !isnan (depth[j]) ? depth[j] : none;
  }
  for (int i = 0; i < size; i++) {
    float v = none;
    for (int k = MAX (0, i - n); k <= MIN (size - 1, i + n); k++) v = MIN (v, x[k]);
    e[i] = v;
  }
  for (int j = 0; j < count; j++) {
    float v = -none;
    for (int k = j + n; k <= j + 3 * n; k++) v = MAX (v, e[k]);
    out[j] = v >= none ? NAN : v;
  }
  g_free (x); g_free (e);
  return out;
}

/* Outer ink extents of the unhinted outline on each scanline. Use y0 <= y < y1 at
 * crossings. */
static OpticalGlyph *
optical_glyph_load (FT_Face face, double step, unsigned glyph)
{
  OpticalGlyph *g = g_new0 (OpticalGlyph, 1);
  if (FT_Load_Glyph (face, glyph, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP)) return g;
  g->advance = face->glyph->metrics.horiAdvance;
  if (face->glyph->format != FT_GLYPH_FORMAT_OUTLINE || face->glyph->outline.n_points <= 0) return g;
  OpticalPath path = { 0, 0, g_array_new (FALSE, FALSE, sizeof (OpticalSegment)) };
  const FT_Outline_Funcs funcs = { optical_move_to, optical_line_to, optical_conic_to, optical_cubic_to, 0, 0 };
  if (!FT_Outline_Decompose (&face->glyph->outline, &funcs, &path) && path.segments->len) {
    double ymin = INFINITY, ymax = -INFINITY, xmin = INFINITY, xmax = -INFINITY;
    for (guint i = 0; i < path.segments->len; i++) {
      const OpticalSegment *s = &g_array_index (path.segments, OpticalSegment, i);
      ymin = MIN (ymin, MIN (s->y0, s->y1)); ymax = MAX (ymax, MAX (s->y0, s->y1));
      xmin = MIN (xmin, MIN (s->x0, s->x1)); xmax = MAX (xmax, MAX (s->x0, s->x1));
    }
    const int first = (int) ceil (ymin / step), last = (int) ceil (ymax / step) - 1;
    g->ink = TRUE; g->xmin = xmin; g->xmax = xmax; g->ymin = ymin; g->ymax = ymax;
    if (last >= first && last - first < 65536) {
      g->first = first; g->count = last - first + 1;
      g->left = g_new (float, g->count); g->right = g_new (float, g->count);
      for (int j = 0; j < g->count; j++) g->left[j] = g->right[j] = NAN;
      for (guint i = 0; i < path.segments->len; i++) {
        const OpticalSegment *s = &g_array_index (path.segments, OpticalSegment, i);
        if (s->y0 == s->y1) continue;
        const double ya = MIN (s->y0, s->y1), yb = MAX (s->y0, s->y1);
        const int j0 = MAX (first, (int) ceil (ya / step));
        const int j1 = MIN (last, (int) ceil (yb / step) - 1);
        for (int j = j0; j <= j1; j++) {
          const double y = j * step;
          if (y < ya || y >= yb) continue;
          const float x = s->x0 + (y - s->y0) / (s->y1 - s->y0) * (s->x1 - s->x0);
          float *l = &g->left[j - first], *r = &g->right[j - first];
          if (isnan (*l) || x < *l) *l = x;
          if (isnan (*r) || x > *r) *r = x;
        }
      }
      float *depth = g_new (float, g->count);
      for (int j = 0; j < g->count; j++) depth[j] = g->advance - g->right[j];
      const int n = (int) round (OPTICAL_CLOSE / 1000 * OPTICAL_STEPS);
      g->lside = optical_close (g->left, g->count, n);
      g->rside = optical_close (depth, g->count, n);
      g_free (depth);
    }
  }
  g_array_unref (path.segments);
  return g;
}

static OpticalGlyph *
optical_glyph (OpticalFace *f, FT_Face face, unsigned glyph)
{
  OpticalGlyph *g = g_hash_table_lookup (f->glyphs, GUINT_TO_POINTER (glyph));
  if (!g && g_hash_table_size (f->glyphs) < 65536) {
    g = optical_glyph_load (face, f->step, glyph);
    g_hash_table_insert (f->glyphs, GUINT_TO_POINTER (glyph), g);
  }
  return g;
}

/* Smallest horizontal gap with b placed at a's advance, ink up to tol
 * scanlines apart vertically counting as level; glyphs that share no
 * scanline that way use their ink boxes. NAN when either has no ink. */
static double
optical_gap (const OpticalGlyph *a, const OpticalGlyph *b, int tol, int *apart)
{
  if (apart) *apart = 0;
  if (!a || !b || !a->ink || !b->ink) return NAN;
  double gap = INFINITY;
  for (int i = 0; i < a->count; i++) {
    const float r = a->right[i];
    if (isnan (r)) continue;
    const int j = a->first + i;
    const int first = MAX (j - tol, b->first), last = MIN (j + tol, b->first + b->count - 1);
    for (int k = first; k <= last; k++) {
      const float l = b->left[k - b->first];
      if (!isnan (l)) gap = MIN (gap, a->advance + l - r);
    }
  }
  if (isfinite (gap)) return gap;
  /* No common scanline: the vertical distance between the two inks in
   * scanlines (both lists of ink scanlines are ascending). */
  if (apart) {
    int best = G_MAXINT, i = 0, k = 0;
    while (i < a->count && k < b->count) {
      if (isnan (a->right[i])) { i++; continue; }
      if (isnan (b->left[k])) { k++; continue; }
      const int ja = a->first + i, jb = b->first + k;
      best = MIN (best, ABS (ja - jb));
      if (ja < jb) i++; else k++;
    }
    *apart = best == G_MAXINT ? 0 : best;
  }
  return a->advance - a->xmax + b->xmin;
}

/* the reference editor’s optical-kerning classes: upper case (with the digits, ! $ % ? and
 * the Latin-1 capitals), lower case (with the cent sign), the letter T, the soft hyphen
 * (never adjusted) and everything else. */
typedef enum { OPTICAL_UPPER, OPTICAL_LOWER, OPTICAL_T, OPTICAL_OTHER, OPTICAL_NONE } OpticalClass;

static OpticalClass
optical_class (gunichar c)
{
  if (c == 'T') return OPTICAL_T;
  if (c == 0xad) return OPTICAL_NONE;
  if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '!' || c == '$' || c == '%' || c == '?' ||
      c == 0xa1 || c == 0xa3 || c == 0xa5 || c == 0xbf || (c >= 0xc0 && c <= 0xde && c != 0xd7))
    return OPTICAL_UPPER;
  if ((c >= 'a' && c <= 'z') || c == 0xa2 || (c >= 0xdf && c <= 0xff && c != 0xf7)) return OPTICAL_LOWER;
  return OPTICAL_OTHER;
}

/* b's left ink extent as seen from scanline j of the zone [0, top]: the
 * smallest b->left[k] + slope * max(0, |j - k| - tol) over ink scanlines k
 * of the zone (font units; >= 1e29 where none). Cached per zone. */
static const float *
optical_cone (OpticalGlyph *b, int zone, int top, int tol, double inc)
{
  if (!b || !b->ink || !b->left || top < 0 || top > 65535) return NULL;
  if (b->cone[zone]) return b->cone[zone];
  float *x = g_new (float, top + 1);
  for (int j = 0; j <= top; j++) {
    float v = 1e30f;
    for (int k = MAX (MAX (0, j - tol), b->first); k <= MIN (MIN (top, j + tol), b->first + b->count - 1); k++) {
      const float l = b->left[k - b->first];
      if (!isnan (l) && l < v) v = l;
    }
    x[j] = v;
  }
  for (int j = 1; j <= top; j++) x[j] = MIN (x[j], x[j - 1] + inc);
  for (int j = top - 1; j >= 0; j--) x[j] = MIN (x[j], x[j + 1] + inc);
  return b->cone[zone] = x;
}

/* b's left extents as seen from the zone's scanlines, counting only ink at
 * most reach scanlines away (no cache; for pairs with T). */
static float *
optical_cone_reach (const OpticalGlyph *b, int top, int tol, double inc, int reach)
{
  if (!b || !b->ink || !b->left || top < 0 || top > 65535) return NULL;
  float *x = g_new (float, top + 1);
  for (int j = 0; j <= top; j++) {
    float v = 1e30f;
    for (int k = MAX (MAX (0, j - reach), b->first); k <= MIN (MIN (top, j + reach), b->first + b->count - 1); k++) {
      const float l = b->left[k - b->first];
      if (!isnan (l)) v = MIN (v, (float)(l + inc * MAX (0, ABS (j - k) - tol)));
    }
    x[j] = v;
  }
  return x;
}

/* The smallest gap with ink further apart vertically than the tolerance
 * counted at slope per unit of the extra distance, on the zone's
 * scanlines [0, top], up to reach scanlines apart (< 0: no limit);
 * INFINITY when none. */
static double
optical_slope_gap (const OpticalGlyph *a, OpticalGlyph *b, int zone, int top, int tol, double inc, int reach)
{
  float *own = reach >= 0 ? optical_cone_reach (b, top, tol, inc, reach) : NULL;
  const float *x = reach >= 0 ? own : optical_cone (b, zone, top, tol, inc);
  double gap = INFINITY;
  if (x && a->ink && a->right)
    for (int j = MAX (0, a->first); j <= MIN (top, a->first + a->count - 1); j++) {
      const float r = a->right[j - a->first];
      if (!isnan (r) && x[j] < 1e29f) gap = MIN (gap, a->advance + x[j] - r);
    }
  g_free (own);
  return gap;
}

/* The horizontal shift (font units) that makes the mean white between a's
 * right and b's left closed profiles, on the scanlines [zone[0], zone[1]]
 * where both have ink and each clipped at clip, equal white. -INFINITY when
 * no such scanline exists. */
static double
optical_area_shift (const OpticalGlyph *a, const OpticalGlyph *b, const int zone[2],
                    double clip, double white)
{
  if (!a || !b || !a->ink || !b->ink || !a->rside || !b->lside) return -INFINITY;
  const int first = MAX (zone[0], MAX (a->first, b->first));
  const int last = MIN (zone[1], MIN (a->first + a->count, b->first + b->count) - 1);
  if (last < first) return -INFINITY;
  double *gaps = g_new (double, last - first + 1);
  int n = 0;
  for (int j = first; j <= last; j++) {
    const float r = a->rside[j - a->first], l = b->lside[j - b->first];
    if (!isnan (r) && !isnan (l)) gaps[n++] = r + l;
  }
  double lo = -6 * clip, hi = 6 * clip;    /* +-1.5 em */
  for (int i = 0; n && i < 48; i++) {
    const double s = (lo + hi) / 2;
    double sum = 0;
    for (int k = 0; k < n; k++) sum += MIN (gaps[k] + s, clip);
    if (sum / n > white) hi = s; else lo = s;
  }
  g_free (gaps);
  return n ? (lo + hi) / 2 : -INFINITY;
}

static double
optical_size_law (double size, double gap, double reference)
{
  static const double sizes[] = { 6, 8, 10, 12, 18, 36, 60, 72 };
  static const double terms[] = { 18.9, 12.3, 6.3, .6, -.6, -3.9, -7.8, -9.6 };
  const double s = CLAMP (size, 6., 72.);
  const double m = .5 + .05 * (s >= 12 ? (s - 12) / 60 : (s - 12) / 6);
  double d0 = terms[G_N_ELEMENTS (terms) - 1];
  for (guint i = 0; i + 1 < G_N_ELEMENTS (sizes); i++)
    if (s <= sizes[i + 1]) {
      d0 = terms[i] + (terms[i + 1] - terms[i]) * (s - sizes[i]) / (sizes[i + 1] - sizes[i]);
      break;
    }
  return round (((1 - m) * reference - m * gap + d0) * 10) / 10;
}

static double
optical_font_size (PangoFont *font, double *xscale)
{
  PangoFontDescription *desc = pango_font_describe_with_absolute_size (font);
  const double size = pango_font_description_get_size (desc) / (double)PANGO_SCALE;
  pango_font_description_free (desc);
  if (xscale) {
    *xscale = 1;
    FcMatrix *matrix = NULL;
    if (PANGO_IS_FC_FONT (font) &&
        FcPatternGetMatrix (pango_fc_font_get_pattern (PANGO_FC_FONT (font)), FC_MATRIX, 0, &matrix) == FcResultMatch &&
        matrix && matrix->xx > 0 && isfinite (matrix->xx)) *xscale = matrix->xx;
  }
  return size;
}

double
oma_text_optical_model (PangoFont *font, PangoGlyph left, PangoGlyph right,
                        gunichar left_char, gunichar right_char)
{
  if (g_unichar_isspace (left_char) || g_unichar_isspace (right_char) ||
      optical_class (left_char) == OPTICAL_NONE || optical_class (right_char) == OPTICAL_NONE) return 0;
  if (!font || !PANGO_IS_FC_FONT (font) || left == PANGO_GLYPH_EMPTY || right == PANGO_GLYPH_EMPTY ||
      (left & PANGO_GLYPH_UNKNOWN_FLAG) || (right & PANGO_GLYPH_UNKNOWN_FLAG)) return NAN;
  const double size = optical_font_size (font, NULL);
  if (!isfinite (size) || size <= 0 || size > 8192) return NAN;
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  FT_Face face = pango_fc_font_lock_face (PANGO_FC_FONT (font));
  G_GNUC_END_IGNORE_DEPRECATIONS
  if (!face) return NAN;
  double result = NAN;
  G_LOCK (optical);
  if (FT_IS_SCALABLE (face) && face->units_per_EM) {
    OpticalFace *f = g_object_get_data (G_OBJECT (font), "oma-text-optical-face");
    if (!f) {
      f = g_new0 (OpticalFace, 1);
      f->upem = face->units_per_EM;
      f->step = f->upem / OPTICAL_STEPS;
      f->glyphs = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, optical_glyph_free);
      g_object_set_data_full (G_OBJECT (font), "oma-text-optical-face", f, optical_face_free);
    }
    const double clip = OPTICAL_CLIP / 1000 * f->upem;
    if (!f->references) {
      const gunichar names[2] = { 'O', 'o' };
      for (int k = 0; k < 2; k++) {
        const FT_UInt glyph = FT_Get_Char_Index (face, names[k]);
        OpticalGlyph *g = glyph ? optical_glyph (f, face, glyph) : NULL;
        f->reference[k] = g ? optical_gap (g, g, 0, NULL) : NAN;
        f->white[k] = NAN;
        if (!g || !isfinite (f->reference[k]) || !g->lside || !g->rside) continue;
        f->zone[k][0] = (int) ceil (g->ymin / f->step); f->zone[k][1] = (int) floor (g->ymax / f->step);
        double sum = 0;
        int n = 0;
        for (int j = MAX (f->zone[k][0], g->first); j <= MIN (f->zone[k][1], g->first + g->count - 1); j++) {
          const float r = g->rside[j - g->first], l = g->lside[j - g->first];
          if (!isnan (r) && !isnan (l)) { sum += MIN (r + l, clip); n++; }
        }
        if (n) f->white[k] = sum / n;
      }
      f->references = TRUE;
    }
    OpticalGlyph *lg = optical_glyph (f, face, left), *rg = optical_glyph (f, face, right);
    const OpticalClass classes[2] = { optical_class (left_char), optical_class (right_char) };
    /* Other characters take the upper-case rule beside upper case and T, else the
     * lower-case rule moved by the difference of the two reference gaps. */
    int mode[2];
    gboolean shifted[2];
    for (int k = 0; k < 2; k++) {
      const OpticalClass own = classes[k], other = classes[!k];
      shifted[k] = own == OPTICAL_OTHER && other != OPTICAL_UPPER && other != OPTICAL_T;
      mode[k] = own == OPTICAL_LOWER || shifted[k];
      if (!isfinite (f->reference[mode[k]])) mode[k] = !mode[k];
    }
    const int tol = (int) round (OPTICAL_LEVEL / 1000 * OPTICAL_STEPS);
    int apart = 0;
    double gap = optical_gap (lg, rg, tol, &apart);
    /* Ink further apart vertically still counts, at OPTICAL_SLOPE per unit,
     * between the baseline and the top of the reference glyph (o when
     * either side uses lower case, else O). */
    const int zone = mode[0] || mode[1];
    const int reach = classes[0] == OPTICAL_T || classes[1] == OPTICAL_T ?
        (int) round (OPTICAL_T_REACH / 1000 * OPTICAL_STEPS) : -1;
    if (isfinite (gap) && isfinite (f->white[zone]))
      gap = MIN (gap, optical_slope_gap (lg, rg, zone, f->zone[zone][1], tol, OPTICAL_SLOPE * f->step, reach));
    /* Pairs with no common scanline are tighter the further apart their inks are
     * vertically. */
    const double away = MAX (0., apart * 1000. / OPTICAL_STEPS - OPTICAL_LEVEL) * OPTICAL_APART / 1000 * f->upem;
    double target = 0;
    for (int k = 0; k < 2; k++) {
      const int c = mode[k];
      double a = f->reference[c];
      if (isfinite (a) && isfinite (gap) && isfinite (f->white[c]))
        a = MAX (a, gap + optical_area_shift (lg, rg, f->zone[c], clip, f->white[c]));
      if (shifted[k] && c == 1 && isfinite (f->reference[0])) a += f->reference[0] - f->reference[1];
      target += a - away;
    }
    target /= 2;
    if (isfinite (gap) && isfinite (target))
      result = optical_size_law (size, gap * 1000 / f->upem, target * 1000 / f->upem);
  }
  G_UNLOCK (optical);
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  pango_fc_font_unlock_face (PANGO_FC_FONT (font));
  G_GNUC_END_IGNORE_DEPRECATIONS
  return result;
}

static gboolean
optical_font (PangoFont *font)
{
  FcChar8 *variations = NULL;
  return font && PANGO_IS_FC_FONT (font) &&
      FcPatternGetString (pango_fc_font_get_pattern (PANGO_FC_FONT (font)), FC_FONT_VARIATIONS, 0,
                          &variations) == FcResultMatch &&
      oma_text_kern_parse ((const char *)variations) == 2;
}

/* The face, style, size and character scale, without the kerning mode: a
 * pair keeps its value when only the mode of its neighbours changes. */
static gchar *
optical_font_key (PangoFont *font)
{
  PangoFontDescription *desc = pango_font_describe_with_absolute_size (font);
  const double size = pango_font_description_get_size (desc) / (double)PANGO_SCALE;
  pango_font_description_unset_fields (desc, PANGO_FONT_MASK_SIZE | PANGO_FONT_MASK_VARIATIONS |
                                       PANGO_FONT_MASK_GRAVITY);
  GString *axes = g_string_new ("");
  FcChar8 *variations = NULL;
  if (PANGO_IS_FC_FONT (font) &&
      FcPatternGetString (pango_fc_font_get_pattern (PANGO_FC_FONT (font)), FC_FONT_VARIATIONS, 0,
                          &variations) == FcResultMatch && variations) {
    gchar **items = g_strsplit ((const char *)variations, ",", -1);
    for (int i = 0; items[i]; i++) {
      if (!*items[i] || !strncmp (items[i], OMA_TEXT_KERN_TAG, 4)) continue;
      g_string_append_printf (axes, "%s%s", axes->len ? "," : "", items[i]);
    }
    g_strfreev (items);
  }
  gchar *name = pango_font_description_to_string (desc);
  gchar *key = g_strdup_printf ("%s|%s|%.4f", name, axes->str, size);
  for (char *c = key; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
  g_free (name); g_string_free (axes, TRUE); pango_font_description_free (desc);
  return key;
}

static GHashTable *
optical_table_parse (const char *text)
{
  const gsize magic = strlen (OPTICAL_TABLE_MAGIC);
  if (!text || strlen (text) > 16u * 1024u * 1024u || strncmp (text, OPTICAL_TABLE_MAGIC, magic) ||
      text[magic] != '\n') return NULL;
  GHashTable *fonts = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                             (GDestroyNotify)g_hash_table_unref);
  GHashTable *pairs = NULL;
  gchar **lines = g_strsplit (text + magic + 1, "\n", -1);
  for (int i = 0; lines[i]; i++) {
    const char *line = lines[i];
    if (line[0] == 'F' && line[1] == '\t') {
      pairs = g_hash_table_lookup (fonts, line + 2);
      if (!pairs && g_hash_table_size (fonts) < 4096) {
        pairs = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
        g_hash_table_insert (fonts, g_strdup (line + 2), pairs);
      }
      continue;
    }
    if (!pairs || !*line) continue;
    char *end = NULL;
    const guint64 left = g_ascii_strtoull (line, &end, 16);
    if (end == line || *end != ' ') continue;
    const char *next = end + 1;
    const guint64 right = g_ascii_strtoull (next, &end, 16);
    if (end == next || *end != ' ') continue;
    next = end + 1;
    const gint64 tenths = g_ascii_strtoll (next, &end, 10);
    if (end == next || *end || left > 0x10ffff || right > 0x10ffff || tenths < -10000 || tenths > 10000 ||
        g_hash_table_size (pairs) >= 1u << 20) continue;
    gint64 *key = g_new (gint64, 1);
    *key = (gint64)(left << 21 | right);
    if (g_hash_table_contains (pairs, key)) { g_free (key); continue; }
    g_hash_table_insert (pairs, key, GINT_TO_POINTER ((gint)tenths));
  }
  g_strfreev (lines);
  return fonts;
}

typedef struct {
  PangoGlyphItem *run;
  gchar *key;
  gboolean optical;
  double size, xscale, spacing;
  hb_font_t *hb;
  PangoGlyphString *raw;                  /* kerned shaping without letter spacing */
} OpticalRun;

typedef struct {
  guint run;
  int glyph;                              /* the cluster's single glyph */
  int start, end;                         /* bytes of the layout text */
} OpticalCluster;

/* One-glyph clusters of a line's left-to-right runs, in logical order. A
 * cluster with several glyphs or an unsupported run separates pairs. */
static void
optical_collect (PangoLayout *layout, PangoLayoutLine *line, const char *text, gsize length,
                 gboolean rounded, GArray *runs, GArray *clusters, guint *glyphs)
{
  (void) layout;
  const OpticalCluster stop = { G_MAXUINT, -1, -1, -1 };
  for (GSList *l = line->resolved_dir == PANGO_DIRECTION_LTR ? line->runs : NULL; l; l = l->next) {
    PangoGlyphItem *glyph_item = l->data;
    PangoItem *item = glyph_item->item;
    const int count = glyph_item->glyphs->num_glyphs;
    *glyphs += MAX (0, count);
    const OpticalCluster separator = { G_MAXUINT, -1, -1, -1 };
    if (!item->analysis.font || item->analysis.level % 2 || item->analysis.gravity != PANGO_GRAVITY_SOUTH ||
        item->offset < 0 || item->length <= 0 || (gsize)item->offset + item->length > length ||
        count <= 0 || *glyphs > MAX_GLYPHS || runs->len >= 4096) {
      g_array_append_val (clusters, separator);
      continue;
    }
    OpticalRun run = { .run = glyph_item, .key = optical_font_key (item->analysis.font),
                       .optical = optical_font (item->analysis.font) };
    run.size = optical_font_size (item->analysis.font, &run.xscale);
    run.hb = pango_font_get_hb_font (item->analysis.font);
    for (GSList *a = item->analysis.extra_attrs; a; a = a->next)
      if (((PangoAttribute *)a->data)->klass->type == PANGO_ATTR_LETTER_SPACING)
        run.spacing = ((PangoAttrInt *)a->data)->value / (double)PANGO_SCALE;
    if (run.optical && run.hb && isfinite (run.size) && run.size > 0 && run.size <= 8192) {
      run.raw = pango_glyph_string_new ();
      pango_shape_with_flags (text + item->offset, item->length, text, length, &item->analysis, run.raw,
                              rounded ? PANGO_SHAPE_ROUND_POSITIONS : PANGO_SHAPE_NONE);
      gboolean same = run.raw->num_glyphs == count;
      for (int i = 0; same && i < count; i++)
        same = run.raw->glyphs[i].glyph == glyph_item->glyphs->glyphs[i].glyph ||
            glyph_item->glyphs->glyphs[i].glyph == PANGO_GLYPH_EMPTY;
      if (!same) { pango_glyph_string_free (run.raw); run.raw = NULL; run.optical = FALSE; }
    } else run.optical = FALSE;
    g_array_append_val (runs, run);
    for (int i = 0; i < count; ) {
      const int cluster = glyph_item->glyphs->log_clusters[i];
      int n = 1;
      while (i + n < count && glyph_item->glyphs->log_clusters[i + n] == cluster) n++;
      const int end = i + n < count ? glyph_item->glyphs->log_clusters[i + n] : item->length;
      if (n != 1 || cluster < 0 || end <= cluster || end > item->length) {
        g_array_append_val (clusters, separator);
      } else {
        const OpticalCluster c = { runs->len - 1, i, item->offset + cluster, item->offset + end };
        g_array_append_val (clusters, c);
      }
      i += n;
    }
  }
  g_array_append_val (clusters, stop);
}

static void
optical_runs_clear (GArray *runs)
{
  for (guint i = 0; i < runs->len; i++) {
    OpticalRun *run = &g_array_index (runs, OpticalRun, i);
    g_free (run->key);
    if (run->raw) pango_glyph_string_free (run->raw);
  }
  g_array_set_size (runs, 0);
}

/* The pair's adjustment in pixels: the reference editor’s value when the table has it,
 * else the model's. NAN keeps the font's own spacing. */
static double
optical_pair_pixels (GHashTable *fonts, const OpticalRun *left, const OpticalRun *right,
                     PangoGlyph lg, PangoGlyph rg, gunichar lc, gunichar rc)
{
  if (g_unichar_isspace (lc) || g_unichar_isspace (rc)) return 0;
  if (strcmp (left->key, right->key)) return 0;   /* Pango shapes no pair across fonts */
  GHashTable *pairs = fonts ? g_hash_table_lookup (fonts, left->key) : NULL;
  const gint64 key = (gint64)lc << 21 | rc;
  gpointer value = NULL;
  if (pairs && g_hash_table_lookup_extended (pairs, &key, NULL, &value))
    return GPOINTER_TO_INT (value) / 10. * left->size / 1000.;
  const double em = oma_text_optical_model (left->run->item->analysis.font, lg, rg, lc, rc);
  return isfinite (em) ? em * left->size * left->xscale / 1000. : NAN;
}

typedef struct {
  gchar *source;
  GHashTable *fonts;
  guint serial;
  gboolean done;
} OpticalState;

static void
optical_state_free (gpointer data)
{
  OpticalState *state = data;
  g_free (state->source);
  if (state->fonts) g_hash_table_unref (state->fonts);
  g_free (state);
}

static gboolean
optical_layout_has_runs (PangoLayout *layout)
{
  for (GSList *l = pango_layout_get_lines_readonly (layout); l; l = l->next)
    for (GSList *r = ((PangoLayoutLine *)l->data)->runs; r; r = r->next)
      if (optical_font (((PangoGlyphItem *)r->data)->item->analysis.font)) return TRUE;
  return FALSE;
}

static void
optical_layout (PangoLayout *layout, OpticalState *state)
{
  state->done = TRUE;
  state->serial = pango_layout_get_serial (layout);
  const char *text = pango_layout_get_text (layout);
  const gsize length = strlen (text);
  if (length > 4u * 1024u * 1024u || !optical_layout_has_runs (layout)) return;
  const gboolean rounded = pango_context_get_round_glyph_positions (pango_layout_get_context (layout));
  GArray *runs = g_array_new (FALSE, TRUE, sizeof (OpticalRun));
  GArray *clusters = g_array_new (FALSE, FALSE, sizeof (OpticalCluster));
  guint glyphs = 0;
  /* Writable lines: Pango then recomputes their extents from the glyphs. */
  for (GSList *l = pango_layout_get_lines (layout); l; l = l->next) {
    optical_collect (layout, l->data, text, length, rounded, runs, clusters, &glyphs);
    for (guint i = 0; i + 1 < clusters->len; i++) {
      const OpticalCluster *c = &g_array_index (clusters, OpticalCluster, i), *n = c + 1;
      if (c->run == G_MAXUINT || n->run == G_MAXUINT || c->end != n->start) continue;
      OpticalRun *left = &g_array_index (runs, OpticalRun, c->run), *right = &g_array_index (runs, OpticalRun, n->run);
      if (!left->optical) continue;
      PangoGlyphInfo *info = &left->run->glyphs->glyphs[c->glyph];
      const PangoGlyph rg = right->run->glyphs->glyphs[n->glyph].glyph;
      if (info->glyph == PANGO_GLYPH_EMPTY || rg == PANGO_GLYPH_EMPTY) continue;
      const gunichar lc = g_utf8_get_char (g_utf8_prev_char (text + c->end));
      const gunichar rc = g_utf8_get_char (text + n->start);
      const double pixels = optical_pair_pixels (state->fonts, left, right, info->glyph, rg, lc, rc);
      if (!isfinite (pixels) || fabs (pixels) > 8192) continue;
      const double nominal = hb_font_get_glyph_h_advance (left->hb, info->glyph);
      double target = nominal + pixels * PANGO_SCALE;
      if (rounded) target = PANGO_UNITS_ROUND ((gint64) nearbyint (target));
      const gint64 width = (gint64)info->geometry.width - left->raw->glyphs[c->glyph].geometry.width +
          (gint64) nearbyint (target);
      if (width >= G_MININT && width <= G_MAXINT) info->geometry.width = (int)width;
    }
    optical_runs_clear (runs);
    g_array_set_size (clusters, 0);
  }
  g_array_unref (runs); g_array_unref (clusters);
  /* Alignment offsets were measured from the previous advances. */
  g_object_set_data (G_OBJECT (layout), "oma-text-alignment", NULL);
  state->serial = pango_layout_get_serial (layout);
}

void
oma_text_optical_apply (PangoLayout *layout, const char *pairs)
{
  if (!layout) return;
  OpticalState *state = g_object_get_data (G_OBJECT (layout), "oma-text-optical");
  if (state && !g_strcmp0 (state->source, pairs)) {
    if (state->done && state->serial == pango_layout_get_serial (layout)) return;
  } else {
    /* Another table for adjusted glyphs: shape them again first. */
    if (state && state->done && state->serial == pango_layout_get_serial (layout))
      pango_layout_context_changed (layout);
    state = g_new0 (OpticalState, 1);
    state->source = g_strdup (pairs);
    state->fonts = optical_table_parse (pairs);
    g_object_set_data_full (G_OBJECT (layout), "oma-text-optical", state, optical_state_free);
  }
  optical_layout (layout, state);
}

void
oma_text_optical_refresh (PangoLayout *layout)
{
  OpticalState *state = layout ? g_object_get_data (G_OBJECT (layout), "oma-text-optical") : NULL;
  if (state && (!state->done || state->serial != pango_layout_get_serial (layout)))
    optical_layout (layout, state);
}

gchar *
oma_text_optical_record (PangoLayout *layout, const double *advances, int count)
{
  if (!layout || !advances || count <= 0) return NULL;
  const char *text = pango_layout_get_text (layout);
  const gsize length = strlen (text);
  if (length > 4u * 1024u * 1024u) return NULL;
  const gboolean rounded = pango_context_get_round_glyph_positions (pango_layout_get_context (layout));
  GArray *runs = g_array_new (FALSE, TRUE, sizeof (OpticalRun));
  GArray *clusters = g_array_new (FALSE, FALSE, sizeof (OpticalCluster));
  guint glyphs = 0;
  /* the reference editor’s pens can pair characters across this layout's line breaks. */
  for (GSList *l = pango_layout_get_lines_readonly (layout); l; l = l->next) {
    optical_collect (layout, l->data, text, length, rounded, runs, clusters, &glyphs);
    g_array_remove_index (clusters, clusters->len - 1);
  }
  GHashTable *seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_hash_table_unref);
  GPtrArray *order = g_ptr_array_new ();
  GString *out = g_string_new (OPTICAL_TABLE_MAGIC "\n");
  GHashTable *bodies = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, NULL);
  int position = 0;
  const char *cursor = text;
  for (guint i = 0; i + 1 < clusters->len; i++) {
    const OpticalCluster *c = &g_array_index (clusters, OpticalCluster, i), *n = c + 1;
    if (c->run == G_MAXUINT || n->run == G_MAXUINT || c->end != n->start) continue;
    const OpticalRun *left = &g_array_index (runs, OpticalRun, c->run), *right = &g_array_index (runs, OpticalRun, n->run);
    if (!left->optical || strcmp (left->key, right->key)) continue;
    const char *last = g_utf8_prev_char (text + c->end);
    if (last != text + c->start) continue;          /* one character per glyph */
    while (cursor < last) { cursor = g_utf8_next_char (cursor); position++; }
    if (cursor != last || position >= count || !isfinite (advances[position])) continue;
    const gunichar lc = g_utf8_get_char (last), rc = g_utf8_get_char (text + n->start);
    const PangoGlyph glyph = left->run->glyphs->glyphs[c->glyph].glyph;
    if (g_unichar_isspace (lc) || g_unichar_isspace (rc) || glyph == PANGO_GLYPH_EMPTY) continue;
    const double pixels = advances[position] - hb_font_get_glyph_h_advance (left->hb, glyph) / (double)PANGO_SCALE -
        left->spacing;
    const double tenths = round (pixels / left->size * 10000);
    if (!isfinite (tenths) || fabs (tenths) > 10000) continue;
    GHashTable *pairs = g_hash_table_lookup (seen, left->key);
    if (!pairs) {
      if (order->len >= 4096) continue;
      pairs = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
      gchar *key = g_strdup (left->key);
      g_hash_table_insert (seen, key, pairs);
      g_ptr_array_add (order, key);
      g_hash_table_insert (bodies, key, g_string_new (""));
    }
    gint64 pair = (gint64)lc << 21 | rc;
    if (g_hash_table_contains (pairs, &pair)) continue;
    g_hash_table_insert (pairs, g_memdup2 (&pair, sizeof pair), NULL);
    g_string_append_printf (g_hash_table_lookup (bodies, left->key), "%x %x %d\n", lc, rc, (int)tenths);
  }
  for (guint i = 0; i < order->len; i++) {
    GString *body = g_hash_table_lookup (bodies, order->pdata[i]);
    g_string_append_printf (out, "F\t%s\n%s", (const char *)order->pdata[i], body->str);
    g_string_free (body, TRUE);
  }
  const gboolean empty = order->len == 0;
  g_hash_table_unref (bodies); g_ptr_array_unref (order); g_hash_table_unref (seen);
  optical_runs_clear (runs);
  g_array_unref (runs); g_array_unref (clusters);
  return g_string_free (out, empty);
}
