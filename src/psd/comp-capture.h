/* Immutable authoring primitives. A capture replaces exactly one membership;
 * inherited and aliased settings for every other comp are resolved first.
 * The caller decides when current ordinary edits replace Last Document State. */
#pragma once
#include "comp-edit.h"

static JsonObject *oma_comp_new_descriptor(const char *class_id)
{
  JsonObject *object=json_object_new();json_object_set_string_member(object,"type","Objc");
  json_object_set_string_member(object,"classID",class_id);
  /* the reference editor’s four-byte "Comp" class is a string ID, unlike "null".
   * Length alone does not determine the descriptor identifier kind. */
  json_object_set_boolean_member(object,"classID-is-string",strcmp(class_id,"null")!=0);
  json_object_set_array_member(object,"descriptor",json_array_new());return object;
}

static JsonObject *oma_comp_long_field(const char *key,guint32 value)
{
  JsonObject *field=json_object_new();json_object_set_string_member(field,"key",key);
  json_object_set_string_member(field,"type","long");json_object_set_int_member(field,"value",(gint32)value);return field;
}

static JsonObject *oma_comp_empty_document(void)
{
  JsonObject *root=oma_comp_new_descriptor("CompList"),*list=json_object_new();
  json_object_set_string_member(list,"key","list");json_object_set_string_member(list,"type","VlLs");
  /* The four-byte list key is a string ID too. A char-ID list parses as
   * bytes, but The reference reader ignores its definitions and invents Default Comps
   * from the layer memberships, losing names and appearance/position flags. */
  json_object_set_boolean_member(list,"key-is-string",TRUE);
  json_object_set_array_member(list,"list",json_array_new());
  json_array_add_object_element(oma_comp_fields(root),list);return root;
}

static JsonObject *oma_comp_document_applied(JsonObject *source,guint32 id)
{
  if(!id)return oma_comp_without_field(source,"lastAppliedComp");
  JsonObject *last=oma_comp_long_field("lastAppliedComp",id);
  JsonObject *result=oma_comp_replace_field(source,"lastAppliedComp",last);json_object_unref(last);return result;
}

static JsonObject *oma_comp_document_add(OmaCompDocument *document,guint32 id,
                                        const char *name,const char *comment,guint32 flags,GError **error)
{
  if(!document || !id || !name || !*name || !comment || !flags || (flags&~7u) ||
     strlen(name)>65536 || strlen(comment)>1048576 || !g_utf8_validate(name,-1,NULL) ||
     !g_utf8_validate(comment,-1,NULL) || document->comps->len>=4096) {
    oma_comp_model_error(error,"Invalid new layer-comp name, properties or identity.");return NULL;
  }
  for(guint i=0;i<document->comps->len;i++)if(g_array_index(document->comps,OmaCompInfo,i).id==id) {
    oma_comp_model_error(error,"A layer comp already has this identity.");return NULL;
  }
  JsonObject *blank=oma_comp_new_descriptor("Comp");
  JsonObject *named=oma_comp_text_field(blank,"Nm  ",name);json_object_unref(blank);
  JsonObject *comp=oma_comp_text_field(named,"comment",comment);json_object_unref(named);
  json_array_add_object_element(oma_comp_fields(comp),oma_comp_long_field("compID",id));
  json_array_add_object_element(oma_comp_fields(comp),oma_comp_long_field("capturedInfo",flags));
  JsonObject *old_list=oma_comp_field(document->root,"list"),*list=oma_comp_descriptor_shell(old_list);
  JsonArray *old=oma_comp_array(old_list,"list"),*rows=json_array_new();
  for(guint i=0;i<json_array_get_length(old);i++)json_array_add_object_element(rows,json_object_ref(oma_comp_object_at(old,i)));
  json_array_add_object_element(rows,comp);json_object_set_array_member(list,"list",rows);
  JsonObject *first=oma_comp_replace_field(document->root,"list",list);json_object_unref(list);
  JsonObject *result=oma_comp_document_applied(first,id);json_object_unref(first);return result;
}

static JsonObject *oma_comp_empty_layer(guint32 layer_id,gint x,gint y,GError **error)
{
  if(!layer_id) {oma_comp_model_error(error,"Invalid layer identity for comp capture.");return NULL;}
  JsonObject *root=oma_comp_new_descriptor("null"),*settings=json_object_new();
  json_array_add_object_element(oma_comp_fields(root),oma_comp_long_field("LyrI",layer_id));
  json_object_set_string_member(settings,"key","layerSettings");json_object_set_string_member(settings,"type","VlLs");
  json_object_set_array_member(settings,"list",json_array_new());json_array_add_object_element(oma_comp_fields(root),settings);
  json_object_set_int_member(root,"oma-native-origin-x",x);json_object_set_int_member(root,"oma-native-origin-y",y);return root;
}

