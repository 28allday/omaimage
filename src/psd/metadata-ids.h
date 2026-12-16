#pragma once
/* PSD layer metadata (shmd) items that name their own layer: Frame
 * Animation states (mlst, LaID) and the Video Timeline track (tmln, LyrI).
 * PSD applies them to the layer whose lyid they name, and Save assigns
 * new layer IDs, so each is bound to its record's final lyid. Only that
 * top-level 'long' changes, in place; an item using a value type not read
 * here, or malformed, stays as it is. */

static gboolean oma_meta_skip(gsize *o,gsize n,guint64 count)
{
  if(count>n-*o)return FALSE;
  *o+=count;return TRUE;
}

static gboolean oma_meta_u32(const guint8 *d,gsize n,gsize *o,guint32 *value)
{
  if(n-*o<4)return FALSE;
  memcpy(value,d+*o,4);*value=GUINT32_FROM_BE(*value);*o+=4;return TRUE;
}

/* A key or class ID: length, or 0 then a four-character code. */
static gboolean oma_meta_id(const guint8 *d,gsize n,gsize *o,const guint8 **id,guint32 *id_size)
{
  guint32 length=0;
  if(!oma_meta_u32(d,n,o,&length))return FALSE;
  if(!length)length=4;
  if(id) {*id=d+*o;*id_size=length;}
  return oma_meta_skip(o,n,length);
}

static gboolean oma_meta_descriptor(const guint8 *d,gsize n,gsize *o,guint depth,const char *key,gsize *at);

static gboolean oma_meta_value(const guint8 *d,gsize n,gsize *o,const guint8 *type,guint depth)
{
  guint32 count=0;
  if(!memcmp(type,"Objc",4) || !memcmp(type,"GlbO",4))return oma_meta_descriptor(d,n,o,depth+1,NULL,NULL);
  if(!memcmp(type,"VlLs",4)) {
    if(!oma_meta_u32(d,n,o,&count))return FALSE;
    for(guint32 i=0;i<count;i++) {
      if(n-*o<4)return FALSE;
      const guint8 *item=d+*o;*o+=4;
      if(!oma_meta_value(d,n,o,item,depth))return FALSE;
    }
    return TRUE;
  }
  if(!memcmp(type,"long",4))return oma_meta_skip(o,n,4);
  if(!memcmp(type,"doub",4) || !memcmp(type,"comp",4))return oma_meta_skip(o,n,8);
  if(!memcmp(type,"UntF",4))return oma_meta_skip(o,n,12);
  if(!memcmp(type,"bool",4))return oma_meta_skip(o,n,1);
  if(!memcmp(type,"TEXT",4))return oma_meta_u32(d,n,o,&count) && oma_meta_skip(o,n,2*(guint64)count);
  if(!memcmp(type,"tdta",4) || !memcmp(type,"alis",4))return oma_meta_u32(d,n,o,&count) && oma_meta_skip(o,n,count);
  if(!memcmp(type,"enum",4))return oma_meta_id(d,n,o,NULL,NULL) && oma_meta_id(d,n,o,NULL,NULL);
  if(!memcmp(type,"type",4) || !memcmp(type,"GlbC",4))
    return oma_meta_u32(d,n,o,&count) && oma_meta_skip(o,n,2*(guint64)count) && oma_meta_id(d,n,o,NULL,NULL);
  return FALSE;
}

/* A descriptor; with a key, *at receives the offset of that top-level
 * 'long' value. */
static gboolean oma_meta_descriptor(const guint8 *d,gsize n,gsize *o,guint depth,const char *key,gsize *at)
{
  guint32 count=0;
  if(depth>32 || !oma_meta_u32(d,n,o,&count) || !oma_meta_skip(o,n,2*(guint64)count) ||
     !oma_meta_id(d,n,o,NULL,NULL) || !oma_meta_u32(d,n,o,&count))return FALSE;
  for(guint32 i=0;i<count;i++) {
    const guint8 *id=NULL;guint32 id_size=0;
    if(!oma_meta_id(d,n,o,&id,&id_size) || n-*o<4)return FALSE;
    const guint8 *type=d+*o;*o+=4;
    if(key && id_size==4 && !memcmp(id,key,4) && !memcmp(type,"long",4) && n-*o>=4) {*at=*o;return TRUE;}
    if(!oma_meta_value(d,n,o,type,depth))return FALSE;
  }
  return !key;
}

/* Rewrite the self IDs in one shmd block (count, then signature/key/copy
 * flag/padding/length entries). */
static void oma_psd_metadata_bind_self_id(guint8 *data,gsize size,guint32 id)
{
  gsize o=0;guint32 count=0;
  if(!oma_meta_u32(data,size,&o,&count) || count>16384)return;
  for(guint32 i=0;i<count;i++) {
    guint32 length=0;
    if(size-o<12)return;
    const guint8 *header=data+o;o+=12;
    if(!oma_meta_u32(data,size,&o,&length) || length>size-o)return;
    const char *key=!memcmp(header+4,"mlst",4) ? "LaID":!memcmp(header+4,"tmln",4) ? "LyrI":NULL;
    gsize at=0,p=4;   /* each descriptor follows its version word (16) */
    if(key && length>=4 && oma_meta_descriptor(data+o,length,&p,0,key,&at)) {
      const guint32 be=GUINT32_TO_BE(id);memcpy(data+o+at,&be,4);
    }
    o+=length;
  }
}
