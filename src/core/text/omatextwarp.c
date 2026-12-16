/* PSD Warp Text on OmaImage's type (see omatextwarp.h). */
#include <math.h>
#include <string.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-font.h>
#include "omatextwarp.h"
#include "omatextraster.h"
#include "text-warp.h"

const OmaTextWarp *
oma_text_warp_get (GObject *text)
{
  return text ? g_object_get_data (text, "oma-psd-warp") : NULL;
}

void
oma_text_warp_anchor (PangoLayout *layout, gboolean fixed, double xscale, double *ax, double *ay)
{
  /* the same anchor point text uses everywhere (omatextpoint.inc) */
  *ax = *ay = 0;
  if (!fixed) oma_text_point_metrics (layout, xscale, ax, ay);
}

void
oma_text_warp_box (PangoLayout *layout, double ax, double ay, double box[4])
{
  PangoRectangle logical; pango_layout_get_extents (layout, NULL, &logical);
  box[0] = logical.x / (double) PANGO_SCALE - ax;
  box[1] = logical.y / (double) PANGO_SCALE - ay;
  box[2] = (logical.x + logical.width) / (double) PANGO_SCALE - ax;
  box[3] = (logical.y + logical.height) / (double) PANGO_SCALE - ay;
}

void
oma_text_warp_bounds (const OmaTextWarp *warp, PangoLayout *layout, double ax, double ay, double bounds[4])
{
  memcpy (bounds, warp->bounds, sizeof warp->bounds);
  if (!warp->has_reference || !layout) return;
  double now[4]; oma_text_warp_box (layout, ax, ay, now);
  for (int i = 0; i < 4; i++) bounds[i] += now[i] - warp->reference[i];
}

static void
warp_cubic (cairo_t *cr, const double mesh[16][2], const double b[4], double ax, double ay,
            const double p[4][2])
{
  double in[4][2], out[16][4][2];
  for (int i = 0; i < 4; i++) { in[i][0] = p[i][0] - ax; in[i][1] = p[i][1] - ay; }
  const int n = oma_text_warp_outline_segment (mesh, b[0], b[1], b[2], b[3], in, out, 16);
  for (int k = 0; k < n; k++)
    cairo_curve_to (cr, out[k][1][0] + ax, out[k][1][1] + ay, out[k][2][0] + ax, out[k][2][1] + ay,
                    out[k][3][0] + ax, out[k][3][1] + ay);
}

static void
warp_line (cairo_t *cr, const double mesh[16][2], const double b[4], double ax, double ay,
           double x0, double y0, double x1, double y1)
{
  const double p[4][2] = { { x0, y0 }, { x0 + (x1 - x0) / 3, y0 + (y1 - y0) / 3 },
                           { x0 + 2 * (x1 - x0) / 3, y0 + 2 * (y1 - y0) / 3 }, { x1, y1 } };
  warp_cubic (cr, mesh, b, ax, ay, p);
}

static gboolean
warp_prepare (PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay, double b[4], double mesh[16][2])
{
  if (!warp) return FALSE;
  oma_text_warp_bounds (warp, layout, ax, ay, b);
  if (!(b[2] > b[0] && b[3] > b[1]) ||
      !oma_text_warp_mesh ((OmaTextWarpStyle) warp->style, warp->bend, warp->hdist, warp->vdist, warp->vertical,
                           b[0], b[1], b[2], b[3], mesh))
    return FALSE;
  OmaTextWarp *state = (OmaTextWarp *) warp;
  memcpy (state->current, b, 4 * sizeof (double)); state->has_current = TRUE;
  return TRUE;
}

/* Replace cr's current path (Pango coordinates) by its warped image. */
static void
warp_current_path (cairo_t *cr, const double mesh[16][2], const double b[4], double ax, double ay)
{
  cairo_path_t *source = cairo_copy_path (cr);
  cairo_new_path (cr);
  double cx = 0, cy = 0, sx = 0, sy = 0;
  for (int i = 0; source && i < source->num_data; i += source->data[i].header.length)
    {
      const cairo_path_data_t *d = &source->data[i];
      switch (d->header.type)
        {
        case CAIRO_PATH_MOVE_TO:
          {
            double x, y;
            cx = sx = d[1].point.x; cy = sy = d[1].point.y;
            oma_text_warp_map (mesh, b[0], b[1], b[2], b[3], cx - ax, cy - ay, &x, &y);
            cairo_move_to (cr, x + ax, y + ay);
          }
          break;
        case CAIRO_PATH_LINE_TO:
          warp_line (cr, mesh, b, ax, ay, cx, cy, d[1].point.x, d[1].point.y);
          cx = d[1].point.x; cy = d[1].point.y;
          break;
        case CAIRO_PATH_CURVE_TO:
          {
            const double p[4][2] = { { cx, cy }, { d[1].point.x, d[1].point.y },
                                     { d[2].point.x, d[2].point.y }, { d[3].point.x, d[3].point.y } };
            warp_cubic (cr, mesh, b, ax, ay, p);
            cx = d[3].point.x; cy = d[3].point.y;
          }
          break;
        case CAIRO_PATH_CLOSE_PATH:
          if (cx != sx || cy != sy) warp_line (cr, mesh, b, ax, ay, cx, cy, sx, sy);
          cairo_close_path (cr);
          cx = sx; cy = sy;
          break;
        }
    }
  cairo_path_destroy (source);
}

/* A run's pen origin where the unwarped rasteriser draws it
 * (omatextraster.c): the run's own baseline, its rise included, moved by
 * the reference editor’s leading, with its letter spacing after each character. FALSE
 * for a run on a line the paragraph frame hides. */
static gboolean
warp_run_origin (PangoLayout *layout, PangoLayoutIter *iter, PangoLayoutRun *run, OmaTextTracking *tracking,
                 double *x, double *y)
{
  if (!oma_text_line_visible (layout, run->item->offset)) return FALSE;
  PangoRectangle logical; pango_layout_iter_get_run_extents (iter, NULL, &logical);
  *x = logical.x / (double) PANGO_SCALE +
       oma_text_tracking_offset (layout, pango_layout_iter_get_line_readonly (iter), run, tracking);
  *y = pango_layout_iter_get_run_baseline (iter) / (double) PANGO_SCALE +
       oma_text_leading_offset (layout, run->item->offset);
  return TRUE;
}

gboolean
oma_text_warp_path (cairo_t *cr, PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay)
{
  double b[4], mesh[16][2];
  /* the outlines the fill warps, so the raster's extents hold what is drawn */
  cairo_new_path (cr);
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  OmaTextTracking tracking = { 0 };
  do
    {
      PangoLayoutRun *run = pango_layout_iter_get_run_readonly (iter);
      double x, y;
      if (!run || !warp_run_origin (layout, iter, run, &tracking, &x, &y)) continue;
      cairo_move_to (cr, x, y);
      pango_cairo_glyph_string_path (cr, run->item->analysis.font, run->glyphs);
    }
  while (pango_layout_iter_next_run (iter));
  pango_layout_iter_free (iter);
  if (!warp_prepare (layout, warp, ax, ay, b, mesh)) return FALSE;
  warp_current_path (cr, mesh, b, ax, ay);
  return TRUE;
}

