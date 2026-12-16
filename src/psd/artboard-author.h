/* Artboard authoring records use the reference editor’s descriptor spelling. Existing
 * records are patched structurally, never decoded and reserialized: preset names, guides,
 * extra supported fields, identifier kinds and padding remain byte-for-byte intact. Colour
 * arguments are source-encoded RGB 0..1. */
#pragma once
#include "artboard-document.h"

static gboolean oma_artboard_author_error(GError **error,const char *message)
{
  if(!error || !*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,message);
  return FALSE;
}

static gboolean oma_artboard_author_colour(gint background,double red,double green,double blue,GError **error)
{
  if(background<1 || background>4 || !isfinite(red) || !isfinite(green) || !isfinite(blue) ||
     red<0 || red>1 || green<0 || green>1 || blue<0 || blue>1)
    return oma_artboard_author_error(error,"Invalid artboard background type or source RGB colour.");
  return TRUE;
}

static void oma_artboard_author_u32(GByteArray *bytes,guint32 value)
{
  value=GUINT32_TO_BE(value);g_byte_array_append(bytes,(const guint8*)&value,4);
}

static void oma_artboard_author_double(GByteArray *bytes,double value)
{
  guint64 bits;memcpy(&bits,&value,8);bits=GUINT64_TO_BE(bits);
  g_byte_array_append(bytes,(const guint8*)&bits,8);
}

static void oma_artboard_author_id(GByteArray *bytes,const char *id,gboolean string_id)
{
  oma_artboard_author_u32(bytes,string_id?strlen(id):0);
  g_byte_array_append(bytes,(const guint8*)id,strlen(id));
}

static void oma_artboard_author_empty_text(GByteArray *bytes)
{
  static const guint8 zero[2]={0};oma_artboard_author_u32(bytes,1);
  g_byte_array_append(bytes,zero,sizeof zero);
}

static void oma_artboard_author_header(GByteArray *bytes,const char *class_id,gboolean string_id,guint fields)
{
  oma_artboard_author_empty_text(bytes);oma_artboard_author_id(bytes,class_id,string_id);
  oma_artboard_author_u32(bytes,fields);
}

static void oma_artboard_author_field(GByteArray *bytes,const char *key,gboolean string_id,const char *type)
{
  oma_artboard_author_id(bytes,key,string_id);g_byte_array_append(bytes,(const guint8*)type,4);
}

static GBytes *oma_artboard_author_document(guint boards,GError **error)
{
  if(boards>G_MAXINT32) {
    oma_artboard_author_error(error,"The artboard document count exceeds the PSD range.");return NULL;
  }
  GByteArray *bytes=g_byte_array_new();oma_artboard_author_u32(bytes,16);
  oma_artboard_author_header(bytes,"null",FALSE,9);
  oma_artboard_author_field(bytes,"Cnt ",FALSE,"long");oma_artboard_author_u32(bytes,boards);
  const char *points[]={"autoExpandOffset","origin"};
  for(guint i=0;i<G_N_ELEMENTS(points);i++) {
    oma_artboard_author_field(bytes,points[i],TRUE,"Objc");oma_artboard_author_header(bytes,"Pnt ",FALSE,2);
    oma_artboard_author_field(bytes,"Hrzn",FALSE,"doub");oma_artboard_author_double(bytes,0);
    oma_artboard_author_field(bytes,"Vrtc",FALSE,"doub");oma_artboard_author_double(bytes,0);
  }
  const char *flags[]={"autoExpandEnabled","autoNestEnabled","autoPositionEnabled","shrinkwrapOnSaveEnabled"};
  const guint8 enabled=1;
  for(guint i=0;i<G_N_ELEMENTS(flags);i++) {
    oma_artboard_author_field(bytes,flags[i],TRUE,"bool");g_byte_array_append(bytes,&enabled,1);
  }
  oma_artboard_author_field(bytes,"docDefaultNewArtboardBackgroundColor",TRUE,"Objc");
  oma_artboard_author_header(bytes,"RGBC",FALSE,3);
  const char *rgb[]={"Rd  ","Grn ","Bl  "};
  for(guint i=0;i<G_N_ELEMENTS(rgb);i++) {
    oma_artboard_author_field(bytes,rgb[i],FALSE,"long");oma_artboard_author_u32(bytes,255);
  }
  oma_artboard_author_field(bytes,"docDefaultNewArtboardBackgroundType",TRUE,"long");
  oma_artboard_author_u32(bytes,1);
  return g_byte_array_free_to_bytes(bytes);
}

