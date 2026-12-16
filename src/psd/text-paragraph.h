/* Imported uniform paragraph formatting for edited PSD text. The native
 * editor currently exposes one justification/indent for the whole layer.
 * Retain all other paragraph properties from the source, including through
 * split/merge edits. Distinct paragraph styles require an edit-range model;
 * never assign them by ordinal after a content change.
 * EngineData and Txt2 are retained independently: their field names and even
 * some value encodings differ. No guessed numeric-key conversion is used. */
#pragma once
#include "text-table.h"

typedef struct {
  const guint8 *local;
  gsize local_size;
  guint index;
  const guint8 *antialias;
  guint antialias_size;
} OmaParagraphSource;

typedef struct { const guint8 *data; gsize size,pos; guint values; } OmaParagraphReader;
static const guint8 *oma_paragraph_bytes(OmaParagraphReader *r,gsize n)
{
  if(n>r->size-r->pos)return NULL;
  const guint8 *p=r->data+r->pos;r->pos+=n;return p;
}
static gboolean oma_paragraph_u32(OmaParagraphReader *r,guint32 *value)
{
  const guint8 *p=oma_paragraph_bytes(r,4);if(!p)return FALSE;
  memcpy(value,p,4);*value=GUINT32_FROM_BE(*value);return TRUE;
}
static gboolean oma_paragraph_id(OmaParagraphReader *r,const guint8 **value,guint32 *size)
{
  if(!oma_paragraph_u32(r,size))return FALSE;
  if(!*size)*size=4;
  if(*size>4096)return FALSE;
  *value=oma_paragraph_bytes(r,*size);return *value!=NULL;
}
static gboolean oma_paragraph_unicode(OmaParagraphReader *r)
{
  guint32 n=0;return oma_paragraph_u32(r,&n) && n<=4u*1024u*1024u && oma_paragraph_bytes(r,(gsize)n*2);
}
static gboolean oma_paragraph_skip_value(OmaParagraphReader *r,const guint8 *kind,guint depth)
{
  if(depth>32 || ++r->values>131072)return FALSE;
  guint32 n=0,count=0;const guint8 *id=NULL;
  if(!memcmp(kind,"TEXT",4))return oma_paragraph_unicode(r);
  if(!memcmp(kind,"enum",4))return oma_paragraph_id(r,&id,&n) && oma_paragraph_id(r,&id,&n);
  if(!memcmp(kind,"long",4))return oma_paragraph_bytes(r,4)!=NULL;
  if(!memcmp(kind,"tdta",4))return oma_paragraph_u32(r,&n) && oma_paragraph_bytes(r,n);
  if(!memcmp(kind,"bool",4))return oma_paragraph_bytes(r,1)!=NULL;
  if(!memcmp(kind,"doub",4))return oma_paragraph_bytes(r,8)!=NULL;
  if(!memcmp(kind,"UntF",4))return oma_paragraph_bytes(r,12)!=NULL;
  const gboolean dict=!memcmp(kind,"Objc",4) || !memcmp(kind,"GlbO",4);
  if(!dict && memcmp(kind,"VlLs",4))return FALSE;
  if(dict && (!oma_paragraph_unicode(r) || !oma_paragraph_id(r,&id,&n)))return FALSE;
  if(!oma_paragraph_u32(r,&count) || count>16384)return FALSE;
  for(guint i=0;i<count;i++) {
    if(dict && !oma_paragraph_id(r,&id,&n))return FALSE;
    const guint8 *type=oma_paragraph_bytes(r,4);
    if(!type || !oma_paragraph_skip_value(r,type,depth+1))return FALSE;
  }
  return TRUE;
}
/* Read only the bounded outer type descriptor. The usual text descriptor
 * contains TEXT, enum, long and raw EngineData fields. Unknown types refuse
 * this regeneration path; they are never searched for inside binary strings. */
