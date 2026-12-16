/* Immutable comp definitions, shared by native recall and PSD regeneration.
 * Inputs and returned descriptor fields are read-only. Inheritance creates new
 * descriptor containers, so later rows never alter an earlier comp's state. */
#pragma once
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

typedef struct {
  guint32 id, captured;
  const char *name, *comment;
  JsonObject *descriptor;                 /* borrowed from document->root */
} OmaCompInfo;

typedef struct {
  JsonObject *root;
  GArray *comps;
  gint64 last_applied;
} OmaCompDocument;

typedef struct {
  JsonObject *root;
  guint32 layer_id;
  GHashTable *states;                       /* comp ID -> complete descriptor */
} OmaCompLayer;

typedef struct {
  gboolean visible;
  double offset_x, offset_y, opacity, fill;
  const char *mode;
  JsonObject *effects, *blend_options, *descriptor; /* borrowed */
  JsonObject *image_mask;                   /* NULL when all mask state is implicit */
  gboolean mask_enabled, mask_linked;
  gboolean mask_global;                    /* layer mask hides the finished effects */
  double mask_x, mask_y;
} OmaCompSettings;

static gboolean oma_comp_model_error(GError **error,const char *message)
{
  if(error && !*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,message);
  return FALSE;
}

static JsonNode *oma_comp_member(JsonObject *object,const char *key)
{return object && json_object_has_member(object,key) ? json_object_get_member(object,key) : NULL;}

static const char *oma_comp_string(JsonObject *object,const char *key)
{
  JsonNode *node=oma_comp_member(object,key);
  return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node)==G_TYPE_STRING ? json_node_get_string(node) : NULL;
}

static JsonArray *oma_comp_array(JsonObject *object,const char *key)
{
  JsonNode *node=oma_comp_member(object,key);return node && JSON_NODE_HOLDS_ARRAY(node) ? json_node_get_array(node) : NULL;
}

static JsonObject *oma_comp_object_at(JsonArray *array,guint index)
{
  if(!array || index>=json_array_get_length(array))return NULL;
  JsonNode *node=json_array_get_element(array,index);return node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
}

static JsonArray *oma_comp_fields(JsonObject *object)
{
  JsonArray *fields=oma_comp_array(object,"descriptor");
  return oma_comp_string(object,"classID") && fields && json_array_get_length(fields)<=4096 ? fields : NULL;
}

static JsonObject *oma_comp_field(JsonObject *object,const char *key)
{
  JsonArray *fields=oma_comp_fields(object);JsonObject *found=NULL;
  for(guint i=0;fields && i<json_array_get_length(fields);i++) {
    JsonObject *field=oma_comp_object_at(fields,i);const char *name=oma_comp_string(field,"key");
    if(!name)return NULL;
    if(!strcmp(name,key)) {if(found)return NULL;found=field;}
  }
  return found;
}

static gboolean oma_comp_integer(JsonObject *field,gint64 *value)
{
  JsonNode *node=oma_comp_member(field,"value");
  if(g_strcmp0(oma_comp_string(field,"type"),"long") || !node || !JSON_NODE_HOLDS_VALUE(node) ||
     json_node_get_value_type(node)!=G_TYPE_INT64)return FALSE;
  const gint64 number=json_node_get_int(node);if(number<G_MININT32 || number>G_MAXINT32)return FALSE;
  *value=number;return TRUE;
}

static gboolean oma_comp_number(JsonObject *field,double *value)
{
  JsonNode *node=oma_comp_member(field,"value");const char *type=oma_comp_string(field,"type");
  if(!node || !JSON_NODE_HOLDS_VALUE(node) || !type ||
     (strcmp(type,"long") && strcmp(type,"doub") && strcmp(type,"UntF")))return FALSE;
  GType kind=json_node_get_value_type(node);if(kind!=G_TYPE_INT64 && kind!=G_TYPE_DOUBLE)return FALSE;
  *value=json_node_get_double(node);return isfinite(*value);
}

