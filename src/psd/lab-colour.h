#pragma once
#include <glib.h>
#include <string.h>

/* PSD channel data has already been decoded to native byte order. PSD
 * encodes a/b over 256 units in 16-bit files, with neutral at the midpoint;
 * Babl's CIE Lab u16 encoding spans 255 units instead. Keep that distinction
 * and remove a merged image's paper-white matte in Lab, before RGB conversion.
 * Ordinary layer channels are straight colours and must not be unmatted. */
static void
oma_psd_lab_decode (const guint8 *source, gfloat *lab, gsize pixels,
                    gint bits, gboolean alpha, gboolean unmatte)
{
  const guint channels = alpha ? 4 : 3;
  const gfloat maximum = bits == 8 ? 255.f : 65535.f;
  for (gsize i = 0; i < pixels; i++, lab += channels)
    {
      for (guint c = 0; c < channels; c++)
        {
          guint16 value;
          if (bits == 8) value = *source++;
          else { memcpy (&value, source, sizeof value); source += sizeof value; }
          lab[c] = value;
        }
      lab[0] *= 100.f / maximum;
      for (guint c = 1; c < 3; c++)
        lab[c] = lab[c] * (bits == 8 ? 1.f : 256.f / 65535.f) - 128.f;
      if (alpha)
        {
          lab[3] /= maximum;
          if (unmatte)
            {
              if (lab[3] > 0)
                {
                  lab[0] = 100.f + (lab[0] - 100.f) / lab[3];
                  lab[1] /= lab[3]; lab[2] /= lab[3];
                }
              else { lab[0] = 100.f; lab[1] = lab[2] = 0; }
            }
        }
    }
}
