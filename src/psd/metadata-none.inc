/* Include after psdfile.inc. File Information policy 0 only.
 * This preserves editable document content, not whole-file anonymization.
 * No source layer/channel/embedded asset is decoded or changed. */
#pragma once
#include "file-info.h"

typedef enum {
  OMA_PSD_NONE_UNCLASSIFIED = 0,
  OMA_PSD_NONE_KEEP = 1,
  OMA_PSD_NONE_DROP = 2
} OmaPsdNoneResourceClass;

/* Published=0, refused before opening destination=-1, publication error=1.
 * The caller may use its general writer only for REFUSED. Metadata policy 1
 * must keep using that writer; a retained original is not a metadata scrubber. */
typedef enum {
  OMA_PSD_NONE_REFUSED = -1,
  OMA_PSD_NONE_PUBLISHED = 0,
  OMA_PSD_NONE_ERROR = 1
} OmaPsdNoneResult;

typedef struct {guint64 start,end;} OmaPsdNoneSkip;
#define OMA_PSD_NONE_MAX_RESOURCES 65536u

static OmaPsdNoneResourceClass
oma_psd_none_resource_class(guint16 id)
{
  /* Paths and opaque plug-in/animation content follow the existing document
   * export policy. The identified retired working resource is removed below;
   * unrelated 4999 publisher data remains ordinary document content. */
  if((id>=2000 && id<=2999) || (id>=4000 && id<=4999))return OMA_PSD_NONE_KEEP;
  if(oma_psd_file_info_resource(id))return OMA_PSD_NONE_DROP;
  switch(id) {
    /* Known image/document structures. Channel names, paths, slice URLs,
     * print settings and animation records are editable content under the
     * existing File Information policy, regardless of policy 0/1/2. */
    case 1003: /* legacy indexed table */
    case 1005: case 1006: case 1007: /* resolution/channel identity/display */
    case 1009: case 1010: case 1011: /* border/background/print flags */
    case 1012: case 1013: case 1014: /* halftoning */
    case 1015: case 1016: case 1017: /* transfer functions */
    case 1018: case 1019: /* duotone/dot range */
    case 1021: case 1022: /* EPS/quick mask */
    case 1024: case 1025: case 1026: /* active layer/path/groups */
    case 1029: case 1030: /* mode/export settings */
    case 1032: /* guides */
    case 1037: case 1038: case 1039: /* global angle/samplers/ICC */
    case 1041: case 1042: case 1043: /* ICC flag/effects/spot halftone */
    case 1044: case 1045: case 1046: case 1047: /* IDs/alpha/indexed */
    case 1049: case 1050: /* altitude/slices */
    case 1053: case 1054: /* alpha IDs/slice URL list */
    case 1057: /* version + has-real-merged flag */
    case 1062: case 1064: case 1065: /* print scale/aspect/layer comps */
    case 1066: case 1067: /* alternate duotone/spot colours */
    case 1069: case 1070: case 1071: case 1072: /* selection/HDR/print/groups */
    case 1073: case 1074: case 1075: case 1076: /* samplers/measure/timeline/UI */
    case 1077: case 1078: case 1080: /* channel display/onion skins/counts */
    case 1082: case 1083: /* print settings already retained by general export */
    case 3000: case 10000: /* document origin path/print flags */
      return OMA_PSD_NONE_KEEP;
    default:return OMA_PSD_NONE_UNCLASSIFIED;
  }
}

