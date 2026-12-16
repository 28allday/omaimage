#pragma once
/* Bounded, lossless EngineData span reader for extending imported Txt2 tables.
 * Keep unknown records and binary literals byte-for-byte. No text decoding or
 * global renumbering: new entries are appended at independently counted bases. */
typedef struct _OmaTextSpan {
  gsize begin,end;
  char kind;
  GPtrArray *children;
} OmaTextSpan;

static void oma_text_span_free(gpointer value)
{
  OmaTextSpan *s=value;
  if(s->children)g_ptr_array_unref(s->children);
  g_free(s);
}
static gboolean oma_text_space(guint8 c)
{return c==' ' || c=='\t' || c=='\r' || c=='\n' || c=='\f';}
static void oma_text_skip(const guint8 *data,gsize size,gsize *p)
{while(*p<size && oma_text_space(data[*p]))++*p;}
static gboolean oma_text_delimiter(guint8 c)
{return oma_text_space(c) || c=='[' || c==']' || c=='<' || c=='>' || c=='(' || c==')' || c=='/';}

static OmaTextSpan *oma_text_span_read(const guint8 *data,gsize size,gsize *p,guint depth,guint *nodes,gboolean root)
{
  oma_text_skip(data,size,p);
  if(depth>128 || ++*nodes>262144 || *p>=size)return NULL;
  OmaTextSpan *s=g_new0(OmaTextSpan,1);s->begin=*p;
  if(root || data[*p]=='[' || (*p+1<size && data[*p]=='<' && data[*p+1]=='<')) {
    s->kind=(root || data[*p]=='<')?'d':'a';
    s->children=g_ptr_array_new_with_free_func(oma_text_span_free);
    if(!root)*p+=s->kind=='d'?2:1;
    while(TRUE) {
      oma_text_skip(data,size,p);
      /* the tagged block's NUL padding to four bytes ends a naked root */
      if(root && size-*p<=3) {gsize q=*p;while(q<size && !data[q])q++;if(q==size)*p=size;}
      if(root && *p==size)break;
      if(!root && *p<size && ((s->kind=='a' && data[*p]==']') ||
          (s->kind=='d' && *p+1<size && data[*p]=='>' && data[*p+1]=='>'))) {
        *p+=s->kind=='d'?2:1;break;
      }
      if(*p>=size)goto invalid;
      const gboolean key=s->kind=='d' && !(s->children->len%2);
      if(key && data[*p]!='/')goto invalid;
      OmaTextSpan *child=oma_text_span_read(data,size,p,depth+1,nodes,FALSE);
      if(!child)goto invalid;
      g_ptr_array_add(s->children,child);
    }
    if(s->kind=='d' && s->children->len%2)goto invalid;
  }else if(data[*p]=='(') {
    s->kind='s';guint nested=1;++*p;
    while(*p<size && nested) {
      guint8 c=data[(*p)++];
      if(c=='\\') {if(*p==size)goto invalid;++*p;}
      else if(c=='(') {if(++nested>128)goto invalid;}
      else if(c==')')--nested;
    }
    if(nested)goto invalid;
  }else {
    s->kind=data[*p]=='/'?'n':'v';
    if(s->kind=='n')++*p;
    gsize start=*p;
    while(*p<size && !oma_text_delimiter(data[*p]) && data[*p])++*p;
    if(*p==start)goto invalid;
  }
  s->end=*p;return s;
invalid:
  oma_text_span_free(s);return NULL;
}
static OmaTextSpan *oma_text_span_member(const guint8 *data,OmaTextSpan *dict,const char *key)
{
  if(!dict || dict->kind!='d')return NULL;
  OmaTextSpan *found=NULL;const gsize n=strlen(key);
  for(guint i=0;i+1<dict->children->len;i+=2) {
    OmaTextSpan *k=g_ptr_array_index(dict->children,i);
    if(k->end-k->begin==n+1 && !memcmp(data+k->begin+1,key,n)) {
      if(found)return NULL; /* Ambiguous required keys must not be extended. */
      found=g_ptr_array_index(dict->children,i+1);
    }
  }
  return found;
}
typedef struct {
  /* fonts, character sheets, paragraph sheets, frames, editors */
  gsize insert[5];
  guint count[5];
  gboolean fractional;
} OmaTextTable;