static GBytes *oma_artboard_author_record(gint x,gint y,gint width,gint height,gint background,
                                         double red,double green,double blue,GError **error)
{
  if(!oma_artboard_author_colour(background,red,green,blue,error))return NULL;
  const gint64 right=(gint64)x+width,bottom=(gint64)y+height;
  if(width<1 || height<1 || right>G_MAXINT32 || right<G_MININT32 || bottom>G_MAXINT32 || bottom<G_MININT32) {
    oma_artboard_author_error(error,"Invalid artboard rectangle.");return NULL;
  }
  GByteArray *bytes=g_byte_array_new();oma_artboard_author_u32(bytes,16);
  oma_artboard_author_header(bytes,"artboard",TRUE,5);
  oma_artboard_author_field(bytes,"artboardRect",TRUE,"Objc");
  oma_artboard_author_header(bytes,"classFloatRect",TRUE,4);
  const char *edges[]={"Top ","Left","Btom","Rght"};const double values[]={y,x,bottom,right};
  for(guint i=0;i<G_N_ELEMENTS(edges);i++) {
    oma_artboard_author_field(bytes,edges[i],FALSE,"doub");oma_artboard_author_double(bytes,values[i]);
  }
  oma_artboard_author_field(bytes,"guideIndeces",TRUE,"VlLs");oma_artboard_author_u32(bytes,0);
  oma_artboard_author_field(bytes,"artboardPresetName",TRUE,"TEXT");oma_artboard_author_empty_text(bytes);
  oma_artboard_author_field(bytes,"Clr ",FALSE,"Objc");oma_artboard_author_header(bytes,"RGBC",FALSE,3);
  const char *rgb[]={"Rd  ","Grn ","Bl  "};const double colour[]={red,green,blue};
  for(guint i=0;i<G_N_ELEMENTS(rgb);i++) {
    oma_artboard_author_field(bytes,rgb[i],FALSE,"doub");
    /* PSD floors source-encoded RGB components, including in 16-bit
     * sRGB, RGB (1998) and Display P3 documents. */
    oma_artboard_author_double(bytes,background==4?floor(colour[i]*255):255);
  }
  oma_artboard_author_field(bytes,"artboardBackgroundType",TRUE,"long");oma_artboard_author_u32(bytes,background);
  /* Genuine PSD artb payloads include their four-byte alignment. */
  static const guint8 padding[3]={0};g_byte_array_append(bytes,padding,(4-bytes->len%4)%4);
  return g_byte_array_free_to_bytes(bytes);
}

static gboolean oma_artboard_author_read_header(OmaCompReader *reader,guint32 *count)
{
  JsonObject *header=json_object_new();gchar *name=oma_comp_read_text(reader);
  const gboolean ok=name && oma_comp_read_id(reader,header,"classID") && oma_comp_read_u32(reader,count);
  g_free(name);json_object_unref(header);return ok;
}

static gboolean oma_artboard_author_rect(JsonObject *field)
{
  if(g_strcmp0(json_object_get_string_member(field,"type"),"Objc"))return FALSE;
  JsonArray *fields=json_object_get_array_member(field,"descriptor");
  const char *keys[]={"Top ","Left","Btom","Rght"};double values[4]={0};guint present=0;
  for(guint i=0;i<json_array_get_length(fields);i++) {
    JsonObject *value=json_array_get_object_element(fields,i);
    for(guint j=0;j<4;j++)if(!strcmp(json_object_get_string_member(value,"key"),keys[j])) {
      if((present&(1u<<j)) || strcmp(json_object_get_string_member(value,"type"),"doub"))return FALSE;
      values[j]=json_object_get_double_member(value,"value");present|=1u<<j;
    }
  }
  if(present!=15)return FALSE;
  for(guint i=0;i<4;i++)if(!isfinite(values[i]) || values[i]<G_MININT32 || values[i]>G_MAXINT32)return FALSE;
  return values[2]>values[0] && values[3]>values[1];
}

