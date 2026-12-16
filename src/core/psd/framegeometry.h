#pragma once
#include <glib.h>

G_BEGIN_DECLS
// The geometry is a sequence of even-padded 8BIM records.
typedef void (*OmaFrameBand)(const int bounds[4], const double colour[3], int y, int rows,
                             const guint8 *coverage, void *user);
gboolean oma_core_frame_coverage(const guint8 *geometry, gsize length, int width, int height,
                                 double resolution, OmaFrameBand store, void *user);
// An ordinary shape's independent solid Normal vector stroke.
gboolean oma_core_vector_stroke_coverage(const guint8 *geometry, gsize length, int width, int height,
                                        double resolution, OmaFrameBand store, void *user);
GBytes *oma_core_frame_translate(const guint8 *geometry, gsize length, int dx, int dy, int width, int height);
G_END_DECLS
