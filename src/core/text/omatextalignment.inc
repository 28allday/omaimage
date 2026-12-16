/* PSD includes kerning against the paragraph terminator when aligning
 * the visible line. Its advance is omitted, but its pair adjustment remains.
 * Retain the original glyphs, tracking, wrapping and logical point anchor.
 * A per-line offset also preserves the established unrounded-width policy. */
typedef struct { int end; double offset, end_kerning, end_adjustment; } OmaTextAlignedLine;
typedef struct { guint serial; GArray *lines; } OmaTextAlignment;

static void
alignment_free (gpointer data)
{
  OmaTextAlignment *cache = data;
  g_array_unref (cache->lines);
  g_free (cache);
}

/* Shape a bounded copy of the final run with and without the terminator.
 * Accept only a final-advance adjustment: contextual substitutions, inserted
 * hyphens, unknown glyphs and changes to preceding glyphs keep their old rule.
 * Wrapped/trailing whitespace already supplies its own kerning partner. */
static double
alignment_end_kerning (const char *text, gsize length, PangoLayoutLine *line)
{
  if (!line->runs || line->length <= 0 || line->start_index < 0 ||
      (gsize)line->start_index + line->length > length) return 0;
  PangoGlyphItem *run = g_slist_last (line->runs)->data;
  if (!run->item->analysis.font || run->item->analysis.level % 2 ||
      run->item->analysis.gravity != PANGO_GRAVITY_SOUTH ||
      run->item->offset < line->start_index || run->item->length <= 0 ||
      (gsize)run->item->offset + run->item->length != (gsize)line->start_index + line->length ||
      run->glyphs->num_glyphs <= 0 || run->glyphs->num_glyphs > MAX_GLYPHS) return 0;
  const char *start = text + run->item->offset;
  const char *last = g_utf8_find_prev_char (start, start + run->item->length);
  if (!last || g_unichar_isspace (g_utf8_get_char (last))) return 0;
  char *copy = g_malloc (run->item->length + 2);
  memcpy (copy, start, run->item->length);
  copy[run->item->length] = ' '; copy[run->item->length + 1] = 0;
  PangoGlyphString *before = pango_glyph_string_new (), *after = pango_glyph_string_new ();
  pango_shape_with_flags (copy, run->item->length, copy, run->item->length,
      &run->item->analysis, before, PANGO_SHAPE_NONE);
  pango_shape_with_flags (copy, run->item->length + 1, copy, run->item->length + 1,
      &run->item->analysis, after, PANGO_SHAPE_NONE);
  const int count = before->num_glyphs;
  gboolean valid = count == run->glyphs->num_glyphs && after->num_glyphs == count + 1;
  for (int i = 0; valid && i < count; i++) {
    const PangoGlyphInfo *a = &before->glyphs[i], *b = &after->glyphs[i];
    valid = !(a->glyph & PANGO_GLYPH_UNKNOWN_FLAG) &&
        a->glyph == run->glyphs->glyphs[i].glyph && a->glyph == b->glyph &&
        a->geometry.x_offset == b->geometry.x_offset && a->geometry.y_offset == b->geometry.y_offset &&
        (i == count - 1 || a->geometry.width == b->geometry.width);
  }
  double adjustment = valid ?
      ((double)after->glyphs[count-1].geometry.width - before->glyphs[count-1].geometry.width) / PANGO_SCALE : 0;
  if (!isfinite (adjustment) || fabs (adjustment) > 8000) adjustment = 0;
  pango_glyph_string_free (before); pango_glyph_string_free (after); g_free (copy);
  return adjustment;
}

/* Trailing spaces have no alignment advance. A wrapped space already has a
 * zero advance, so this preserves its existing kerning without applying it
 * twice. Use the same natural-width correction as the surrounding line. */
