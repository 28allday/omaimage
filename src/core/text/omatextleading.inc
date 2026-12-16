/* Explicit PSD leading measures from the previous baseline using the
 * largest leading on the current line. Pango's default instead joins the
 * previous descent to the current ascent. Keep its shaping and first baseline,
 * and share the resulting offsets between bounds, glyphs, paths and carets. */
typedef struct { guint serial, visible; double frame_height; gboolean baseline_supported; GArray *offsets; } OmaTextLeading;
typedef struct { guint start, end; double value; gboolean relative; } OmaLeadingSpan;
typedef struct {
  PangoAttrList *original, *shaping;
  GArray *spans;
} OmaLeadingAttributes;

static void
leading_attributes_free (gpointer data)
{
  OmaLeadingAttributes *attrs = data;
  if (attrs->original) pango_attr_list_unref (attrs->original);
  if (attrs->shaping) pango_attr_list_unref (attrs->shaping);
  g_array_unref (attrs->spans);
  g_free (attrs);
}

static gboolean
leading_attribute (PangoAttribute *attr, gpointer unused)
{
  (void)unused;
  return attr->klass->type == PANGO_ATTR_ABSOLUTE_LINE_HEIGHT ||
      attr->klass->type == PANGO_ATTR_LINE_HEIGHT;
}

/* Retain per-character explicit leading in ordinary editable/XCF markup, but
 * do not let Pango's CSS line-height semantics change the first baseline.
 * Only the PSD policy extracts it; older native layouts are untouched. */
static OmaLeadingAttributes *
leading_attributes (PangoLayout *layout)
{
  if (!g_object_get_data (G_OBJECT (layout), "oma-text-leading-enabled")) return NULL;
  PangoAttrList *current = pango_layout_get_attributes (layout);
  OmaLeadingAttributes *attrs = g_object_get_data (G_OBJECT (layout), "oma-leading-attributes");
  if (attrs && attrs->shaping == current) return attrs;
  attrs = g_new0 (OmaLeadingAttributes, 1);
  attrs->original = current ? pango_attr_list_ref (current) : NULL;
  attrs->spans = g_array_new (FALSE, FALSE, sizeof (OmaLeadingSpan));
  PangoAttrList *shaping = current ? pango_attr_list_copy (current) : pango_attr_list_new ();
  PangoAttrList *removed = pango_attr_list_filter (shaping, leading_attribute, NULL);
  gboolean valid = TRUE;
  if (removed) {
    PangoAttrIterator *iter = pango_attr_list_get_iterator (removed);
    do {
      PangoAttribute *attr = pango_attr_iterator_get (iter, PANGO_ATTR_ABSOLUTE_LINE_HEIGHT);
      const gboolean relative = attr == NULL;
      if (!attr) attr = pango_attr_iterator_get (iter, PANGO_ATTR_LINE_HEIGHT);
      if (!attr) continue;
      int start, end;
      pango_attr_iterator_range (iter, &start, &end);
      const double value = relative ? ((PangoAttrFloat *)attr)->value :
          ((PangoAttrInt *)attr)->value / (double)PANGO_SCALE;
      if (attrs->spans->len >= 4096 || !isfinite (value) || value < 0 || value > 8192) { valid = FALSE; break; }
      OmaLeadingSpan span = { start, end, value, relative };
      g_array_append_val (attrs->spans, span);
    } while (pango_attr_iterator_next (iter));
    pango_attr_iterator_destroy (iter);
    pango_attr_list_unref (removed);
  }
  if (valid && attrs->spans->len) {
    pango_layout_set_attributes (layout, shaping);
    attrs->shaping = shaping;
  } else {
    pango_attr_list_unref (shaping);
    attrs->shaping = current ? pango_attr_list_ref (current) : NULL;
    g_array_set_size (attrs->spans, 0);
  }
  g_object_set_data_full (G_OBJECT (layout), "oma-leading-attributes", attrs, leading_attributes_free);
  return attrs;
}

PangoAttrList *
oma_text_leading_attributes (PangoLayout *layout)
{
  OmaLeadingAttributes *attrs = leading_attributes (layout);
  return attrs ? attrs->original : pango_layout_get_attributes (layout);
}

static double
leading_for_range (const OmaLeadingAttributes *attrs, guint start, guint end, double fallback, double size)
{
  double result = -1;
  guint at = start;
  for (guint i = 0; attrs && i < attrs->spans->len && at < end; i++) {
    const OmaLeadingSpan *span = &g_array_index (attrs->spans, OmaLeadingSpan, i);
    if (span->end <= at) continue;
    if (span->start >= end) break;
    if (span->start > at) result = MAX (result, fallback);
    result = MAX (result, span->relative ? span->value * size : span->value);
    at = MAX (at, span->end);
  }
  if (at < end) result = MAX (result, fallback);
  return result >= 0 ? result : fallback;
}