static OmaPsdNoneResult
document_publish_metadata_none(const char *source,const char *target,GError **error)
{
  g_auto(OmaSaveTraceSpan) total_trace=save_trace_span("publish-none.total",0);
  FILE *input=NULL;GFileOutputStream *output=NULL;
  GArray *skip=g_array_new(FALSE,FALSE,sizeof(OmaPsdNoneSkip));
  guint8 header[30],word[8];guint64 size=0,length_at=0,start=0,end=0,removed=0;
  OmaPsdNoneResult result=OMA_PSD_NONE_ERROR;guint resources=0;
  if(!source || !target || !(input=g_fopen(source,"rb")) ||
     fseeko(input,0,SEEK_END) || ftello(input)<0)goto invalid;
  size=(guint64)ftello(input);
  if(size<sizeof header || !psd_file_read(input,0,header,sizeof header) ||
     memcmp(header,"8BPS\0",5) || (header[5]!=1 && header[5]!=2) ||
     memcmp(header+6,"\0\0\0\0\0\0",6))goto invalid;
  length_at=30u+(guint64)psd_file_u32(header+26);
  if(length_at>size || size-length_at<4 || !psd_file_read(input,length_at,word,4))goto invalid;
  start=length_at+4;end=start+(guint64)psd_file_u32(word);
  if(end>size)goto invalid;
  /* Validate container bounds without interpreting native layer/channel data. */
  const guint length_bytes=header[5]==2 ? 8:4;
  if(size-end<length_bytes || !psd_file_read(input,end,word,length_bytes))goto invalid;
  const guint64 layers=length_bytes==8 ? ((guint64)psd_file_u32(word)<<32)|psd_file_u32(word+4) : psd_file_u32(word);
  if(layers>size-end-length_bytes || size-end-length_bytes-layers<2)goto invalid;
  for(guint64 at=start;at<end;) {
    guint8 block[7];
    if(resources++>=OMA_PSD_NONE_MAX_RESOURCES) {result=OMA_PSD_NONE_REFUSED;goto done;}
    if(end-at<7 || !psd_file_read(input,at,block,sizeof block) || memcmp(block,"8BIM",4))goto invalid;
    const guint name_size=block[6],padded=(name_size+2u)&~1u;
    if(end-at<6u+padded+4u)goto invalid;
    const guint64 length=at+6u+padded;
    if(!psd_file_read(input,length,word,4))goto invalid;
    const guint32 bytes=psd_file_u32(word);const guint64 data=length+4;
    if((guint64)bytes+(bytes&1u)>end-data)goto invalid;
    const guint64 next=data+(guint64)bytes+(bytes&1u);
    const guint16 id=((guint16)block[4]<<8)|block[5];
    OmaPsdNoneResourceClass action=oma_psd_none_resource_class(id);
    if(action==OMA_PSD_NONE_UNCLASSIFIED) {result=OMA_PSD_NONE_REFUSED;goto done;}
    if(id==4999 && name_size==22 && bytes>=16) {
      guint8 name[22],magic[16];
      if(!psd_file_read(input,at+7,name,sizeof name) || !psd_file_read(input,data,magic,sizeof magic))goto invalid;
      if(!memcmp(name,"OmaImage working state",22) && !memcmp(magic,"OmaImage-XCF-v1\0\0",16))action=OMA_PSD_NONE_DROP;
    }
    if(action==OMA_PSD_NONE_DROP) {
      const OmaPsdNoneSkip range={at,next};g_array_append_val(skip,range);removed+=next-at;
    }
    at=next;
  }
  /* No destination operation occurs until every resource has been classified. */
  {
    GFile *destination=g_file_new_for_path(target);
    output=g_file_replace(destination,NULL,FALSE,G_FILE_CREATE_NONE,NULL,error);g_object_unref(destination);
  }
  if(!output)goto done;
  GOutputStream *stream=G_OUTPUT_STREAM(output);
  gboolean ok=psd_file_transfer(input,0,length_at,stream,error);
  const guint32 kept=GUINT32_TO_BE((guint32)(end-start-removed));
  if(ok)ok=g_output_stream_write_all(stream,&kept,4,NULL,NULL,error);
  guint64 cursor=start;
  for(guint i=0;ok && i<skip->len;i++) {
    const OmaPsdNoneSkip range=g_array_index(skip,OmaPsdNoneSkip,i);
    ok=psd_file_transfer(input,cursor,range.start-cursor,stream,error);cursor=range.end;
  }
  if(ok)ok=psd_file_transfer(input,cursor,size-cursor,stream,error);
  {
    g_auto(OmaSaveTraceSpan) close_trace=save_trace_span("publish-none.close-output",0);
    if(ok)ok=g_output_stream_close(stream,NULL,error);
    else {
      GCancellable *cancel=g_cancellable_new();g_cancellable_cancel(cancel);
      g_output_stream_close(stream,cancel,NULL);g_object_unref(cancel);
    }
    close_trace.result=ok;
  }
  if(ok)result=OMA_PSD_NONE_PUBLISHED;
  goto done;
invalid:
  if(!error || !*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,
      "Cannot safely classify the original PSD resources. The previous file has been kept.");
done:
  if(result==OMA_PSD_NONE_ERROR && (!error || !*error))g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,
      "Could not publish the filtered layered document. The previous file has been kept.");
  g_clear_object(&output);if(input)fclose(input);g_array_unref(skip);total_trace.result=result==OMA_PSD_NONE_PUBLISHED;return result;
}