static double
alignment_trailing_spaces (const char *text, gsize length, PangoLayoutLine *line, gboolean rounded_positions)
{
  const int end = line->start_index + line->length;
  int first = end;
  while (first > line->start_index && text[first-1] == ' ') --first;
  if (first == end) return 0;
  double total = 0;
  PangoGlyphString *raw = pango_glyph_string_new (), *rounded = pango_glyph_string_new ();
  for (GSList *item = line->runs; item; item = item->next) {
    PangoGlyphItem *run = item->data;
    gboolean widths = FALSE;
    if (rounded_positions) {
      pango_shape_with_flags (text + run->item->offset, run->item->length,
          text, length, &run->item->analysis, raw, PANGO_SHAPE_NONE);
      pango_shape_with_flags (text + run->item->offset, run->item->length,
          text, length, &run->item->analysis, rounded, PANGO_SHAPE_ROUND_POSITIONS);
      widths = raw->num_glyphs == run->glyphs->num_glyphs && rounded->num_glyphs == raw->num_glyphs;
    }
    for (int i = 0; i < run->glyphs->num_glyphs; i++) {
      const int index = run->item->offset + run->glyphs->log_clusters[i];
      if (index < first || index >= end) continue;
      double advance = run->glyphs->glyphs[i].geometry.width;
      if (widths) advance += (double)raw->glyphs[i].geometry.width - rounded->glyphs[i].geometry.width;
      total += advance / PANGO_SCALE;
    }
  }
  pango_glyph_string_free (raw); pango_glyph_string_free (rounded);
  return isfinite (total) && fabs (total) <= 8000 ? total : 0;
}

static OmaTextAlignment *
alignment_offsets (PangoLayout *layout)
{
  const PangoAlignment alignment = pango_layout_get_alignment (layout);
  const int width = pango_layout_get_width (layout);
  PangoContext *context = pango_layout_get_context (layout);
  if (width > 8000 * PANGO_SCALE || pango_layout_get_justify (layout) ||
      pango_context_get_base_gravity (context) != PANGO_GRAVITY_SOUTH) return NULL;
  PangoRectangle all;
  pango_layout_get_extents (layout, NULL, &all);
  const int available = width > 0 ? width : all.width;
  if (available < 0 || available > 8000 * PANGO_SCALE) return NULL;
  const gboolean rounded_positions = pango_context_get_round_glyph_positions (context);
  OmaTextAlignment *cache = g_object_get_data (G_OBJECT (layout), "oma-text-alignment");
  const guint serial = pango_layout_get_serial (layout);
  if (!cache || cache->serial != serial) {
    cache = g_new0 (OmaTextAlignment, 1);
    cache->serial = serial;
    cache->lines = g_array_new (FALSE, FALSE, sizeof (OmaTextAlignedLine));
    const char *text = pango_layout_get_text (layout);
    const gsize length = strlen (text);
    gboolean valid = length <= 4u * 1024u * 1024u;
    guint glyphs = 0, runs = 0;
    PangoGlyphString *raw = pango_glyph_string_new (), *rounded = pango_glyph_string_new ();
    PangoLayoutIter *iter = pango_layout_get_iter (layout);
    do {
      PangoLayoutLine *line = pango_layout_iter_get_line_readonly (iter);
      if (!valid || cache->lines->len >= 4096 || line->resolved_dir != PANGO_DIRECTION_LTR) {
        valid = FALSE; break;
      }
      PangoRectangle logical;
      pango_layout_iter_get_line_extents (iter, NULL, &logical);
      double natural = logical.width;
      for (GSList *item = line->runs; item; item = item->next) {
        PangoGlyphItem *run = item->data;
        glyphs += run->glyphs->num_glyphs;
        if (++runs > 4096 || glyphs > MAX_GLYPHS || run->item->analysis.level % 2) {
          valid = FALSE; break;
        }
        if (rounded_positions) {
          pango_shape_with_flags (text + run->item->offset, run->item->length,
              text, length, &run->item->analysis, raw, PANGO_SHAPE_NONE);
          pango_shape_with_flags (text + run->item->offset, run->item->length,
              text, length, &run->item->analysis, rounded, PANGO_SHAPE_ROUND_POSITIONS);
          natural += (double)pango_glyph_string_get_width (raw) - pango_glyph_string_get_width (rounded);
        }
      }
      const double end_kerning = valid ? alignment_end_kerning (text, length, line) : 0;
      const double end_adjustment = end_kerning -
          (valid ? alignment_trailing_spaces (text, length, line, rounded_positions) : 0);
      const double anchor = (available - natural - end_adjustment * PANGO_SCALE) /
          (alignment == PANGO_ALIGN_CENTER ? 2 : 1);
      const double offset = alignment == PANGO_ALIGN_LEFT ? 0 : (anchor - logical.x) / PANGO_SCALE;
      if (!isfinite (offset) || fabs (offset) > 8000) valid = FALSE;
      OmaTextAlignedLine row = { line->start_index + line->length, offset, end_kerning, end_adjustment };
      g_array_append_val (cache->lines, row);
    } while (valid && pango_layout_iter_next_line (iter));
    pango_layout_iter_free (iter);
    pango_glyph_string_free (raw); pango_glyph_string_free (rounded);
    if (!valid) g_array_set_size (cache->lines, 0);
    g_object_set_data_full (G_OBJECT (layout), "oma-text-alignment", cache, alignment_free);
  }
  return cache;
}