static void
leading_free (gpointer data)
{
  OmaTextLeading *cache = data;
  g_array_unref (cache->offsets);
  g_free (cache);
}

/* Empty paragraphs have no glyph run. Resolve the font at their newline, so
 * automatic leading uses the styled em size rather than the ink/line height. */
static double
leading_empty_size (PangoLayout *layout, const OmaLeadingAttributes *attrs, guint index)
{
  PangoContext *context = pango_layout_get_context (layout);
  const PangoFontDescription *base = pango_layout_get_font_description (layout);
  PangoFontDescription *desc = pango_font_description_copy (base ? base :
      pango_context_get_font_description (context));
  if (attrs && attrs->original) {
    PangoAttrIterator *iter = pango_attr_list_get_iterator (attrs->original);
    do {
      int start, end;
      pango_attr_iterator_range (iter, &start, &end);
      if (index >= (guint)start && index < (guint)end) {
        pango_attr_iterator_get_font (iter, desc, NULL, NULL);
        break;
      }
    } while (pango_attr_iterator_next (iter));
    pango_attr_iterator_destroy (iter);
  }
  PangoFont *font = pango_context_load_font (context, desc);
  if (font) {
    pango_font_description_free (desc);
    desc = pango_font_describe_with_absolute_size (font);
    g_object_unref (font);
  }
  double size = pango_font_description_get_size (desc) / (double)PANGO_SCALE;
  pango_font_description_free (desc);
  return size;
}

/* Independent PSD default-baseline controls use the ordinary lowercase
 * ascender rounded to1000em, then truncated to16.16 before scaling. This is
 * separate from Pango's line ascent and from an explicit frame override. */
static double
leading_default_ascent (PangoFont *font)
{
  if (!font) return -1;
  hb_font_t *source = pango_font_get_hb_font (font);
  hb_face_t *face = source ? hb_font_get_face (source) : NULL;
  const unsigned upem = face ? hb_face_get_upem (face) : 0;
  if (!upem || upem > 65536 || hb_ot_var_has_data (face)) return -1;
  PangoFontDescription *desc = pango_font_describe_with_absolute_size (font);
  const double size = pango_font_description_get_size (desc) / (double)PANGO_SCALE;
  gchar *axes = oma_text_variations_public (pango_font_description_get_variations (desc));
  const gboolean valid = !axes &&
      isfinite (size) && size > 0 && size <= 8192;
  pango_font_description_free (desc);
  g_free (axes);
  if (!valid) return -1;
  hb_font_t *unhinted = hb_font_create (face);
  hb_ot_font_set_funcs (unhinted); hb_font_set_scale (unhinted, upem, upem);
  hb_codepoint_t glyph = 0; hb_glyph_extents_t extents;
  const gboolean found = hb_font_get_nominal_glyph (unhinted, 'd', &glyph) &&
      hb_font_get_glyph_extents (unhinted, glyph, &extents) && extents.y_bearing > 0;
  hb_font_destroy (unhinted);
  if (!found) return -1;
  const double em = floor (extents.y_bearing * 1000. / upem + .5) / 1000.;
  return floor (em * 65536.) / 65536. * size;
}

static double
leading_empty_ascent (PangoLayout *layout, const OmaLeadingAttributes *attrs, guint index)
{
  PangoContext *context = pango_layout_get_context (layout);
  const PangoFontDescription *base = pango_layout_get_font_description (layout);
  PangoFontDescription *desc = pango_font_description_copy (base ? base :
      pango_context_get_font_description (context));
  if (attrs && attrs->original) {
    PangoAttrIterator *iter = pango_attr_list_get_iterator (attrs->original);
    do {
      int start, end; pango_attr_iterator_range (iter, &start, &end);
      if (index >= (guint)start && index < (guint)end) {
        pango_attr_iterator_get_font (iter, desc, NULL, NULL); break;
      }
    } while (pango_attr_iterator_next (iter));
    pango_attr_iterator_destroy (iter);
  }
  PangoFont *font = pango_context_load_font (context, desc);
  const double ascent = leading_default_ascent (font);
  g_clear_object (&font); pango_font_description_free (desc); return ascent;
}

