

#ifndef OMA_SO_WARP_H
#define OMA_SO_WARP_H

#include <glib.h>

typedef struct {
  int nu, nv;               /* control net size, 2..4 each */
  double net[16][2];        /* raw net, net[j*nu+i] = row j (v), column i (u) */
} OmaSoWarp;

/* A split (quilt) warp: opaque, heap-allocated (its mesh has any size). */
typedef struct _OmaSoQuilt OmaSoQuilt;

/* Net from a record. style_id: the warpStyle enum ID ("warpCustom", a
 * preset such as "warpArc", or "warpNone"). warpCustom uses u_order x
 * v_order mesh_points (x,y pairs, n_points = u_order * v_order); a preset
 * (as other writers may store it) is built with src/psd/text-warp.h over
 * bounds (left, top, right, bottom) from bend / hdist / vdist (-100..100)
 * and vertical (warpRotate Vrtc). FALSE: no warp to render (warpNone, an
 * empty preset, bad sizes or non-finite values). */
gboolean oma_so_warp_mesh_from_record(const char *style_id, double bend, double hdist,
                                      double vdist, gboolean vertical, const double bounds[4],
                                      int u_order, int v_order, const double *mesh_points,
                                      int n_points, OmaSoWarp *out);

/* Integer pixel box [x0,x1) x [y0,y1) PSD draws for this warp placed
 * at corners (TL TR BR BL, document space). FALSE on degenerate input. */
gboolean oma_so_warp_bounds(const OmaSoWarp *warp, const double corners[8], int box[4]);

/* Render the source (sw x sh premultiplied RGBA floats, row-major) into the
 * dw x dh destination whose top-left pixel is document pixel (dx, dy);
 * every destination pixel is written (transparent where nothing is drawn).
 * FALSE on degenerate input or allocation failure (dst untouched then). */
gboolean oma_so_warp_render(const OmaSoWarp *warp, const double corners[8],
                            const float *src_rgba_premul, int sw, int sh,
                            float *dst_rgba_premul, int dx, int dy, int dw, int dh);



int oma_so_warp_triangles(const OmaSoWarp *warp, const double corners[8], double **triangles);

/* SPLIT (QUILT) WARPS. From a record's quiltWarp descriptor: cols x rows
 * mesh points (deformNumCols x deformNumRows; x,y pairs, row-major,
 * n_points = cols * rows; cols = 3 m + 1, rows = 3 n + 1, m, n in 1..100)
 * and the slices (quiltSliceX: m + 1 values, quiltSliceY: n + 1, strictly
 * increasing; n_slice_* = 0 means evenly spaced). NULL on bad sizes or
 * values. A 1 x 1 quilt renders exactly like the same 4 x 4 warpCustom. */
OmaSoQuilt *oma_so_quilt_from_record(int cols, int rows, const double *mesh_points, int n_points,
                                     const double *slice_x, int n_slice_x,
                                     const double *slice_y, int n_slice_y);
void oma_so_quilt_free(OmaSoQuilt *quilt);

/* A self-contained byte form to keep with a layer (e.g. a parasite): the
 * 8-byte magic "OMASOQ01", int32 cols, rows, then little-endian doubles:
 * the cols * rows points, m + 1 and n + 1 patch boundaries (0..1). It never
 * has sizeof(OmaSoWarp) bytes, and deserialize returns NULL for anything
 * that is not exactly such a blob. serialize: g_malloc'd. */
guint8 *oma_so_quilt_serialize(const OmaSoQuilt *quilt, gsize *size);
OmaSoQuilt *oma_so_quilt_deserialize(const void *data, gsize size);

/* As oma_so_warp_bounds / _render / _triangles, for a split warp. */
gboolean oma_so_quilt_bounds(const OmaSoQuilt *quilt, const double corners[8], int box[4]);
gboolean oma_so_quilt_render(const OmaSoQuilt *quilt, const double corners[8],
                             const float *src_rgba_premul, int sw, int sh,
                             float *dst_rgba_premul, int dx, int dy, int dw, int dh);
int oma_so_quilt_triangles(const OmaSoQuilt *quilt, const double corners[8], double **triangles);

#endif