static gboolean oma_paragraph_source(const guint8 *data,gsize size,OmaParagraphSource *out)
{
  if(!data || size<56 || size>64u*1024u*1024u || data[0] || data[1]!=1 ||
     data[50] || data[51]!=50 || data[52] || data[53] || data[54] || data[55]!=16)return FALSE;
  OmaParagraphReader r={data,size,56};guint32 n=0,count=0;const guint8 *id=NULL;
  if(!oma_paragraph_unicode(&r) || !oma_paragraph_id(&r,&id,&n) ||
     !oma_paragraph_u32(&r,&count) || count>4096)return FALSE;
  OmaParagraphSource result={0};gboolean has_index=FALSE,ok=TRUE;
  GHashTable *keys=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
  for(guint i=0;i<count && ok;i++) {
    if(!oma_paragraph_id(&r,&id,&n) || memchr(id,0,n)){ok=FALSE;break;}
    gchar *key=g_strndup((const char*)id,n);
    if(g_hash_table_contains(keys,key)){g_free(key);ok=FALSE;break;}
    g_hash_table_add(keys,key);
    const guint8 *kind=oma_paragraph_bytes(&r,4);if(!kind){ok=FALSE;break;}
    if(!strcmp(key,"AntA") && memcmp(kind,"enum",4)){ok=FALSE;break;}
    if(!memcmp(kind,"long",4)) {
      ok=oma_paragraph_u32(&r,&n);
      if(ok && !strcmp(key,"TextIndex")){result.index=n;has_index=TRUE;}
    }else if(!memcmp(kind,"tdta",4)) {
      ok=oma_paragraph_u32(&r,&n);
      const guint8 *body=ok?oma_paragraph_bytes(&r,n):NULL;ok=body!=NULL;
      if(ok && !strcmp(key,"EngineData")){result.local=body;result.local_size=n;}
    }else if(!strcmp(key,"AntA") && !memcmp(kind,"enum",4)) {
      const guint8 *type=NULL;guint32 type_size=0;
      ok=oma_paragraph_id(&r,&type,&type_size) && type_size==4 && !memcmp(type,"Annt",4) &&
          oma_paragraph_id(&r,&result.antialias,&result.antialias_size);
    }else ok=oma_paragraph_skip_value(&r,kind,0);
  }
  g_hash_table_unref(keys);
  if(!ok || !has_index)return FALSE;
  *out=result;return TRUE;
}

/* Canonical token strings make whitespace irrelevant while retaining exact
 * scalar/literal values. Duplicate keys anywhere in retained features fail. */
