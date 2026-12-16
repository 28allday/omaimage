#include "framegeometry.h"
#include "../../psd/frame-stroke.h"
#include "../../psd/frame-move.h"

static gboolean strokeCoverage(const guint8 *geometry, gsize length, int width, int height,
                                 double resolution, OmaFrameBand store, void *user, gboolean frameOnly)
{
    OmaFrameStroke stroke;
    OmaFsPath path;
    OmaFrameInfo frame;
    gboolean rendered = FALSE;
    if (oma_frame_stroke_parse(geometry, length, width, height, resolution, &stroke, &path, &frame, NULL) &&
        (frameOnly ? oma_frame_stroke_visible(&stroke, &path, &frame) :
         stroke.present && stroke.enabled && stroke.width > 0 && path.n_subs > 0 &&
         (!strcmp(stroke.blend_mode, "normal") || !strcmp(stroke.blend_mode, "Nrml"))) &&
        stroke.content == OMA_FS_CONTENT_SOLID) {
        OmaFsBuilt built;
        if (oma_fs_build(&stroke, &path, &built)) {
            const double x = floor(built.bounds[0]) - 1, y = floor(built.bounds[1]) - 1;
            const double right = ceil(built.bounds[2]) + 1, bottom = ceil(built.bounds[3]) + 1;
            if (x >= G_MININT && y >= G_MININT && right <= G_MAXINT && bottom <= G_MAXINT &&
                right > x && bottom > y && right - x <= 300000 && bottom - y <= 300000 &&
                (frameOnly || (right - x) * (bottom - y) <= 16777216.0)) {
                const int bounds[] = {(int)x, (int)y, (int)(right - x), (int)(bottom - y)};
                const int band = MIN(bounds[3], 64);
                guint8 *coverage = g_try_malloc_n(bounds[2], band);
                rendered = coverage != NULL;
                for (int row = 0; rendered && row < bounds[3]; row += band) {
                    const int rows = MIN(bounds[3] - row, band);
                    rendered = oma_frame_stroke_coverage(&stroke, &path, bounds[0], bounds[1] + row,
                                                         bounds[2], rows, coverage, bounds[2]);
                    if (rendered) store(bounds, stroke.rgb, row, rows, coverage, user);
                }
                g_free(coverage);
            }
        }
        oma_fs_built_free(&built);
    }
    oma_fs_path_clear(&path);
    return rendered;
}

gboolean oma_core_frame_coverage(const guint8 *geometry, gsize length, int width, int height,
                                 double resolution, OmaFrameBand store, void *user)
{
    return strokeCoverage(geometry, length, width, height, resolution, store, user, TRUE);
}

gboolean oma_core_vector_stroke_coverage(const guint8 *geometry, gsize length, int width, int height,
                                        double resolution, OmaFrameBand store, void *user)
{
    return strokeCoverage(geometry, length, width, height, resolution, store, user, FALSE);
}

GBytes *oma_core_frame_translate(const guint8 *geometry, gsize length, int dx, int dy, int width, int height)
{
    return oma_frame_records_translate(geometry, length, dx, dy, width, height, NULL);
}