static JsonObject *oma_comp_percent_field(const char *key,double value)
{
  JsonObject *field=json_object_new();json_object_set_string_member(field,"key",key);
  json_object_set_string_member(field,"type","UntF");json_object_set_string_member(field,"float_name","#Prc");
  json_object_set_double_member(field,"value",value);return field;
}

/* Current properties, with positions relative to this layer's native anchor.
 * Effects are already in document colour encoding, never a cached old comp.
 * Empty effects are explicit so following states cannot inherit a stale style. */
static JsonObject *oma_comp_snapshot(gboolean visible,gint64 x,gint64 y,double opacity,double fill,
                                     const char *mode,JsonObject *effects,GError **error)
{
  if(x<G_MININT32 || x>G_MAXINT32 || y<G_MININT32 || y>G_MAXINT32 ||
     !isfinite(opacity) || opacity<0 || opacity>100 || !isfinite(fill) || fill<0 || fill>100 ||
     !mode || !*mode || strlen(mode)>4096 || !g_utf8_validate(mode,-1,NULL) ||
     (effects && (g_strcmp0(oma_comp_string(effects,"type"),"Objc") || !oma_comp_fields(effects)))) {
    oma_comp_model_error(error,"Current layer properties cannot be captured as a PSD comp.");return NULL;
  }
  JsonObject *state=oma_comp_new_descriptor("null"),*enabled=json_object_new();
  json_object_set_string_member(enabled,"key","enab");json_object_set_string_member(enabled,"type","bool");
  json_object_set_boolean_member(enabled,"value",visible);json_array_add_object_element(oma_comp_fields(state),enabled);
  JsonObject *offset=oma_comp_new_descriptor("null");json_object_set_string_member(offset,"key","Ofst");
  json_array_add_object_element(oma_comp_fields(offset),oma_comp_long_field("Hrzn",(guint32)x));
  json_array_add_object_element(oma_comp_fields(offset),oma_comp_long_field("Vrtc",(guint32)y));
  json_array_add_object_element(oma_comp_fields(state),offset);
  JsonObject *blend=oma_comp_new_descriptor("null");json_object_set_string_member(blend,"key","blendOptions");
  json_array_add_object_element(oma_comp_fields(blend),oma_comp_percent_field("Opct",opacity));
  json_array_add_object_element(oma_comp_fields(blend),oma_comp_percent_field("fillOpacity",fill));
  JsonObject *mask_global=json_object_new();
  json_object_set_string_member(mask_global,"key","layerMaskAsGlobalMask");
  json_object_set_boolean_member(mask_global,"key-is-string",TRUE);
  json_object_set_string_member(mask_global,"type","bool");json_object_set_boolean_member(mask_global,"value",FALSE);
  json_array_add_object_element(oma_comp_fields(blend),mask_global);
  JsonObject *blend_mode=json_object_new();json_object_set_string_member(blend_mode,"key","Md  ");
  json_object_set_string_member(blend_mode,"type","enum");json_object_set_string_member(blend_mode,"enum_name","BlnM");
  json_object_set_string_member(blend_mode,"value",mode);json_array_add_object_element(oma_comp_fields(blend),blend_mode);
  json_array_add_object_element(oma_comp_fields(state),blend);
  JsonObject *fx=effects ? oma_comp_descriptor_shell(effects):oma_comp_new_descriptor("null");
  if(effects) {
    JsonArray *fields=json_array_new(),*old=oma_comp_fields(effects);
    for(guint i=0;i<json_array_get_length(old);i++)json_array_add_object_element(fields,json_object_ref(oma_comp_object_at(old,i)));
    json_object_set_array_member(fx,"descriptor",fields);
  }
  json_object_set_string_member(fx,"key","Lefx");json_array_add_object_element(oma_comp_fields(state),fx);return state;
}

/* Record0 is an ordinary full state at this boundary, so the same operation
 * also stores pending ordinary edits without touching user comp definitions.
 * A source alias row may contain both0 and user IDs: split only the target. */
