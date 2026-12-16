#pragma once
#include "json.inc"
/* Bounded PSD ActionDescriptor writer for the records we generate. */
static void psd_put16(GByteArray *b,guint16 v)
{v=GUINT16_TO_BE(v);g_byte_array_append(b,(const guint8*)&v,2);}
static void psd_put32(GByteArray *b,guint32 v)
{v=GUINT32_TO_BE(v);g_byte_array_append(b,(const guint8*)&v,4);}
static void psd_put64(GByteArray *b,guint64 v)
{v=GUINT64_TO_BE(v);g_byte_array_append(b,(const guint8*)&v,8);}
static void psd_put_double(GByteArray *b,double v)
{guint64 bits;memcpy(&bits,&v,8);psd_put64(b,bits);}
static void psd_put_string(GByteArray *b,const char *s)
{
  glong length=0;gunichar2 *utf16=g_utf8_to_utf16(s ? s : "",-1,NULL,&length,NULL);
  psd_put32(b,length+1);for(glong i=0;i<length;i++)psd_put16(b,utf16[i]);psd_put16(b,0);g_free(utf16);
}
static void psd_put_id(GByteArray *b,const char *id)
{
  guint n=strlen(id);
  /* These string IDs also occur in generated records and older working
   * snapshots which predate explicit identifier-kind metadata. */
  gboolean string_id=!strcmp(id,"warp") || !strcmp(id,"comp");
  psd_put32(b,n==4 && !string_id ? 0 : n);g_byte_array_append(b,(const guint8*)id,n);
}
static gboolean psd_put_json_id(GByteArray *b,JsonObject *object,const char *member)
{
  const char *id=psd_json_string(object,member);
  if(!id || !*id || strlen(id)>4096)return FALSE;
  gchar *kind=g_strconcat(member,"-is-string",NULL);
  JsonNode *node=psd_json_member(object,kind);g_free(kind);
  if(!node) {psd_put_id(b,id);return TRUE;}
  if(!JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node)!=G_TYPE_BOOLEAN)return FALSE;
  gboolean string_id=json_node_get_boolean(node);guint n=strlen(id);
  if(!string_id && n!=4)return FALSE;
  psd_put32(b,string_id ? n : 0);g_byte_array_append(b,(const guint8*)id,n);return TRUE;
}
static gboolean psd_descriptor_value(GByteArray *b,JsonObject *value,guint depth);
/* Only immutable filter/warp parameters may bypass reconstruction. The decoder has
 * already parsed this body; retaining its original bytes also retains opaque
 * map/alias payloads and exact Unicode spelling. Reject malformed/noncanonical
 * base64 and enforce the same total output bound as generated descriptors. */
