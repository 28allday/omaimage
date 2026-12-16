#ifndef OMA_PSD_PATTERN_WRITE_H
#define OMA_PSD_PATTERN_WRITE_H


#include <glib.h>
#include <string.h>

#define OMA_PSD_PATTERN_PARASITE "oma-psd-export-patterns-v1"
#define OMA_PSD_PATTERN_MAX_SIDE 8192u                 /* import's limit */
#define OMA_PSD_PATTERN_MAX_BLOCK (256u * 1024u * 1024u)
#define OMA_PSD_PATTERN_SLOTS 24u                      /* the reference editor’s channel count */
/* Validation knob: -1 the reference editor’s choice (default), 0 always raw, 1 always
 * RLE for 8-bit channels (PSD opens all three identically). */
#ifndef OMA_PSD_PATTERN_COMPRESSION
#define OMA_PSD_PATTERN_COMPRESSION (-1)
#endif

typedef struct {
  const char   *uuid;      /* Pascal unique id, 1..255 ASCII bytes */
  const char   *name;      /* UTF-8, may be empty */
  guint         width, height;
  guint         channels;  /* 1 grey, 2 grey+alpha, 3 RGB, 4 RGBA */
  guint         bpc;       /* 8 or 16 */
  const guint8 *samples;   /* interleaved; 16-bit as big-endian byte pairs */
} OmaPsdPatternTile;

static inline void oma_psd_pw_u32(GByteArray *o,guint32 v)
{guint8 b[4]={v>>24,v>>16,v>>8,v};g_byte_array_append(o,b,4);}
static inline void oma_psd_pw_u16(GByteArray *o,guint16 v)
{guint8 b[2]={v>>8,v};g_byte_array_append(o,b,2);}
static inline void oma_psd_pw_put32(GByteArray *o,guint at,guint32 v)
{o->data[at]=v>>24;o->data[at+1]=v>>16;o->data[at+2]=v>>8;o->data[at+3]=v;}

/* One row, the reference editor’s PackBits (see FORMAT). Appends; returns the count. */
static inline gsize oma_psd_pattern_packbits(GByteArray *o,const guint8 *row,gsize n)
{
  const guint start=o->len;
  for(gsize c0=0;c0<n;c0+=128) {
    const guint8 *ch=row+c0;const gsize m=MIN(128,n-c0);
    gsize i=0,lit=0,lit_at=0;
    while(i<m) {
      gsize j=i+1;while(j<m && ch[j]==ch[i])j++;
      const gsize run=j-i;
      if(run>=3 || (run==2 && !lit)) {
        if(lit) {guint8 k=lit-1;g_byte_array_append(o,&k,1);g_byte_array_append(o,ch+lit_at,lit);lit=0;}
        guint8 r[2]={(guint8)(257-run),ch[i]};g_byte_array_append(o,r,2);
      } else {if(!lit)lit_at=i;lit+=run;}
      i=j;
    }
    if(lit) {guint8 k=lit-1;g_byte_array_append(o,&k,1);g_byte_array_append(o,ch+lit_at,lit);}
  }
  return o->len-start;
}

static inline gboolean oma_psd_pattern_tile_valid(const OmaPsdPatternTile *t)
{
  if(!t || !t->samples || !t->uuid || (t->bpc!=8 && t->bpc!=16) || t->channels<1 || t->channels>4)return FALSE;
  const gsize ul=strlen(t->uuid);
  if(ul<1 || ul>255 || t->width<1 || t->height<1 ||
     t->width>OMA_PSD_PATTERN_MAX_SIDE || t->height>OMA_PSD_PATTERN_MAX_SIDE)return FALSE;
  for(gsize i=0;i<ul;i++)if((guchar)t->uuid[i]<0x20 || (guchar)t->uuid[i]>0x7e)return FALSE;
  if(t->name && !g_utf8_validate(t->name,-1,NULL))return FALSE;
  return (guint64)t->width*t->height*t->channels*(t->bpc/8)<=OMA_PSD_PATTERN_MAX_BLOCK/2;
}