static gboolean oma_paragraph_token(GString *out,const guint8 *data,OmaTextSpan *span)
{
  if(!span)return FALSE;
  if(span->kind!='d' && span->kind!='a') {
    g_string_append_len(out,(const char*)data+span->begin,span->end-span->begin);return TRUE;
  }
  gboolean ok=TRUE;GHashTable *keys=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
  g_string_append(out,span->kind=='d'?"<< ":"[ ");
  for(guint i=0;i<span->children->len && ok;i++) {
    OmaTextSpan *child=g_ptr_array_index(span->children,i);
    if(span->kind=='d' && !(i%2)) {
      gchar *key=g_strndup((const char*)data+child->begin,child->end-child->begin);
      if(g_hash_table_contains(keys,key)){g_free(key);ok=FALSE;break;}
      g_hash_table_add(keys,key);
    }
    ok=oma_paragraph_token(out,data,child);g_string_append_c(out,' ');
  }
  g_string_append(out,span->kind=='d'?">>":"]");g_hash_table_unref(keys);return ok;
}
static GHashTable *oma_paragraph_properties(void)
{return g_hash_table_new_full(g_str_hash,g_str_equal,g_free,(GDestroyNotify)g_bytes_unref);}
static gboolean oma_paragraph_merge(GHashTable *props,const guint8 *data,OmaTextSpan *dict)
{
  if(!dict || dict->kind!='d')return FALSE;
  GHashTable *keys=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);gboolean ok=TRUE;
  for(guint i=0;i+1<dict->children->len && ok;i+=2) {
    OmaTextSpan *key=g_ptr_array_index(dict->children,i),*value=g_ptr_array_index(dict->children,i+1);
    gchar *name=g_strndup((const char*)data+key->begin+1,key->end-key->begin-1);
    if(g_hash_table_contains(keys,name)){g_free(name);ok=FALSE;break;}
    g_hash_table_add(keys,g_strdup(name));
    GString *s=g_string_new("");ok=oma_paragraph_token(s,data,value);
    if(ok)g_hash_table_replace(props,name,g_string_free_to_bytes(s));
    else {g_free(name);g_string_free(s,TRUE);}
  }
  g_hash_table_unref(keys);return ok;
}
static gboolean oma_paragraph_equal_retained(GHashTable *a,GHashTable *b,const char *native_leading)
{
  /* Auto-leading ratios already have an editable per-range native model.
   * The exporter writes each current paragraph's ratio from that model;
   * only properties copied from the source need to be uniform. */
  if(g_hash_table_size(a)-g_hash_table_contains(a,native_leading)!=
     g_hash_table_size(b)-g_hash_table_contains(b,native_leading))return FALSE;
  GHashTableIter iter;gpointer key,value;g_hash_table_iter_init(&iter,a);
  while(g_hash_table_iter_next(&iter,&key,&value)) {
    if(!strcmp(key,native_leading))continue;
    GBytes *other=g_hash_table_lookup(b,key);if(!other || !g_bytes_equal(value,other))return FALSE;
  }
  return TRUE;
}
static GString *oma_paragraph_write(GHashTable *props)
{
  GString *s=g_string_new("<< ");GList *keys=g_hash_table_get_keys(props);keys=g_list_sort(keys,(GCompareFunc)strcmp);
  for(GList *it=keys;it;it=it->next) {
    GBytes *bytes=g_hash_table_lookup(props,it->data);gsize size;const void *data=g_bytes_get_data(bytes,&size);
    g_string_append_printf(s,"/%s ",(char*)it->data);g_string_append_len(s,data,size);g_string_append_c(s,' ');
  }
  g_list_free(keys);g_string_append(s,">>");return s;
}
static OmaTextSpan *oma_paragraph_parse(const guint8 *data,gsize size,gboolean naked)
{
  if(!data || !size || size>64u*1024u*1024u)return NULL;
  gsize p=0;guint nodes=0;OmaTextSpan *root=oma_text_span_read(data,size,&p,0,&nodes,naked);
  oma_text_skip(data,size,&p);
  if(root && (p!=size || root->kind!='d')){oma_text_span_free(root);root=NULL;}
  return root;
}
static OmaTextSpan *oma_paragraph_member(const guint8 *d,OmaTextSpan *p,const char *a,const char *b)
{return oma_text_span_member(d,oma_text_span_member(d,p,a),b);}
static OmaTextSpan *oma_paragraph_at(OmaTextSpan *array,guint i)
{return array && array->kind=='a' && i<array->children->len?g_ptr_array_index(array->children,i):NULL;}
static gboolean oma_paragraph_index(const guint8 *data,OmaTextSpan *span,guint *index)
{
  if(!span || span->kind!='v' || span->end-span->begin>10)return FALSE;
  guint64 n=0;for(gsize i=span->begin;i<span->end;i++) {
    if(data[i]<'0' || data[i]>'9')return FALSE;
    n=n*10+data[i]-'0';
  }
  if(n>G_MAXUINT)return FALSE;*index=n;return TRUE;
}

static GString *oma_paragraph_updated(GHashTable *source,const guint8 *data,OmaTextSpan *generated,
    const char *justify,const char *indent,const char *leading)
{
  GHashTable *result=oma_paragraph_properties(),*native=oma_paragraph_properties();
  GHashTableIter iter;gpointer key,value;g_hash_table_iter_init(&iter,source);
  while(g_hash_table_iter_next(&iter,&key,&value))g_hash_table_insert(result,g_strdup(key),g_bytes_ref(value));
  gboolean ok=oma_paragraph_merge(native,data,generated);
  g_hash_table_iter_init(&iter,native);
  while(ok && g_hash_table_iter_next(&iter,&key,&value))
    if(!g_hash_table_contains(result,key) || !strcmp(key,justify) || !strcmp(key,indent) || !strcmp(key,leading))
      g_hash_table_replace(result,g_strdup(key),g_bytes_ref(value));
  GString *written=ok?oma_paragraph_write(result):NULL;
  g_hash_table_unref(native);g_hash_table_unref(result);return written;
}
/* Known local properties contain no indices into regenerated fonts/sheets.
 * Unknown reference-bearing paragraph data needs explicit remapping before
 * this path can safely admit it. Global opaque fields retain their namespace
 * because imported Txt2 tables are extended without renumbering. */