static gboolean oma_text_table_read(const guint8 *data,gsize size,OmaTextTable *table)
{
  if(!data || !size || size>64u*1024u*1024u)return FALSE;
  gsize p=0;guint nodes=0;
  OmaTextSpan *root=oma_text_span_read(data,size,&p,0,&nodes,TRUE);
  if(!root)return FALSE;
  OmaTextSpan *resources=oma_text_span_member(data,root,"0"),*engine=oma_text_span_member(data,root,"1");
  OmaTextSpan *arrays[5];const char *keys[]={"1","5","6","8"};gboolean ok=TRUE;
  for(guint i=0;i<4;i++)arrays[i]=oma_text_span_member(data,oma_text_span_member(data,resources,keys[i]),"0");
  arrays[4]=oma_text_span_member(data,engine,"1");
  for(guint i=0;i<5;i++) {
    if(!arrays[i] || arrays[i]->kind!='a' || arrays[i]->children->len>(i==0?65536u:4096u)) {ok=FALSE;break;}
    table->insert[i]=arrays[i]->end-1;table->count[i]=arrays[i]->children->len;
  }
  OmaTextSpan *fractional=oma_text_span_member(data,oma_text_span_member(data,engine,"0"),"8");
  if(!fractional || fractional->kind!='v')ok=FALSE;
  else if(fractional->end-fractional->begin==4 && !memcmp(data+fractional->begin,"true",4))table->fractional=TRUE;
  else if(fractional->end-fractional->begin==5 && !memcmp(data+fractional->begin,"false",5))table->fractional=FALSE;
  else ok=FALSE;
  oma_text_span_free(root);return ok;
}

static GString *oma_text_table_extend(const guint8 *data,gsize size,const OmaTextTable *table,GString *entries[5])
{
  gsize total=size;
  for(guint i=0;i<5;i++)total+=entries[i]->len+2;
  if(total>64u*1024u*1024u)return NULL;
  GString *s=g_string_sized_new(total);gsize p=0;
  for(guint done=0;done<5;done++) {
    guint next=5;gsize at=size;
    for(guint i=0;i<5;i++)if(table->insert[i]>=p && table->insert[i]<at) {next=i;at=table->insert[i];}
    if(next==5){g_string_free(s,TRUE);return NULL;}
    g_string_append_len(s,(const char*)data+p,at-p);g_string_append_c(s,' ');
    g_string_append_len(s,entries[next]->str,entries[next]->len);g_string_append(s," ]");p=at+1;
  }
  g_string_append_len(s,(const char*)data+p,size-p);
  while(s->len%4)g_string_append_c(s,' ');
  return s;
}

typedef struct { gsize begin,end; } OmaTextCut;
static gint oma_text_cut_compare(gconstpointer a,gconstpointer b)
{
  const OmaTextCut *x=a,*y=b;
  return (x->begin>y->begin)-(x->begin<y->begin);
}

/* A resource's Parent is an index in its own sheet table, not a character
 * style/default reference. Earlier generated paragraphs parented themselves,
 * or used a character-table index. The reference editor can open/resave those records
 * but loops when duplicating the text. Remove only unambiguous self/dangling
 * edges: they cannot supply any inherited features. Preserve every other byte,
 * including unknown tables, names, features and valid inheritance. */
static GBytes *oma_text_table_repair_parents(const guint8 *data,gsize size)
{
  if(!data || !size || size>64u*1024u*1024u)return NULL;
  gsize p=0;guint nodes=0;
  OmaTextSpan *root=oma_text_span_read(data,size,&p,0,&nodes,TRUE);
  if(!root)return NULL;
  OmaTextSpan *resources=oma_text_span_member(data,root,"0");
  GArray *cuts=g_array_new(FALSE,FALSE,sizeof(OmaTextCut));
  for(guint kind=0;kind<2;kind++) {
    const char *key=kind?"6":"5";
    OmaTextSpan *array=oma_text_span_member(data,oma_text_span_member(data,resources,key),"0");
    if(!array || array->kind!='a' || array->children->len>4096)continue;
    for(guint i=0;i<array->children->len;i++) {
      OmaTextSpan *sheet=oma_text_span_member(data,g_ptr_array_index(array->children,i),"0");
      OmaTextSpan *parent=oma_text_span_member(data,sheet,key);
      if(!parent || parent->kind!='v' || parent->end-parent->begin>10)continue;
      guint64 index=0;gboolean integer=TRUE;
      for(gsize j=parent->begin;j<parent->end;j++) {
        if(data[j]<'0' || data[j]>'9') {integer=FALSE;break;}
        index=index*10+data[j]-'0';
      }
      if(!integer || (index!=i && index<array->children->len))continue;
      for(guint j=1;j<sheet->children->len;j+=2)if(g_ptr_array_index(sheet->children,j)==parent) {
        OmaTextSpan *name=g_ptr_array_index(sheet->children,j-1);
        OmaTextCut cut={name->begin,parent->end};g_array_append_val(cuts,cut);break;
      }
    }
  }
  g_array_sort(cuts,oma_text_cut_compare);
  GString *out=g_string_sized_new(size);p=0;
  for(guint i=0;i<cuts->len;i++) {
    OmaTextCut cut=g_array_index(cuts,OmaTextCut,i);
    g_string_append_len(out,(const char*)data+p,cut.begin-p);p=cut.end;
  }
  g_string_append_len(out,(const char*)data+p,size-p);
  if(cuts->len)while(out->len%4)g_string_append_c(out,' ');
  g_array_unref(cuts);oma_text_span_free(root);
  return g_string_free_to_bytes(out);
}
