/* Eligibility only: inspect bounded PSD metadata, never pixel channels.
 * Large native-colour originals can defer their editable layer decode while
 * preserving the complete source. This does not validate deferred semantics. */
#pragma once
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define OMA_NATIVE_PREVIEW_MIN_FILE (512ull * 1024 * 1024)
#define OMA_NATIVE_PREVIEW_MIN_PIXELS (256ull * 1024 * 1024)
#define OMA_NATIVE_PREVIEW_METADATA_LIMIT (64ull * 1024 * 1024)
#define OMA_NATIVE_PREVIEW_READ_LIMIT (256u * 1024)

typedef struct {
  guint16 version,depth,mode,channels;
  guint32 width,height,layers,roots,root_smart;
  guint64 size,layer_pixels,merged_offset,merged_size;
} OmaPsdNativePreview;

typedef struct {FILE *file;guint64 size,read;guint operations;} OmaNativePreviewReader;
static guint16 oma_np_u16(const guint8 *p) {return ((guint16)p[0]<<8)|p[1];}
static guint32 oma_np_u32(const guint8 *p)
{return ((guint32)p[0]<<24)|((guint32)p[1]<<16)|((guint32)p[2]<<8)|p[3];}
static guint64 oma_np_u64(const guint8 *p)
{return ((guint64)oma_np_u32(p)<<32)|oma_np_u32(p+4);}
static gboolean oma_np_read(OmaNativePreviewReader *r,guint64 at,void *data,gsize n)
{
  if(r->operations++>=OMA_NATIVE_PREVIEW_READ_LIMIT || at>r->size || n>r->size-at ||
     r->read>OMA_NATIVE_PREVIEW_METADATA_LIMIT ||
     n>OMA_NATIVE_PREVIEW_METADATA_LIMIT-r->read ||
     at>G_MAXINT64 || fseeko(r->file,(goffset)at,SEEK_SET) || fread(data,1,n,r->file)!=n)return FALSE;
  r->read+=n;return TRUE;
}
static gboolean oma_np_length(OmaNativePreviewReader *r,guint64 *at,guint64 end,guint n,guint64 *length)
{
  guint8 data[8];if(*at>end || n>end-*at || !oma_np_read(r,*at,data,n))return FALSE;
  *length=n==8 ? oma_np_u64(data):oma_np_u32(data);*at+=n;
  return *length<=end-*at;
}
static gboolean oma_np_large_key(const guint8 *key)
{
  static const char keys[][5]={"LMsk","Lr16","Lr32","Layr","Mt16","Mt32","Mtrn","Alph","FMsk",
    "lnk2","lnk3","lnkE","FEid","FXid","FELS","PxSD","pths","extd","extn","cinf","artd"};
  for(guint i=0;i<G_N_ELEMENTS(keys);i++)if(!memcmp(key,keys[i],4))return TRUE;
  return FALSE;
}
static gboolean oma_np_tag(OmaNativePreviewReader *r,guint64 *at,guint64 end,guint version,
                            guint8 key[4],guint64 *data,guint64 *length)
{
  guint8 head[8];if(*at>end || end-*at<12 || !oma_np_read(r,*at,head,8) ||
      (memcmp(head,"8BIM",4) && memcmp(head,"8B64",4)) ||
      (version!=2 && !memcmp(head,"8B64",4)))return FALSE;
  memcpy(key,head+4,4);*at+=8;
  if(!oma_np_length(r,at,end,version==2 && oma_np_large_key(key) ? 8:4,length))return FALSE;
  *data=*at;return TRUE;
}
static gboolean oma_np_private(const guint8 key[4])
{return !memcmp(key,"omSi",4) || !memcmp(key,"omTc",4) || !memcmp(key,"omRw",4);}

