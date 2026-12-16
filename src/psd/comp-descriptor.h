/* Bounded ActionDescriptor reader for document/layer comp metadata. The JSON
 * shape matches the existing native writer. Unsupported types are explicit;
 * callers retain the original record instead of accepting a partial model. */
#pragma once
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

#define OMA_COMP_DESCRIPTOR_LIMIT (64u * 1024u * 1024u)

typedef struct {
  const guint8 *data;
  gsize size, position;
  guint values;
  GError **error;
} OmaCompReader;

static gboolean
oma_comp_read_error(OmaCompReader *r,GIOErrorEnum code,const char *message)
{
  if(r->error && !*r->error)g_set_error_literal(r->error,G_IO_ERROR,code,message);
  return FALSE;
}

static const guint8 *
oma_comp_read_bytes(OmaCompReader *r,gsize count)
{
  if(count>r->size-r->position) {
    oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Truncated PSD layer-comp descriptor.");return NULL;
  }
  const guint8 *p=r->data+r->position;r->position+=count;return p;
}

static gboolean oma_comp_read_u32(OmaCompReader *r,guint32 *value)
{
  const guint8 *p=oma_comp_read_bytes(r,4);if(!p)return FALSE;
  memcpy(value,p,4);*value=GUINT32_FROM_BE(*value);return TRUE;
}

static gchar *oma_comp_read_text(OmaCompReader *r)
{
  guint32 count=0;if(!oma_comp_read_u32(r,&count))return NULL;
  if(count>2u*1024u*1024u || count>(r->size-r->position)/2) {
    oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp text length.");return NULL;
  }
  const guint8 *p=oma_comp_read_bytes(r,(gsize)count*2);if(!p)return NULL;
  gunichar2 *text=g_new(gunichar2,(gsize)count+1);
  for(guint32 i=0;i<count;i++)text[i]=((guint16)p[i*2]<<8)|p[i*2+1];
  if(count && !text[count-1])count--;
  for(guint32 i=0;i<count;i++)if(!text[i]) {
    g_free(text);oma_comp_read_error(r,G_IO_ERROR_NOT_SUPPORTED,"Embedded NUL in PSD layer-comp text.");return NULL;
  }
  text[count]=0;
  gchar *utf8=g_utf16_to_utf8(text,count,NULL,NULL,NULL);g_free(text);
  if(!utf8)oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp Unicode text.");
  return utf8;
}

static gboolean
oma_comp_read_id(OmaCompReader *r,JsonObject *object,const char *member)
{
  guint32 count=0;if(!oma_comp_read_u32(r,&count))return FALSE;
  const gboolean string_id=count!=0;if(!count)count=4;
  if(count>4096)return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"PSD layer-comp identifier is too long.");
  const guint8 *p=oma_comp_read_bytes(r,count);if(!p)return FALSE;
  if(memchr(p,0,count) || !g_utf8_validate((const char*)p,count,NULL))
    return oma_comp_read_error(r,G_IO_ERROR_NOT_SUPPORTED,"Unsupported PSD layer-comp identifier.");
  gchar *id=g_strndup((const char*)p,count),*kind=g_strconcat(member,"-is-string",NULL);
  json_object_set_string_member(object,member,id);json_object_set_boolean_member(object,kind,string_id);
  g_free(id);g_free(kind);return TRUE;
}

static gboolean oma_comp_read_descriptor(OmaCompReader *,JsonObject *,guint);

