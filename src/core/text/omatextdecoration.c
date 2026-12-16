/* Horizontal single underlines and strikes for PSD text.
 * SFNT decoration uses the midpoint of the font bounding box minimum and post
 * underline position, rather than Pango's rounded post position. Keep original shaped
 * glyphs: re-shaping a copy with fewer style boundaries can change kerning. Only the
 * renderer's run-local decoration attributes are replaced during a synchronous draw, then
 * restored. */
#include "omatextdecoration.h"
#include "omatextraster.h"
#include <pango/pangofc-font.h>
#include <math.h>
#include FT_TRUETYPE_TABLES_H

typedef struct {
  PangoLayoutRun *run;
  PangoAttrType kind;
  double x, y, width, height, alpha;
  PangoColor color;
  gboolean colored, alpha_set;
  GSList *original, *temporary;
} OmaTextDecoration;

static GArray *
decorations (PangoLayout *layout, gboolean compatible_alignment)
{
  if (compatible_alignment) oma_text_leading_attributes (layout);
  GArray *items = g_array_new (FALSE, TRUE, sizeof (OmaTextDecoration));
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  guint count = 0;
  do {
    PangoLayoutRun *run = pango_layout_iter_get_run_readonly (iter);
    if (!run) continue;
    if (compatible_alignment && !oma_text_line_visible (layout, run->item->offset)) continue;
    if (++count > 4096) { g_array_set_size (items, 0); break; }
    if (run->item->analysis.gravity != PANGO_GRAVITY_SOUTH) continue;
    gboolean single = FALSE, strike = FALSE, has_under_color = FALSE, has_strike_color = FALSE;
    PangoColor under_color = {0}, strike_color = {0};
    OmaTextDecoration d = { .run = run, .alpha = 1 };
    for (GSList *a = run->item->analysis.extra_attrs; a; a = a->next) {
      PangoAttribute *attr = a->data;
      switch (attr->klass->type) {
      case PANGO_ATTR_UNDERLINE:
        single = ((PangoAttrInt *)attr)->value == PANGO_UNDERLINE_SINGLE;
        break;
      case PANGO_ATTR_STRIKETHROUGH:
        strike = ((PangoAttrInt *)attr)->value != 0;
        break;
      case PANGO_ATTR_FOREGROUND:
        d.color = ((PangoAttrColor *)attr)->color; d.colored = TRUE;
        break;
      case PANGO_ATTR_UNDERLINE_COLOR:
        under_color = ((PangoAttrColor *)attr)->color; has_under_color = TRUE;
        break;
      case PANGO_ATTR_STRIKETHROUGH_COLOR:
        strike_color = ((PangoAttrColor *)attr)->color; has_strike_color = TRUE;
        break;
      case PANGO_ATTR_FOREGROUND_ALPHA:
        d.alpha = CLAMP (((PangoAttrInt *)attr)->value / 65535., 0, 1);
        d.alpha_set = TRUE;
        break;
      default: break;
      }
    }
    PangoFont *font = run->item->analysis.font;
    if ((!single && !strike) || !font || !PANGO_IS_FC_FONT (font)) continue;
    FcBool embolden = FcFalse;
    FcPatternGetBool (pango_fc_font_get_pattern (PANGO_FC_FONT (font)),
                      FC_EMBOLDEN, 0, &embolden);
    if (embolden) continue;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    FT_Face face = pango_fc_font_lock_face (PANGO_FC_FONT (font));
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (!face) continue;
    const TT_Header *head = FT_Get_Sfnt_Table (face, ft_sfnt_head);
    const TT_Postscript *post = FT_Get_Sfnt_Table (face, ft_sfnt_post);
    const TT_OS2 *os2 = FT_Get_Sfnt_Table (face, ft_sfnt_os2);
    gboolean valid = head && post && !FT_HAS_MULTIPLE_MASTERS (face) &&
        head->Units_Per_EM > 0 && post->underlineThickness > 0 &&
        post->underlineThickness <= head->Units_Per_EM;
    double thickness = 0, under_center = 0, strike_center = 0;
    if (valid) {
      PangoFontDescription *desc = pango_font_describe_with_absolute_size (font);
      const double px = pango_font_description_get_size (desc) / (double)PANGO_SCALE;
      pango_font_description_free (desc);
      thickness = px * post->underlineThickness / head->Units_Per_EM;
      under_center = -px * ((double)head->yMin + post->underlinePosition) /
          (2. * head->Units_Per_EM);
      /* Use half the declared x-height and the underline thickness, rather than the OS/2
       * strike position/size. Missing x-height and synthetic/variable faces keep their
       * native decoration. */
      strike = strike && os2 && os2->version >= 2 && os2->version != 0xffff && os2->sxHeight > 0;
      /* Fine-position controls distinguish the rounded 1000-unit em metric
       * from the raw SFNT fraction, notably at 60 and 125 pixels. */
      if (strike) strike_center = -px * round (os2->sxHeight * 1000. / head->Units_Per_EM) / 2000.;
      valid = isfinite (under_center) && isfinite (strike_center) && isfinite (thickness) &&
          thickness > 0 && fabs (under_center) < 1000000 &&
          fabs (strike_center) < 1000000 && thickness < 1000000;
    }
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    pango_fc_font_unlock_face (PANGO_FC_FONT (font));
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (!valid) continue;
    PangoRectangle logical;
    pango_layout_iter_get_run_extents (iter, NULL, &logical);
    d.x = logical.x / (double)PANGO_SCALE;
    if (compatible_alignment) d.x += oma_text_alignment_offset (layout, run->item->offset);
    d.width = logical.width / (double)PANGO_SCALE;
    GArray *advances=compatible_alignment?oma_text_precise_advances(layout,run):NULL;
    if(advances) {
      double width=0;for(guint a=0;a<advances->len;a++)width+=g_array_index(advances,double,a);
      d.width+=width-pango_glyph_string_get_width(run->glyphs)/(double)PANGO_SCALE;
      g_array_unref(advances);
    }
    if (compatible_alignment) d.width += oma_text_alignment_run_end_kerning (layout, run);
    d.height = thickness;
    const double baseline = pango_layout_iter_get_run_baseline (iter) / (double)PANGO_SCALE +
        (compatible_alignment ? oma_text_leading_offset (layout, run->item->offset) : 0);
    for (int k = 0; k < 2; k++) if (d.width > 0 && (k ? strike : single)) {
      OmaTextDecoration rule = d;
      rule.kind = k ? PANGO_ATTR_STRIKETHROUGH : PANGO_ATTR_UNDERLINE;
      rule.y = baseline + (k ? strike_center : under_center) - thickness / 2;
      if (k ? has_strike_color : has_under_color) {
        rule.colored = TRUE; rule.color = k ? strike_color : under_color;
      }
      g_array_append_val (items, rule);
    }
  } while (pango_layout_iter_next_run (iter));
  pango_layout_iter_free (iter);
  return items;
}

