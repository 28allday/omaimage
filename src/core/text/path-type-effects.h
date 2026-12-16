

#ifndef OMA_PSD_PATH_TYPE_EFFECTS_H
#define OMA_PSD_PATH_TYPE_EFFECTS_H

#include <glib.h>
#include <math.h>

#include "path-type.h"

/* For a Txt2 glyph run, ascent A (/12) is (em + cap) / 2 using the OS/2 cap height in
 * pixels. The em centre is A - em/2 = cap/2. */
static inline double
oma_path_type_line_ascent(double em, double cap_height)
{
  return (em + cap_height) / 2;
}

/* Gravity centre: middle of the tight Bezier bounds of the whole path,
 * TEXT space (frame points after oma_path_type_frame_to_text). */
static inline void
oma_path_type_effect_centre(const double *points, size_t nsegs, double *cx, double *cy)
{
  double l, t, r, b;
  if (nsegs == 0) { *cx = *cy = 0; return; }
  oma_path_type_bbox(points, nsegs, &l, &t, &r, &b);
  *cx = (l + r) / 2;
  *cy = (t + b) / 2;
}

/* Glyph-local (pen origin on the baseline, y down) -> text space for one
 * glyph placed by oma_path_type_place() (+ oma_path_type_vertical() when
 * vertical): x' = m[0] gx + m[2] gy + m[4], y' = m[1] gx + m[3] gy + m[5].
 * effect: OMA_PATH_TYPE_RAINBOW .. OMA_PATH_TYPE_GRAVITY (unknown values
 * are treated as rainbow). emcentre = A - em/2 (= cap / 2; gravity only);
 * cx, cy = oma_path_type_effect_centre() (gravity only). */
static inline void
oma_path_type_effect_matrix(const OmaPathTypeGlyph *g, gboolean vertical, int effect, double emcentre,
                            double cx, double cy, double m[6])
{
  const double dx = g->tx, dy = g->ty;
  /* path direction: the vertical glyph's x axis is the tangent turned -90 */
  const double Tx = vertical ? -dy : dx, Ty = vertical ? dx : dy;
  const double Nx = -Ty, Ny = Tx;
  /* glyph -> line frame: R(T)^T R(dir) (identity, or (x, y) -> (y, -x)) */
  const double a = Tx * dx + Ty * dy, b = Tx * -dy + Ty * dx;   /* row 0 */
  const double c = -Ty * dx + Tx * dy, d = Ty * dy + Tx * dx;   /* row 1 */
  /* line-frame axes in text space */
  double fxx = Tx, fxy = Ty, fyx = Nx, fyy = Ny, ex = 0, ey = 0;
  switch (effect) {
  case OMA_PATH_TYPE_SKEW: fyx = 0; fyy = 1; break;
  case OMA_PATH_TYPE_RIBBON: fxx = 1; fxy = 0; break;
  case OMA_PATH_TYPE_STAIR_STEP: fxx = 1; fxy = 0; fyx = 0; fyy = 1; break;
  case OMA_PATH_TYPE_GRAVITY: {
    /* em-box centre: glyph-local (-ox, -emcentre) + offset = (0, oy - k) */
    const double ly = g->oy - emcentre;
    const double Lx = b * ly, Ly = d * ly;
    const double Ex = g->px + Lx * Tx + Ly * Nx, Ey = g->py + Lx * Ty + Ly * Ny;
    double gx = cx - Ex, gy = cy - Ey;
    const double len = hypot(gx, gy);
    if (len > 1e-9) { gx /= len; gy /= len; } else { gx = Nx; gy = Ny; }
    if (gx * Nx + gy * Ny < 0) { gx = -gx; gy = -gy; }
    fyx = gx; fyy = gy;
    ex = Ly * (Nx - gx); ey = Ly * (Ny - gy);
    break;
  }
  default: break;
  }
  /* M = F G2L */
  m[0] = fxx * a + fyx * c; m[1] = fxy * a + fyy * c;
  m[2] = fxx * b + fyx * d; m[3] = fxy * b + fyy * d;
  m[4] = g->px + m[0] * g->ox + m[2] * g->oy + ex;
  m[5] = g->py + m[1] * g->ox + m[3] * g->oy + ey;
}

static inline void
oma_path_type_effect_map(const double m[6], double gx, double gy, double *x, double *y)
{
  *x = m[0] * gx + m[2] * gy + m[4];
  *y = m[1] * gx + m[3] * gy + m[5];
}

#endif