static gboolean oma_paragraph_local_keys(GHashTable *props)
{
  static const char *keys[]={"Justification","FirstLineIndent","StartIndent","EndIndent","SpaceBefore","SpaceAfter",
    "AutoHyphenate","HyphenatedWordSize","PreHyphen","PostHyphen","ConsecutiveHyphens","Zone",
    "WordSpacing","LetterSpacing","GlyphSpacing","AutoLeading","LeadingType","Hanging","Burasagari","KinsokuOrder","EveryLineComposer"};
  GHashTableIter iter;gpointer key,value;g_hash_table_iter_init(&iter,props);
  while(g_hash_table_iter_next(&iter,&key,&value)) {
    gboolean known=FALSE;for(guint i=0;i<G_N_ELEMENTS(keys);i++)known|=!strcmp(key,keys[i]);
    if(!known) {if(g_getenv("OMA_PSD_TEXT_TRACE"))g_printerr("psdtext: unknown paragraph key %s\n",(const char *)key);return FALSE;}
    gsize n;const char *v=g_bytes_get_data(value,&n);
    if(!n || v[0]=='<' || v[0]=='(' || v[0]=='/') {if(g_getenv("OMA_PSD_TEXT_TRACE"))g_printerr("psdtext: paragraph key %s value %.*s\n",(const char *)key,(int)MIN(n,40),v);return FALSE;}
  }
  return TRUE;
}
/* Recent The reference editor saves may contain only Txt2. These scalar/array mappings
 * are independently visible in paired local/global PSD records. Keep
 * the complete numeric features too, including their opaque newer fields.
 * Legacy local Burasagari is Boolean; Txt2 retains its full enum. PSD
 * writes its unlimited global hyphen limit (0) as legacy local limit 8. */
static gboolean oma_paragraph_local_from_global(GHashTable *local,GHashTable *global)
{
  static const char *names[][2]={{"0","Justification"},{"1","FirstLineIndent"},{"2","StartIndent"},
    {"3","EndIndent"},{"4","SpaceBefore"},{"5","SpaceAfter"},{"7","AutoLeading"},{"8","LeadingType"},
    {"9","AutoHyphenate"},{"10","HyphenatedWordSize"},{"11","PreHyphen"},{"12","PostHyphen"},
    {"13","ConsecutiveHyphens"},{"14","Zone"},{"17","WordSpacing"},{"18","LetterSpacing"},
    {"19","GlyphSpacing"},{"21","Hanging"},{"24","Burasagari"},{"25","KinsokuOrder"},{"29","EveryLineComposer"}};
  for(guint i=0;i<G_N_ELEMENTS(names);i++) {
    GBytes *value=g_hash_table_lookup(global,names[i][0]);if(!value)return FALSE;
    gsize n;const char *data=g_bytes_get_data(value,&n);GBytes *copy=NULL;
    if(!strcmp(names[i][0],"24")) {
      if(n!=1 || data[0]<'0' || data[0]>'2')return FALSE;
      copy=g_bytes_new_static(data[0]=='0'?"false":"true",data[0]=='0'?5:4);
    }else if(!strcmp(names[i][0],"13") && n==1 && data[0]=='0')copy=g_bytes_new_static("8",1);
    else copy=g_bytes_ref(value);
    g_hash_table_insert(local,g_strdup(names[i][1]),copy);
  }
  return oma_paragraph_local_keys(local);
}
/* On success both returned dictionaries own their bytes. Source buffers are
 * immutable, and no output table is committed until regeneration succeeds. */
