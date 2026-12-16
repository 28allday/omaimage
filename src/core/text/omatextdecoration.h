#ifndef OMA_TEXT_DECORATION_H
#define OMA_TEXT_DECORATION_H

#include <pango/pangocairo.h>

/* Versioned native layout policy; callers keep legacy documents on version 0.
 * The Pango layout and its serialized attributes remain unchanged. */
void oma_text_decoration_extents (PangoLayout *layout, PangoRectangle *ink);
void oma_text_decoration_render (PangoLayout *layout, cairo_t *cr,
                                gboolean path, gboolean antialias);

void oma_text_decoration_render_psd (PangoLayout *layout, cairo_t *cr,
                                    gboolean path, gboolean antialias);

/* Paint only the rules after glyphs were drawn as paths. */
void oma_text_decoration_rules_psd (PangoLayout *layout, cairo_t *cr, gboolean antialias);

#endif