static gboolean psd_descriptor_original(GByteArray *b,const char *encoded)
{
  const gsize limit=64u*1024u*1024u,n=strlen(encoded);
  if(!n || n%4 || n>4*((limit+2)/3) || b->len>limit)return FALSE;
  gsize size=0;guchar *body=g_base64_decode(encoded,&size);
  gchar *canonical=g_base64_encode(body,size);
  gboolean ok=size>=12 && size<=limit-b->len && !strcmp(canonical,encoded);
  if(ok)g_byte_array_append(b,body,size);
  g_free(canonical);g_free(body);return ok;
}
static gboolean psd_descriptor(GByteArray *b,JsonObject *descriptor,guint depth)
{
  if(depth>32 || !descriptor || !json_object_has_member(descriptor,"classID") ||
     !json_object_has_member(descriptor,"descriptor"))return FALSE;
  if(json_object_has_member(descriptor,"oma-original-body")) {
    const char *encoded=psd_json_string(descriptor,"oma-original-body");
    const char *key=psd_json_string(descriptor,"key"),*id=psd_json_string(descriptor,"classID");
    const gboolean retained=!g_strcmp0(key,"Fltr") ||
      (!g_strcmp0(key,"warp") && !g_strcmp0(id,"warp")) ||
      (!g_strcmp0(key,"quiltWarp") && !g_strcmp0(id,"quiltWarp"));
    return encoded && retained &&
      !g_strcmp0(psd_json_string(descriptor,"type"),"Objc") && psd_descriptor_original(b,encoded);
  }
  const char *id=psd_json_string(descriptor,"classID");
  JsonArray *fields=psd_json_array(descriptor,"descriptor");
  if(!fields || !id || strlen(id)>4096 || json_array_get_length(fields)>4096)return FALSE;
  const char *name=psd_json_string(descriptor,"name");
  if(name && strlen(name)>4u*1024u*1024u)return FALSE;
  psd_put_string(b,name ? name : "");
  if(!psd_put_json_id(b,descriptor,"classID"))return FALSE;
  psd_put32(b,json_array_get_length(fields));
  for(guint i=0;i<json_array_get_length(fields);i++) {
    JsonObject *field=psd_json_object_at(fields,i);
    if(!field || !json_object_has_member(field,"key"))return FALSE;
    const char *key=psd_json_string(field,"key");if(!key || strlen(key)>4096)return FALSE;
    if(!psd_put_json_id(b,field,"key") || !psd_descriptor_value(b,field,depth+1))return FALSE;
  }
  return b->len<=64u*1024u*1024u;
}
static gboolean psd_descriptor_value(GByteArray *b,JsonObject *value,guint depth)
{
  if(depth>32 || !value || !json_object_has_member(value,"type") || b->len>64u*1024u*1024u)return FALSE;
  const char *type=psd_json_string(value,"type");
  if(!type || strlen(type)!=4)return FALSE;
  g_byte_array_append(b,(const guint8*)type,4);
  if(!strcmp(type,"Objc") || !strcmp(type,"GlbO"))return psd_descriptor(b,value,depth+1);
  if(!strcmp(type,"obj ")) {
    /* a reference: its items with their forms (Enmr, Clss, prop, name,
     * rele, Idnt, indx), as the codec reads them */
    JsonArray *list=json_object_has_member(value,"list") ? psd_json_array(value,"list") : NULL;
    if(!list || json_array_get_length(list)>64)return FALSE;
    psd_put32(b,json_array_get_length(list));
    for(guint i=0;i<json_array_get_length(list);i++) {
      JsonObject *item=psd_json_object_at(list,i);
      const char *form=item ? psd_json_string(item,"type") : NULL;
      if(!form || strlen(form)!=4)return FALSE;
      g_byte_array_append(b,(const guint8*)form,4);
      if(!strcmp(form,"Idnt") || !strcmp(form,"indx")) {
        double n=psd_json_number(item,"value");if(!isfinite(n) || n<G_MININT32 || n>G_MAXINT32)return FALSE;
        psd_put32(b,(guint32)(gint32)n);continue;
      }
      if(strcmp(form,"prop") && strcmp(form,"Clss") && strcmp(form,"Enmr") && strcmp(form,"rele") && strcmp(form,"name"))return FALSE;
      const char *name=psd_json_string(item,"name");
      psd_put_string(b,name ? name : "");
      if(!psd_put_json_id(b,item,"classID"))return FALSE;
      if(!strcmp(form,"prop") || !strcmp(form,"Enmr"))
        if(!psd_put_json_id(b,item,"enum_name"))return FALSE;
      if(!strcmp(form,"Enmr")) {if(!psd_put_json_id(b,item,"value"))return FALSE;}
      else if(!strcmp(form,"rele")) {
        double n=psd_json_number(item,"value");if(!isfinite(n) || n<G_MININT32 || n>G_MAXINT32)return FALSE;
        psd_put32(b,(guint32)(gint32)n);
      } else if(!strcmp(form,"name")) {const char *v=psd_json_string(item,"value");psd_put_string(b,v ? v : "");}
    }
    return TRUE;
  }
  if(!strcmp(type,"VlLs")) {
    if(!json_object_has_member(value,"list"))return FALSE;
    JsonArray *list=psd_json_array(value,"list");if(!list || json_array_get_length(list)>16384)return FALSE;
    psd_put32(b,json_array_get_length(list));
    for(guint i=0;i<json_array_get_length(list);i++) {
      JsonObject *item=psd_json_object_at(list,i);
      if(!item || !psd_descriptor_value(b,item,depth+1))return FALSE;
    }
  } else {
    if(!json_object_has_member(value,"value"))return FALSE;
    if(!strcmp(type,"TEXT")) {const char *text=psd_json_string(value,"value");if(!text || strlen(text)>4u*1024u*1024u)return FALSE;psd_put_string(b,text);}
    else if(!strcmp(type,"long")) {double n=psd_json_number(value,"value");if(!isfinite(n) || n<G_MININT32 || n>G_MAXINT32 || floor(n)!=n)return FALSE;psd_put32(b,(gint32)n);}
    else if(!strcmp(type,"bool")) {if(!JSON_NODE_HOLDS_VALUE(psd_json_member(value,"value")) || json_node_get_value_type(psd_json_member(value,"value"))!=G_TYPE_BOOLEAN)return FALSE;guint8 v=json_object_get_boolean_member(value,"value");g_byte_array_append(b,&v,1);}
    else if(!strcmp(type,"doub") || !strcmp(type,"UntF")) {
      double v=psd_json_number(value,"value");if(!isfinite(v))return FALSE;
      if(!strcmp(type,"UntF")) {
        if(!json_object_has_member(value,"float_name"))return FALSE;
        const char *unit=psd_json_string(value,"float_name");if(!unit || strlen(unit)!=4)return FALSE;
        g_byte_array_append(b,(const guint8*)unit,4);
      }
      psd_put_double(b,v);
    } else if(!strcmp(type,"enum")) {
      if(!json_object_has_member(value,"enum_name"))return FALSE;
      const char *name=psd_json_string(value,"enum_name"),*selection=psd_json_string(value,"value");
      if(!name || !selection || strlen(name)>4096 || strlen(selection)>4096)return FALSE;
      if(!psd_put_json_id(b,value,"enum_name") || !psd_put_json_id(b,value,"value"))return FALSE;
    } else return FALSE;
  }
  return TRUE;
}