static gboolean oma_paragraph_uniform(const OmaParagraphSource *source,const guint8 *global,gsize global_size,
    GHashTable **local_out,GHashTable **global_out)
{
  const guint8 *local=source->local;
  OmaTextSpan *lr=source->local_size?oma_paragraph_parse(local,source->local_size,FALSE):NULL,*gr=oma_paragraph_parse(global,global_size,TRUE);
  if((source->local_size && !lr) || !gr){if(lr)oma_text_span_free(lr);if(gr)oma_text_span_free(gr);return FALSE;}
  OmaTextSpan *lp=oma_paragraph_member(local,lr,"EngineDict","ParagraphRun");
  OmaTextSpan *la=oma_text_span_member(local,lp,"RunArray");
  OmaTextSpan *ld=oma_paragraph_member(local,oma_text_span_member(local,lp,"DefaultRunData"),"ParagraphSheet","Properties");
  OmaTextSpan *resources=oma_text_span_member(local,lr,"ResourceDict");
  guint normal=0;
  gboolean normal_ok=oma_paragraph_index(local,oma_text_span_member(local,resources,"TheNormalParagraphSheet"),&normal);
  OmaTextSpan *base=oma_text_span_member(local,oma_paragraph_at(oma_text_span_member(local,resources,"ParagraphSheetSet"),normal),"Properties");
  OmaTextSpan *ge=oma_text_span_member(global,gr,"1"),*editors=oma_text_span_member(global,ge,"1");
  OmaTextSpan *body=oma_text_span_member(global,oma_paragraph_at(editors,source->index),"0");
  OmaTextSpan *ga=oma_paragraph_member(global,body,"5","0"),*gd=oma_text_span_member(global,ge,"3");
  /* Local EngineData may compact uniform paragraph properties into one
   * run while Txt2 has a run per paragraph. Prove each representation's
   * retained properties uniform independently; their run counts need not
   * match, and neither stream may hide a differing paragraph style. */
  gboolean ok=ga && ga->kind=='a' && ga->children->len && ga->children->len<=4096 &&
      (!lr || (normal_ok && base && la && la->kind=='a' &&
               la->children->len && la->children->len<=4096));
  GHashTable *first_l=NULL,*first_g=NULL;
  for(guint i=0;ok && i<ga->children->len;i++) {
    GHashTable *g=oma_paragraph_properties();
    OmaTextSpan *gprops=oma_text_span_member(global,oma_paragraph_member(global,oma_paragraph_at(ga,i),"0","0"),"5");
    /* A paragraph without its own properties uses the defaults. */
    ok=oma_paragraph_merge(g,global,gd) && (!gprops || oma_paragraph_merge(g,global,gprops));
    if(!ok && g_getenv("OMA_PSD_TEXT_TRACE"))
      g_printerr("psdtext: global paragraph merge failed (defaults %d, own %d)\n",gd?gd->kind:0,gprops?gprops->kind:0);
    if(i)ok=ok && oma_paragraph_equal_retained(g,first_g,"7");
    if(!i && ok)first_g=g;else g_hash_table_unref(g);
  }
  for(guint i=0;ok && lr && i<la->children->len;i++) {
    GHashTable *l=oma_paragraph_properties();
    OmaTextSpan *lprops=oma_paragraph_member(local,oma_paragraph_at(la,i),"ParagraphSheet","Properties");
    ok=oma_paragraph_merge(l,local,base) && (!ld || oma_paragraph_merge(l,local,ld)) &&
        oma_paragraph_merge(l,local,lprops) && oma_paragraph_local_keys(l);
    if(i)ok=ok && oma_paragraph_equal_retained(l,first_l,"AutoLeading");
    if(!i && ok)first_l=l;else g_hash_table_unref(l);
  }
  if(ok && !lr) {
    first_l=oma_paragraph_properties();
    ok=oma_paragraph_local_from_global(first_l,first_g);
  }
  if(lr)oma_text_span_free(lr);oma_text_span_free(gr);
  if(!ok){if(first_l)g_hash_table_unref(first_l);if(first_g)g_hash_table_unref(first_g);return FALSE;}
  *local_out=first_l;*global_out=first_g;return TRUE;
}