static gboolean oma_comp_boolean(JsonObject *field,gboolean *value)
{
  JsonNode *node=oma_comp_member(field,"value");
  if(g_strcmp0(oma_comp_string(field,"type"),"bool") || !node || !JSON_NODE_HOLDS_VALUE(node) ||
     json_node_get_value_type(node)!=G_TYPE_BOOLEAN)return FALSE;
  *value=json_node_get_boolean(node);return TRUE;
}

static void oma_comp_document_free(OmaCompDocument *document)
{
  if(!document)return;
  g_clear_pointer(&document->root,json_object_unref);g_clear_pointer(&document->comps,g_array_unref);g_free(document);
}

static OmaCompDocument *oma_comp_document_read(JsonObject *root,GError **error)
{
  JsonObject *list=oma_comp_field(root,"list");JsonArray *rows=oma_comp_array(list,"list");
  if(g_strcmp0(oma_comp_string(list,"type"),"VlLs") || !rows || json_array_get_length(rows)>4096) {
    oma_comp_model_error(error,"Invalid layered document comp list.");return NULL;
  }
  OmaCompDocument *document=g_new0(OmaCompDocument,1);document->root=json_object_ref(root);
  document->comps=g_array_new(FALSE,FALSE,sizeof(OmaCompInfo));document->last_applied=-1;
  GHashTable *ids=g_hash_table_new(g_direct_hash,g_direct_equal);gboolean ok=TRUE;
  for(guint i=0;i<json_array_get_length(rows) && ok;i++) {
    JsonObject *row=oma_comp_object_at(rows,i),*name=oma_comp_field(row,"Nm  "),*comment=oma_comp_field(row,"comment");
    gint64 id=0,flags=0;
    ok=!g_strcmp0(oma_comp_string(row,"type"),"Objc") &&
       oma_comp_integer(oma_comp_field(row,"compID"),&id) && id!=0 &&
       oma_comp_integer(oma_comp_field(row,"capturedInfo"),&flags) &&
       !g_strcmp0(oma_comp_string(name,"type"),"TEXT") && oma_comp_string(name,"value") &&
       (!comment || (!g_strcmp0(oma_comp_string(comment,"type"),"TEXT") && oma_comp_string(comment,"value")));
    if(!ok || g_hash_table_contains(ids,GUINT_TO_POINTER((guint32)id))) {ok=FALSE;break;}
    g_hash_table_add(ids,GUINT_TO_POINTER((guint32)id));
    OmaCompInfo info={(guint32)id,(guint32)flags,oma_comp_string(name,"value"),
                      comment ? oma_comp_string(comment,"value") : "",row};
    g_array_append_val(document->comps,info);
  }
  JsonObject *last=oma_comp_field(root,"lastAppliedComp");
  if(last) {
    gint64 id=0;
    if(!oma_comp_integer(last,&id))ok=FALSE;
    else document->last_applied=(guint32)id;
  }
  g_hash_table_unref(ids);
  if(!ok) {oma_comp_model_error(error,"Invalid or duplicate PSD comp identity or properties.");oma_comp_document_free(document);return NULL;}
  return document;
}

/* New containers, shared immutable values. Do not use this helper to prepare
 * a mutable effect application; make a deep copy at that boundary. */
static JsonObject *oma_comp_descriptor_shell(JsonObject *source)
{
  JsonObject *copy=json_object_new();GList *members=json_object_get_members(source);
  for(GList *it=members;it;it=it->next)
    if(strcmp(it->data,"descriptor"))json_object_set_member(copy,it->data,json_node_copy(json_object_get_member(source,it->data)));
  g_list_free(members);return copy;
}