/* Fill the warped type run by run, each in its own colour (else cr's
 * source), non-zero winding, with the layer's anti-aliasing. Without a warp:
 * the same outlines unwarped, which is how outlined type is drawn through a
 * transform. */
gboolean
oma_text_warp_fill (cairo_t *cr, PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay, gboolean antialias)
{
  double b[4], mesh[16][2];
  if (warp && !warp_prepare (layout, warp, ax, ay, b, mesh)) return FALSE;
  cairo_pattern_t *fallback = cairo_pattern_reference (cairo_get_source (cr));
  double fr = 0, fg = 0, fb = 0, fa = 1;
  cairo_pattern_get_rgba (fallback, &fr, &fg, &fb, &fa);
  cairo_set_fill_rule (cr, CAIRO_FILL_RULE_WINDING);
  cairo_set_antialias (cr, antialias ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_NONE);
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  OmaTextTracking tracking = { 0 };
  do
    {
      PangoLayoutRun *run = pango_layout_iter_get_run_readonly (iter);
      double x, y;
      if (!run || !warp_run_origin (layout, iter, run, &tracking, &x, &y)) continue;
      double r = fr, g = fg, bl = fb, a = fa;
      for (GSList *l = run->item->analysis.extra_attrs; l; l = l->next)
        {
          const PangoAttribute *attr = l->data;
          if (attr->klass->type == PANGO_ATTR_FOREGROUND)
            {
              const PangoColor *c = &((const PangoAttrColor *) attr)->color;
              r = c->red / 65535.; g = c->green / 65535.; bl = c->blue / 65535.;
            }
          else if (attr->klass->type == PANGO_ATTR_FOREGROUND_ALPHA)
            a = ((const PangoAttrInt *) attr)->value / 65535.;
        }
      cairo_new_path (cr);
      cairo_move_to (cr, x, y);
      pango_cairo_glyph_string_path (cr, run->item->analysis.font, run->glyphs);
      if (warp) warp_current_path (cr, mesh, b, ax, ay);
      /* An outline is drawn round the warped glyphs, at its own width. */
      OmaTextOutline edge;
      oma_text_run_outline (run, &edge);
      oma_text_outline_paint (cr, &edge, r, g, bl, a);
    }
  while (pango_layout_iter_next_run (iter));
  pango_layout_iter_free (iter);
  cairo_set_source (cr, fallback);
  cairo_pattern_destroy (fallback);
  return TRUE;
}

/* The extents of cr's path as the layout's glyphs: with the widest outline
 * any run has round them. */
static void
outlined_extents (cairo_t *cr, PangoLayout *layout, double box[4])
{
  OmaTextOutline widest;
  if (oma_text_layout_outline (layout, &widest))
    {
      oma_text_outline_stroke (cr, &widest, 0);
      cairo_stroke_extents (cr, &box[0], &box[1], &box[2], &box[3]);
    }
  else cairo_path_extents (cr, &box[0], &box[1], &box[2], &box[3]);
}

gboolean
oma_text_warp_extents (PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay, double box[4])
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_A8, 1, 1);
  cairo_t *cr = cairo_create (surface);
  const gboolean warped = oma_text_warp_path (cr, layout, warp, ax, ay);
  outlined_extents (cr, layout, box);
  cairo_destroy (cr); cairo_surface_destroy (surface);
  return warped;
}

/* ---- the record ------------------------------------------------------ */

static gboolean
record_field (const guint8 *data, gsize size, const char *key, const char *type, const guint8 **value)
{
  const gsize k = strlen (key), t = strlen (type);
  for (const guint8 *p = data; p + 4 + k + t <= data + size; p++)
    if (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == (guint8) k && !memcmp (p + 4, key, k) && !memcmp (p + 4 + k, type, t))
      { *value = p + 4 + k + t; return TRUE; }
  return FALSE;
}

static double
record_double (const guint8 *p)
{
  guint64 v = 0; for (int i = 0; i < 8; i++) v = v << 8 | p[i];
  double d; memcpy (&d, &v, sizeof d); return d;
}

gboolean
oma_text_warp_from_record (const guint8 *data, gsize size, OmaTextWarp *warp)
{
  memset (warp, 0, sizeof *warp);
  const guint8 *v = NULL, *end = data + size;
  if (size < 16 || !record_field (data, size, "warpStyle", "enum", &v) || end - v < 8) return FALSE;
  /* enum: type id (length 9 "warpStyle"), value id */
  /* big-endian words at any alignment */
  guint32 n = ((guint32) v[0] << 24) | ((guint32) v[1] << 16) | ((guint32) v[2] << 8) | v[3]; v += 4 + (n ? n : 4);
  if (end - v < 4) return FALSE;
  n = ((guint32) v[0] << 24) | ((guint32) v[1] << 16) | ((guint32) v[2] << 8) | v[3]; v += 4;
  const guint32 id = n ? n : 4;
  if ((gsize) (end - v) < id || id > 32) return FALSE;
  gchar style[33]; memcpy (style, v, id); style[id] = 0;
  warp->style = oma_text_warp_style_from_id (style);
  if (warp->style == OMA_TEXT_WARP_NONE || warp->style >= OMA_TEXT_WARP_CUSTOM) return FALSE;
  if (record_field (data, size, "warpValue", "doub", &v) && end - v >= 8) warp->bend = record_double (v);
  if (record_field (data, size, "warpPerspective", "doub", &v) && end - v >= 8) warp->hdist = record_double (v);
  if (record_field (data, size, "warpPerspectiveOther", "doub", &v) && end - v >= 8) warp->vdist = record_double (v);
  /* warpRotate ends the descriptor; the trailer (left, top, right, bottom
   * as big-endian float32) follows it, before any record padding */
  static const guint8 rotate[] = "warpRotateenum\0\0\0\0Ornt\0\0\0\0";
  const guint8 *r = memmem (data, size, rotate, sizeof rotate - 1);
  if (!r || end - (r + sizeof rotate - 1) < 4 + 16) return FALSE;
  r += sizeof rotate - 1;
  warp->vertical = !memcmp (r, "Vrtc", 4);
  for (int i = 0; i < 4; i++)
    {
      guint32 bits = GUINT32_FROM_BE (({ guint32 be_; memcpy (&be_, (r + 4 + 4 * i), 4); be_; }));
      float f; memcpy (&f, &bits, sizeof f); warp->bounds[i] = f;
    }
  return isfinite (warp->bend) && isfinite (warp->hdist) && isfinite (warp->vdist) &&
         warp->bounds[2] > warp->bounds[0] && warp->bounds[3] > warp->bounds[1];
}

