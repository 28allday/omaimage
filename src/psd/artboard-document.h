/* Global artd is document behaviour, distinct from each board's artb rectangle.
 * Keep unknown fields and original spelling/padding. Count updates and explicit
 * canvas rebasing patch only their checked numeric fields. */
#pragma once
#include "comp-descriptor.h"

#define OMA_ARTBOARD_DOCUMENT_TAG "oma-psd-artboard-document-v1"
#define OMA_ARTBOARD_DOCUMENT_LIMIT (1024u * 1024u)

static GBytes *
oma_artboard_document_record(const guint8 *data,gsize size,gint64 boards,GError **error)
{
  if(size>OMA_ARTBOARD_DOCUMENT_LIMIT || boards < -1 || boards>G_MAXINT32) {
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid artboard document size or count.");return NULL;
  }
  JsonNode *checked=oma_comp_descriptor_read(data,size,error);
  if(!checked)return NULL;
  json_node_free(checked);
  OmaCompReader reader={data,size,4,0,error};
  JsonObject *header=json_object_new();gchar *name=oma_comp_read_text(&reader);guint32 count=0;
  gboolean ok=name && oma_comp_read_id(&reader,header,"classID") && oma_comp_read_u32(&reader,&count);
  g_free(name);json_object_unref(header);
  gsize position=0;gint64 original=-1;
  for(guint i=0;ok && i<count;i++) {
    JsonObject *field=json_object_new();ok=oma_comp_read_id(&reader,field,"key");
    const gsize value=reader.position+4;
    if(ok)ok=oma_comp_read_value(&reader,field,1);
    if(ok && !strcmp(json_object_get_string_member(field,"key"),"Cnt ")) {
      ok=!position && !strcmp(json_object_get_string_member(field,"type"),"long");
      if(ok) {original=json_object_get_int_member(field,"value");position=value;ok=original>=0;}
    }
    json_object_unref(field);
  }
  if(!ok || !position) {
    if(!error || !*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid artboard document count field.");
    return NULL;
  }
  if(boards<0 || boards==original)return g_bytes_new(data,size);
  guint8 *copy=g_memdup2(data,size);guint32 value=GUINT32_TO_BE((guint32)boards);
  memcpy(copy+position,&value,4);return g_bytes_new_take(copy,size);
}

/* Canvas rebasing translates both saved coordinate frames. Preserve every
 * other byte, including descriptor identifiers and unknown supported fields. */
static GBytes *
oma_artboard_document_translate(const guint8 *data,gsize size,gint dx,gint dy,GError **error)
{
  GBytes *validated=oma_artboard_document_record(data,size,-1,error);
  if(!validated)return NULL;
  g_bytes_unref(validated);
  OmaCompReader reader={data,size,4,0,error};
  JsonObject *header=json_object_new();gchar *name=oma_comp_read_text(&reader);guint32 count=0;
  gboolean ok=name && oma_comp_read_id(&reader,header,"classID") && oma_comp_read_u32(&reader,&count);
  g_free(name);json_object_unref(header);
  gsize positions[2][2]={{0}};double values[2][2]={{0}};
  const char *objects[]={"autoExpandOffset","origin"},*axes[]={"Hrzn","Vrtc"};
  const gint steps[]={dx,dy};
  for(guint i=0;ok && i<count;i++) {
    JsonObject *field=json_object_new();ok=oma_comp_read_id(&reader,field,"key");
    const gsize start=reader.position;
    if(ok)ok=oma_comp_read_value(&reader,field,1);
    for(guint object=0;ok && object<2;object++)if(!strcmp(json_object_get_string_member(field,"key"),objects[object])) {
      ok=!strcmp(json_object_get_string_member(field,"type"),"Objc");
      OmaCompReader point={data,size,start+4,0,error};
      JsonObject *h=json_object_new();gchar *n=ok?oma_comp_read_text(&point):NULL;guint32 fields=0;
      ok=ok && n && oma_comp_read_id(&point,h,"classID") && oma_comp_read_u32(&point,&fields);
      g_free(n);json_object_unref(h);
      for(guint j=0;ok && j<fields;j++) {
        JsonObject *value=json_object_new();ok=oma_comp_read_id(&point,value,"key");
        const gsize offset=point.position+4;
        if(ok)ok=oma_comp_read_value(&point,value,2);
        for(guint axis=0;ok && axis<2;axis++)if(!strcmp(json_object_get_string_member(value,"key"),axes[axis])) {
          ok=!positions[object][axis] && !strcmp(json_object_get_string_member(value,"type"),"doub") &&
             offset<=size && size-offset>=8;
          if(ok) {
            values[object][axis]=json_object_get_double_member(value,"value")+steps[axis];
            positions[object][axis]=offset;
            ok=isfinite(values[object][axis]) && fabs(values[object][axis])<=G_MAXINT32;
          }
        }
        json_object_unref(value);
      }
    }
    json_object_unref(field);
  }
  for(guint object=0;object<2;object++)for(guint axis=0;axis<2;axis++)ok=ok && positions[object][axis];
  if(!ok) {
    if(!error || !*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid artboard document coordinate frame.");
    return NULL;
  }
  if(!dx && !dy)return g_bytes_new(data,size);
  guint8 *copy=g_memdup2(data,size);
  for(guint object=0;object<2;object++)for(guint axis=0;axis<2;axis++) {
    guint64 bits;memcpy(&bits,&values[object][axis],8);bits=GUINT64_TO_BE(bits);
    memcpy(copy+positions[object][axis],&bits,8);
  }
  return g_bytes_new_take(copy,size);
}