static gboolean
oma_comp_merge_fields(JsonObject *source,GHashTable *values,GPtrArray *order,GError **error)
{
  JsonArray *fields=oma_comp_fields(source);if(!fields)return oma_comp_model_error(error,"Invalid PSD comp settings descriptor.");
  GHashTable *seen=g_hash_table_new(g_str_hash,g_str_equal);gboolean ok=TRUE;
  for(guint i=0;i<json_array_get_length(fields) && ok;i++) {
    JsonObject *field=oma_comp_object_at(fields,i);const char *key=oma_comp_string(field,"key");
    if(!key || !*key || !oma_comp_string(field,"type") || g_hash_table_contains(seen,key)) {ok=FALSE;break;}
    g_hash_table_add(seen,(gpointer)key);
    if(!g_hash_table_contains(values,key))g_ptr_array_add(order,g_strdup(key));
    g_hash_table_replace(values,g_strdup(key),json_object_ref(field));
  }
  g_hash_table_unref(seen);
  return ok || oma_comp_model_error(error,"Invalid or duplicate PSD comp setting.");
}

static JsonObject *oma_comp_merge_object(JsonObject *before,JsonObject *after,GError **error)
{
  if(g_strcmp0(oma_comp_string(after,"type"),"Objc")) {
    oma_comp_model_error(error,"Invalid PSD comp nested settings.");return NULL;
  }
  GHashTable *values=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,(GDestroyNotify)json_object_unref);
  GPtrArray *order=g_ptr_array_new_with_free_func(g_free);JsonObject *result=NULL;
  if(oma_comp_merge_fields(before,values,order,error) && oma_comp_merge_fields(after,values,order,error)) {
    result=oma_comp_descriptor_shell(after);JsonArray *fields=json_array_new();
    for(guint i=0;i<order->len;i++)json_array_add_object_element(fields,json_object_ref(g_hash_table_lookup(values,g_ptr_array_index(order,i))));
    json_object_set_array_member(result,"descriptor",fields);
  }
  g_ptr_array_unref(order);g_hash_table_unref(values);return result;
}

static void oma_comp_layer_free(OmaCompLayer *layer)
{
  if(!layer)return;
  g_clear_pointer(&layer->root,json_object_unref);g_clear_pointer(&layer->states,g_hash_table_unref);g_free(layer);
}