/* ---- PSD vertical type (src/psd/vertical-type.h) --------------- */

#include <hb.h>
#include <hb-ot.h>
#include "vertical-type.h"

gboolean
oma_text_vertical_get (GObject *text)
{
  return text && g_object_get_data (text, "oma-psd-vertical") != NULL;
}

/* E (em-box top above the baseline) in px for a font at size px. */
static double
vt_em_top (PangoFont *font, double size)
{
  hb_font_t *hb = pango_font_get_hb_font (font);
  if (!hb) return size * 0.88;
  hb_face_t *face = hb_font_get_face (hb);
  const double upem = hb_face_get_upem (face);
  int xs = 0, ys = 0; hb_font_get_scale (hb, &xs, &ys);
  if (upem <= 0 || ys == 0) return size * 0.88;
  const double to_units = upem / (double) ys;
  hb_position_t ideo = 0;
  const gboolean has_ideo = hb_ot_layout_get_baseline (hb, HB_OT_LAYOUT_BASELINE_TAG_IDEO_EMBOX_BOTTOM_OR_LEFT,
      HB_DIRECTION_LTR, HB_OT_TAG_DEFAULT_SCRIPT, HB_OT_TAG_DEFAULT_LANGUAGE, &ideo);
  int version = 0; double cap = 0;
  hb_blob_t *os2 = hb_face_reference_table (face, HB_TAG ('O', 'S', '/', '2'));
  unsigned length = 0; const guint8 *d = (const guint8 *) hb_blob_get_data (os2, &length);
  if (d && length >= 2) version = d[0] << 8 | d[1];
  if (d && length >= 90) cap = (gint16) (d[88] << 8 | d[89]);
  hb_blob_destroy (os2);
  double t_height = 0; hb_codepoint_t glyph;
  if (hb_font_get_nominal_glyph (hb, 'T', &glyph))
    {
      hb_glyph_extents_t extents;
      if (hb_font_get_glyph_extents (hb, glyph, &extents)) t_height = extents.y_bearing * to_units;
    }
  const double units = oma_vtype_em_top_units (upem, has_ideo, ideo * to_units, version, cap, t_height);
  return units / upem * size;
}

typedef struct { PangoLayoutRun *run; int index; gboolean hidden; } VtSource;

/* A run's character scale: the face's own matrix carries it
 * (oma_text_scale_substitute), so Pango's advances and outlines already hold it. */
static void
vt_run_scale (PangoFont *font, double *hscale, double *vscale)
{
  *hscale = *vscale = 1;
  FcMatrix *matrix = NULL;
  if (!PANGO_IS_FC_FONT (font) ||
      FcPatternGetMatrix (pango_fc_font_get_pattern (PANGO_FC_FONT (font)), FC_MATRIX, 0, &matrix) != FcResultMatch ||
      !matrix) return;
  if (isfinite (matrix->xx) && matrix->xx > 0) *hscale = matrix->xx;
  if (isfinite (matrix->yy) && matrix->yy > 0) *vscale = matrix->yy;
}

/* A, the reference editor’s first-baseline ascent (the height of 'd' rounded to 1/1000
 * em) in px for a font at size px: places paragraph type's first column. */
/* The space after each upright character of a run, from its letter spacing (Pango units),
 * which holds its tracking and any manual pair value. PSD scales the tracking with the
 * character's width and the pair value with its height. */
static double
vt_run_spacing (PangoLayoutRun *run, int spacing, double size, double hscale, double vscale)
{
  if (!spacing || (hscale == 1 && vscale == 1)) return spacing / (double) PANGO_SCALE;
  FcChar8 *variations = NULL;
  double pair = 0;
  if (PANGO_IS_FC_FONT (run->item->analysis.font) &&
      FcPatternGetString (pango_fc_font_get_pattern (PANGO_FC_FONT (run->item->analysis.font)),
                          FC_FONT_VARIATIONS, 0, &variations) == FcResultMatch)
    pair = oma_text_pair_parse ((const char *) variations) * size / 1000.;
  return (spacing / (double) PANGO_SCALE - pair) * hscale + pair * vscale;
}

static double
vt_ascent (PangoFont *font, double size)
{
  hb_font_t *hb = pango_font_get_hb_font (font);
  if (!hb) return size * 0.75;
  hb_face_t *face = hb_font_get_face (hb);
  const double upem = hb_face_get_upem (face);
  int xs = 0, ys = 0; hb_font_get_scale (hb, &xs, &ys);
  hb_codepoint_t glyph; hb_glyph_extents_t extents;
  if (upem <= 0 || ys == 0 || !hb_font_get_nominal_glyph (hb, 'd', &glyph) ||
      !hb_font_get_glyph_extents (hb, glyph, &extents)) return size * 0.75;
  return oma_vtype_ascent_units (upem, extents.y_bearing * upem / (double) ys) / upem * size;
}

/* A run's leading as the PSD writer saves it (the old text decoder): a Pango
 * line-height ratio is the reference editor’s auto leading (ratio x size), an absolute
 * line height explicit leading, neither the font's natural line height. */
extern PangoAttrList *oma_text_leading_attributes (PangoLayout *layout);
static double
vt_leading (PangoLayout *source, PangoLayoutRun *run, double size)
{
  PangoAttrList *list = oma_text_leading_attributes (source);
  double leading = -1;
  if (list)
    {
      PangoAttrIterator *iter = pango_attr_list_get_iterator (list);
      do
        {
          int start, end; pango_attr_iterator_range (iter, &start, &end);
          if (run->item->offset < start || run->item->offset >= end) continue;
          PangoAttribute *a = pango_attr_iterator_get (iter, PANGO_ATTR_ABSOLUTE_LINE_HEIGHT);
          if (a) leading = ((PangoAttrInt *) a)->value / (double) PANGO_SCALE;
          else if ((a = pango_attr_iterator_get (iter, PANGO_ATTR_LINE_HEIGHT)))
            leading = ((PangoAttrFloat *) a)->value * size;
          break;
        }
      while (pango_attr_iterator_next (iter));
      pango_attr_iterator_destroy (iter);
    }
  if (leading < 0)
    {
      PangoFontMetrics *metrics = pango_font_get_metrics (run->item->analysis.font, NULL);
      leading = metrics ? (pango_font_metrics_get_ascent (metrics) + pango_font_metrics_get_descent (metrics)) / (double) PANGO_SCALE
                        : 1.2 * size;
      if (metrics) pango_font_metrics_unref (metrics);
    }
  return isfinite (leading) && leading > 0 ? leading : 1.2 * size;
}