static OmaTextLeading *
leading_offsets (PangoLayout *layout)
{
  if (!g_object_get_data (G_OBJECT (layout), "oma-text-leading-enabled")) return NULL;
  const OmaLeadingAttributes *attrs = leading_attributes (layout);
  const guint serial = pango_layout_get_serial (layout);
  const double *frame = g_object_get_data (G_OBJECT (layout), "oma-text-frame-height");
  const double frame_height = frame ? *frame : -1;
  OmaTextLeading *cache = g_object_get_data (G_OBJECT (layout), "oma-text-leading");
  if (cache && cache->serial == serial && cache->frame_height == frame_height) return cache;
  cache = g_new0 (OmaTextLeading, 1);
  cache->serial = serial;
  cache->frame_height = frame_height;
  cache->baseline_supported = TRUE;
  cache->visible = G_MAXUINT;
  cache->offsets = g_array_new (FALSE, FALSE, sizeof (double));
  gboolean valid = strlen (pango_layout_get_text (layout)) <= 4u * 1024u * 1024u;
  gboolean changed = FALSE;
  guint runs = 0;
  double previous = 0;
  const double *policy = g_object_get_data (G_OBJECT (layout), "oma-text-first-baseline");
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  do {
    PangoLayoutLine *line = pango_layout_iter_get_line_readonly (iter);
    if (!valid || cache->offsets->len >= 4096 || line->resolved_dir != PANGO_DIRECTION_LTR) {
      valid = FALSE; break;
    }
    double height = 0;
    double ascent = 0;
    double default_ascent = 0;
    const gboolean default_baseline = !cache->offsets->len && frame_height >= 0 && policy && *policy == -1;
    gboolean shifted = FALSE;
    for (GSList *item = line->runs; item; item = item->next) {
      PangoGlyphItem *run = item->data;
      if (++runs > 4096 || !run->item->analysis.font) { valid = FALSE; break; }
      PangoFontMetrics *metrics = pango_font_get_metrics (run->item->analysis.font, NULL);
      const double native = ((double)pango_font_metrics_get_ascent (metrics) +
                             pango_font_metrics_get_descent (metrics)) / PANGO_SCALE;
      PangoFontDescription *desc = pango_font_describe_with_absolute_size (run->item->analysis.font);
      const double size = pango_font_description_get_size (desc) / (double)PANGO_SCALE;
      pango_font_description_free (desc);
      ascent = MAX (ascent, pango_font_metrics_get_ascent (metrics) / (double)PANGO_SCALE);
      if (default_baseline) {
        const double measured = leading_default_ascent (run->item->analysis.font);
        if (measured < 0) cache->baseline_supported = FALSE;
        else default_ascent = MAX (default_ascent, measured);
      }
      for (GSList *a = run->item->analysis.extra_attrs; a; a = a->next) {
        PangoAttribute *attr = a->data;
        if (attr->klass->type == PANGO_ATTR_RISE && ((PangoAttrInt *)attr)->value) shifted = TRUE;
      }
      height = MAX (height, leading_for_range (attrs, run->item->offset,
          run->item->offset + run->item->length, native, size));
      pango_font_metrics_unref (metrics);
    }
    if (!line->runs) {
      PangoRectangle logical;
      pango_layout_iter_get_line_extents (iter, NULL, &logical);
      height = leading_for_range (attrs, line->start_index, line->start_index + 1,
          logical.height / (double)PANGO_SCALE, leading_empty_size (layout, attrs, line->start_index));
      if (default_baseline) {
        default_ascent = leading_empty_ascent (layout, attrs, line->start_index);
        if (default_ascent < 0) cache->baseline_supported = FALSE;
      }
    }
    const double baseline = pango_layout_iter_get_baseline (iter) / (double)PANGO_SCALE;
    double wanted = cache->offsets->len ?
        previous + height + pango_layout_get_spacing (layout) / (double)PANGO_SCALE :
        /* A fixed paragraph starts at its frame top; point text is anchored
         * to the Pango baseline by the importer/exporter instead. */
        shifted && pango_layout_get_width (layout) >= 0 ? ascent : baseline;
    if (!cache->offsets->len && frame_height >= 0 && policy) {
      if (*policy >= 0) wanted = *policy;
      else if (*policy == -1 && cache->baseline_supported) wanted = default_ascent;
    }
    const double offset = wanted - baseline;
    if (!isfinite (offset) || fabs (offset) > 1000000) { valid = FALSE; break; }
    /* PSD requires 0.005 device pixels of baseline clearance. Independent
     * 36/72/144/300-dpi controls, font sizes and fractional baselines distinguish
     * this from font-relative or physical-unit rounding. Compare the difference
     * itself; subtracting the clearance from the frame rounds boundary ties
     * differently. This is line fitting, not a raster comparison tolerance.
     * A fitting line keeps its full ink, including descenders and decorations.
     * Overflow remains shaped/editable so enlarging the frame reveals it. */
    if (frame_height >= 0 && frame_height - wanted <= 0.005 && cache->visible == G_MAXUINT)
      cache->visible = cache->offsets->len;
    g_array_append_val (cache->offsets, offset);
    changed |= offset != 0;
    previous = wanted;
  } while (valid && pango_layout_iter_next_line (iter));
  pango_layout_iter_free (iter);
  if (!valid) cache->visible = G_MAXUINT;
  if (!valid || !changed) g_array_set_size (cache->offsets, 0);
  g_object_set_data_full (G_OBJECT (layout), "oma-text-leading", cache, leading_free);
  return cache;
}