static JsonObject *oma_comp_default_mask(void)
{
  static const char mask_defaults[]=
    "{\"key\":\"imageMask\",\"key-is-string\":true,\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":["
    "{\"key\":\"enab\",\"type\":\"bool\",\"value\":true},"
    "{\"key\":\"Lnkd\",\"type\":\"bool\",\"value\":true},"
    "{\"key\":\"Ofst\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":["
      "{\"key\":\"Hrzn\",\"type\":\"long\",\"value\":0},{\"key\":\"Vrtc\",\"type\":\"long\",\"value\":0}]}]}";
  JsonNode *node=json_from_string(mask_defaults,NULL);
  JsonObject *mask=json_object_ref(json_node_get_object(node));json_node_free(node);return mask;
}

static OmaCompLayer *oma_comp_layer_read(JsonObject *root,GError **error)
{
  gint64 id=0;JsonObject *settings=oma_comp_field(root,"layerSettings");JsonArray *rows=oma_comp_array(settings,"list");
  if(!oma_comp_integer(oma_comp_field(root,"LyrI"),&id) || !id ||
     g_strcmp0(oma_comp_string(settings,"type"),"VlLs") || !rows || json_array_get_length(rows)>16384) {
    oma_comp_model_error(error,"Invalid PSD layer comp identity or settings list.");return NULL;
  }
  static const char defaults[]=
    "{\"classID\":\"null\",\"descriptor\":["
    "{\"key\":\"enab\",\"type\":\"bool\",\"value\":true},"
    "{\"key\":\"Ofst\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":["
      "{\"key\":\"Hrzn\",\"type\":\"long\",\"value\":0},{\"key\":\"Vrtc\",\"type\":\"long\",\"value\":0}]},"
    "{\"key\":\"blendOptions\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":["
      "{\"key\":\"Opct\",\"type\":\"UntF\",\"float_name\":\"#Prc\",\"value\":100},"
      "{\"key\":\"fillOpacity\",\"type\":\"UntF\",\"float_name\":\"#Prc\",\"value\":100},"
      "{\"key\":\"layerMaskAsGlobalMask\",\"key-is-string\":true,\"type\":\"bool\",\"value\":false},"
      "{\"key\":\"Md  \",\"type\":\"enum\",\"enum_name\":\"BlnM\",\"value\":\"normal\"}]},"
    "{\"key\":\"Lefx\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":[]}]}";
  JsonNode *base=json_from_string(defaults,NULL);
  /* imageMask is sparse independently of the paint Ofst. Its initial state
   * is enabled/linked at zero offset. Materialize that state on every row of
   * a masked descriptor, including rows before the first explicit imageMask,
   * so New/Update/Delete cannot make an earlier state inherit a later mask.
   * Do not add imageMask to ordinary layers with no mask settings. */
  for(guint i=0;base && i<json_array_get_length(rows);i++) {
    if(oma_comp_field(oma_comp_object_at(rows,i),"imageMask")) {
      json_array_add_object_element(oma_comp_fields(json_node_get_object(base)),oma_comp_default_mask());break;
    }
  }
  OmaCompLayer *layer=g_new0(OmaCompLayer,1);layer->root=json_object_ref(root);layer->layer_id=(guint32)id;
  layer->states=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,(GDestroyNotify)json_object_unref);
  GHashTable *carry=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,(GDestroyNotify)json_object_unref);
  GPtrArray *order=g_ptr_array_new_with_free_func(g_free);
  gboolean ok=base && oma_comp_merge_fields(json_node_get_object(base),carry,order,error);
  for(guint i=0;i<json_array_get_length(rows) && ok;i++) {
    JsonObject *row=oma_comp_object_at(rows,i),*ids=oma_comp_field(row,"compList");JsonArray *comp_ids=oma_comp_array(ids,"list");
    JsonArray *fields=oma_comp_fields(row);
    if(g_strcmp0(oma_comp_string(row,"type"),"Objc") || !fields ||
       g_strcmp0(oma_comp_string(ids,"type"),"VlLs") || !comp_ids ||
       !json_array_get_length(comp_ids) || json_array_get_length(comp_ids)>16384) {ok=FALSE;break;}
    GHashTable *seen=g_hash_table_new(g_str_hash,g_str_equal);
    for(guint j=0;j<json_array_get_length(fields) && ok;j++) {
      JsonObject *field=oma_comp_object_at(fields,j);const char *key=oma_comp_string(field,"key");
      if(!key || !*key || !oma_comp_string(field,"type") || g_hash_table_contains(seen,key)) {ok=FALSE;break;}
      g_hash_table_add(seen,(gpointer)key);
      if(!strcmp(key,"compList"))continue;
      JsonObject *value=(!strcmp(key,"blendOptions") || !strcmp(key,"imageMask")) ?
        oma_comp_merge_object(g_hash_table_lookup(carry,key),field,error) : json_object_ref(field);
      if(!value) {ok=FALSE;break;}
      if(!g_hash_table_contains(carry,key))g_ptr_array_add(order,g_strdup(key));
      g_hash_table_replace(carry,g_strdup(key),value);
    }
    g_hash_table_unref(seen);if(!ok)break;
    JsonObject *state=oma_comp_descriptor_shell(row);JsonArray *all=json_array_new();
    for(guint j=0;j<order->len;j++)json_array_add_object_element(all,json_object_ref(g_hash_table_lookup(carry,g_ptr_array_index(order,j))));
    json_array_add_object_element(all,json_object_ref(ids));json_object_set_array_member(state,"descriptor",all);
    for(guint j=0;j<json_array_get_length(comp_ids) && ok;j++) {
      gint64 comp_id=0;
      if(!oma_comp_integer(oma_comp_object_at(comp_ids,j),&comp_id) ||
         g_hash_table_contains(layer->states,GUINT_TO_POINTER((guint32)comp_id)) || g_hash_table_size(layer->states)>=16384) {ok=FALSE;break;}
      g_hash_table_insert(layer->states,GUINT_TO_POINTER((guint32)comp_id),json_object_ref(state));
    }
    json_object_unref(state);
  }
  g_clear_pointer(&base,json_node_free);g_ptr_array_unref(order);g_hash_table_unref(carry);
  if(!ok) {oma_comp_model_error(error,"Invalid or duplicate PSD per-layer comp settings.");oma_comp_layer_free(layer);return NULL;}
  return layer;
}

