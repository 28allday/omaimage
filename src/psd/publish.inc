/* Atomic PSD/PSB publication. Strip only the identified legacy XCF resource;
 * its payload is skipped without allocating, parsing or opening it. */
#include "save-trace.inc"
static guint32 psd_file_u32(const guint8 *p)
{ return ((guint32)p[0]<<24)|((guint32)p[1]<<16)|((guint32)p[2]<<8)|p[3]; }
static gboolean psd_file_read(FILE *file,guint64 at,void *data,gsize size)
{ return at<=G_MAXINT64 && !fseeko(file,at,SEEK_SET) && fread(data,1,size,file)==size; }
static gboolean psd_file_transfer(FILE *file,guint64 at,guint64 size,GOutputStream *out,GError **error)
{
  guint8 buffer[65536];
  if(at>G_MAXINT64 || fseeko(file,at,SEEK_SET))return FALSE;
  while(size) {
    const gsize count=MIN(size,sizeof buffer);
    const gint64 read_at=save_trace_io_clock();
    const gsize got=fread(buffer,1,count,file);
    save_trace_io_slow("publish.read",read_at,count,got==count);
    if(got!=count)return FALSE;
    const gint64 write_at=save_trace_io_clock();
    const gboolean written=g_output_stream_write_all(out,buffer,count,NULL,NULL,error);
    save_trace_io_slow("publish.write",write_at,count,written);
    if(!written)return FALSE;
    size-=count;
    const gint64 pump_at=save_trace_io_clock();oma_source_progress();
    save_trace_io_slow("publish.progress-callback",pump_at,0,1);
  }
  return TRUE;
}
static gboolean document_publish(const char *source,const char *target,GError **error)
{
  g_auto(OmaSaveTraceSpan) total_trace=save_trace_span("publish.total",0);
  FILE *input;
  { g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.open-input",0);
    input=g_fopen(source,"rb");trace.result=input!=NULL; }
  guint8 header[30],word[4];
  GFileOutputStream *output=NULL;GArray *skip=g_array_new(FALSE,FALSE,sizeof(guint64)*2);
  gboolean ok=FALSE;guint64 size=0,length_at=0,start=0,end=0,removed=0;
  {
  g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.scan-resources",0);
  if(!input || fseeko(input,0,SEEK_END) || ftello(input)<0)goto done;
  size=ftello(input);
  if(!psd_file_read(input,0,header,sizeof header) || memcmp(header,"8BPS\0",5) ||
     (header[5]!=1 && header[5]!=2))goto done;
  length_at=30u+(guint64)psd_file_u32(header+26);
  if(!psd_file_read(input,length_at,word,4))goto done;
  start=length_at+4;end=start+psd_file_u32(word);
  if(end>size)goto done;
  for(guint64 at=start;at<end;) {
    guint8 block[7];
    if(!psd_file_read(input,at,block,7) || memcmp(block,"8BIM",4))goto done;
    const guint name_size=block[6],padded=(name_size+2)&~1u;
    const guint64 length=at+6+padded;
    if(length+4>end || !psd_file_read(input,length,word,4))goto done;
    const guint32 bytes=psd_file_u32(word);const guint64 data=length+4,next=data+bytes+(bytes&1u);
    if(next>end)goto done;
    if(block[4]==0x13 && block[5]==0x87 && name_size==22 && bytes>=16) {
      guint8 name[22],magic[16];
      if(!psd_file_read(input,at+7,name,sizeof name) || !psd_file_read(input,data,magic,sizeof magic))goto done;
      if(!memcmp(name,"OmaImage working state",22) && !memcmp(magic,"OmaImage-XCF-v1\0\0",16)) {
        const guint64 range[2]={at,next};g_array_append_vals(skip,range,1);removed+=next-at;
      }
    }
    at=next;
  }
  }
  { g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.open-output",0);
    GFile *destination=g_file_new_for_path(target);
    output=g_file_replace(destination,NULL,FALSE,G_FILE_CREATE_NONE,NULL,error);g_object_unref(destination);
    trace.result=output!=NULL;
  }
  if(!output)goto done;
  {
  g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.copy",size);
  GOutputStream *stream=G_OUTPUT_STREAM(output);
  ok=psd_file_transfer(input,0,length_at,stream,error);
  const guint32 resources=GUINT32_TO_BE((guint32)(end-start-removed));
  if(ok)ok=g_output_stream_write_all(stream,&resources,4,NULL,NULL,error);
  guint64 cursor=start;
  for(guint i=0;ok && i<skip->len;i++) {
    const guint64 *range=(const guint64 *)(skip->data+(gsize)i*2*sizeof(guint64));
    ok=psd_file_transfer(input,cursor,range[0]-cursor,stream,error);cursor=range[1];
  }
  if(ok)ok=psd_file_transfer(input,cursor,size-cursor,stream,error);
  trace.result=ok;
  }
done:
  if(output) {
    g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.close-output",size);
    if(ok)ok=g_output_stream_close(G_OUTPUT_STREAM(output),NULL,error);
    else {
      GCancellable *cancel=g_cancellable_new();g_cancellable_cancel(cancel);
      g_output_stream_close(G_OUTPUT_STREAM(output),cancel,NULL);g_object_unref(cancel);
    }
  }
  if(!ok && (!error || !*error))g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Could not publish the complete layered document. The previous file has been kept.");
  { g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.release-output",0);
    g_clear_object(&output); }
  if(input) { g_auto(OmaSaveTraceSpan) trace=save_trace_span("publish.close-input",0);fclose(input); }
  g_array_unref(skip);total_trace.result=ok;return ok;
}
