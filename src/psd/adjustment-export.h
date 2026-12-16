/* Private hand-off from the validated detached export tree to the codec.
 * The live adjustment remains a group for rendering; its PSD identity is a
 * single adjustment leaf. This marker never admits a source document. */
#pragma once
#include <glib.h>
#include <string.h>

#define OMA_PSD_EXPORT_ADJUSTMENT_TAG "oma-psd-export-adjustment-v1"
#define OMA_PSD_EXPORT_ADJUSTMENTS_TAG "oma-psd-export-adjustments-v1"

/* Adjustments without an editable writer, saved as the original record
 * while unchanged since import. */
static const char *const oma_psd_adjustment_retained_keys[]={
  "hue2","hue ","expA","mixr","phfl","nvrt","post","thrs","selc",
  "grdm","clrL","vibA","blwh"};

static inline const char *
oma_psd_adjustment_retained_key(const guint8 *key)
{
  for(guint i=0;i<G_N_ELEMENTS(oma_psd_adjustment_retained_keys);i++)
    if(!memcmp(key,oma_psd_adjustment_retained_keys[i],4))return oma_psd_adjustment_retained_keys[i];
  return NULL;
}

static inline const char *
oma_psd_adjustment_marker_kind(const void *data,gsize size)
{
  static const guint8 version[]={0,0,0,1};
  if(!data || size!=8 || memcmp(data,version,4))return NULL;
  const guint8 *p=data;
  if(!memcmp(p+4,"levl",4))return "levl";
  if(!memcmp(p+4,"brit",4))return "brit";
  if(!memcmp(p+4,"blnc",4))return "blnc";
  if(!memcmp(p+4,"curv",4))return "curv";
  return oma_psd_adjustment_retained_key(p+4);
}

/* The engine already validated each record's semantics. At this boundary
 * require a complete resource stream and exactly the marked adjustment.
 * A malformed marker or missing record must never silently expose helpers. */
static inline gboolean
oma_psd_adjustment_resources_match(const guint8 *data,gsize size,const char *kind)
{
  if(!data || !size || !kind)return FALSE;
  guint levels=0,bc=0,cb=0,curves=0,cged=0,retained=0;
  for(gsize pos=0;pos<size;) {
    if(size-pos<12 || memcmp(data+pos,"8BIM",4))return FALSE;
    guint32 length;memcpy(&length,data+pos+8,4);length=GUINT32_FROM_BE(length);
    guint64 total=12+(guint64)length+(length&1);
    if(total>size-pos)return FALSE;
    const guint8 *key=data+pos+4;
    if(!memcmp(key,"levl",4))levels++;
    if(!memcmp(key,"brit",4))bc++;
    if(!memcmp(key,"blnc",4))cb++;
    if(!memcmp(key,"curv",4))curves++;
    if(!memcmp(key,"CgEd",4))cged++;
    /* These would give a second public content identity to the group. */
    static const char *foreign[]={"TySh","SoLd","SoLE","SoCo","GdFl","PtFl",
      "hue2","hue ","expA","vibA","blwh","mixr","grdm",
      "phfl","selc","clrL","nvrt","post","thrs","lsct","lsdk","artb"};
    if(!memcmp(key,kind,4) && oma_psd_adjustment_retained_key(key)) {retained++;pos+=(gsize)total;continue;}
    for(guint i=0;i<G_N_ELEMENTS(foreign);i++)if(!memcmp(key,foreign[i],4))return FALSE;
    pos+=(gsize)total;
  }
  if(!strcmp(kind,"levl"))return levels==1 && bc==0 && cb==0 && curves==0 && cged==0;
  if(!strcmp(kind,"brit"))return levels==0 && bc==1 && cb==0 && curves==0 && cged<=1;
  if(!strcmp(kind,"blnc"))return levels==0 && bc==0 && cb==1 && curves==0 && cged==0;
  if(!strcmp(kind,"curv"))return levels==0 && bc==0 && cb==0 && curves==1 && cged==0;
  if(oma_psd_adjustment_retained_key((const guint8 *)kind))
    return levels==0 && bc==0 && cb==0 && curves==0 && cged==0 && retained==1;
  return FALSE;
}
