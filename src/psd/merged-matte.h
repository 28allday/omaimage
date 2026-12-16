/* PSD stores its merged RGB preview over white, with a separate alpha plane.
 * Operate on samples, not bytes: byte arithmetic corrupts float32 values and
 * the two halves of a 16-bit sample. The caller uses the output ICC encoding. */
#pragma once
#include <string.h>
static gboolean
oma_psd_matte_white (guchar *data, gint count, gint components, gint sample_bytes)
{
  gboolean transparent = FALSE;
  for (gint i = 0; i < count; i++)
    {
      if (sample_bytes == 4)
        {
          float *p = (float *) data;
          const float alpha = p[components - 1];
          if (alpha < 1)
            {
              transparent = TRUE;
              for (gint c = 0; c < components - 1; c++) p[c] = p[c] * alpha + 1 - alpha;
            }
        }
      else if (sample_bytes == 2)
        {
          guint16 *p = (guint16 *) data;
          const guint32 alpha = p[components - 1];
          if (alpha < 65535)
            {
              transparent = TRUE;
              for (gint c = 0; c < components - 1; c++)
                p[c] = ((guint32) p[c] * alpha + 32768) / 65535 + 65535 - alpha;
            }
        }
      else
        {
          const guint32 alpha = data[components - 1];
          if (alpha < 255)
            {
              transparent = TRUE;
              for (gint c = 0; c < components - 1; c++) data[c] = (data[c] * alpha + 128) / 255 + 255 - alpha;
            }
        }
      data += components * sample_bytes;
    }
  return transparent;
}

/* CMYK/Lab previews are converted before matting. Detect alpha without
 * changing RGB here, so the later ICC transform sees straight colours. */
static gboolean
oma_psd_has_transparency(const guchar *data,gint count,gint components,gint bpc)
{
  for(gint i=0;i<count;i++,data+=components*bpc) {
    const guchar *p=data+(components-1)*bpc;
    if(bpc==1 && *p<255)return TRUE;
    if(bpc==2) {guint16 v;memcpy(&v,p,2);if(v<65535)return TRUE;}
    if(bpc==4) {gfloat v;memcpy(&v,p,4);if(v<1.f)return TRUE;}
  }
  return FALSE;
}

/* Lab paper white is L=100,a=b=0, not the maximum a/b channel code. */
static void
oma_psd_matte_lab(guchar *data,gint count,gint bpc)
{
  if(bpc!=1 && bpc!=2)return;
  const guint32 maximum=bpc==1 ? 255:65535,neutral=bpc==1 ? 128:32768;
  for(gint i=0;i<count;i++,data+=4*bpc) {
    guint16 alpha16=0;
    if(bpc==2)memcpy(&alpha16,data+6,2);
    const guint32 alpha=bpc==1 ? data[3]:alpha16;
    for(gint c=0;c<3;c++) {
      guint16 value16=0;
      if(bpc==2)memcpy(&value16,data+2*c,2);
      const guint32 value=bpc==1 ? data[c]:value16,white=c==0 ? maximum:neutral;
      const guint32 blended=(value*alpha+white*(maximum-alpha)+maximum/2)/maximum;
      if(bpc==1)data[c]=(guint8)blended;
      else {value16=(guint16)blended;memcpy(data+2*c,&value16,2);}
    }
  }
}