static gboolean oma_np_layers(OmaNativePreviewReader *r,guint64 start,guint64 length,
                               OmaPsdNativePreview *out)
{
  guint8 head[34];guint64 at=start,end=start+length,channel_bytes=0;
  if(length<2 || !oma_np_read(r,at,head,2))return FALSE;
  const gint count=(gint16)oma_np_u16(head);
  if(count==G_MININT16 || !count)return FALSE;
  out->layers=ABS(count);out->roots=out->root_smart=0;out->layer_pixels=0;at+=2;
  guint nesting=0;
  for(guint i=0;i<out->layers;i++) {
    if(at>end || end-at<18 || !oma_np_read(r,at,head,18))return FALSE;
    const gint64 top=(gint32)oma_np_u32(head),left=(gint32)oma_np_u32(head+4);
    const gint64 bottom=(gint32)oma_np_u32(head+8),right=(gint32)oma_np_u32(head+12);
    const guint channels=oma_np_u16(head+16);at+=18;
    if(bottom<top || right<left || bottom-top>G_MAXINT || right-left>G_MAXINT || channels>56)return FALSE;
    const guint64 pixels=(guint64)(bottom-top)*(right-left);
    if(pixels>G_MAXUINT64-out->layer_pixels)return FALSE;
    out->layer_pixels+=pixels;
    for(guint c=0;c<channels;c++) {
      const guint n=out->version==2 ? 10:6;
      if(at>end || n>end-at || !oma_np_read(r,at,head,n))return FALSE;
      const guint64 bytes=out->version==2 ? oma_np_u64(head+2):oma_np_u32(head+2);
      if(bytes<2 || bytes>G_MAXUINT64-channel_bytes)return FALSE;
      channel_bytes+=bytes;at+=n;
    }
    if(at>end || end-at<16 || !oma_np_read(r,at,head,16) || memcmp(head,"8BIM",4))return FALSE;
    const guint64 extra=oma_np_u32(head+12);at+=16;
    if(extra>end-at)return FALSE;
    const guint64 extra_end=at+extra;guint64 bytes;
    if(!oma_np_length(r,&at,extra_end,4,&bytes))return FALSE;at+=bytes;
    if(!oma_np_length(r,&at,extra_end,4,&bytes))return FALSE;at+=bytes;
    if(at>=extra_end || !oma_np_read(r,at,head,1))return FALSE;
    bytes=(head[0]+4u)&~3u;if(bytes>extra_end-at)return FALSE;at+=bytes;
    guint section=0;gboolean smart=FALSE;
    while(extra_end-at>=12) {
      guint8 key[4];guint64 data,n;
      if(!oma_np_tag(r,&at,extra_end,out->version,key,&data,&n) || oma_np_private(key))return FALSE;
      if(!memcmp(key,"SoLd",4) || !memcmp(key,"SoLE",4) || !memcmp(key,"PlLd",4) || !memcmp(key,"plLd",4))smart=TRUE;
      if(!memcmp(key,"lsct",4) || !memcmp(key,"lsdk",4)) {
        if(n<4 || !oma_np_read(r,data,head,4))return FALSE;
        section=oma_np_u32(head);if(section>3)return FALSE;
      }
      if(!memcmp(key,"lnkD",4) || !memcmp(key,"lnk2",4) || !memcmp(key,"lnk3",4) || !memcmp(key,"lnkE",4))return FALSE;
      const guint64 padding=n&1u;if(n+padding>extra_end-data)return FALSE;
      at=data+n+padding;
    }
    /* Only zero padding may follow complete additional-info blocks. */
    while(at<extra_end) {if(!oma_np_read(r,at++,head,1) || head[0])return FALSE;}
    if(section==3)++nesting;
    else if(section==1 || section==2) {if(!nesting)return FALSE;if(!--nesting){++out->roots;out->root_smart+=smart;}}
    else if(!nesting){++out->roots;out->root_smart+=smart;}
  }
  return !nesting && channel_bytes<=end-at && end-at-channel_bytes<=3;
}

/* Only ordinary embedded files are eligible. External/alias entries need the
 * original container context and use the normal full importer instead. */
static gboolean oma_np_embedded(OmaNativePreviewReader *r,guint64 at,guint64 end)
{
  while(at<end) {
    guint8 h[16];guint64 n;
    if(!oma_np_length(r,&at,end,8,&n) || n<8 || !oma_np_read(r,at,h,8) || memcmp(h,"liFD",4))return FALSE;
    const guint64 entry_size=n,entry_end=at+n;const guint version=oma_np_u32(h+4);at+=8;
    if(version<2 || version>7 || at==entry_end || !oma_np_read(r,at,h,1))return FALSE;
    if((guint64)h[0]+1>entry_end-at)return FALSE;at+=1+h[0];
    if(!oma_np_length(r,&at,entry_end,4,&n) || n>4096 || n*2>entry_end-at)return FALSE;at+=n*2;
    if(entry_end-at<17 || !oma_np_read(r,at,h,16))return FALSE;
    const guint64 data_size=oma_np_u64(h+8);at+=16;
    if(!oma_np_read(r,at,h,1) || h[0])return FALSE;at++;
    if(data_size>entry_end-at)return FALSE;
    /* A nested layered document can resolve relative external sources on
     * its initial full import. Defer no such container-context decisions. */
    if(data_size>=4 && (!oma_np_read(r,at,h,4) || !memcmp(h,"8BPS",4)))return FALSE;
    at+=data_size;
    if(version>=5) {if(!oma_np_length(r,&at,entry_end,4,&n) || n>4096 || n*2>entry_end-at)return FALSE;at+=n*2;}
    if(version>=6) {if(entry_end-at<8)return FALSE;at+=8;}
    if(version>=7) {if(at==entry_end)return FALSE;at++;}
    if(at!=entry_end)return FALSE;
    /* Records themselves are padded to four bytes outside their size. */
    const guint64 padding=(-entry_size)&3u;if(padding>end-entry_end)return FALSE;
    at=entry_end;for(guint i=0;i<padding;i++)if(!oma_np_read(r,at++,h,1) || h[0])return FALSE;
  }
  return at==end;
}

