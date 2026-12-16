/* Rebase complete comp definitions onto the layer records being written.
 * All source nodes remain immutable; unmodelled descriptor fields survive.
 * This helper does not capture a new Last Document State or edit comp lists. */
#pragma once
#include "comp-state.h"

static JsonObject *
oma_comp_replace_field(JsonObject *source,const char *key,JsonObject *replacement)
{
  JsonObject *result=oma_comp_descriptor_shell(source);JsonArray *fields=json_array_new();
  JsonArray *old=oma_comp_fields(source);gboolean replaced=FALSE;
  for(guint i=0;i<json_array_get_length(old);i++) {
    JsonObject *field=oma_comp_object_at(old,i);
    if(!g_strcmp0(oma_comp_string(field,"key"),key)) {
      json_array_add_object_element(fields,json_object_ref(replacement));replaced=TRUE;
    } else json_array_add_object_element(fields,json_object_ref(field));
  }
  if(!replaced)json_array_add_object_element(fields,json_object_ref(replacement));
  json_object_set_array_member(result,"descriptor",fields);return result;
}

static JsonObject *oma_comp_rebased_number(JsonObject *source,gint64 delta,GError **error)
{
  double value=0;
  if(!oma_comp_number(source,&value) ||
     (!strcmp(oma_comp_string(source,"type"),"long") && value!=floor(value)) || !isfinite(value+delta) ||
     value+delta<G_MININT32 || value+delta>G_MAXINT32) {
    oma_comp_model_error(error,"Rebased layer-comp position exceeds the supported PSD range.");return NULL;
  }
  JsonObject *result=oma_comp_descriptor_shell(source);
  if(!strcmp(oma_comp_string(source,"type"),"long"))
    json_object_set_int_member(result,"value",(gint64)value+delta);
  else json_object_set_double_member(result,"value",value+delta);
  return result;
}

/* delta = imported native anchor - final exported paint origin. Explicit
 * offsets keep recalls independent of whichever view is currently saved.
 * Alias comp IDs share a source state and stay grouped. Every row is complete,
 * including explicit empty effects, so inheritance cannot change on reorder. */
static JsonObject *oma_comp_rebased_offset(JsonObject *offset,gint64 dx,gint64 dy,GError **error)
{
  JsonObject *x=oma_comp_rebased_number(oma_comp_field(offset,"Hrzn"),dx,error);
  JsonObject *y=oma_comp_rebased_number(oma_comp_field(offset,"Vrtc"),dy,error),*result=NULL;
  if(x && y) {
    JsonObject *first=oma_comp_replace_field(offset,"Hrzn",x);
    result=oma_comp_replace_field(first,"Vrtc",y);json_object_unref(first);
  }
  g_clear_pointer(&x,json_object_unref);g_clear_pointer(&y,json_object_unref);return result;
}

static JsonObject *
oma_comp_layer_regenerate_full(OmaCompLayer *layer,guint32 exported_id,gint64 dx,gint64 dy,
                               gboolean has_mask,gint64 mask_dx,gint64 mask_dy,GError **error)
{
  if(!layer || !exported_id || dx<G_MININT32 || dx>G_MAXINT32 || dy<G_MININT32 || dy>G_MAXINT32 ||
     mask_dx<G_MININT32 || mask_dx>G_MAXINT32 || mask_dy<G_MININT32 || mask_dy>G_MAXINT32) {
    oma_comp_model_error(error,"Invalid exported layer-comp identity or origin.");return NULL;
  }
  JsonObject *old_list=oma_comp_field(layer->root,"layerSettings");
  JsonArray *old=oma_comp_array(old_list,"list"),*rows=json_array_new();gboolean ok=TRUE;
  for(guint i=0;i<json_array_get_length(old) && ok;i++) {
    JsonObject *row=oma_comp_object_at(old,i),*ids=oma_comp_field(row,"compList");
    gint64 id=0;OmaCompSettings state={0};
    ok=oma_comp_integer(oma_comp_object_at(oma_comp_array(ids,"list"),0),&id) &&
       oma_comp_layer_settings(layer,(guint32)id,&state,error);
    if(!ok)break;
    JsonObject *offset=oma_comp_rebased_offset(oma_comp_field(state.descriptor,"Ofst"),dx,dy,error);
    JsonObject *complete=offset ? oma_comp_replace_field(state.descriptor,"Ofst",offset):NULL;
    g_clear_pointer(&offset,json_object_unref);
    if(complete && (has_mask || state.image_mask)) {
      JsonObject *source_mask=state.image_mask ? json_object_ref(state.image_mask):oma_comp_default_mask();
      offset=oma_comp_rebased_offset(oma_comp_field(source_mask,"Ofst"),mask_dx,mask_dy,error);
      if(offset) {
        JsonObject *mask=oma_comp_replace_field(source_mask,"Ofst",offset);
        JsonObject *next=oma_comp_replace_field(complete,"imageMask",mask);
        json_object_unref(complete);complete=next;json_object_unref(mask);json_object_unref(offset);
      } else g_clear_pointer(&complete,json_object_unref);
      json_object_unref(source_mask);
    }
    if(complete)json_array_add_object_element(rows,complete);else ok=FALSE;
  }
  if(!ok) {
    json_array_unref(rows);oma_comp_model_error(error,"Could not regenerate PSD layer comps.");return NULL;
  }
  JsonObject *list=oma_comp_descriptor_shell(old_list);json_object_set_array_member(list,"list",rows);
  JsonObject *identity=oma_comp_descriptor_shell(oma_comp_field(layer->root,"LyrI"));
  json_object_set_int_member(identity,"value",(gint32)exported_id);
  JsonObject *first=oma_comp_replace_field(layer->root,"LyrI",identity);
  JsonObject *result=oma_comp_replace_field(first,"layerSettings",list);
  json_object_unref(first);json_object_unref(identity);json_object_unref(list);return result;
}

static JsonObject *
oma_comp_layer_regenerate(OmaCompLayer *layer,guint32 exported_id,gint64 dx,gint64 dy,GError **error)
{return oma_comp_layer_regenerate_full(layer,exported_id,dx,dy,FALSE,0,0,error);}

static JsonObject *
oma_comp_layer_regenerate_mask(OmaCompLayer *layer,guint32 exported_id,gint64 dx,gint64 dy,
                               gint64 mask_dx,gint64 mask_dy,GError **error)
{return oma_comp_layer_regenerate_full(layer,exported_id,dx,dy,TRUE,mask_dx,mask_dy,error);}
