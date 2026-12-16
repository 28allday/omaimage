

#ifndef OMA_PSD_LIVE_SHAPE_H
#define OMA_PSD_LIVE_SHAPE_H

#include "frame-stroke.h"

/* vscg: a 4-byte content key ("SoCo" solid) then a version-16 descriptor
 * holding "Clr " (RGBC, 0..255) */
static inline gboolean
oma_ls_fill_colour(const guint8 *blob, gsize len, double rgb[3])
{
  for (gsize pos = 0; pos + 12 <= len;) {
    if (memcmp(blob + pos, "8BIM", 4)) return FALSE;
    const guint32 n = (guint32)blob[pos + 8] << 24 | (guint32)blob[pos + 9] << 16 | (guint32)blob[pos + 10] << 8 | blob[pos + 11];
    if ((guint64)n > len - pos - 12) return FALSE;
    const guint8 *b = blob + pos + 12;
    if (!memcmp(blob + pos + 4, "vscg", 4) && n > 8 && !memcmp(b, "SoCo", 4)) {
      OmaFsNode *d = oma_fs_parse_versioned(b + 4, n - 4);
      const OmaFsNode *clr = d ? oma_fs_get(d, "Clr ") : NULL;
      gboolean ok = clr && clr->str && !strcmp(clr->str, "RGBC");
      if (ok) {
        rgb[0] = CLAMP(oma_fs_num(clr, "Rd  ", 0) / 255.0, 0.0, 1.0);
        rgb[1] = CLAMP(oma_fs_num(clr, "Grn ", 0) / 255.0, 0.0, 1.0);
        rgb[2] = CLAMP(oma_fs_num(clr, "Bl  ", 0) / 255.0, 0.0, 1.0);
      }
      oma_fs_node_free(d);
      return ok;
    }
    pos += 12 + (gsize)n + (n & 1);
  }
  return FALSE;
}

/* The shape's coverage for the document rectangle (x, y, w, h), sampled
 * as the stroke is (17 x 15 points a pixel): scov the stroke's samples,
 * ucov those of the union of the stroke and the fill (the path's filled
 * region, components combined by their operations; none when !fill). One
 * set of points for both, so where the two meet -- an inside stroke's outer
 * edge, an outside stroke against the fill -- the pixel is the union's
 * coverage, not two edges composited (an inside stroke's rim came out up to
 * 64 levels too opaque). */
static inline void
oma_ls_coverage(const OmaFrameStroke *st, const OmaFsPath *path, gboolean fill_on,
                int x, int y, int w, int h, guint8 *scov, guint8 *ucov)
{
  memset(scov, 0, (gsize)w * h); memset(ucov, 0, (gsize)w * h);
  if (w <= 0 || h <= 0 || !path->n_subs) return;
  OmaFsBuilt b; memset(&b, 0, sizeof b);
  const gboolean stroke_on = st->present && st->enabled && st->width > 0 && oma_fs_build(st, path, &b);
  const guint nc = MAX(path->n_components, 1u);
  OmaFsShape *fill = g_new0(OmaFsShape, nc);
  OmaFsOp *op = g_new0(OmaFsOp, nc);
  guint n_fill = 0; int c = -1;
  for (guint i = 0; i < path->n_subs; i++) {
    if (path->subs[i].starts_component || c < 0) {
      c++;
      if ((guint)c >= nc) break;
      oma_fs_shape_init(&fill[c]); op[c] = path->subs[i].op; n_fill = c + 1;
    }
    OmaFsPoly p = oma_fs_flatten(&path->subs[i]);
    if (p.n >= 3) oma_fs_shape_poly(&fill[c], p.p, p.n, FALSE);
    oma_fs_poly_clear(&p);
  }
  OmaFsScan *scan = g_new0(OmaFsScan, MAX(n_fill, 1u)), sscan;
  for (guint i = 0; i < n_fill; i++) oma_fs_scan_init(&scan[i], fill[i].edges);
  if (stroke_on) oma_fs_scan_init(&sscan, b.stroke.edges);
  GArray *cross = g_array_new(FALSE, FALSE, sizeof(OmaFsCross));
  GArray *fsp = g_array_new(FALSE, FALSE, sizeof(double) * 2), *acc = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  GArray *tmp = g_array_new(FALSE, FALSE, sizeof(double) * 2), *sspans = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  GArray *band = g_array_new(FALSE, FALSE, sizeof(double) * 2), *uni = g_array_new(FALSE, FALSE, sizeof(double) * 2);
  int *scnt = g_new0(int, w + 1), *sdiff = g_new0(int, w + 2), *ucnt = g_new0(int, w + 1), *udiff = g_new0(int, w + 2);
  for (int py = y; py < y + h; py++) {
    memset(scnt, 0, sizeof(int) * (w + 1)); memset(sdiff, 0, sizeof(int) * (w + 2));
    memset(ucnt, 0, sizeof(int) * (w + 1)); memset(udiff, 0, sizeof(int) * (w + 2));
    gboolean any = FALSE;
    for (int k = 0; k < OMA_FS_SY; k++) {
      const double sy = py + (k + 0.5) / OMA_FS_SY - OMA_FS_TIE;
      /* the filled region */
      g_array_set_size(acc, 0);
      if (path->initial_fill) { double all[2] = { -1e9, 1e9 }; g_array_append_val(acc, all); }
      for (guint j = 0; j < n_fill; j++) {
        oma_fs_scan_spans(&scan[j], sy, cross, fsp);
        const OmaFsOp o = j == 0 && !path->initial_fill && op[j] != OMA_FS_OP_SUBTRACT ? OMA_FS_OP_ADD : op[j];
        oma_fs_spans_op(acc, fsp, o, tmp);
        GArray *sw = acc; acc = tmp; tmp = sw;
      }
      /* the stroke's visible band: inside / outside clip it to the region */
      g_array_set_size(band, 0);
      if (stroke_on) {
        oma_fs_scan_spans(&sscan, sy, cross, sspans);
        if (b.align == OMA_FS_ALIGN_CENTER) g_array_append_vals(band, sspans->data, sspans->len);
        else oma_fs_spans_op(sspans, acc, b.align == OMA_FS_ALIGN_INSIDE ? OMA_FS_OP_INTERSECT : OMA_FS_OP_SUBTRACT, band);
      }
      if (fill_on) oma_fs_spans_op(band, acc, OMA_FS_OP_ADD, uni);
      else { g_array_set_size(uni, 0); g_array_append_vals(uni, band->data, band->len); }
      if (band->len) { oma_fs_accumulate(band, x, w, scnt, sdiff); any = TRUE; }
      if (uni->len) { oma_fs_accumulate(uni, x, w, ucnt, udiff); any = TRUE; }
    }
    if (!any) continue;
    guint8 *srow = scov + (gsize)(py - y) * w, *urow = ucov + (gsize)(py - y) * w;
    int srun = 0, urun = 0;
    for (int i = 0; i < w; i++) {
      srun += sdiff[i]; urun += udiff[i];
      srow[i] = (guint8)CLAMP(scnt[i] + srun, 0, 255); urow[i] = (guint8)CLAMP(ucnt[i] + urun, 0, 255);
    }
  }
  g_free(scnt); g_free(sdiff); g_free(ucnt); g_free(udiff);
  g_array_free(cross, TRUE); g_array_free(fsp, TRUE); g_array_free(acc, TRUE); g_array_free(tmp, TRUE);
  g_array_free(sspans, TRUE); g_array_free(band, TRUE); g_array_free(uni, TRUE);
  for (guint i = 0; i < n_fill; i++) oma_fs_scan_free(&scan[i]);
  if (stroke_on) oma_fs_scan_free(&sscan);
  for (guint i = 0; i < nc; i++) if (fill[i].edges) g_array_free(fill[i].edges, TRUE);
  g_free(scan); g_free(fill); g_free(op);
  oma_fs_built_free(&b);
}

