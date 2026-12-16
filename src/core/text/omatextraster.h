#pragma once
#include <pango/pangocairo.h>
#include <fontconfig/fontconfig.h>

/* Private per-run variation tags in Pango font descriptions (never font
 * axes): PSD character scale, kerning mode and manual pair value. */
#define OMA_TEXT_HSCALE_TAG "Xhsc"
#define OMA_TEXT_VSCALE_TAG "Xvsc"
#define OMA_TEXT_KERN_TAG "Xkrn"
#define OMA_TEXT_PAIR_TAG "Xkrv"
gboolean oma_text_scale_parse (const char *variations, double *horizontal, double *vertical);
/* Kerning mode 0 manual, 1 metrics, 2 optical; -1 when absent. */
int oma_text_kern_parse (const char *variations);
/* the reference editor’s manual pair value, thousandths of an em added after each
 * character of the run (which is in kerning mode 0); 0 when absent. */
int oma_text_pair_parse (const char *variations);
/* An outline round the run's glyphs, and whether they are filled (the reference editor’s
 * StrokeFlag, OutlineWidth, StrokeColor, FillFirst and FillFlag), as private
 * tags: Xolw the outline's width in pixels (present when outlined), Xolr,
 * Xolg and Xolb its colour (0..65535, the document's encoding), Xolu=1 when
 * it lies under the fill, Xnof=1 when the glyphs are not filled. */
#define OMA_TEXT_OUTLINE_TAG "Xolw"
#define OMA_TEXT_OUTLINE_RED_TAG "Xolr"
#define OMA_TEXT_OUTLINE_GREEN_TAG "Xolg"
#define OMA_TEXT_OUTLINE_BLUE_TAG "Xolb"
#define OMA_TEXT_OUTLINE_UNDER_TAG "Xolu"
#define OMA_TEXT_UNFILLED_TAG "Xnof"
/* Txt2 line keys 61, 62, 64, 65 and 66. A pattern has one private
 * variation per length in sequence. Use the Xol prefix so none of these
 * layout settings become font axis selections. */
#define OMA_TEXT_DASH_IDS "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345"
#define OMA_TEXT_DASH_LIMIT (sizeof (OMA_TEXT_DASH_IDS) - 1)
#define OMA_TEXT_OUTLINE_JOIN_TAG "Xolj"
#define OMA_TEXT_OUTLINE_CAP_TAG "Xolc"
#define OMA_TEXT_OUTLINE_MITER_TAG "Xolm"
#define OMA_TEXT_OUTLINE_OFFSET_TAG "Xolo"
typedef struct {
  double width, red, green, blue;   /* width 0: no outline; colour 0..1 */
  gboolean under, unfilled;
  int join, cap;                    /* 0 mitred and butt, 1 round, 2 bevelled and square */
  double miter;                     /* the miter limit; 0 reads as the reference editor’s 4 */
  double offset;
  unsigned int count;
  double dashes[OMA_TEXT_DASH_LIMIT];
} OmaTextOutline;
/* FALSE for ordinary filled type, which carries none of the tags. */
gboolean oma_text_outline_parse (const char *variations, OmaTextOutline *outline);
/* The same for a laid-out run, from its font. */
gboolean oma_text_run_outline (PangoLayoutRun *run, OmaTextOutline *outline);
/* A solid mitred outline no run's reaches past: the widest among the layout's
 * runs with the largest miter limit. FALSE when none has one. */
gboolean oma_text_layout_outline (PangoLayout *layout, OmaTextOutline *reach);
/* Stroke cr's path as that outline (centred on it, the reference editor’s joins) with
 * the run's alpha; the path stays. */
void oma_text_outline_stroke (cairo_t *cr, const OmaTextOutline *outline, double alpha);
/* Paint cr's path as a run's glyphs in its colour: the fill unless they are
 * unfilled, its outline under or over that. The path is consumed. */
void oma_text_outline_paint (cairo_t *cr, const OmaTextOutline *outline, double r, double g, double b, double a);
/* The real font axes of a variations string, or NULL when none remain. */
gchar *oma_text_variations_public (const char *variations);
/* Font map default-substitute hook: scale tags -> FC_MATRIX. */
void oma_text_scale_substitute (FcPattern *pattern, gpointer data);

/* PSD Optical kerning (kerning mode 2). Apply sets each optical pair's advance in the
 * layout's glyphs (drawing, bounds and carets follow): a pair in the table
 * (oma_text_optical_record's text, may be NULL) reuses the reference editor’s value, any
 * other pair the outline model. Refresh repeats it with the same table after the layout
 * has been rebuilt. */