static GBytes *oma_artboard_author_background(const guint8 *data,gsize size,gint background,
                                             double red,double green,double blue,GError **error)
{
  if(!oma_artboard_author_colour(background,red,green,blue,error))return NULL;
  if(size>OMA_ARTBOARD_DOCUMENT_LIMIT) {
    oma_artboard_author_error(error,"The artboard descriptor exceeds its size limit.");return NULL;
  }
  JsonNode *checked=oma_comp_descriptor_read(data,size,error);if(!checked)return NULL;json_node_free(checked);
  OmaCompReader reader={data,size,4,0,error};guint32 count=0;
  gboolean ok=oma_artboard_author_read_header(&reader,&count),have_rect=FALSE;
  gsize type_position=0,colour_positions[3]={0};double old_colour[3]={0};
  const char *rgb[]={"Rd  ","Grn ","Bl  "};const double colour[]={red,green,blue};
  for(guint i=0;ok && i<count;i++) {
    JsonObject *field=json_object_new();ok=oma_comp_read_id(&reader,field,"key");
    const gsize value_position=reader.position+4;
    if(ok)ok=oma_comp_read_value(&reader,field,1);
    if(ok) {
      const char *key=json_object_get_string_member(field,"key"),*type=json_object_get_string_member(field,"type");
      if(!strcmp(key,"artboardRect"))have_rect=ok=oma_artboard_author_rect(field);
      if(!strcmp(key,"artboardBackgroundType")) {
        ok=!type_position && !strcmp(type,"long");
        if(ok) {
          const gint64 before=json_object_get_int_member(field,"value");
          ok=before>=1 && before<=4;type_position=value_position;
        }
      }
      if(!strcmp(key,"Clr ")) {
        ok=!strcmp(type,"Objc") && !g_strcmp0(json_object_get_string_member(field,"classID"),"RGBC");
        OmaCompReader nested={data,size,value_position,0,error};guint32 fields=0;
        if(ok)ok=oma_artboard_author_read_header(&nested,&fields);
        for(guint j=0;ok && j<fields;j++) {
          JsonObject *value=json_object_new();ok=oma_comp_read_id(&nested,value,"key");
          const gsize offset=nested.position+4;
          if(ok)ok=oma_comp_read_value(&nested,value,2);
          for(guint channel=0;ok && channel<3;channel++)
            if(!strcmp(json_object_get_string_member(value,"key"),rgb[channel])) {
              ok=!colour_positions[channel] && !strcmp(json_object_get_string_member(value,"type"),"doub") &&
                 offset<=size && size-offset>=8;
              if(ok) {
                old_colour[channel]=json_object_get_double_member(value,"value");
                ok=old_colour[channel]>=0 && old_colour[channel]<=255;colour_positions[channel]=offset;
              }
            }
          json_object_unref(value);
        }
      }
    }
    json_object_unref(field);
  }
  ok=ok && have_rect && type_position && colour_positions[0] && colour_positions[1] && colour_positions[2];
  if(!ok) {
    oma_artboard_author_error(error,"The artboard descriptor has no supported editable background.");return NULL;
  }
  guint8 *copy=g_memdup2(data,size);guint32 type=GUINT32_TO_BE((guint32)background);
  memcpy(copy+type_position,&type,4);
  if(background==4)for(guint i=0;i<3;i++) {
    double value=floor(colour[i]*255);
    /* Preserve the original double bits when the quantized value is equal. */
    if(value==old_colour[i])continue;
    guint64 bits;memcpy(&bits,&value,8);bits=GUINT64_TO_BE(bits);
    memcpy(copy+colour_positions[i],&bits,8);
  }
  return g_bytes_new_take(copy,size);
}
