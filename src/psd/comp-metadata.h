#pragma once
#include "comp-descriptor.h"
#include "comp-tags.h"

/* MetadataSettings is a count followed by signature/key/copy/padding/length
 * entries. Each length includes its descriptor padding; entries themselves
 * have no additional alignment. Unknown settings stay in the retained shmd. */
static JsonNode *
oma_comp_metadata_read(const guint8 *data,gsize size,GError **error)
{
  OmaCompReader reader={data,size,0,0,error};guint32 count=0;JsonNode *result=NULL;
  if(!data || size<4 || size>OMA_COMP_DESCRIPTOR_LIMIT) {
    oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer metadata size.");return NULL;
  }
  if(!oma_comp_read_u32(&reader,&count))return NULL;
  if(count>16384 || count>(size-4)/16) {
    oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer metadata count.");return NULL;
  }
  for(guint32 i=0;i<count;i++) {
    const guint8 *header=oma_comp_read_bytes(&reader,12);guint32 length=0;
    if(!header)goto fail;
    if(memcmp(header,"8BIM",4) && memcmp(header,"8ELE",4)) {
      oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer metadata signature.");goto fail;
    }
    if(!oma_comp_read_u32(&reader,&length))goto fail;
    const guint8 *body=oma_comp_read_bytes(&reader,length);if(!body)goto fail;
    if(!memcmp(header+4,"cmls",4)) {
      if(result) {oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Duplicate PSD layer-comp metadata.");goto fail;}
      result=oma_comp_descriptor_read(body,length,error);if(!result)goto fail;
    }
  }
  if(size-reader.position>3) {oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Trailing PSD layer metadata.");goto fail;}
  for(gsize i=reader.position;i<size;i++)if(data[i]) {
    oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Nonzero PSD layer metadata padding.");goto fail;
  }
  return result;
fail:
  g_clear_pointer(&result,json_node_free);return NULL;
}

/* Replace only cmls inside shmd. Other entries, their flags and payload bytes
 * remain verbatim. A newly generated descriptor is padded to four bytes,
 * inside its declared length's MetadataSettings records. */
static GByteArray *
oma_comp_metadata_replace(const guint8 *data,gsize size,const guint8 *descriptor,gsize length,GError **error)
{
  JsonNode *check=oma_comp_descriptor_read(descriptor,length,error);
  if(!check)return NULL;
  json_node_free(check);
  guint32 count=0;
  if(data || size) {
    GError *validation=NULL;check=oma_comp_metadata_read(data,size,&validation);
    g_clear_pointer(&check,json_node_free);
    if(validation) {g_propagate_error(error,validation);return NULL;}
    memcpy(&count,data,4);count=GUINT32_FROM_BE(count);
  }
  if((guint64)size+length+23>OMA_COMP_DESCRIPTOR_LIMIT) {
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Regenerated PSD layer metadata is too large.");return NULL;
  }
  const guint32 padded=(length+3)&~3u;const guint8 zero[3]={0};
  GByteArray *result=g_byte_array_new();guint32 be=GUINT32_TO_BE(count);
  g_byte_array_append(result,(const guint8*)&be,4);gsize position=4;gboolean replaced=FALSE;
  for(guint32 i=0;i<count;i++) {
    guint32 n;memcpy(&n,data+position+12,4);n=GUINT32_FROM_BE(n);
    if(!memcmp(data+position+4,"cmls",4)) {
      g_byte_array_append(result,data+position,12);be=GUINT32_TO_BE(padded);
      g_byte_array_append(result,(const guint8*)&be,4);g_byte_array_append(result,descriptor,length);
      g_byte_array_append(result,zero,padded-length);replaced=TRUE;
    } else g_byte_array_append(result,data+position,16+(gsize)n);
    position+=16+(gsize)n;
  }
  if(!replaced) {
    if(count==16384) {
      g_byte_array_unref(result);g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Too many PSD layer metadata entries.");return NULL;
    }
    const guint8 header[]={'8','B','I','M','c','m','l','s',1,0,0,0};
    be=GUINT32_TO_BE(count+1);memcpy(result->data,&be,4);
    g_byte_array_append(result,header,sizeof header);be=GUINT32_TO_BE(padded);
    g_byte_array_append(result,(const guint8*)&be,4);g_byte_array_append(result,descriptor,length);
    g_byte_array_append(result,zero,padded-length);
  }
  if(size>position)g_byte_array_append(result,data+position,size-position);
  return result;
}