static inline gboolean
oma_ls_has(const guint8 *blob, gsize len, const char *key)
{
  for (gsize pos = 0; blob && pos + 12 <= len;) {
    if (memcmp(blob + pos, "8BIM", 4)) return FALSE;
    const guint32 n = (guint32)blob[pos + 8] << 24 | (guint32)blob[pos + 9] << 16 | (guint32)blob[pos + 10] << 8 | blob[pos + 11];
    if (!memcmp(blob + pos + 4, key, 4)) return TRUE;
    if ((guint64)n > len - pos - 12) return FALSE;
    pos += 12 + (gsize)n + (n & 1);
  }
  return FALSE;
}

/* Is this a live shape (vscg with a path, not a frame)? */
static inline gboolean
oma_ls_is_live_shape(const guint8 *blob, gsize len)
{
  return oma_ls_has(blob, len, "vscg") && (oma_ls_has(blob, len, "vsms") || oma_ls_has(blob, len, "vmsk")) &&
         !oma_ls_has(blob, len, "frgb");
}

/* The shape as premultiplied gamma RGBA float for the document rectangle
 * (x, y, w, h), stride in floats. FALSE (and nothing drawn) when it is not
 * a live shape this can draw. */
static inline gboolean
oma_ls_render(const guint8 *blob, gsize len, double doc_w, double doc_h, double doc_res,
              int x, int y, int w, int h, float *rgba, int stride)
{
  if (!oma_ls_is_live_shape(blob, len) || w <= 0 || h <= 0) return FALSE;
  OmaFrameStroke st; OmaFsPath path; OmaFrameInfo fi;
  if (!oma_frame_stroke_parse(blob, len, doc_w, doc_h, doc_res, &st, &path, &fi, NULL) || !path.n_subs) {
    oma_fs_path_clear(&path); return FALSE;
  }
  double fill[3] = { 0, 0, 0 };
  const gboolean has_fill = (!st.present || st.fill_enabled) && oma_ls_fill_colour(blob, len, fill);
  const gboolean has_stroke = st.present && st.enabled && st.width > 0;
  if ((st.present && st.fill_enabled && !has_fill) || (has_stroke && st.content != OMA_FS_CONTENT_SOLID)) {
    oma_fs_path_clear(&path); return FALSE;   /* gradient or pattern content */
  }
  guint8 *sc = g_new0(guint8, (gsize)w * h), *uc = g_new0(guint8, (gsize)w * h);
  oma_ls_coverage(&st, &path, has_fill, x, y, w, h, sc, uc);
  for (int r = 0; r < h; r++)
    for (int i = 0; i < w; i++) {
      const double sa = has_stroke ? sc[(gsize)r * w + i] / 255.0 : 0, ua = uc[(gsize)r * w + i] / 255.0;
      const double fa = MAX(ua - sa, 0.0);   /* the fill's own samples */
      float *o = rgba + (gsize)r * stride + 4 * i;
      for (int k = 0; k < 3; k++) o[k] = (float)(st.rgb[k] * sa + fill[k] * fa);
      o[3] = (float)(sa + fa);
    }
  g_free(sc); g_free(uc);
  oma_fs_path_clear(&path);
  return TRUE;
}

#endif /* OMA_PSD_LIVE_SHAPE_H */