/* Lay the text out as vertical columns: point type (box_width < 0) one
 * column per paragraph; paragraph type wraps each paragraph into columns of
 * the frame height H (at word breaks, a word longer than H at the last
 * character that fits, as PSD composes upright Latin), and hides the
 * columns past the frame's left edge (as horizontal type hides lines whose
 * baseline leaves the frame: the column's centre must reach E - S/2).
 * Returns the glyph count; the glyph, source and matrix arrays are
 * g_free'd by the caller, which also unrefs *runs (the layout the sources'
 * runs belong to). */
static guint
vt_layout (PangoLayout *source, int justify, double box_width, double box_height,
           OmaVTypeGlyph **glyphs, VtSource **sources, OmaVTypeMatrix **matrices, PangoLayout **runs)
{
  const gboolean point = box_width < 0;
  /* paragraphs, unwrapped (Pango's own wrapping is horizontal) */
  PangoLayout *layout = pango_layout_copy (source);
  pango_layout_set_width (layout, -1);
  gint n_attrs = 0;
  const PangoLogAttr *attrs = pango_layout_get_log_attrs_readonly (layout, &n_attrs);
  GArray *g = g_array_new (FALSE, TRUE, sizeof (OmaVTypeGlyph));
  GArray *s = g_array_new (FALSE, TRUE, sizeof (VtSource));
  GArray *chars = g_array_new (FALSE, TRUE, sizeof (gint));
  GArray *ends = g_array_new (FALSE, TRUE, sizeof (guint));
  GArray *empty = g_array_new (FALSE, TRUE, sizeof (OmaVTypeGlyph));
  const char *text = pango_layout_get_text (layout);
  OmaVTypeGlyph last = { .size = 12, .em_top = 10, .ascent = 9, .hscale = 1, .vscale = 1, .leading = -1 };
  for (GSList *l = pango_layout_get_lines_readonly (layout); l; l = l->next)
    {
      PangoLayoutLine *line = l->data;
      const guint begin = g->len;
      for (GSList *r = line->runs; r; r = r->next)
        {
          PangoLayoutRun *run = r->data;
          PangoFontDescription *desc = pango_font_describe_with_absolute_size (run->item->analysis.font);
          const double size = pango_font_description_get_size (desc) / (double) PANGO_SCALE;
          pango_font_description_free (desc);
          const double em_top = vt_em_top (run->item->analysis.font, size);
          const double ascent = point ? em_top : vt_ascent (run->item->analysis.font, size);
          const double leading = vt_leading (source, run, size);
          double hscale, vscale; vt_run_scale (run->item->analysis.font, &hscale, &vscale);
          /* tracking goes down the column and baseline shift across it
           * (vertical-type.h); Pango holds them as letter spacing and rise */
          int spacing = 0, rise = 0;
          for (GSList *a = run->item->analysis.extra_attrs; a; a = a->next)
            {
              const PangoAttribute *attr = a->data;
              if (attr->klass->type == PANGO_ATTR_LETTER_SPACING) spacing = ((const PangoAttrInt *) attr)->value;
              else if (attr->klass->type == PANGO_ATTR_RISE) rise = ((const PangoAttrInt *) attr)->value;
            }
          hb_font_t *hb = pango_font_get_hb_font (run->item->analysis.font);
          int xs = 0, ys = 0; if (hb) hb_font_get_scale (hb, &xs, &ys);
          for (int i = 0; i < run->glyphs->num_glyphs; i++)
            {
              const char *at = text + run->item->offset + run->glyphs->log_clusters[i];
              const gunichar c = g_utf8_get_char (at);
              if (c == 0x2028) continue;   /* a soft return ends its column and takes no cell */
              const PangoGlyphInfo *info = &run->glyphs->glyphs[i];
              /* The advance at size, before the character scale. Pango's holds
               * the letter spacing and the pair's kerning, which upright glyphs
               * never take: such a glyph uses the font's own advance. Others
               * keep Pango's, which may be rounded to the pixel grid. */
              double advance = info->geometry.width / (double) PANGO_SCALE / hscale;
              if (hb && xs && info->glyph != PANGO_GLYPH_EMPTY && !(info->glyph & PANGO_GLYPH_UNKNOWN_FLAG))
                {
                  const double own = hb_font_get_glyph_h_advance (hb, info->glyph) * size / (double) xs;
                  if (spacing || fabs (advance - own) * hscale > 0.5) advance = own;
                }
              OmaVTypeGlyph glyph = { .size = size, .advance = advance,
                                      .em_top = em_top, .ascent = ascent,
                                      .tracking = size > 0 ? vt_run_spacing (run, spacing, size, hscale, vscale) / size * 1000 : 0,
                                      .hscale = hscale, .vscale = vscale,
                                      .baseline_shift = rise / (double) PANGO_SCALE, .leading = leading,
                                      .space = c == 0x20 || c == 0xa0 };
              g_array_append_val (g, glyph);
              VtSource src = { run, i, FALSE }; g_array_append_val (s, src);
              const gint index = (gint) g_utf8_pointer_to_offset (text, at); g_array_append_val (chars, index);
              last = glyph;
            }
        }
      /* columns of this paragraph */
      guint column = begin, opportunity = begin;
      for (guint i = begin; !point && i < g->len; i++)
        {
          const gint k = g_array_index (chars, gint, i);
          if (i > column && k < n_attrs && attrs[k].is_line_break) opportunity = i;
          if (i == column || oma_vtype_wrap_fits ((OmaVTypeGlyph *) g->data + column, i - column + 1, box_height))
            continue;
          const guint end = opportunity > column ? opportunity : i;
          g_array_append_val (ends, end); g_array_append_val (empty, last);
          column = opportunity = end;
          i = end - 1;   /* the loop's i++ rescans from the new column */
        }
      guint end = g->len; g_array_append_val (ends, end);
      g_array_append_val (empty, last);
    }
  const OmaVTypeAlign align = justify == 1 ? OMA_VTYPE_BOTTOM : justify == 2 ? OMA_VTYPE_CENTER : OMA_VTYPE_TOP;
  OmaVTypeMatrix *m = g_new0 (OmaVTypeMatrix, MAX (g->len, 1));
  double *centres = g_new0 (double, MAX (ends->len, 1));
  if (!ends->len || !oma_vtype_layout ((OmaVTypeGlyph *) g->data, (guint *) ends->data, ends->len,
                                       (OmaVTypeGlyph *) empty->data, point, MAX (box_width, 0), MAX (box_height, 0),
                                       align, 1.2, m, centres, NULL))
    { g_array_set_size (g, 0); g_array_set_size (s, 0); }
  else if (!point)
    for (guint j = 0, begin = 0; j < ends->len; begin = g_array_index (ends, guint, j), j++)
      {
        const guint end = g_array_index (ends, guint, j);
        double size = 0, em_top = 0;
        for (guint i = begin; i < end; i++)
          {
            const OmaVTypeGlyph *glyph = &g_array_index (g, OmaVTypeGlyph, i);
            if (glyph->size > size) { size = glyph->size; em_top = glyph->em_top; }
          }
        if (centres[j] - (em_top - size / 2) < 0.005)
          for (guint i = begin; i < end; i++) g_array_index (s, VtSource, i).hidden = TRUE;
      }
  const guint n = g->len;
  /* the face has scaled the outlines already: the matrices only place them */
  for (guint i = 0; i < n; i++) m[i].xx = m[i].yy = 1;
  *glyphs = (OmaVTypeGlyph *) g_array_free (g, FALSE);
  *sources = (VtSource *) g_array_free (s, FALSE);
  *matrices = m;
  g_free (centres);
  g_array_free (chars, TRUE); g_array_free (ends, TRUE); g_array_free (empty, TRUE);
  *runs = layout;
  return n;
}

