/* Pango distributes letter spacing between graphemes. In the supported
 * one-glyph-per-grapheme scope, the PSD origin policy differs by half of the run's
 * tracking. A line's initial half is already trimmed by Pango, so mixed runs need (initial
 * - current) / 2 at paint time. This is not a caret or decoration offset. Keep the
 * existing paint policy unless the actual shaped offsets and line-edge advances prove this
 * model. */
/* The part of a run's letter spacing Pango puts before each grapheme: half,
 * and a whole pixel of it when the spacing is whole pixels (5 px gives 3). */
static gint
tracking_before (gint spacing)
{
  const gint half = spacing / 2;
  return (spacing & (PANGO_SCALE - 1)) ? half : PANGO_UNITS_ROUND (half);
}

static gint
tracking_units (PangoLayoutRun *run)
{
  for (GSList *a = run->item->analysis.extra_attrs; a; a = a->next) {
    PangoAttribute *attr = a->data;
    if (attr->klass->type == PANGO_ATTR_LETTER_SPACING)
      return ((PangoAttrInt *)attr)->value;
  }
  return 0;
}

/* Called once per visited line. The caller supplies its character index by
 * advancing one UTF-8 cursor across the layout, avoiding repeated prefix scans.
 * FALSE includes uniform tracking: its origin correction is zero and no
 * reshaping is necessary. Unsupported lines keep their exact previous policy. */
static gboolean
tracking_line_policy (PangoLayout *layout, PangoLayoutLine *line,
                      gint first_char, gsize length, gint *initial_tracking)
{
  if (!line->runs || line->resolved_dir != PANGO_DIRECTION_LTR ||
      line->start_index < 0 || line->length <= 0 ||
      (gsize) line->start_index + line->length > length)
    return FALSE;
  /* Shaped again as the layout shaped it, so the spacing alone differs. */
  const PangoShapeFlags shaping = pango_context_get_round_glyph_positions (pango_layout_get_context (layout))
      ? PANGO_SHAPE_ROUND_POSITIONS : PANGO_SHAPE_NONE;
  gint initial = tracking_units (line->runs->data);
  gboolean mixed = FALSE;
  guint runs = 0, glyphs = 0;
  for (GSList *item = line->runs; item; item = item->next) {
    PangoLayoutRun *run = item->data;
    const gint spacing = tracking_units (run);
    if (++runs > 4096 || (spacing % 2) ||
        (gint64) spacing < -8192 * PANGO_SCALE ||
        (gint64) spacing > 8192 * PANGO_SCALE) return FALSE;
    mixed |= spacing != initial;
  }
  if (!mixed) return FALSE;

  const char *text = pango_layout_get_text (layout);
  gint attrs_count = 0;
  const PangoLogAttr *attrs = pango_layout_get_log_attrs_readonly (layout, &attrs_count);
  gint at = line->start_index, character = first_char;
  PangoGlyphString *raw = pango_glyph_string_new ();
  gboolean valid = TRUE;
  for (GSList *item = line->runs; valid && item; item = item->next) {
    PangoLayoutRun *run = item->data;
    const gint spacing = tracking_units (run);
    const gint end = run->item->offset + run->item->length;
    const gint end_char = character + run->item->num_chars;
    const gint count = run->glyphs->num_glyphs;
    glyphs += MAX (0, count);
    if (!run->item->analysis.font || run->item->analysis.level % 2 ||
        run->item->analysis.gravity != PANGO_GRAVITY_SOUTH ||
        run->start_x_offset || run->end_x_offset || run->y_offset ||
        run->item->offset != at || run->item->length <= 0 ||
        end > line->start_index + line->length || count <= 0 ||
        glyphs > MAX_GLYPHS || character < 0 || end_char >= attrs_count ||
        !attrs[character].is_cursor_position || !attrs[end_char].is_cursor_position) {
      valid = FALSE; break;
    }
    pango_shape_with_flags (text + at, run->item->length, text, length,
                            &run->item->analysis, raw, shaping);
    if (raw->num_glyphs != count || run->glyphs->log_clusters[0] != 0) {
      valid = FALSE; break;
    }
    gint last_ink = count - 1;
    while (last_ink >= 0 && run->glyphs->glyphs[last_ink].glyph == PANGO_GLYPH_EMPTY)
      --last_ink;
    const char *cursor = text + at;
    for (gint i = 0; valid && i < count; ++i) {
      PangoGlyphInfo *g = &run->glyphs->glyphs[i], *unspaced = &raw->glyphs[i];
      const gint start = run->glyphs->log_clusters[i];
      const gint next = i + 1 < count ? run->glyphs->log_clusters[i + 1] : run->item->length;
      if (start < 0 || next <= start || next > run->item->length ||
          cursor != text + at + start || raw->log_clusters[i] != start ||
          !attrs[character].is_cursor_position) { valid = FALSE; break; }
      gint graphemes = 0;
      while (cursor < text + at + next && character < end_char) {
        cursor = g_utf8_next_char (cursor);
        ++character;
        if (attrs[character].is_cursor_position) ++graphemes;
      }
      if (cursor != text + at + next || graphemes != 1 ||
          !attrs[character].is_cursor_position) { valid = FALSE; break; }
      /* Pango may suppress a wrapped trailing space. Its zero advance must
       * remain zero; it contributes no painted glyph to the origin model. */
      if (g->glyph == PANGO_GLYPH_EMPTY) {
        if (g->geometry.width || !g_unichar_isspace (g_utf8_get_char (text + at + start)))
          valid = FALSE;
        continue;
      }
      const gboolean first = item == line->runs && i == 0;
      const gboolean last = !item->next && i == last_ink;
      const gint64 offset = (gint64) g->geometry.x_offset - unspaced->geometry.x_offset;
      const gint64 advance = (gint64) g->geometry.width - unspaced->geometry.width;
      const gint before = tracking_before (spacing);
      const gint expected_offset = first ? 0 : before;
      const gint expected_advance = spacing - (first ? before : 0);
      if (g->glyph != unspaced->glyph || (g->glyph & PANGO_GLYPH_UNKNOWN_FLAG) ||
          g->geometry.y_offset != unspaced->geometry.y_offset ||
          offset != expected_offset ||
          (advance != expected_advance &&
           !(last && advance == expected_advance - (spacing - before)))) valid = FALSE;
    }
    if (character != end_char) valid = FALSE;
    at = end;
  }
  pango_glyph_string_free (raw);
  if (at != line->start_index + line->length) valid = FALSE;
  if (valid) *initial_tracking = initial;
  return valid;
}