static const char psdref_smart_template[] =
"{\"classID\":\"null\",\"descriptor\":[{\"key\":\"Idnt\",\"type\":\"TEXT\",\"value\":\"\"},{\"key\":\"placed\",\"type\":\"TEXT\",\"value\":\"\"},{\"key\":\"PgNm\",\"type\":\"long\",\"value\":1},{\"key\":\"totalPages\",\"type\":\"long\",\"value\":1},{\"key\":\"Crop\",\"type\":\"long\",\"value\":1},{\"key\":\"frameStep\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":[{\"key\":\"numerator\",\"type\":\"long\",\"value\":0},{\"key\":\"denominator\",\"type\":\"long\",\"value\":600}]},{\"key\":\"duration\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":[{\"key\":\"numerator\",\"type\":\"long\",\"value\":0},{\"key\":\"denominator\",\"type\":\"long\",\"value\":600}]},{\"key\":\"frameCount\",\"type\":\"long\",\"value\":1},{\"key\":\"Annt\",\"type\":\"long\",\"value\":16},{\"key\":\"Type\",\"type\":\"long\",\"value\":2},{\"key\":\"Trnf\",\"type\":\"VlLs\",\"list\":[{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0}]},{\"key\":\"nonAffineTransform\",\"type\":\"VlLs\",\"list\":[{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0},{\"type\":\"doub\",\"value\":0}]},{\"key\":\"warp\",\"type\":\"Objc\",\"classID\":\"warp\",\"descriptor\":[{\"key\":\"warpStyle\",\"type\":\"enum\",\"value\":\"warpNone\",\"enum_name\":\"warpStyle\"},{\"key\":\"warpValue\",\"type\":\"doub\",\"value\":0},{\"key\":\"warpPerspective\",\"type\":\"doub\",\"value\":0},{\"key\":\"warpPerspectiveOther\",\"type\":\"doub\",\"value\":0},{\"key\":\"warpRotate\",\"type\":\"enum\",\"value\":\"Hrzn\",\"enum_name\":\"Ornt\"},{\"key\":\"bounds\",\"type\":\"Objc\",\"classID\":\"classFloatRect\",\"descriptor\":[{\"key\":\"Top \",\"type\":\"doub\",\"value\":0},{\"key\":\"Left\",\"type\":\"doub\",\"value\":0},{\"key\":\"Btom\",\"type\":\"doub\",\"value\":0},{\"key\":\"Rght\",\"type\":\"doub\",\"value\":0}]},{\"key\":\"uOrder\",\"type\":\"long\",\"value\":4},{\"key\":\"vOrder\",\"type\":\"long\",\"value\":4}]},{\"key\":\"Sz  \",\"type\":\"Objc\",\"classID\":\"Pnt \",\"descriptor\":[{\"key\":\"Wdth\",\"type\":\"doub\",\"value\":0},{\"key\":\"Hght\",\"type\":\"doub\",\"value\":0}]},{\"key\":\"Rslt\",\"type\":\"UntF\",\"value\":72,\"float_name\":\"#Rsl\"},{\"key\":\"comp\",\"type\":\"long\",\"value\":-1},{\"key\":\"compInfo\",\"type\":\"Objc\",\"classID\":\"null\",\"descriptor\":[{\"key\":\"compID\",\"type\":\"long\",\"value\":-1},{\"key\":\"originalCompID\",\"type\":\"long\",\"value\":-1}]}]}";