/* Channel c of the tile as a planar buffer (big-endian for 16-bit). */
static inline guint8 *oma_psd_pattern_plane(const OmaPsdPatternTile *t,guint c)
{
  const gsize bytes=t->bpc/8,px=(gsize)t->width*t->height;
  guint8 *p=g_malloc(px*bytes);
  for(gsize i=0;i<px;i++)memcpy(p+i*bytes,t->samples+(i*t->channels+c)*bytes,bytes);
  return p;
}

static inline void oma_psd_pattern_channel(GByteArray *o,const OmaPsdPatternTile *t,const guint8 *plane)
{
  const gsize rowbytes=(gsize)t->width*(t->bpc/8),raw=rowbytes*t->height;
  GByteArray *rle=NULL;
  if(t->bpc==8 && OMA_PSD_PATTERN_COMPRESSION!=0) {
    rle=g_byte_array_sized_new(2*t->height+raw/4);
    g_byte_array_set_size(rle,2*t->height);
    for(guint y=0;y<t->height;y++) {
      const gsize n=oma_psd_pattern_packbits(rle,plane+y*rowbytes,rowbytes);
      if(n>0xffff || (rle->len>raw && OMA_PSD_PATTERN_COMPRESSION<0)) {g_byte_array_unref(rle);rle=NULL;break;}
      rle->data[2*y]=n>>8;rle->data[2*y+1]=n;
    }
    if(rle && OMA_PSD_PATTERN_COMPRESSION<0 && (guint64)rle->len*4>(guint64)raw*3) {g_byte_array_unref(rle);rle=NULL;}
  }
  const guint8 *data=rle ? rle->data : plane;const gsize n=rle ? rle->len : raw;
  oma_psd_pw_u32(o,1);                               /* written */
  oma_psd_pw_u32(o,23+n);                            /* length of what follows */
  oma_psd_pw_u32(o,t->bpc);
  oma_psd_pw_u32(o,0);oma_psd_pw_u32(o,0);oma_psd_pw_u32(o,t->height);oma_psd_pw_u32(o,t->width);
  oma_psd_pw_u16(o,t->bpc);
  const guint8 comp=rle ? 1 : 0;g_byte_array_append(o,&comp,1);
  g_byte_array_append(o,data,n);
  if(rle)g_byte_array_unref(rle);
}

/* Appends {u32 length, entry, pad to 4}. FALSE (nothing appended) when the
 * tile is invalid. */
static inline gboolean oma_psd_pattern_entry_append(GByteArray *o,const OmaPsdPatternTile *t)
{
  if(!oma_psd_pattern_tile_valid(t))return FALSE;
  glong units=0;gunichar2 *name=g_utf8_to_utf16(t->name ? t->name : "",-1,NULL,&units,NULL);
  if(!name)return FALSE;
  const guint colour=t->channels>=3 ? 3 : 1;
  const gboolean has_alpha=t->channels==2 || t->channels==4;
  guint8 *alpha=has_alpha ? oma_psd_pattern_plane(t,t->channels-1) : NULL;
  if(alpha) {                                  /* opaque: no sheet mask */
    const gsize n=(gsize)t->width*t->height*(t->bpc/8);gsize i=0;
    while(i<n && alpha[i]==0xff)i++;
    if(i==n)g_clear_pointer(&alpha,g_free);
  }
  const guint at=o->len;
  oma_psd_pw_u32(o,0);                          /* entry length, below */
  oma_psd_pw_u32(o,1);oma_psd_pw_u32(o,colour==3 ? 3 : 1);
  oma_psd_pw_u16(o,t->height);oma_psd_pw_u16(o,t->width);
  oma_psd_pw_u32(o,units+1);
  for(glong i=0;i<=units;i++)oma_psd_pw_u16(o,i<units ? name[i] : 0);
  g_free(name);
  const guint8 ul=strlen(t->uuid);g_byte_array_append(o,&ul,1);g_byte_array_append(o,(const guint8*)t->uuid,ul);
  oma_psd_pw_u32(o,3);
  const guint vma=o->len;oma_psd_pw_u32(o,0);
  oma_psd_pw_u32(o,0);oma_psd_pw_u32(o,0);oma_psd_pw_u32(o,t->height);oma_psd_pw_u32(o,t->width);
  oma_psd_pw_u32(o,OMA_PSD_PATTERN_SLOTS);
  for(guint s=0;s<OMA_PSD_PATTERN_SLOTS+2;s++) {
    if(s<colour) {
      guint8 *plane=oma_psd_pattern_plane(t,s);oma_psd_pattern_channel(o,t,plane);g_free(plane);
    } else if(s==OMA_PSD_PATTERN_SLOTS+1 && alpha)oma_psd_pattern_channel(o,t,alpha);
    else oma_psd_pw_u32(o,0);
  }
  g_free(alpha);
  oma_psd_pw_put32(o,vma,o->len-vma-4);
  const guint32 len=o->len-at-4;oma_psd_pw_put32(o,at,len);
  static const guint8 zero[4]={0,0,0,0};
  g_byte_array_append(o,zero,(4-len%4)%4);
  return TRUE;
}

