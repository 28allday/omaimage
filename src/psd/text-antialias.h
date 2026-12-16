#pragma once
#include "text-paragraph.h"

/* PSD text antialiasing descriptors. Sharp uses a string identifier. */
static const char *oma_text_antialias_id(guint mode)
{
  static const char *ids[]={"Anno","AnCr","AnSt","AnSm","antiAliasSharp"};
  return mode<G_N_ELEMENTS(ids)?ids[mode]:NULL;
}

static GHashTable *oma_text_antialias_global(const guint8 *data,gsize size,guint index)
{
  OmaTextSpan *root=oma_paragraph_parse(data,size,TRUE);
  if(!root)return NULL;
  OmaTextSpan *editor=oma_paragraph_at(oma_paragraph_member(data,root,"1","1"),index);
  OmaTextSpan *settings=oma_paragraph_member(data,editor,"0","10");
  GHashTable *props=oma_paragraph_properties(),*record=oma_paragraph_properties();
  /* Check the containing dictionary too: duplicate optional /10 is invalid,
   * rather than indistinguishable from an absent setting. */
  gboolean ok=oma_paragraph_merge(record,data,oma_text_span_member(data,editor,"0")) &&
      (!settings || oma_paragraph_merge(props,data,settings));
  g_hash_table_unref(record);oma_text_span_free(root);
  if(!ok){g_hash_table_unref(props);return NULL;}
  return props;
}

static gboolean oma_text_antialias_value(GHashTable *props,const char *key,guint *value)
{
  GBytes *bytes=g_hash_table_lookup(props,key);
  if(!bytes)return FALSE;
  gsize size;const guint8 *data=g_bytes_get_data(bytes,&size);
  if(size!=1 || data[0]<'0' || data[0]>'4')return FALSE;
  *value=data[0]-'0';return TRUE;
}

static gboolean oma_text_antialias_read(const OmaParagraphSource *source,
    const guint8 *global,gsize global_size,guint *mode)
{
  guint value=3,descriptor=3,local=3;gboolean has_descriptor=FALSE,has_local=FALSE;
  if(source->antialias) {
    for(guint i=0;i<5;i++) {
      const char *id=oma_text_antialias_id(i);
      if(strlen(id)==source->antialias_size && !memcmp(id,source->antialias,source->antialias_size))
        {descriptor=i;has_descriptor=TRUE;break;}
    }
    if(!has_descriptor)return FALSE;
  }
  if(source->local) {
    OmaTextSpan *root=oma_paragraph_parse(source->local,source->local_size,FALSE);
    GHashTable *props=oma_paragraph_properties();
    gboolean ok=oma_paragraph_merge(props,source->local,oma_text_span_member(source->local,root,"EngineDict"));
    if(ok && g_hash_table_contains(props,"AntiAlias")) {
      has_local=TRUE;ok=oma_text_antialias_value(props,"AntiAlias",&local);
    }
    g_hash_table_unref(props);if(root)oma_text_span_free(root);
    if(!ok)return FALSE;
  }
  if(global && global_size) {
    GHashTable *props=oma_text_antialias_global(global,global_size,source->index);
    if(!props)return FALSE;
    gboolean ok=!g_hash_table_contains(props,"0") || oma_text_antialias_value(props,"0",&value);
    g_hash_table_unref(props);
    if(!ok || (has_local && local!=value) || (has_descriptor && descriptor!=value))return FALSE;
  }else {
    if(!has_descriptor && !has_local)return FALSE;
    value=has_descriptor?descriptor:local;
  }
  if(has_local && has_descriptor && local!=descriptor)return FALSE;
  *mode=value;return TRUE;
}