void
oma_text_decoration_extents (PangoLayout *layout, PangoRectangle *ink)
{
  GArray *items = decorations (layout, TRUE);
  for (guint i = 0; i < items->len; i++) {
    const OmaTextDecoration *d = &g_array_index (items, OmaTextDecoration, i);
    double extra = MAX (0, round (d->height * 4) / 4 - d->height) / 2;
    int x1 = floor (d->x), y1 = floor (d->y - extra);
    int x2 = ceil (d->x + d->width + .25), y2 = ceil (d->y + d->height + extra);
    if (ink->width > 0 && ink->height > 0) {
      x1 = MIN (x1, ink->x); y1 = MIN (y1, ink->y);
      x2 = MAX (x2, ink->x + ink->width);
      y2 = MAX (y2, ink->y + ink->height);
    }
    *ink = (PangoRectangle) { x1, y1, x2 - x1, y2 - y1 };
  }
  g_array_unref (items);
}

static gboolean
same_paint (const OmaTextDecoration *a, const OmaTextDecoration *b)
{
  return a->colored == b->colored && a->alpha == b->alpha && a->alpha_set == b->alpha_set &&
      (!a->colored || (a->color.red == b->color.red &&
       a->color.green == b->color.green && a->color.blue == b->color.blue));
}

static void
paint_rules (PangoLayout *layout, GArray *items, cairo_t *cr, cairo_pattern_t *source,
             double x, double y, gboolean path, gboolean antialias, gboolean compatible_glyphs)
{
  cairo_save (cr);
  cairo_set_antialias (cr, antialias ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_NONE);
  for (guint i = 0; i < items->len; i++) {
    const OmaTextDecoration *d = &g_array_index (items, OmaTextDecoration, i);
    double width = d->width;
    /* Adjacent same-colour runs form one rectangle, avoiding alpha seams. */
    while (i + 1 < items->len) {
      const OmaTextDecoration *next = &g_array_index (items, OmaTextDecoration, i + 1);
      if (!same_paint (d, next) || fabs (d->x + width - next->x) > 1e-6 ||
          d->y != next->y || d->height != next->height) break;
      width += next->width; i++;
    }
    if (!path) {
      if (d->colored)
        cairo_set_source_rgba (cr, d->color.red / 65535., d->color.green / 65535.,
                              d->color.blue / 65535., d->alpha);
      else {
        double r, g, b, a;
        if (cairo_pattern_get_rgba (source, &r, &g, &b, &a) == CAIRO_STATUS_SUCCESS)
          cairo_set_source_rgba (cr, r, g, b, d->alpha_set ? d->alpha : a);
        else cairo_set_source (cr, source);
      }
    }
    if (path || !compatible_glyphs || !antialias ||
        !oma_text_raster_rectangle (cr, x + d->x, y + d->y, width, d->height, oma_text_is_paragraph(layout))) {
      cairo_rectangle (cr, x + d->x, y + d->y, width, d->height);
      if (!path) cairo_fill (cr);
    }
  }
  cairo_restore (cr);
}