static void
vt_glyph_path (cairo_t *cr, const VtSource *src, const OmaVTypeMatrix *m)
{
  PangoGlyphString *one = pango_glyph_string_new ();
  pango_glyph_string_set_size (one, 1);
  one->glyphs[0] = src->run->glyphs->glyphs[src->index];
  one->glyphs[0].geometry.x_offset = one->glyphs[0].geometry.y_offset = 0;
  one->log_clusters[0] = 0;
  cairo_save (cr);
  cairo_matrix_t matrix; cairo_matrix_init (&matrix, m->xx, m->yx, m->xy, m->yy, m->x0, m->y0);
  cairo_transform (cr, &matrix);
  cairo_move_to (cr, 0, 0);
  pango_cairo_glyph_string_path (cr, src->run->item->analysis.font, one);
  cairo_restore (cr);
  pango_glyph_string_free (one);
}

gboolean
oma_text_vertical_draw (cairo_t *cr, PangoLayout *layout, int justify, double box_width, double box_height,
                        gboolean path, gboolean antialias)
{
  OmaVTypeGlyph *g; VtSource *s; OmaVTypeMatrix *m; PangoLayout *runs;
  const guint n = vt_layout (layout, justify, box_width, box_height, &g, &s, &m, &runs);
  if (!n) { g_free (g); g_free (s); g_free (m); g_object_unref (runs); return FALSE; }
  cairo_pattern_t *fallback = cairo_pattern_reference (cairo_get_source (cr));
  double fr = 0, fg = 0, fb = 0, fa = 1; cairo_pattern_get_rgba (fallback, &fr, &fg, &fb, &fa);
  if (!path)
    {
      cairo_set_fill_rule (cr, CAIRO_FILL_RULE_WINDING);
      cairo_set_antialias (cr, antialias ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_NONE);
    }
  else cairo_new_path (cr);
  for (guint i = 0; i < n; )
    {
      /* a run's glyphs: its outline under them all, their fills, its outline over them */
      PangoLayoutRun *run = s[i].run;
      guint end = i + 1;
      while (end < n && s[end].run == run) end++;
      if (path)
        {
          for (guint k = i; k < end; k++) if (!s[k].hidden) vt_glyph_path (cr, &s[k], &m[k]);
          i = end;
          continue;
        }
      double r = fr, gr = fg, b = fb, a = fa;
      for (GSList *l = run->item->analysis.extra_attrs; l; l = l->next)
        {
          const PangoAttribute *attr = l->data;
          if (attr->klass->type == PANGO_ATTR_FOREGROUND)
            {
              const PangoColor *c = &((const PangoAttrColor *) attr)->color;
              r = c->red / 65535.; gr = c->green / 65535.; b = c->blue / 65535.;
            }
          else if (attr->klass->type == PANGO_ATTR_FOREGROUND_ALPHA)
            a = ((const PangoAttrInt *) attr)->value / 65535.;
        }
      OmaTextOutline edge;
      oma_text_run_outline (run, &edge);
      for (int pass = edge.width > 0 ? 0 : 1; pass < (edge.width > 0 ? 3 : 2); pass++)
        {
          const gboolean stroking = pass != 1;
          if (stroking ? (pass == 0) != (edge.under != FALSE) : edge.unfilled) continue;
          cairo_new_path (cr);
          for (guint k = i; k < end; k++)
            {
              if (s[k].hidden) continue;
              vt_glyph_path (cr, &s[k], &m[k]);
              if (stroking) continue;
              cairo_set_source_rgba (cr, r, gr, b, a);
              cairo_fill (cr);
            }
          if (stroking) { oma_text_outline_stroke (cr, &edge, a); cairo_new_path (cr); }
        }
      i = end;
    }
  if (!path) cairo_set_source (cr, fallback);
  cairo_pattern_destroy (fallback);
  g_free (g); g_free (s); g_free (m); g_object_unref (runs);
  return TRUE;
}

/* The editing caret before the character at byte index in vertical type:
 * across its column at the top of its cell (after the last glyph of a
 * column: the bottom of that glyph's cell), in text space. */
gboolean
oma_text_vertical_caret (PangoLayout *layout, int justify, double box_width, double box_height, int byte_index, double line[4])
{
  OmaVTypeGlyph *g; VtSource *s; OmaVTypeMatrix *m; PangoLayout *runs;
  const guint n = vt_layout (layout, justify, box_width, box_height, &g, &s, &m, &runs);
  gboolean found = FALSE;
  for (guint k = 0; k < n && !found; k++)
    {
      PangoLayoutRun *run = s[k].run;
      const int at = run->item->offset + run->glyphs->log_clusters[s[k].index];
      const gboolean last = k + 1 == n;
      if (at < byte_index && !last) continue;
      /* upright glyph: origin = (centre - hscale * advance/2, cell top + vscale * E) */
      const double centre = m[k].x0 + g[k].hscale * g[k].advance / 2, top = m[k].y0 - g[k].vscale * g[k].em_top;
      const double y = at < byte_index ? top + oma_vtype_advance (&g[k]) : top;
      line[0] = centre + g[k].size / 2; line[1] = y; line[2] = centre - g[k].size / 2; line[3] = y;
      found = TRUE;
    }
  g_free (g); g_free (s); g_free (m); g_object_unref (runs);
  return found;
}

gboolean
oma_text_vertical_extents (PangoLayout *layout, int justify, double box_width, double box_height, double box[4])
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_A8, 1, 1);
  cairo_t *cr = cairo_create (surface);
  const gboolean ok = oma_text_vertical_draw (cr, layout, justify, box_width, box_height, TRUE, TRUE);
  if (ok) outlined_extents (cr, layout, box);
  cairo_destroy (cr); cairo_surface_destroy (surface);
  return ok;
}

/* ---- PSD type on a path (src/psd/path-type.h) ------------------- */

#include "path-type-effects.h"

const OmaTextPath *
oma_text_path_get (GObject *text)
{
  return text ? g_object_get_data (text, "oma-psd-path") : NULL;
}

static void
text_path_free (gpointer data)
{
  OmaTextPath *path = data;
  g_free (path->points); g_free (path);
}