/* "Patt" / "Pat2" / "Pat3" for a document of this many BITS per channel. */
static inline const char *oma_psd_pattern_block_key(guint document_bits)
{return document_bits>=32 ? "Pat3" : document_bits==16 ? "Pat2" : "Patt";}

/* The block body for n tiles (a repeated uuid is written once). NULL when a
 * tile is invalid or the block would exceed OMA_PSD_PATTERN_MAX_BLOCK. */
static inline GByteArray *oma_psd_pattern_block_body(const OmaPsdPatternTile *tiles,guint n)
{
  GByteArray *o=g_byte_array_new();GHashTable *seen=g_hash_table_new(g_str_hash,g_str_equal);
  gboolean ok=TRUE;
  for(guint i=0;i<n && ok;i++) {
    if(tiles[i].uuid && g_hash_table_contains(seen,tiles[i].uuid))continue;
    ok=oma_psd_pattern_entry_append(o,&tiles[i]) && o->len<=OMA_PSD_PATTERN_MAX_BLOCK;
    if(ok)g_hash_table_add(seen,(gpointer)tiles[i].uuid);
  }
  g_hash_table_destroy(seen);
  if(!ok){g_byte_array_unref(o);return NULL;}
  return o;
}

/* "8BIM" + key + u32 length + body, appended to o. Nothing is appended for
 * zero tiles (The reference writer writes an empty block; readers do not need it). */
static inline gboolean oma_psd_pattern_block_append(GByteArray *o,guint document_bits,
                                                    const OmaPsdPatternTile *tiles,guint n)
{
  if(!n)return TRUE;
  GByteArray *body=oma_psd_pattern_block_body(tiles,n);
  if(!body)return FALSE;
  g_byte_array_append(o,(const guint8*)"8BIM",4);
  g_byte_array_append(o,(const guint8*)oma_psd_pattern_block_key(document_bits),4);
  oma_psd_pw_u32(o,body->len);g_byte_array_append(o,body->data,body->len);
  g_byte_array_unref(body);return TRUE;
}

/* ---- The export parasite (see INTEGRATION (a)) -------------------------- */

static inline gboolean oma_psd_pattern_list_has(const guint8 *d,gsize n,const char *uuid);

/* Appends one tile to a parasite list ("OPW1" is written when empty);
 * a uuid already listed is not added again (TRUE). */
static inline gboolean oma_psd_pattern_list_add(GByteArray *list,const OmaPsdPatternTile *t)
{
  if(!oma_psd_pattern_tile_valid(t))return FALSE;
  if(!list->len)g_byte_array_append(list,(const guint8*)"OPW1",4);
  else if(list->len<4 || memcmp(list->data,"OPW1",4))return FALSE;
  if(oma_psd_pattern_list_has(list->data,list->len,t->uuid))return TRUE;
  const gsize nl=t->name ? strlen(t->name) : 0;
  if(nl>0xffff)return FALSE;
  const gsize bytes=(gsize)t->width*t->height*t->channels*(t->bpc/8);
  if(list->len+bytes+nl+300>OMA_PSD_PATTERN_MAX_BLOCK)return FALSE;
  const guint8 ul=strlen(t->uuid);g_byte_array_append(list,&ul,1);g_byte_array_append(list,(const guint8*)t->uuid,ul);
  oma_psd_pw_u16(list,nl);if(nl)g_byte_array_append(list,(const guint8*)t->name,nl);
  oma_psd_pw_u16(list,t->width);oma_psd_pw_u16(list,t->height);
  const guint8 f[2]={t->bpc,t->channels};g_byte_array_append(list,f,2);
  g_byte_array_append(list,t->samples,bytes);
  return TRUE;
}