void
oma_text_decoration_rules_psd (PangoLayout *layout, cairo_t *cr, gboolean antialias)
{
  GArray *items = decorations (layout, TRUE);
  cairo_pattern_t *source = cairo_pattern_reference (cairo_get_source (cr));
  paint_rules (layout, items, cr, source, 0, 0, FALSE, antialias, FALSE);
  cairo_pattern_destroy (source);
  g_array_unref (items);
}

static void
render (PangoLayout *layout, cairo_t *cr,
        gboolean path, gboolean antialias, gboolean compatible_glyphs)
{
  GArray *items = decorations (layout, compatible_glyphs);
  double x = 0, y = 0;
  if (cairo_has_current_point (cr)) cairo_get_current_point (cr, &x, &y);
  cairo_pattern_t *source = cairo_pattern_reference (cairo_get_source (cr));
  for (guint i = 0; i < items->len; i++) {
    OmaTextDecoration *d = &g_array_index (items, OmaTextDecoration, i);
    if (i && g_array_index (items, OmaTextDecoration, i - 1).run == d->run) continue;
    d->original = d->run->item->analysis.extra_attrs;
    for (GSList *a = d->original; a; a = a->next) {
      PangoAttribute *attr = pango_attribute_copy (a->data);
      for (guint k = i; k < items->len && g_array_index (items, OmaTextDecoration, k).run == d->run; k++)
        if (attr->klass->type == g_array_index (items, OmaTextDecoration, k).kind)
          ((PangoAttrInt *)attr)->value = 0;
      d->temporary = g_slist_prepend (d->temporary, attr);
    }
    d->temporary = g_slist_reverse (d->temporary);
    d->run->item->analysis.extra_attrs = d->temporary;
  }
  gboolean painted = FALSE;
  if (!path && compatible_glyphs && antialias) {
    double r, g, b, a;
    if (cairo_pattern_get_rgba (source, &r, &g, &b, &a) == CAIRO_STATUS_SUCCESS) {
      GArray *rules = g_array_sized_new (FALSE, FALSE, sizeof (OmaTextRasterRule), items->len);
      for (guint i = 0; i < items->len; i++) {
        const OmaTextDecoration *d = &g_array_index (items, OmaTextDecoration, i);
        OmaTextRasterRule rule = { d->x, d->y, d->width, d->height,
          d->colored ? d->color.red / 65535. : r,
          d->colored ? d->color.green / 65535. : g,
          d->colored ? d->color.blue / 65535. : b,
          d->alpha_set ? d->alpha : d->colored ? 1 : a };
        g_array_append_val (rules, rule);
      }
      painted = oma_text_raster_render_rules (layout, cr,
          (const OmaTextRasterRule *)rules->data, rules->len);
      g_array_unref (rules);
    }
  }
  if (!painted && !(compatible_glyphs && oma_text_alignment_render (layout, cr, path))) {
    if (path) pango_cairo_layout_path (cr, layout);
    else pango_cairo_show_layout (cr, layout);
  }
  /* Restore before any later layout measurement/export can observe the runs. */
  for (guint i = 0; i < items->len; i++) {
    OmaTextDecoration *d = &g_array_index (items, OmaTextDecoration, i);
    if (!d->original) continue;
    d->run->item->analysis.extra_attrs = d->original;
    g_slist_free_full (d->temporary, (GDestroyNotify)pango_attribute_destroy);
  }
  if (painted) {
    cairo_pattern_destroy (source);
    g_array_unref (items);
    return;
  }
  paint_rules (layout, items, cr, source, x, y, path, antialias, compatible_glyphs);
  cairo_pattern_destroy (source);
  g_array_unref (items);
}

void
oma_text_decoration_render (PangoLayout *layout, cairo_t *cr,
                            gboolean path, gboolean antialias)
{
  render (layout, cr, path, antialias, FALSE);
}

void
oma_text_decoration_render_psd (PangoLayout *layout, cairo_t *cr,
                                gboolean path, gboolean antialias)
{
  render (layout, cr, path, antialias, TRUE);
}
