/* PSD Warp Text on OmaImage's type: the warp read from a layer's PSD record, applied to
 * the glyph outlines in the reference implementation (src/psd/text-warp.h). */
#pragma once
#include <cairo.h>
#include <pango/pango.h>
#include <glib-object.h>

typedef struct {
  int style;                 /* OmaTextWarpStyle */
  double bend, hdist, vdist; /* warpValue, warpPerspective, warpPerspectiveOther */
  gboolean vertical;         /* warpRotate Vrtc */
  double bounds[4];          /* the reference editor’s unwarped line box (text space) */
  gboolean has_reference;
  double reference[4];       /* OmaImage's own box for that same text */
  gboolean has_current;
  double current[4];         /* the bounds last drawn (for PSD Save) */
} OmaTextWarp;

/* The warp attached to a Text (object data "oma-psd-warp"), or NULL. */
const OmaTextWarp *oma_text_warp_get (GObject *text);
/* The text-space origin in Pango coordinates: a point layout's anchor, a
 * paragraph frame's corner. */
void oma_text_warp_anchor (PangoLayout *layout, gboolean fixed, double xscale, double *ax, double *ay);
/* The box OmaImage's layout gives the text (text space). */
void oma_text_warp_box (PangoLayout *layout, double ax, double ay, double box[4]);
/* The bounds the warp is built over: the reference editor’s, moved by any change in
 * OmaImage's own box since import. */
void oma_text_warp_bounds (const OmaTextWarp *warp, PangoLayout *layout, double ax, double ay, double bounds[4]);
/* Replace cr's path with the warped outlines of layout (user space = Pango
 * coordinates). FALSE: no warp applies (the plain outlines are drawn). */
gboolean oma_text_warp_path (cairo_t *cr, PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay);
/* Draw warped type (each run in its colour, with any outline it has). FALSE:
 * no warp applies. A NULL warp draws the same outlines unwarped. */
gboolean oma_text_warp_fill (cairo_t *cr, PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay, gboolean antialias);
/* Extents of the warped outlines in Pango coordinates. */
gboolean oma_text_warp_extents (PangoLayout *layout, const OmaTextWarp *warp, double ax, double ay, double box[4]);
/* Parse the 'warp' descriptor and trailer bounds of a TySh record. */
gboolean oma_text_warp_from_record (const guint8 *data, gsize size, OmaTextWarp *warp);

/* PSD vertical type (object data "oma-psd-vertical" on the Text):
 * point type drawn as the reference editor’s upright columns, in text space (origin =
 * the top of the first column on its centre line). justify: TextJustify
 * (left = top, right = bottom, center). */
gboolean oma_text_vertical_get (GObject *text);
/* box_width < 0: point type; else paragraph type in a W x H frame */
gboolean oma_text_vertical_draw (cairo_t *cr, PangoLayout *layout, int justify, double box_width, double box_height,
                                 gboolean path, gboolean antialias);
gboolean oma_text_vertical_extents (PangoLayout *layout, int justify, double box_width, double box_height, double box[4]);

/* PSD type on a path (object data "oma-psd-path"): the path in text
 * space (the TySh origin = the reference editor’s path bounds minimum), rainbow effect,
 * horizontal. */
typedef struct {
  gsize nsegs; gboolean closed;
  double t0, t1; gboolean flip; int align;
  gboolean vertical;         /* upright glyphs down the path (frame /2/1 2) */
  int effect;                /* 0 rainbow, 1 skew, 2 3D ribbon, 3 stair step, 4 gravity */
  double *points;            /* 8 doubles per segment, text space */
} OmaTextPath;
const OmaTextPath *oma_text_path_get (GObject *text);
gboolean oma_text_path_attach (GObject *text, const char *txt2, gsize txt2_size, const guint8 *tysh, gsize tysh_size);
/* The path of story index from Txt2; points are the caller's to g_free. FALSE: not usable path type. */
gboolean oma_text_path_read (const char *txt2, gsize txt2_size, unsigned index, OmaTextPath *path);
gboolean oma_text_path_draw (cairo_t *cr, PangoLayout *layout, const OmaTextPath *path, int justify, gboolean as_path, gboolean antialias);
gboolean oma_text_path_extents (PangoLayout *layout, const OmaTextPath *path, int justify, double box[4]);

/* Editing carets as a line in text space (x0 y0 x1 y1), byte index into the
 * layout's text; FALSE: use the ordinary caret. */
gboolean oma_text_vertical_caret (PangoLayout *layout, int justify, double box_width, double box_height, int byte_index, double line[4]);
gboolean oma_text_path_caret (PangoLayout *layout, const OmaTextPath *path, int justify, int byte_index, double line[4]);