gboolean
oma_text_path_read (const char *txt2, gsize txt2_size, unsigned index, OmaTextPath *path)
{
  memset (path, 0, sizeof *path);
  unsigned frame_index; OmaPathTypeFrame frame;
  if (!txt2 || !oma_path_type_story_frame (txt2, txt2_size, index, &frame_index) ||
      !oma_path_type_frame_parse (txt2, txt2_size, frame_index, &frame)) return FALSE;
  const gboolean usable = frame.kind == OMA_PATH_TYPE_PATH && frame.effect >= 0 && frame.effect <= 4 &&
                          (frame.orientation == 0 || frame.orientation == 2) &&
                          frame.nsegs > 0 && frame.t1 > frame.t0;
  if (usable)
    {
      oma_path_type_frame_to_text (&frame);
      path->nsegs = frame.nsegs; path->closed = frame.closed;
      path->t0 = frame.t0; path->t1 = frame.t1; path->flip = frame.flip; path->align = frame.align;
      path->vertical = frame.orientation == 2;
      path->effect = frame.effect;
      path->points = g_memdup2 (frame.points, frame.nsegs * 8 * sizeof (double));
    }
  oma_path_type_frame_clear (&frame);
  return usable;
}

gboolean
oma_text_path_attach (GObject *text, const char *txt2, gsize txt2_size, const guint8 *tysh, gsize tysh_size)
{
  g_object_set_data (text, "oma-psd-path", NULL);
  static const guint8 key[] = "TextIndexlong";
  const guint8 *v = tysh ? memmem (tysh, tysh_size, key, sizeof key - 1) : NULL;
  if (!v || !txt2 || (gsize) (tysh + tysh_size - v) < sizeof key - 1 + 4) return FALSE;
  v += sizeof key - 1;
  const unsigned index = (unsigned) (v[0] << 24 | v[1] << 16 | v[2] << 8 | v[3]);
  unsigned frame_index; OmaPathTypeFrame frame;
  if (!oma_path_type_story_frame (txt2, txt2_size, index, &frame_index) ||
      !oma_path_type_frame_parse (txt2, txt2_size, frame_index, &frame)) return FALSE;
  const gboolean usable = frame.kind == OMA_PATH_TYPE_PATH && frame.effect >= 0 && frame.effect <= 4 &&
                          (frame.orientation == 0 || frame.orientation == 2) &&
                          frame.nsegs > 0 && frame.t1 > frame.t0;
  if (usable)
    {
      oma_path_type_frame_to_text (&frame);
      OmaTextPath *path = g_new0 (OmaTextPath, 1);
      path->nsegs = frame.nsegs; path->closed = frame.closed;
      path->t0 = frame.t0; path->t1 = frame.t1; path->flip = frame.flip; path->align = frame.align;
      path->vertical = frame.orientation == 2;
      path->effect = frame.effect;
      path->points = g_memdup2 (frame.points, frame.nsegs * 8 * sizeof (double));
      g_object_set_data_full (text, "oma-psd-path", path, text_path_free);
    }
  oma_path_type_frame_clear (&frame);
  return usable;
}

/* The font's cap height in px at size: OS/2 sCapHeight (version >= 2), else
 * the height of 'H'. */
static double
path_cap_height (PangoFont *font, double size)
{
  hb_font_t *hb = pango_font_get_hb_font (font);
  if (!hb) return size * 0.7;
  hb_face_t *face = hb_font_get_face (hb);
  const double upem = hb_face_get_upem (face);
  int xs = 0, ys = 0; hb_font_get_scale (hb, &xs, &ys);
  if (upem <= 0 || ys == 0) return size * 0.7;
  hb_blob_t *os2 = hb_face_reference_table (face, HB_TAG ('O', 'S', '/', '2'));
  unsigned length = 0; const guint8 *d = (const guint8 *) hb_blob_get_data (os2, &length);
  double cap = 0;
  if (d && length >= 90 && (d[0] << 8 | d[1]) >= 2) cap = (gint16) (d[88] << 8 | d[89]);
  hb_blob_destroy (os2);
  if (cap > 0) return cap / upem * size;
  hb_codepoint_t glyph; hb_glyph_extents_t extents;
  if (hb_font_get_nominal_glyph (hb, 'H', &glyph) && hb_font_get_glyph_extents (hb, glyph, &extents))
    return extents.y_bearing / (double) ys * size;
  return size * 0.7;
}

/* The path's one line, laid out along it: glyph k is placed[k], drawn from
 * run runs[k], glyph index[k] of that run. */
typedef struct {
  PangoLayout *line_layout; double *cum; OmaPathTypeGlyph *placed;
  GPtrArray *runs; GArray *index, *widths; guint n;
  double (*matrix)[6];   /* glyph space -> text space, with the path effect */
} PathLine;

static void
path_line_free (PathLine *pl)
{
  g_free (pl->placed); g_free (pl->cum); g_free (pl->matrix);
  g_array_free (pl->widths, TRUE); g_array_free (pl->index, TRUE); g_ptr_array_free (pl->runs, TRUE);
  g_object_unref (pl->line_layout);
}