static const OmaTextAlignedLine *
alignment_line (PangoLayout *layout, int utf8_index)
{
  OmaTextAlignment *cache = alignment_offsets (layout);
  if (!cache) return NULL;
  int line = -1;
  pango_layout_index_to_line_x (layout, utf8_index, FALSE, &line, NULL);
  return line >= 0 && (guint)line < cache->lines->len ?
      &g_array_index (cache->lines, OmaTextAlignedLine, line) : NULL;
}

double
oma_text_alignment_offset (PangoLayout *layout, int utf8_index)
{
  const OmaTextAlignedLine *line = alignment_line (layout, utf8_index);
  return line ? line->offset : 0;
}

double
oma_text_alignment_caret_offset (PangoLayout *layout, int utf8_index)
{
  if (pango_layout_get_alignment (layout) == PANGO_ALIGN_LEFT) return 0;
  const OmaTextAlignedLine *line = alignment_line (layout, utf8_index);
  /* The final advance includes the terminator pair, keeping the right-end
   * caret at its logical anchor even when the last glyph overhangs it. */
  return line ? line->offset + (utf8_index == line->end ? line->end_adjustment : 0) : 0;
}

double
oma_text_alignment_run_end_kerning (PangoLayout *layout, PangoLayoutRun *run)
{
  const OmaTextAlignedLine *line = alignment_line (layout, run->item->offset);
  return line && run->item->offset + run->item->length == line->end ? line->end_kerning : 0;
}

/* Keep vector paths and a fallback Cairo draw aligned with the same caret
 * geometry. The usual renderer is unchanged when this policy does not apply. */
gboolean
oma_text_alignment_render (PangoLayout *layout, cairo_t *cr, gboolean path)
{
  oma_text_leading_attributes (layout);
  OmaTextAlignment *cache = alignment_offsets (layout);
  if (!g_object_get_data (G_OBJECT (layout), "oma-text-leading-enabled") &&
      (pango_layout_get_alignment (layout) == PANGO_ALIGN_LEFT ||
      !cache || cache->serial != pango_layout_get_serial (layout) ||
      !cache->lines->len)) return FALSE;
  double x = 0, y = 0;
  if (cairo_has_current_point (cr)) cairo_get_current_point (cr, &x, &y);
  PangoLayoutIter *iter = pango_layout_get_iter (layout);
  do {
    PangoLayoutLine *line = pango_layout_iter_get_line_readonly (iter);
    if (!oma_text_line_visible (layout, line->start_index)) continue;
    PangoRectangle logical;
    pango_layout_iter_get_line_extents (iter, NULL, &logical);
    cairo_move_to (cr, x + logical.x / (double)PANGO_SCALE +
        oma_text_alignment_offset (layout, line->start_index),
        y + pango_layout_iter_get_baseline (iter) / (double)PANGO_SCALE +
        oma_text_leading_offset (layout, line->start_index));
    if (path) pango_cairo_layout_line_path (cr, line);
    else pango_cairo_show_layout_line (cr, line);
  } while (pango_layout_iter_next_line (iter));
  pango_layout_iter_free (iter);
  cairo_move_to (cr, x, y);
  return TRUE;
}