static gboolean
oma_comp_read_value(OmaCompReader *r,JsonObject *object,guint depth)
{
  if(depth>32 || ++r->values>131072)
    return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"PSD layer-comp descriptor exceeds its nesting or value limit.");
  const guint8 *p=oma_comp_read_bytes(r,4);if(!p)return FALSE;
  char type[5];memcpy(type,p,4);type[4]=0;
  if(memchr(type,0,4) || !g_utf8_validate(type,4,NULL))
    return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp value type.");
  json_object_set_string_member(object,"type",type);
  if(!strcmp(type,"Objc") || !strcmp(type,"GlbO"))return oma_comp_read_descriptor(r,object,depth+1);
  if(!strcmp(type,"VlLs")) {
    guint32 count=0;if(!oma_comp_read_u32(r,&count))return FALSE;
    if(count>16384 || count>(r->size-r->position)/4)
      return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp list length.");
    JsonArray *list=json_array_new();json_object_set_array_member(object,"list",list);
    for(guint32 i=0;i<count;i++) {
      JsonObject *value=json_object_new();
      if(!oma_comp_read_value(r,value,depth+1)) {json_object_unref(value);return FALSE;}
      json_array_add_object_element(list,value);
    }
    return TRUE;
  }
  if(!strcmp(type,"TEXT")) {
    gchar *text=oma_comp_read_text(r);if(!text)return FALSE;
    json_object_set_string_member(object,"value",text);g_free(text);return TRUE;
  }
  if(!strcmp(type,"long")) {
    guint32 value=0;if(!oma_comp_read_u32(r,&value))return FALSE;
    json_object_set_int_member(object,"value",(gint32)value);return TRUE;
  }
  if(!strcmp(type,"bool")) {
    p=oma_comp_read_bytes(r,1);if(!p)return FALSE;
    if(*p>1)return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp Boolean.");
    json_object_set_boolean_member(object,"value",*p!=0);return TRUE;
  }
  if(!strcmp(type,"doub") || !strcmp(type,"UntF")) {
    if(!strcmp(type,"UntF")) {
      p=oma_comp_read_bytes(r,4);if(!p)return FALSE;
      if(memchr(p,0,4) || !g_utf8_validate((const char*)p,4,NULL))
        return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp unit.");
      char unit[5];memcpy(unit,p,4);unit[4]=0;json_object_set_string_member(object,"float_name",unit);
    }
    p=oma_comp_read_bytes(r,8);if(!p)return FALSE;
    guint64 bits;double value;memcpy(&bits,p,8);bits=GUINT64_FROM_BE(bits);memcpy(&value,&bits,8);
    if(!isfinite(value))return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Non-finite PSD layer-comp value.");
    json_object_set_double_member(object,"value",value);return TRUE;
  }
  if(!strcmp(type,"enum"))return oma_comp_read_id(r,object,"enum_name") && oma_comp_read_id(r,object,"value");
  return oma_comp_read_error(r,G_IO_ERROR_NOT_SUPPORTED,"Unsupported PSD layer-comp descriptor type.");
}

static gboolean
oma_comp_read_descriptor(OmaCompReader *r,JsonObject *object,guint depth)
{
  if(depth>32)return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"PSD layer-comp descriptor is too deeply nested.");
  gchar *name=oma_comp_read_text(r);if(!name)return FALSE;
  json_object_set_string_member(object,"name",name);g_free(name);
  if(!oma_comp_read_id(r,object,"classID"))return FALSE;
  guint32 count=0;if(!oma_comp_read_u32(r,&count))return FALSE;
  if(count>4096 || count>(r->size-r->position)/12)
    return oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp field count.");
  JsonArray *fields=json_array_new();json_object_set_array_member(object,"descriptor",fields);
  GHashTable *keys=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
  gboolean ok=TRUE;
  for(guint32 i=0;i<count && ok;i++) {
    JsonObject *field=json_object_new();
    ok=oma_comp_read_id(r,field,"key");
    if(ok) {
      const char *key=json_object_get_string_member(field,"key");
      if(g_hash_table_contains(keys,key))ok=oma_comp_read_error(r,G_IO_ERROR_INVALID_DATA,"Duplicate PSD layer-comp descriptor field.");
      else g_hash_table_add(keys,g_strdup(key));
    }
    if(ok)ok=oma_comp_read_value(r,field,depth+1);
    if(ok)json_array_add_object_element(fields,field);else json_object_unref(field);
  }
  g_hash_table_unref(keys);return ok;
}

/* Version16 followed by a descriptor, with at most three zero padding bytes.
 * Never publish a partially decoded object or mutate the input record. */
static JsonNode *
oma_comp_descriptor_read(const guint8 *data,gsize size,GError **error)
{
  OmaCompReader reader={data,size,0,0,error};
  if(!data || size<16 || size>OMA_COMP_DESCRIPTOR_LIMIT) {
    oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Invalid PSD layer-comp descriptor size.");return NULL;
  }
  guint32 version=0;
  if(!oma_comp_read_u32(&reader,&version) || version!=16) {
    oma_comp_read_error(&reader,G_IO_ERROR_NOT_SUPPORTED,"Unsupported PSD layer-comp descriptor version.");return NULL;
  }
  JsonObject *object=json_object_new();gboolean ok=oma_comp_read_descriptor(&reader,object,0);
  if(ok && size-reader.position>3)ok=oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Trailing PSD layer-comp descriptor data.");
  for(gsize i=reader.position;ok && i<size;i++)
    if(data[i])ok=oma_comp_read_error(&reader,G_IO_ERROR_INVALID_DATA,"Nonzero PSD layer-comp padding.");
  if(!ok) {json_object_unref(object);return NULL;}
  JsonNode *node=json_node_new(JSON_NODE_OBJECT);json_node_take_object(node,object);return node;
}