/* Parses a parasite list into tiles (uuid/name newly allocated, samples
 * pointing into d, which must outlive them). NULL when malformed. Free
 * with oma_psd_pattern_tiles_free. */
static inline GArray *oma_psd_pattern_list_parse(const guint8 *d,gsize n)
{
  if(!d || n<4 || memcmp(d,"OPW1",4))return NULL;
  GArray *a=g_array_new(FALSE,TRUE,sizeof(OmaPsdPatternTile));gsize p=4;
  while(p<n) {
    OmaPsdPatternTile t={0};
    const gsize ul=d[p++];if(!ul || p+ul+2>n)goto bad;
    t.uuid=g_strndup((const char*)d+p,ul);p+=ul;
    const gsize nl=(d[p]<<8)|d[p+1];p+=2;if(p+nl+6>n){g_free((char*)t.uuid);goto bad;}
    t.name=g_strndup((const char*)d+p,nl);p+=nl;
    t.width=(d[p]<<8)|d[p+1];t.height=(d[p+2]<<8)|d[p+3];t.bpc=d[p+4];t.channels=d[p+5];p+=6;
    t.samples=d+p;
    g_array_append_val(a,t);
    if(!oma_psd_pattern_tile_valid(&t) || strlen(t.uuid)!=ul)goto bad;
    const gsize bytes=(gsize)t.width*t.height*t.channels*(t.bpc/8);
    if(bytes>n-p)goto bad;
    p+=bytes;
  }
  return a;
bad:
  for(guint i=0;i<a->len;i++){g_free((char*)g_array_index(a,OmaPsdPatternTile,i).uuid);g_free((char*)g_array_index(a,OmaPsdPatternTile,i).name);}
  g_array_free(a,TRUE);return NULL;
}
static inline void oma_psd_pattern_tiles_free(GArray *a)
{
  if(!a)return;
  for(guint i=0;i<a->len;i++){g_free((char*)g_array_index(a,OmaPsdPatternTile,i).uuid);g_free((char*)g_array_index(a,OmaPsdPatternTile,i).name);}
  g_array_free(a,TRUE);
}
static inline gboolean oma_psd_pattern_list_has(const guint8 *d,gsize n,const char *uuid)
{
  GArray *a=oma_psd_pattern_list_parse(d,n);gboolean hit=FALSE;
  for(guint i=0;a && i<a->len && !hit;i++)hit=!strcmp(g_array_index(a,OmaPsdPatternTile,i).uuid,uuid);
  oma_psd_pattern_tiles_free(a);return hit;
}

/* From an oma:pattern-overlay "tile-data" (base64 "OPT1" + u32be w,h +
 * straight R'G'B'A u8, pattern-tile.h) without GEGL. */
static inline gboolean oma_psd_pattern_list_add_opt1(GByteArray *list,const char *tile_data,
                                                     const char *name,const char *uuid)
{
  if(!tile_data || !*tile_data || strlen(tile_data)>((gsize)64*1024*1024+14)/3*4)return FALSE;
  gsize size=0;guint8 *data=g_base64_decode(tile_data,&size);gboolean ok=FALSE;
  if(size>=12 && !memcmp(data,"OPT1",4)) {
    const guint32 w=((guint32)data[4]<<24)|(data[5]<<16)|(data[6]<<8)|data[7];
    const guint32 h=((guint32)data[8]<<24)|(data[9]<<16)|(data[10]<<8)|data[11];
    if(w && h && w<=OMA_PSD_PATTERN_MAX_SIDE && h<=OMA_PSD_PATTERN_MAX_SIDE && size==12+(guint64)w*h*4) {
      OmaPsdPatternTile t={uuid,name,w,h,4,8,data+12};
      ok=oma_psd_pattern_list_add(list,&t);
    }
  }
  g_free(data);return ok;
}

#endif