/* Querying a missing comp is explicit. Late/deleted-layer semantics must be
 * handled by the native action, not guessed as a default visible layer. */
static gboolean
oma_comp_layer_settings(OmaCompLayer *layer,guint32 comp_id,OmaCompSettings *settings,GError **error)
{
  JsonObject *state=layer ? g_hash_table_lookup(layer->states,GUINT_TO_POINTER(comp_id)) : NULL;
  if(!state)return oma_comp_model_error(error,"This layer has no settings for the requested comp.");
  OmaCompSettings out={0};out.descriptor=state;
  out.mask_enabled=out.mask_linked=TRUE;
  out.image_mask=oma_comp_field(state,"imageMask");
  if(out.image_mask) {
    JsonObject *position=oma_comp_field(out.image_mask,"Ofst");
    if(g_strcmp0(oma_comp_string(out.image_mask,"type"),"Objc") ||
       !oma_comp_boolean(oma_comp_field(out.image_mask,"enab"),&out.mask_enabled) ||
       !oma_comp_boolean(oma_comp_field(out.image_mask,"Lnkd"),&out.mask_linked) ||
       g_strcmp0(oma_comp_string(position,"type"),"Objc") ||
       !oma_comp_number(oma_comp_field(position,"Hrzn"),&out.mask_x) ||
       !oma_comp_number(oma_comp_field(position,"Vrtc"),&out.mask_y) ||
       out.mask_x<G_MININT32 || out.mask_x>G_MAXINT32 || out.mask_y<G_MININT32 || out.mask_y>G_MAXINT32)
      return oma_comp_model_error(error,"Invalid PSD comp mask state.");
  }
  JsonObject *offset=oma_comp_field(state,"Ofst");out.blend_options=oma_comp_field(state,"blendOptions");
  out.effects=oma_comp_field(state,"Lefx");JsonObject *mode=oma_comp_field(out.blend_options,"Md  ");
  gboolean ok=oma_comp_boolean(oma_comp_field(state,"enab"),&out.visible) &&
    !g_strcmp0(oma_comp_string(offset,"type"),"Objc") &&
    oma_comp_number(oma_comp_field(offset,"Hrzn"),&out.offset_x) &&
    oma_comp_number(oma_comp_field(offset,"Vrtc"),&out.offset_y) &&
    oma_comp_number(oma_comp_field(out.blend_options,"Opct"),&out.opacity) &&
    oma_comp_number(oma_comp_field(out.blend_options,"fillOpacity"),&out.fill) &&
    !g_strcmp0(oma_comp_string(mode,"type"),"enum") && (out.mode=oma_comp_string(mode,"value")) &&
    !g_strcmp0(oma_comp_string(out.effects,"type"),"Objc") && oma_comp_fields(out.effects) &&
    out.opacity>=0 && out.opacity<=100 && out.fill>=0 && out.fill<=100 &&
    out.offset_x>=G_MININT32 && out.offset_x<=G_MAXINT32 && out.offset_y>=G_MININT32 && out.offset_y<=G_MAXINT32;
  if(!ok)return oma_comp_model_error(error,"Invalid PSD comp visibility, position or appearance.");
  JsonObject *global=oma_comp_field(out.blend_options,"layerMaskAsGlobalMask");
  if(global && !oma_comp_boolean(global,&out.mask_global))
    return oma_comp_model_error(error,"Invalid PSD comp mask/effect blending.");
  *settings=out;return TRUE;
}