static gboolean
path_line_build (PangoLayout *layout, const OmaTextPath *tp, int justify, PathLine *pl)
{
  if (!tp || !tp->nsegs) return FALSE;
  pl->cum = g_new0 (double, tp->nsegs + 1);
  OmaPathTypeGeom geom; oma_path_type_geom_init (&geom, tp->points, tp->nsegs, tp->closed, pl->cum);
  const double length = oma_path_type_geom_s_of_t (&geom, tp->t1) - oma_path_type_geom_s_of_t (&geom, tp->t0);
  pl->line_layout = pango_layout_copy (layout);
  pango_layout_set_width (pl->line_layout, (int) MAX (1, floor (length * PANGO_SCALE)));
  pango_layout_set_wrap (pl->line_layout, PANGO_WRAP_WORD);
  pango_layout_set_alignment (pl->line_layout, PANGO_ALIGN_LEFT);
  if (tp->vertical)   /* columns are not Pango's (horizontal) lines */
    pango_layout_set_width (pl->line_layout, -1);
  PangoLayoutLine *line = pango_layout_get_line_readonly (pl->line_layout, 0);
  GArray *pens = g_array_new (FALSE, FALSE, sizeof (double));
  GArray *hwidths = g_array_new (FALSE, FALSE, sizeof (double)), *tops = g_array_new (FALSE, FALSE, sizeof (double));
  gint n_attrs = 0;
  const PangoLogAttr *attrs = pango_layout_get_log_attrs_readonly (pl->line_layout, &n_attrs);
  guint opportunity = 0;
  pl->widths = g_array_new (FALSE, FALSE, sizeof (double));
  pl->runs = g_ptr_array_new (); pl->index = g_array_new (FALSE, FALSE, sizeof (int));
  const char *text = pango_layout_get_text (pl->line_layout);
  double pen = 0, line_width = 0;
  OmaTextTracking tracking = { 0 };
  for (GSList *r = line ? line->runs : NULL; r; r = r->next)
    {
      PangoLayoutRun *run = r->data;
      /* letter spacing after each character, as the unwarped rasteriser has it */
      const double spaced = oma_text_tracking_offset (pl->line_layout, line, run, &tracking);
      hb_font_t *hb = pango_font_get_hb_font (run->item->analysis.font);
      PangoFontDescription *desc = pango_font_describe_with_absolute_size (run->item->analysis.font);
      const double size = pango_font_description_get_size (desc) / (double) PANGO_SCALE;
      pango_font_description_free (desc);
      int xs = 0, ys = 0; if (hb) hb_font_get_scale (hb, &xs, &ys);
      /* vertical: the run's character scale (in the face) and its letter
       * spacing, which holds tracking and a manual pair value */
      double hscale = 1, vscale = 1; int spacing = 0;
      if (tp->vertical)
        {
          vt_run_scale (run->item->analysis.font, &hscale, &vscale);
          for (GSList *a = run->item->analysis.extra_attrs; a; a = a->next)
            if (((const PangoAttribute *) a->data)->klass->type == PANGO_ATTR_LETTER_SPACING)
              spacing = ((const PangoAttrInt *) a->data)->value;
        }
      for (int i = 0; i < run->glyphs->num_glyphs; i++)
        {
          const PangoGlyphInfo *info = &run->glyphs->glyphs[i];
          /* the glyph's own advance, without its kerning or tracking */
          double w = info->geometry.width / (double) PANGO_SCALE;
          if (hb && xs) w = hb_font_get_glyph_h_advance (hb, info->glyph) * size / (double) xs;
          const char *at = text + run->item->offset + run->glyphs->log_clusters[i];
          const gunichar c = g_utf8_get_char (at);
          if (tp->vertical)
            {
              /* The glyph's width across the column, as the face scales it.
               * Pango's holds the letter spacing and the pair's kerning, which
               * upright glyphs never take: such a glyph uses the font's own. */
              double hw = info->geometry.width / (double) PANGO_SCALE;
              if (hb && xs && info->glyph != PANGO_GLYPH_EMPTY && !(info->glyph & PANGO_GLYPH_UNKNOWN_FLAG) &&
                  (spacing || fabs (hw - w * hscale) > 0.5))
                hw = w * hscale;
              /* upright glyphs advance one em down the path, scaled as the
               * character is, a space by its own width (vertical-type.h);
               * tracking follows each */
              const double cell = c == 0x20 || c == 0xa0 ? hw : size * vscale;
              const double tracked = vt_run_spacing (run, spacing, size, hscale, vscale);
              /* wrap at the last word break that fits, as PSD composes */
              const gint k = (gint) g_utf8_pointer_to_offset (text, at);
              if (pens->len && k < n_attrs && attrs[k].is_line_break) opportunity = pens->len;
              if (pen + cell > length + 1e-6 &&
                  !g_unichar_isspace (c))
                {
                  if (opportunity) { g_array_set_size (pens, opportunity); g_array_set_size (pl->widths, opportunity);
                                     g_array_set_size (hwidths, opportunity); g_array_set_size (tops, opportunity);
                                     g_ptr_array_set_size (pl->runs, opportunity); g_array_set_size (pl->index, opportunity); }
                  line_width = 0;
                  for (guint q = 0; q < pens->len; q++)
                    {
                      PangoLayoutRun *qr = g_ptr_array_index (pl->runs, q);
                      const gunichar qc = g_utf8_get_char (text + qr->item->offset + qr->glyphs->log_clusters[g_array_index (pl->index, int, q)]);
                      if (!g_unichar_isspace (qc)) line_width = g_array_index (pens, double, q) + g_array_index (pl->widths, double, q);
                    }
                  goto placed;
                }
              const double top = vt_em_top (run->item->analysis.font, size) * vscale;
              g_array_append_val (pens, pen); g_array_append_val (pl->widths, cell);
              g_array_append_val (hwidths, hw); g_array_append_val (tops, top);
              g_ptr_array_add (pl->runs, run); g_array_append_val (pl->index, i);
              if (!g_unichar_isspace (c)) line_width = pen + cell;
              pen += cell + tracked;
              continue;
            }
          const double p = pen + info->geometry.x_offset / (double) PANGO_SCALE + spaced;
          g_array_append_val (pens, p); g_array_append_val (pl->widths, w);
          g_ptr_array_add (pl->runs, run); g_array_append_val (pl->index, i);
          if (!g_unichar_isspace (c)) line_width = p + w;
          pen += info->geometry.width / (double) PANGO_SCALE;
        }
    }
placed:
  pl->n = pens->len;
  pl->placed = g_new0 (OmaPathTypeGlyph, MAX (pl->n, 1));
  const int justification = justify == 1 ? OMA_PATH_TYPE_RIGHT : justify == 2 ? OMA_PATH_TYPE_CENTER_JUSTIFY : OMA_PATH_TYPE_LEFT;
  if (pl->n)
    oma_path_type_place (&geom, tp->t0, tp->t1, tp->flip, justification, line_width, 0, pl->n,
                         (double *) pens->data, (double *) pl->widths->data, NULL, pl->placed);
  if (tp->vertical)
    for (guint k = 0; k < pl->n; k++)
      {
        oma_path_type_vertical (&pl->placed[k], g_array_index (hwidths, double, k), g_array_index (tops, double, k),
                                g_array_index (pl->widths, double, k), 0);
        g_array_index (pl->widths, double, k) = g_array_index (hwidths, double, k);   /* caret: across the glyph */
      }
  g_array_free (pens, TRUE); g_array_free (hwidths, TRUE); g_array_free (tops, TRUE);
  /* the effect's per-glyph map (src/psd/path-type-effects.h; 0 = rainbow) */
  double cx = 0, cy = 0;
  if (tp->effect == 4) oma_path_type_effect_centre (tp->points, tp->nsegs, &cx, &cy);
  pl->matrix = g_malloc0_n (MAX (pl->n, 1), sizeof *pl->matrix);
  for (guint k = 0; k < pl->n; k++)
    {
      PangoLayoutRun *run = g_ptr_array_index (pl->runs, k);
      PangoFontDescription *desc = pango_font_describe_with_absolute_size (run->item->analysis.font);
      const double size = pango_font_description_get_size (desc) / (double) PANGO_SCALE;
      pango_font_description_free (desc);
      /* the em-box centre above the baseline: cap height / 2 = A - em/2, A = (em + cap
       * height) / 2 (path-type-effects.h) */
      const double emcentre = path_cap_height (run->item->analysis.font, size) / 2;
      oma_path_type_effect_matrix (&pl->placed[k], tp->vertical, tp->effect, emcentre, cx, cy, pl->matrix[k]);
    }
  return TRUE;
}

