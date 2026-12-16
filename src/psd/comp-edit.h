/* Immutable comp-list edits. Removing a sparse row must not change the
 * inheritance of later rows; write their already-resolved settings first. */
#pragma once
#include "comp-regenerate.h"

static JsonObject *oma_comp_without_field(JsonObject *source,const char *key)
{
  JsonObject *result=oma_comp_descriptor_shell(source);JsonArray *fields=json_array_new();
  JsonArray *old=oma_comp_fields(source);
  for(guint i=0;i<json_array_get_length(old);i++) {
    JsonObject *field=oma_comp_object_at(old,i);
    if(g_strcmp0(oma_comp_string(field,"key"),key))json_array_add_object_element(fields,json_object_ref(field));
  }
  json_object_set_array_member(result,"descriptor",fields);return result;
}

static JsonObject *oma_comp_text_field(JsonObject *source,const char *key,const char *value)
{
  JsonObject *old=oma_comp_field(source,key);
  JsonObject *field=old ? oma_comp_descriptor_shell(old):json_object_new();
  json_object_set_string_member(field,"key",key);json_object_set_string_member(field,"type","TEXT");
  json_object_set_string_member(field,"value",value);
  JsonObject *result=oma_comp_replace_field(source,key,field);json_object_unref(field);return result;
}

/* NULL name/comment removes the definition. Capture flags and unknown
 * descriptor fields remain untouched when editing names/comments. */
static JsonObject *oma_comp_document_edit(OmaCompDocument *document,guint32 id,
                                         const char *name,const char *comment,GError **error)
{
  const gboolean remove=!name && !comment;
  if(!document || !id || (!remove && (!name || !comment || !*name ||
       strlen(name)>65536 || strlen(comment)>1048576 || !g_utf8_validate(name,-1,NULL) ||
       !g_utf8_validate(comment,-1,NULL)))) {
    oma_comp_model_error(error,"Invalid layer-comp name, comment or identity.");return NULL;
  }
  JsonObject *old_list=oma_comp_field(document->root,"list");
  JsonArray *old=oma_comp_array(old_list,"list"),*rows=json_array_new();gboolean found=FALSE;
  for(guint i=0;i<json_array_get_length(old);i++) {
    JsonObject *row=oma_comp_object_at(old,i);gint64 current=0;
    oma_comp_integer(oma_comp_field(row,"compID"),&current);
    if((guint32)current!=id)json_array_add_object_element(rows,json_object_ref(row));
    else {
      found=TRUE;
      if(!remove) {
        JsonObject *first=oma_comp_text_field(row,"Nm  ",name);
        JsonObject *next=oma_comp_text_field(first,"comment",comment);
        json_object_unref(first);json_array_add_object_element(rows,next);
      }
    }
  }
  if(!found) {
    json_array_unref(rows);oma_comp_model_error(error,"The requested layer comp no longer exists.");return NULL;
  }
  JsonObject *list=oma_comp_descriptor_shell(old_list);json_object_set_array_member(list,"list",rows);
  JsonObject *result=oma_comp_replace_field(document->root,"list",list);json_object_unref(list);
  if(remove && document->last_applied==(gint64)id) {
    JsonObject *next=oma_comp_without_field(result,"lastAppliedComp");json_object_unref(result);result=next;
  }
  return result;
}

/* Missing membership is allowed: layers added after a comp was captured do
 * not acquire a new state when that comp is deleted. Row0 is always retained. */
static JsonObject *oma_comp_layer_remove(OmaCompLayer *layer,guint32 id,GError **error)
{
  if(!layer || !id) {oma_comp_model_error(error,"Invalid layer-comp identity for deletion.");return NULL;}
  JsonObject *old_list=oma_comp_field(layer->root,"layerSettings");
  JsonArray *old=oma_comp_array(old_list,"list"),*rows=json_array_new();
  for(guint i=0;i<json_array_get_length(old);i++) {
    JsonObject *row=oma_comp_object_at(old,i),*membership=oma_comp_field(row,"compList");
    JsonArray *ids=oma_comp_array(membership,"list"),*kept=json_array_new();gint64 first=0;
    oma_comp_integer(oma_comp_object_at(ids,0),&first);
    for(guint j=0;j<json_array_get_length(ids);j++) {
      JsonObject *value=oma_comp_object_at(ids,j);gint64 current=0;oma_comp_integer(value,&current);
      if((guint32)current!=id)json_array_add_object_element(kept,json_object_ref(value));
    }
    if(json_array_get_length(kept)) {
      JsonObject *complete=g_hash_table_lookup(layer->states,GUINT_TO_POINTER((guint32)first));
      JsonObject *next_ids=oma_comp_descriptor_shell(membership);json_object_set_array_member(next_ids,"list",kept);
      json_array_add_object_element(rows,oma_comp_replace_field(complete,"compList",next_ids));json_object_unref(next_ids);
    } else json_array_unref(kept);
  }
  JsonObject *list=oma_comp_descriptor_shell(old_list);json_object_set_array_member(list,"list",rows);
  JsonObject *result=oma_comp_replace_field(layer->root,"layerSettings",list);json_object_unref(list);return result;
}
