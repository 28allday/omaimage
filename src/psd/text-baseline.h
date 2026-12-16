#pragma once
#include <math.h>
#include "text-paragraph.h"

/* A frame reference is independent of TextIndex. -1 means the original
 * default ascender policy; a nonnegative value is an explicit pixel baseline.
 * Other policies remain unsupported until their actual layout is implemented. */
static gboolean oma_text_baseline_read(const guint8 *data,gsize size,guint editor_index,double *baseline)
{
  OmaTextSpan *root=oma_paragraph_parse(data,size,TRUE);
  if(!root)return FALSE;
  OmaTextSpan *engine=oma_text_span_member(data,root,"1");
  OmaTextSpan *editor=oma_paragraph_at(oma_text_span_member(data,engine,"1"),editor_index);
  OmaTextSpan *refs=oma_paragraph_member(data,editor,"1","0");
  guint frame_index=0,kind=0;
  gboolean ok=refs && refs->kind=='a' && refs->children->len==1 &&
      oma_paragraph_index(data,oma_text_span_member(data,oma_paragraph_at(refs,0),"0"),&frame_index);
  OmaTextSpan *frames=oma_text_span_member(data,oma_paragraph_member(data,root,"0","8"),"0");
  OmaTextSpan *geometry=oma_paragraph_member(data,oma_paragraph_at(frames,frame_index),"0","2");
  GHashTable *properties=oma_paragraph_properties();
  ok=ok && oma_paragraph_merge(properties,data,geometry) &&
      oma_paragraph_index(data,oma_text_span_member(data,geometry,"0"),&kind) && kind==1;
  OmaTextSpan *setting=oma_text_span_member(data,geometry,"10");
  double value=-1;
  if(ok && setting) {
    guint mode=0;
    OmaTextSpan *number=oma_text_span_member(data,setting,"1");
    ok=setting->kind=='d' && setting->children->len==4 &&
        oma_paragraph_index(data,oma_text_span_member(data,setting,"0"),&mode) && mode==2 &&
        number && number->kind=='v' && number->end-number->begin<64;
    if(ok) {
      gchar *token=g_strndup((const char*)data+number->begin,number->end-number->begin),*end=NULL;
      value=g_ascii_strtod(token,&end);
      ok=end!=token && !*end && !strpbrk(token,"eE") && isfinite(value);
      /* Integers in this real-valued EngineData field encode16.16. */
      if(!strchr(token,'.'))value/=65536.;
      ok=ok && value>=0 && value<=100000;g_free(token);
    }
  }
  g_hash_table_unref(properties);oma_text_span_free(root);
  if(ok)*baseline=value;
  return ok;
}