/* Glyph k's matrix: its own space (origin on the baseline at its pen) to text space. */
static void
path_glyph_matrix (const PathLine *pl, guint k, cairo_matrix_t *m)
{
  const double *e = pl->matrix[k];
  cairo_matrix_init (m, e[0], e[1], e[2], e[3], e[4], e[5]);
}

/* Add glyph k's outline, in text space, to cr's path. */
static void
path_glyph_outline (cairo_t *cr, const PathLine *pl, guint k)
{
  PangoLayoutRun *run = g_ptr_array_index (pl->runs, k);
  PangoGlyphString *one = pango_glyph_string_new ();
  pango_glyph_string_set_size (one, 1);
  one->glyphs[0] = run->glyphs->glyphs[g_array_index (pl->index, int, k)];
  one->glyphs[0].geometry.x_offset = 0;
  one->log_clusters[0] = 0;
  cairo_save (cr);
  cairo_matrix_t m; path_glyph_matrix (pl, k, &m);
  cairo_transform (cr, &m);
  cairo_move_to (cr, 0, 0);
  pango_cairo_glyph_string_path (cr, run->item->analysis.font, one);
  cairo_restore (cr);
  pango_glyph_string_free (one);
}

gboolean
oma_text_path_draw (cairo_t *cr, PangoLayout *layout, const OmaTextPath *tp, int justify, gboolean path, gboolean antialias)
{
  PathLine pl;
  if (!path_line_build (layout, tp, justify, &pl)) return FALSE;
  cairo_pattern_t *fallback = cairo_pattern_reference (cairo_get_source (cr));
  double fr = 0, fg = 0, fb = 0, fa = 1; cairo_pattern_get_rgba (fallback, &fr, &fg, &fb, &fa);
  if (!path)
    {
      cairo_set_fill_rule (cr, CAIRO_FILL_RULE_WINDING);
      cairo_set_antialias (cr, antialias ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_NONE);
    }
  else cairo_new_path (cr);
  for (guint first = 0; first < pl.n; )
    {
      /* a run's glyphs: its outline under them all, their fills, its outline over them */
      PangoLayoutRun *run = g_ptr_array_index (pl.runs, first);
      guint end = first + 1;
      while (end < pl.n && g_ptr_array_index (pl.runs, end) == run) end++;
      if (path)
        {
          for (guint k = first; k < end; k++) path_glyph_outline (cr, &pl, k);
          first = end;
          continue;
        }
      double r = fr, gr = fg, b = fb, a = fa;
      for (GSList *l = run->item->analysis.extra_attrs; l; l = l->next)
        {
          const PangoAttribute *attr = l->data;
          if (attr->klass->type == PANGO_ATTR_FOREGROUND)
            {
              const PangoColor *c = &((const PangoAttrColor *) attr)->color;
              r = c->red / 65535.; gr = c->green / 65535.; b = c->blue / 65535.;
            }
          else if (attr->klass->type == PANGO_ATTR_FOREGROUND_ALPHA)
            a = ((const PangoAttrInt *) attr)->value / 65535.;
        }
      OmaTextOutline edge;
      oma_text_run_outline (run, &edge);
      for (int pass = edge.width > 0 ? 0 : 1; pass < (edge.width > 0 ? 3 : 2); pass++)
        {
          const gboolean stroking = pass != 1;
          if (stroking ? (pass == 0) != (edge.under != FALSE) : edge.unfilled) continue;
          cairo_new_path (cr);
          for (guint k = first; k < end; k++)
            {
              path_glyph_outline (cr, &pl, k);
              if (stroking) continue;
              cairo_set_source_rgba (cr, r, gr, b, a);
              cairo_fill (cr);
            }
          if (stroking) { oma_text_outline_stroke (cr, &edge, a); cairo_new_path (cr); }
        }
      first = end;
    }
  if (!path) cairo_set_source (cr, fallback);
  cairo_pattern_destroy (fallback);
  const gboolean drawn = pl.n > 0;
  path_line_free (&pl);
  return drawn;
}

/* The editing caret before the character at byte index, as a line in text
 * space from the glyph's ascent to its descent (top x,y then bottom x,y):
 * across the path at that glyph. FALSE when there is no glyph to place it at. */
gboolean
oma_text_path_caret (PangoLayout *layout, const OmaTextPath *tp, int justify, int byte_index, double line[4])
{
  PathLine pl;
  if (!path_line_build (layout, tp, justify, &pl)) return FALSE;
  gboolean found = FALSE;
  for (guint k = 0; k < pl.n && !found; k++)
    {
      PangoLayoutRun *run = g_ptr_array_index (pl.runs, k);
      const int i = g_array_index (pl.index, int, k);
      const int at = run->item->offset + run->glyphs->log_clusters[i];
      const gboolean last = k + 1 == pl.n;
      if (at < byte_index && !last) continue;
      PangoFontMetrics *metrics = pango_font_get_metrics (run->item->analysis.font, NULL);
      const double ascent = metrics ? pango_font_metrics_get_ascent (metrics) / (double) PANGO_SCALE : 10;
      const double descent = metrics ? pango_font_metrics_get_descent (metrics) / (double) PANGO_SCALE : 3;
      if (metrics) pango_font_metrics_unref (metrics);
      cairo_matrix_t m; path_glyph_matrix (&pl, k, &m);
      const double w = g_array_index (pl.widths, double, k);
      if (tp->vertical)
        {
          /* across the column at the top of the glyph's em box (after the
           * last glyph: its bottom) */
          PangoFontDescription *desc = pango_font_describe_with_absolute_size (run->item->analysis.font);
          const double size = pango_font_description_get_size (desc) / (double) PANGO_SCALE;
          pango_font_description_free (desc);
          double hscale, vscale; vt_run_scale (run->item->analysis.font, &hscale, &vscale);
          const double y = (-vt_em_top (run->item->analysis.font, size) + (at < byte_index ? size : 0)) * vscale;
          line[0] = w / 2 + size * hscale / 2; line[1] = y; line[2] = w / 2 - size * hscale / 2; line[3] = y;
        }
      else
        {
          /* after the last glyph: its far side */
          const double x = at < byte_index ? w : 0;
          line[0] = x; line[1] = -ascent; line[2] = x; line[3] = descent;
        }
      cairo_matrix_transform_point (&m, &line[0], &line[1]);
      cairo_matrix_transform_point (&m, &line[2], &line[3]);
      found = TRUE;
    }
  path_line_free (&pl);
  return found;
}

gboolean
oma_text_path_extents (PangoLayout *layout, const OmaTextPath *tp, int justify, double box[4])
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_A8, 1, 1);
  cairo_t *cr = cairo_create (surface);
  const gboolean ok = oma_text_path_draw (cr, layout, tp, justify, TRUE, TRUE);
  if (ok) outlined_extents (cr, layout, box);
  cairo_destroy (cr); cairo_surface_destroy (surface);
  return ok;
}