void oma_text_optical_apply (PangoLayout *layout, const char *pairs);
void oma_text_optical_refresh (PangoLayout *layout);
/* the reference editor’s pair values from its composed pen advances: advances[i] is
 * the pen advance (pixels) of code point i of the layout's text, NAN where
 * unknown. Returns the table text, or NULL when no optical pair is known.
 * The PSD importer calls it with the pens the text table keeps
 * (typeimport.cpp), so imported point type holds the original values. */
gchar *oma_text_optical_record (PangoLayout *layout, const double *advances, int count);
/* The model's pair value in 1/1000 em (the font's pixel size), or NAN. */
double oma_text_optical_model (PangoFont *font, PangoGlyph left, PangoGlyph right,
                               gunichar left_char, gunichar right_char);

/* FALSE leaves the destination unchanged; the caller uses ordinary Pango. */
gboolean oma_text_raster_render (PangoLayout *layout, cairo_t *cr);
typedef struct {
  double x, y, width, height;
  double red, green, blue, alpha;
} OmaTextRasterRule;
/* Decorations share the glyph sampling surface: compositing two already
 * averaged masks gives incorrect coverage at their intersections. */
gboolean oma_text_raster_render_rules (PangoLayout *layout, cairo_t *cr,
                                       const OmaTextRasterRule *rules, guint count);
void oma_text_raster_extents (PangoLayout *layout, PangoRectangle *ink);
GArray *oma_text_precise_advances (PangoLayout *layout, PangoLayoutRun *run);
/* How far a run's origin moves so its letter spacing falls after each
 * character, as PSD spaces type (Pango puts part before): 0 where the
 * line needs none. state starts zeroed and is kept across a layout's runs,
 * visited in order. */
typedef struct {
  PangoLayoutLine *line;
  const char *cursor;
  gsize length;
  gint character, initial;
  gboolean valid;
} OmaTextTracking;
double oma_text_tracking_offset (PangoLayout *layout, PangoLayoutLine *line, PangoLayoutRun *run,
                                 OmaTextTracking *state);
gboolean oma_text_is_paragraph (PangoLayout *layout);
double oma_text_alignment_offset (PangoLayout *layout, int utf8_index);
double oma_text_alignment_caret_offset (PangoLayout *layout, int utf8_index);
double oma_text_alignment_run_end_kerning (PangoLayout *layout, PangoLayoutRun *run);
gboolean oma_text_alignment_render (PangoLayout *layout, cairo_t *cr, gboolean path);
gboolean oma_text_raster_rectangle (cairo_t *cr, double x, double y,
                                    double width, double height, gboolean paragraph);

void oma_text_leading_enable (PangoLayout *layout);
void oma_text_first_baseline (PangoLayout *layout, double baseline);
gboolean oma_text_first_baseline_supported (PangoLayout *layout);
/* Negative height disables paragraph overflow. Never truncates layout text. */
void oma_text_paragraph_height (PangoLayout *layout, double height);
gboolean oma_text_line_visible (PangoLayout *layout, int utf8_index);
PangoAttrList *oma_text_leading_attributes (PangoLayout *layout);
double oma_text_leading_offset (PangoLayout *layout, int utf8_index);
void oma_text_leading_extents (PangoLayout *layout, PangoRectangle *ink, PangoRectangle *logical);

/* A point anchor is stored with the integer raster origin it describes.
 * Keeping the anchor itself avoids losing its low bits when an aligned
 * line becomes wider than its document coordinate. Older point: offsets
 * remain readable as relative coordinates. */
typedef struct {
  double x, y;
  int base_x, base_y;
  gboolean absolute;
} OmaTextPointOrigin;
gboolean oma_text_point_read (const char *value, OmaTextPointOrigin *origin);
gchar *oma_text_point_write (double x, double y, int base_x, int base_y);
gboolean oma_text_point_target (const OmaTextPointOrigin *origin, int x, int y,
                                double *target_x, double *target_y);
void oma_text_point_metrics (PangoLayout *layout, double xscale, double *x, double *y);
void oma_text_point_setup (PangoLayout *layout, const char *origin, double xscale);
void oma_text_point_setup_origin (PangoLayout *layout, const char *value);
void oma_text_point_phase (PangoLayout *layout, double *x, double *y);
void oma_text_point_extents (PangoLayout *layout, PangoRectangle *rect);
gchar *oma_text_affine_write (double x, double y, int base_x, int base_y);
gboolean oma_text_affine_origin (const char *value, OmaTextPointOrigin *origin);
gboolean oma_text_affine_matrix (const cairo_matrix_t *matrix);


gboolean oma_text_affine_layout (PangoLayout *layout, const char *origin,
                                gboolean fixed, const cairo_matrix_t *matrix,
                                int *x, int *y, int *width, int *height);
