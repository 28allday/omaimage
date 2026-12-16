/* Bounded, endian-stable PSD guide snapshots shared by codec/editor.
 * Native guide IDs bind fractional positions to the actual imported guides. */
#pragma once
#include <glib.h>
#include <string.h>

#define OMA_PSD_GUIDES_SNAPSHOT "oma-psd-guide-source-v1"
#define OMA_PSD_GUIDES_EXPORT "oma-psd-guide-export-v1"
#define OMA_PSD_GUIDES_LIMIT 1000000u
typedef struct {const guint8 *raw,*ids;guint32 width,height,count;} OmaPsdGuides;
static inline guint32 oma_guides_u32(const guint8 *p)
{guint32 n;memcpy(&n,p,4);return GUINT32_FROM_BE(n);}
static inline void oma_guides_put(guint8 *p,guint32 n)
{n=GUINT32_TO_BE(n);memcpy(p,&n,4);}
static inline gboolean oma_guides_body_valid(const guint8 *raw,gsize size)
{
  if(!raw || size<16 || oma_guides_u32(raw)!=1)return FALSE;
  const guint32 count=oma_guides_u32(raw+12);
  if(count>OMA_PSD_GUIDES_LIMIT || size!=16+(guint64)count*5)return FALSE;
  for(guint32 i=0;i<count;i++)if(raw[20+5*i]>1)return FALSE;
  return TRUE;
}
static inline gboolean oma_guides_parse(const guint8 *data,gsize size,OmaPsdGuides *out)
{
  if(!data || size<36 || memcmp(data,"OG01",4))return FALSE;
  const guint32 count=oma_guides_u32(data+16);
  if(count>OMA_PSD_GUIDES_LIMIT || size!=36+(guint64)count*9 ||
     !oma_guides_u32(data+4) || !oma_guides_u32(data+8) || oma_guides_u32(data+12)!=16+count*5 ||
     !oma_guides_body_valid(data+20,16+count*5) || oma_guides_u32(data+32)!=count)return FALSE;
  if(out)*out=(OmaPsdGuides){data+20,data+36+count*5,oma_guides_u32(data+4),oma_guides_u32(data+8),count};
  return TRUE;
}
static inline GByteArray *oma_guides_snapshot(const guint8 *raw,gsize size,const guint32 *ids,
                                              guint32 width,guint32 height)
{
  if(!width || !height || !oma_guides_body_valid(raw,size))return NULL;
  const guint32 count=oma_guides_u32(raw+12);if(count && !ids)return NULL;
  GByteArray *bytes=g_byte_array_sized_new(36+count*9);g_byte_array_set_size(bytes,36+count*9);
  memcpy(bytes->data,"OG01",4);oma_guides_put(bytes->data+4,width);oma_guides_put(bytes->data+8,height);
  oma_guides_put(bytes->data+12,size);oma_guides_put(bytes->data+16,count);memcpy(bytes->data+20,raw,size);
  for(guint32 i=0;i<count;i++)oma_guides_put(bytes->data+36+count*5+i*4,ids[i]);
  return bytes;
}
static inline guint32 oma_guides_position(const OmaPsdGuides *source,guint32 id,guint8 direction,
                                           gint position,guint32 width,guint32 height)
{
  const guint32 integer=position>=0 && (guint64)position*32<=G_MAXUINT32 ? (guint32)position*32:0;
  if(!source || !id || (direction ? source->height!=height:source->width!=width))return integer;
  for(guint32 i=0;i<source->count;i++) {
    if(oma_guides_u32(source->ids+4*i)!=id)continue;
    const guint8 *record=source->raw+16+5*i;const guint32 original=oma_guides_u32(record);
    return record[4]==direction && position>=0 && original/32==(guint32)position ? original:integer;
  }
  return integer;
}
/* Keep the original grid header while invalidating only guides whose actual
 * position/orientation is deliberately edited. Zero is never a native ID. */
static inline gboolean oma_guides_invalidate(GByteArray *bytes,guint32 id,gint direction,
                                             guint32 width,guint32 height)
{
  OmaPsdGuides source;if(!oma_guides_parse(bytes->data,bytes->len,&source))return FALSE;
  gboolean changed=FALSE;
  for(guint32 i=0;i<source.count;i++) {
    guint8 *entry=bytes->data+(source.ids-bytes->data)+4*i;
    const guint32 old=oma_guides_u32(entry);
    if(old && (!id || old==id) && (direction<0 || source.raw[20+5*i]==direction)) {
      memset(entry,0,4);changed=TRUE;
    }
  }
  if(width && source.width!=width){oma_guides_put(bytes->data+4,width);changed=TRUE;}
  if(height && source.height!=height){oma_guides_put(bytes->data+8,height);changed=TRUE;}
  return changed;
}