static gboolean oma_psd_native_preview_probe(const char *path,OmaPsdNativePreview *result)
{
  OmaPsdNativePreview out={0};GStatBuf st;guint8 h[30];gboolean ok=FALSE;
  if(!path || g_lstat(path,&st) || !S_ISREG(st.st_mode) || st.st_size<0 ||
     (guint64)st.st_size<OMA_NATIVE_PREVIEW_MIN_FILE)return FALSE;
  FILE *file=g_fopen(path,"rb");if(!file)return FALSE;
  OmaNativePreviewReader r={file,(guint64)st.st_size,0,0};guint64 at=26,n,end;
  if(!oma_np_read(&r,0,h,26) || memcmp(h,"8BPS\0",5) || (h[5]!=1 && h[5]!=2) ||
     memcmp(h+6,"\0\0\0\0\0\0",6))goto done;
  out.version=h[5];out.channels=oma_np_u16(h+12);out.height=oma_np_u32(h+14);out.width=oma_np_u32(h+18);
  out.depth=oma_np_u16(h+22);out.mode=oma_np_u16(h+24);out.size=r.size;
  if((out.mode!=4 && out.mode!=9) || (out.depth!=8 && out.depth!=16) ||
     out.channels<(out.mode==4 ? 4:3) || out.channels>56 || !out.width || !out.height ||
     out.width>100000 || out.height>100000 || (guint64)out.width*out.height>268435456)goto done;
  if(!oma_np_length(&r,&at,r.size,4,&n) || n)goto done;
  if(!oma_np_length(&r,&at,r.size,4,&n))goto done;end=at+n;
  gboolean has_merged=FALSE,has_icc=FALSE;
  while(at<end) {
    if(end-at<12 || !oma_np_read(&r,at,h,7) || memcmp(h,"8BIM",4))goto done;
    const guint resource=oma_np_u16(h+4),name_size=h[6],padded=(name_size+2u)&~1u;at+=6;
    if(padded>end-at)goto done;at+=padded;
    if(!oma_np_length(&r,&at,end,4,&n))goto done;
    if(resource==4999)goto done; /* ambiguous legacy/private slot: full importer decides */
    if(resource==1057) {
      if(has_merged || n<5 || !oma_np_read(&r,at,h,5) || oma_np_u32(h)!=1 || h[4]!=1)goto done;
      has_merged=TRUE;
    }
    if(resource==1039) {
      if(has_icc)goto done;has_icc=TRUE;
      if(out.mode==4) {
        guint8 icc[40];
        if(n<132 || n>OMA_NATIVE_PREVIEW_METADATA_LIMIT || !oma_np_read(&r,at,icc,sizeof icc) ||
           oma_np_u32(icc)<132 || oma_np_u32(icc)>n || memcmp(icc+16,"CMYK",4) || memcmp(icc+36,"acsp",4))goto done;
      }
    }
    if(n+(n&1u)>end-at)goto done;at+=n+(n&1u);
  }
  /* An unprofiled CMYK preview would otherwise depend on a mutable input
   * assumption when its original source is materialized later. The codec
   * must also accept this profile before the bridge retains a lazy wrapper. */
  if(!has_merged || (out.mode==4 && !has_icc) ||
     !oma_np_length(&r,&at,r.size,out.version==2 ? 8:4,&n) || !n)goto done;
  end=at+n;out.merged_offset=end;out.merged_size=r.size-end;
  if(end>G_MAXUINT32 || out.merged_size>G_MAXUINT32 || out.merged_size<2)goto done;
  guint64 layer_length;if(!oma_np_length(&r,&at,end,out.version==2 ? 8:4,&layer_length))goto done;
  gboolean layers=FALSE;
  if(layer_length) {if(!oma_np_layers(&r,at,layer_length,&out))goto done;layers=TRUE;}at+=layer_length;
  if(at&1u)at++;
  if(at>end)goto done;
  if(end-at>=4) {if(!oma_np_length(&r,&at,end,4,&n))goto done;at+=n;}
  while(end-at>=12) {
    guint8 key[4];guint64 data;
    if(!oma_np_tag(&r,&at,end,out.version,key,&data,&n) || oma_np_private(key))goto done;
    if(!memcmp(key,"Lr16",4)) {if(out.depth!=16 || !oma_np_layers(&r,data,n,&out))goto done;layers=TRUE;}
    else if(!memcmp(key,"Lr32",4) || !memcmp(key,"Layr",4))goto done;
    else if(!memcmp(key,"lnkD",4) || !memcmp(key,"lnk2",4) || !memcmp(key,"lnk3",4) || !memcmp(key,"lnkE",4)) {
      if(!oma_np_embedded(&r,data,data+n))goto done;
    }
    if(n+((-n)&3u)>end-data)goto done;at=data+n+((-n)&3u);
  }
  while(at<end) {if(!oma_np_read(&r,at++,h,1) || h[0])goto done;}
  if(!layers || out.layer_pixels<OMA_NATIVE_PREVIEW_MIN_PIXELS || !out.roots ||
     (out.roots==1 && out.root_smart) || !oma_np_read(&r,out.merged_offset,h,2) || oma_np_u16(h)>1)goto done;
  /* Even an uncompressed composite must cover every declared plane. */
  if(!oma_np_u16(h) && (guint64)out.width*out.height*out.channels*(out.depth/8)>out.merged_size-2)goto done;
  ok=TRUE;if(result)*result=out;
 done:
  fclose(file);return ok;
}
