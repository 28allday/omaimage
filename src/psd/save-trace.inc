/* Optional main-thread observation; no pumping, sync or copy policy changes. */
#pragma once
#include <stdint.h>
typedef struct {
  const char *stage;
  guint64 start,end,bytes;
  int result;
} OmaSaveTraceRecord;
#define OMA_SAVE_TRACE_LIMIT 4096
static OmaSaveTraceRecord save_trace_records[OMA_SAVE_TRACE_LIMIT];
static guint save_trace_count,save_trace_dropped,save_trace_active;
static gboolean save_trace_enabled(void)
{
  static int enabled=-1;
  if(enabled<0)enabled=!g_strcmp0(g_getenv("OMA_SAVE_TRACE"),"1");
  return enabled;
}
uint64_t oma_save_trace_begin(const char *stage,uint64_t bytes)
{
  if(!save_trace_enabled())return 0;
  if(save_trace_count==OMA_SAVE_TRACE_LIMIT) {++save_trace_dropped;return 0;}
  const guint index=save_trace_count++;
  save_trace_records[index]=(OmaSaveTraceRecord){stage,g_get_monotonic_time(),0,bytes,-1};
  ++save_trace_active;return index+1;
}
void oma_save_trace_end(uint64_t token,int result)
{
  if(!token || token>save_trace_count)return;
  OmaSaveTraceRecord *record=&save_trace_records[token-1];
  if(record->end)return;
  record->end=g_get_monotonic_time();record->result=result;--save_trace_active;
}
static void save_trace_completed(const char *stage,guint64 start,guint64 end,guint64 bytes,int result)
{
  if(save_trace_count==OMA_SAVE_TRACE_LIMIT) {++save_trace_dropped;return;}
  save_trace_records[save_trace_count++]=(OmaSaveTraceRecord){stage,start,end,bytes,result};
}
void oma_save_trace_gap(uint64_t microseconds)
{
  if(microseconds<100000 || !save_trace_enabled())return;
  const guint64 now=g_get_monotonic_time();
  save_trace_completed("probe.dispatch-gap",now>microseconds?now-microseconds:0,now,0,-1);
}
/* Optional deeper pass: timestamps each bounded I/O call, records only >=100ms.
 * Keep this off for the first stage-only attribution run. */
static gint64 save_trace_io_clock(void)
{
  static int enabled=-1;
  if(enabled<0)enabled=save_trace_enabled() && !g_strcmp0(g_getenv("OMA_SAVE_TRACE_IO"),"1");
  return enabled?g_get_monotonic_time():0;
}
static void save_trace_io_slow(const char *stage,gint64 start,guint64 bytes,int result)
{
  if(!start)return;
  const gint64 now=g_get_monotonic_time();
  if(now-start>=100000)save_trace_completed(stage,start,now,bytes,result);
}
void oma_save_trace_dump(void)
{
  if(!save_trace_enabled() || save_trace_active)return;
  for(guint i=0;i<save_trace_count;i++) {
    const OmaSaveTraceRecord *r=&save_trace_records[i];
    fprintf(stderr,"oma-save-span: stage=%s beginUs=%" G_GUINT64_FORMAT
      " endUs=%" G_GUINT64_FORMAT " durationUs=%" G_GUINT64_FORMAT
      " bytes=%" G_GUINT64_FORMAT " result=%d\n",r->stage,r->start,r->end,r->end-r->start,r->bytes,r->result);
  }
  if(save_trace_dropped)fprintf(stderr,"oma-save-span: dropped=%u\n",save_trace_dropped);
  save_trace_count=save_trace_dropped=0;
}
typedef struct {guint64 token;int result;} OmaSaveTraceSpan;
static OmaSaveTraceSpan save_trace_span(const char *stage,guint64 bytes)
{ return (OmaSaveTraceSpan){oma_save_trace_begin(stage,bytes),-1}; }
static void save_trace_span_clear(OmaSaveTraceSpan *span)
{ oma_save_trace_end(span->token,span->result); }
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(OmaSaveTraceSpan,save_trace_span_clear)