void
oma_text_first_baseline (PangoLayout *layout, double baseline)
{
  double *stored = g_new (double, 1);
  *stored = isfinite (baseline) && (baseline == -2 || baseline == -1 ||
      (baseline >= 0 && baseline <= 100000)) ? baseline : -2;
  g_object_set_data_full (G_OBJECT (layout), "oma-text-first-baseline", stored, g_free);
  g_object_set_data (G_OBJECT (layout), "oma-text-leading", NULL);
}

gboolean
oma_text_first_baseline_supported (PangoLayout *layout)
{
  OmaTextLeading *cache = leading_offsets (layout);
  return !cache || cache->baseline_supported;
}

void
oma_text_leading_enable (PangoLayout *layout)
{
  g_object_set_data (G_OBJECT (layout), "oma-text-leading-enabled", GINT_TO_POINTER (1));
  leading_attributes (layout);
}

void
oma_text_paragraph_height (PangoLayout *layout, double height)
{
  double *frame = g_new (double, 1);
  *frame = isfinite (height) && height >= 0 && height <= 100000 ? height : -1;
  g_object_set_data_full (G_OBJECT (layout), "oma-text-frame-height", frame, g_free);
}

gboolean
oma_text_is_paragraph (PangoLayout *layout)
{
  const double *height = g_object_get_data (G_OBJECT (layout), "oma-text-frame-height");
  return height ? *height >= 0 : pango_layout_get_width (layout) >= 0;
}

gboolean
oma_text_line_visible (PangoLayout *layout, int utf8_index)
{
  OmaTextLeading *cache = leading_offsets (layout);
  if (!cache || cache->visible == G_MAXUINT) return TRUE;
  int line = -1;
  pango_layout_index_to_line_x (layout, utf8_index, FALSE, &line, NULL);
  return line >= 0 && (guint)line < cache->visible;
}

double
oma_text_leading_offset (PangoLayout *layout, int utf8_index)
{
  OmaTextLeading *cache = leading_offsets (layout);
  if (!cache || !cache->offsets->len) return 0;
  int line = -1;
  pango_layout_index_to_line_x (layout, utf8_index, FALSE, &line, NULL);
  return line >= 0 && (guint)line < cache->offsets->len ?
      g_array_index (cache->offsets, double, line) : 0;
}

void
oma_text_leading_extents (PangoLayout *layout, PangoRectangle *ink, PangoRectangle *logical)
{
  OmaTextLeading *cache = leading_offsets (layout);
  if (!cache || (!cache->offsets->len && cache->visible == G_MAXUINT)) return;
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  double top[2] = { G_MAXDOUBLE, G_MAXDOUBLE }, bottom[2] = { -G_MAXDOUBLE, -G_MAXDOUBLE };
  guint i = 0;
  do {
    if (i >= cache->visible) break;
    PangoRectangle r[2];
    pango_layout_iter_get_line_extents (iter, &r[0], &r[1]);
    const double shift = cache->offsets->len ? g_array_index (cache->offsets, double, i) : 0;
    i++;
    for (int k = 0; k < 2; k++) if (k || r[k].height) {
      top[k] = MIN (top[k], r[k].y / (double)PANGO_SCALE + shift);
      bottom[k] = MAX (bottom[k], ((double)r[k].y + r[k].height) / PANGO_SCALE + shift);
    }
  } while (pango_layout_iter_next_line (iter));
  pango_layout_iter_free (iter);
  PangoRectangle *rects[] = { ink, logical };
  for (int k = 0; k < 2; k++) if (top[k] <= bottom[k]) {
    rects[k]->y = floor (top[k]);
    rects[k]->height = ceil (bottom[k]) - rects[k]->y;
  } else *rects[k] = (PangoRectangle) { 0, 0, 0, 0 };
}