static gboolean oma_comp_snapshot_mask(JsonObject *snapshot,gboolean enabled,gboolean linked,
                                       gint64 x,gint64 y,GError **error)
{
  if(!oma_comp_fields(snapshot) || oma_comp_field(snapshot,"imageMask") ||
     x<G_MININT32 || x>G_MAXINT32 || y<G_MININT32 || y>G_MAXINT32)
    return oma_comp_model_error(error,"Current mask properties cannot be captured as a PSD comp.");
  JsonObject *mask=oma_comp_new_descriptor("null");
  json_object_set_string_member(mask,"key","imageMask");json_object_set_boolean_member(mask,"key-is-string",TRUE);
  const char *keys[]={"enab","Lnkd"};const gboolean values[]={enabled,linked};
  for(guint i=0;i<2;i++) {
    JsonObject *field=json_object_new();json_object_set_string_member(field,"key",keys[i]);
    json_object_set_string_member(field,"type","bool");json_object_set_boolean_member(field,"value",values[i]);
    json_array_add_object_element(oma_comp_fields(mask),field);
  }
  JsonObject *offset=oma_comp_new_descriptor("null");json_object_set_string_member(offset,"key","Ofst");
  json_array_add_object_element(oma_comp_fields(offset),oma_comp_long_field("Hrzn",(guint32)x));
  json_array_add_object_element(oma_comp_fields(offset),oma_comp_long_field("Vrtc",(guint32)y));
  json_array_add_object_element(oma_comp_fields(mask),offset);
  json_array_add_object_element(oma_comp_fields(snapshot),mask);return TRUE;
}

static JsonObject *oma_comp_layer_capture(OmaCompLayer *layer,guint32 id,JsonObject *snapshot,GError **error)
{
  if(!layer || !snapshot || !oma_comp_fields(snapshot)) {
    oma_comp_model_error(error,"Invalid current layer state for comp capture.");return NULL;
  }
  OmaCompLayer direct={0};OmaCompSettings direct_settings={0};
  direct.states=g_hash_table_new(g_direct_hash,g_direct_equal);
  g_hash_table_insert(direct.states,GUINT_TO_POINTER(id),snapshot);
  const gboolean complete=oma_comp_layer_settings(&direct,id,&direct_settings,error);
  g_hash_table_unref(direct.states);if(!complete)return NULL;
  JsonObject *membership=json_object_new();json_object_set_string_member(membership,"key","compList");
  json_object_set_string_member(membership,"type","VlLs");JsonArray *one=json_array_new();
  JsonObject *identity=oma_comp_long_field("compID",id);json_object_remove_member(identity,"key");
  json_array_add_object_element(one,identity);json_object_set_array_member(membership,"list",one);
  JsonObject *captured=oma_comp_replace_field(snapshot,"compList",membership);json_object_unref(membership);
  JsonObject *old_list=oma_comp_field(layer->root,"layerSettings");JsonArray *old=oma_comp_array(old_list,"list"),*rows=json_array_new();
  for(guint i=0;i<json_array_get_length(old);i++) {
    JsonObject *row=oma_comp_object_at(old,i),*ids=oma_comp_field(row,"compList");
    JsonArray *values=oma_comp_array(ids,"list"),*kept=json_array_new();gint64 first=0;
    oma_comp_integer(oma_comp_object_at(values,0),&first);
    for(guint j=0;j<json_array_get_length(values);j++) {
      JsonObject *value=oma_comp_object_at(values,j);gint64 number=0;oma_comp_integer(value,&number);
      if((guint32)number!=id)json_array_add_object_element(kept,json_object_ref(value));
    }
    if(json_array_get_length(kept)) {
      JsonObject *resolved=g_hash_table_lookup(layer->states,GUINT_TO_POINTER((guint32)first));
      JsonObject *next_ids=oma_comp_descriptor_shell(ids);json_object_set_array_member(next_ids,"list",kept);
      json_array_add_object_element(rows,oma_comp_replace_field(resolved,"compList",next_ids));json_object_unref(next_ids);
    } else json_array_unref(kept);
  }
  json_array_add_object_element(rows,captured);
  JsonObject *list=oma_comp_descriptor_shell(old_list);json_object_set_array_member(list,"list",rows);
  JsonObject *result=oma_comp_replace_field(layer->root,"layerSettings",list);json_object_unref(list);
  OmaCompLayer *check=oma_comp_layer_read(result,error);OmaCompSettings state={0};
  const gboolean ok=check && oma_comp_layer_settings(check,id,&state,error);oma_comp_layer_free(check);
  if(!ok) {json_object_unref(result);return NULL;}return result;
}
