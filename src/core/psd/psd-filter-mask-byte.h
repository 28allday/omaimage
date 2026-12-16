#pragma once
#include "psd-blendif-byte.h"

static inline unsigned oma_psd_mask_byte(float sample)
{
    return (unsigned)fmin(255.0, fmax(0.0, floor((double)sample * 255 + .5)));
}

/* PSD rounds both alpha contributions before recovering the colour
 * weight. The premultiplied float interpolation can differ near a gamut edge. */
static inline void oma_psd_filter_mask_byte(const float *from, const float *to, float mask, float *out)
{
    const unsigned m = oma_psd_mask_byte(mask), end = oma_psd_mask_byte(to[3]);
    const unsigned alpha = oma_blendif_byte_mix(oma_psd_mask_byte(from[3]), end, m);
    const unsigned share = alpha ? (255 * oma_blendif_byte_multiply(m, end) + alpha / 2) / alpha : 0;
    const unsigned weight = share > 255 ? 255 : share;
    for (int c = 0; c < 3; ++c)
        out[c] = alpha ? oma_blendif_byte_mix(oma_psd_mask_byte(from[c]), oma_psd_mask_byte(to[c]), weight) / 255.f : 0.f;
    out[3] = alpha / 255.f;
}
