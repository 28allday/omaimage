

#pragma once
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <string.h>

#define OMA_PSD_SOURCE_FILE "oma-psd-smart-source-file-v1"
#define OMA_PSD_SOURCE_INFO "oma-psd-smart-source-info-v1"
#define OMA_SMART_SOURCE_FILE "oma-smart-source-file-v1"
#define OMA_PSD_FILTER_CACHE_FILE "oma-psd-filter-cache-file-v1"
#define OMA_PSD_FILTER_PIXELS_FILE "oma-psd-filter-pixels-source-v1"
#define OMA_SOURCE_CHUNK (64 * 1024)

/* The caller installs its progress callback on the calling
 * thread. Workers never dispatch UI callbacks, and hashing stays exact. */
static void (*oma_source_progress_callback)(void);
static GThread *oma_source_progress_thread;
static gint64 oma_source_progress_last;
static inline void oma_source_progress_set(void (*callback)(void))
{
  oma_source_progress_callback=callback;
  oma_source_progress_thread=g_thread_self();oma_source_progress_last=0;
}
static inline void oma_source_progress(void)
{
  if(!oma_source_progress_callback || g_thread_self()!=oma_source_progress_thread)return;
  const gint64 now=g_get_monotonic_time();
  if(now-oma_source_progress_last<100000)return;
  oma_source_progress_last=now;oma_source_progress_callback();
}

static inline gboolean oma_source_tag(const char *name)
{
  return !g_strcmp0(name,OMA_PSD_SOURCE_FILE) || !g_strcmp0(name,OMA_SMART_SOURCE_FILE) ||
         !g_strcmp0(name,OMA_PSD_FILTER_CACHE_FILE) || !g_strcmp0(name,OMA_PSD_FILTER_PIXELS_FILE);
}

/* sha256:size:extension, NUL terminated; only local cache basenames are made. */
static inline gboolean oma_source_ref_parse(const char *ref,guint64 *size,const char **extension)
{
  if(!ref || strlen(ref)>100 || strlen(ref)<69 || ref[64]!=':')return FALSE;
  for(guint i=0;i<64;i++)if(!g_ascii_isxdigit(ref[i]) || g_ascii_isupper(ref[i]))return FALSE;
  if(!g_ascii_isdigit(ref[65]))return FALSE;
  gchar *end=NULL;errno=0;guint64 n=g_ascii_strtoull(ref+65,&end,10);
  if(errno==ERANGE || !n || !end || *end!=':' || (strcmp(end+1,"psd") && strcmp(end+1,"feid")))return FALSE;
  if(size)*size=n;
  if(extension)*extension=end+1;
  return TRUE;
}

static inline gchar *oma_source_path(const char *ref)
{
  const char *ext=NULL;if(!oma_source_ref_parse(ref,NULL,&ext))return NULL;
  gchar *name=g_strdup_printf("%.64s.%s",ref,ext);
  gchar *path=g_build_filename(oma_source_cache_directory(),"oma-smart-sources",name,NULL);
  g_free(name);return path;
}

static inline GFileOutputStream *oma_source_temp(gchar **path,GError **error)
{
  gchar *directory=g_build_filename(oma_source_cache_directory(),"oma-smart-sources",NULL);
  if(g_mkdir_with_parents(directory,0700)) {
    g_set_error(error,G_IO_ERROR,g_io_error_from_errno(errno),"Cannot create Smart Object disk cache: %s",g_strerror(errno));
    g_free(directory);return NULL;
  }
  gchar *uuid=g_uuid_string_random(),*name=g_strconcat(".source-",uuid,NULL);
  *path=g_build_filename(directory,name,NULL);
  GFile *file=g_file_new_for_path(*path);
  GFileOutputStream *out=g_file_create(file,G_FILE_CREATE_PRIVATE,NULL,error);
  g_object_unref(file);g_free(directory);g_free(uuid);g_free(name);return out;
}

static inline gboolean oma_source_verify(const char *ref,GError **error);
static inline gchar *oma_source_finish(const char *temporary,GChecksum *hash,guint64 size,const char *ext,GError **error)
{
  gchar *ref=g_strdup_printf("%s:%" G_GUINT64_FORMAT ":%s",g_checksum_get_string(hash),size,ext);
  gchar *path=oma_source_path(ref);
  if(path && oma_source_verify(ref,NULL)) {g_unlink(temporary);g_free(path);return ref;}
  if(!path || g_rename(temporary,path)) {
    g_set_error(error,G_IO_ERROR,g_io_error_from_errno(errno),"Cannot preserve Smart Object in disk cache: %s",g_strerror(errno));
    g_clear_pointer(&ref,g_free);
  }
  g_free(path);return ref;
}

/* Exactly length bytes from the current input position. No partial cache
 * entry is published on truncation, write/close failure or a hash mismatch. */
static inline gchar *oma_source_store(GInputStream *input,guint64 length,const char *ext,const char *expected,GError **error)
{
  gchar *temporary=NULL,*ref=NULL;
  GFileOutputStream *out=oma_source_temp(&temporary,error);
  GChecksum *hash=g_checksum_new(G_CHECKSUM_SHA256);
  guint8 block[OMA_SOURCE_CHUNK];guint64 remaining=length;
  gboolean ok=out && length>0;
  while(ok && remaining) {
    gsize count=(gsize)MIN(remaining,sizeof block),got=0;
    ok=g_input_stream_read_all(input,block,count,&got,NULL,error);
    if(ok && got!=count) {g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_PARTIAL_INPUT,"Truncated embedded Smart Object source.");ok=FALSE;}
    if(ok)ok=g_output_stream_write_all(G_OUTPUT_STREAM(out),block,count,NULL,NULL,error);
    if(ok) {g_checksum_update(hash,block,count);remaining-=count;}
    oma_source_progress();
  }
  if(out && ok)ok=g_output_stream_close(G_OUTPUT_STREAM(out),NULL,error);
  if(ok && expected && strncmp(expected,g_checksum_get_string(hash),64)) {
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Embedded Smart Object checksum does not match.");ok=FALSE;
  }
  if(ok)ref=oma_source_finish(temporary,hash,length,ext,error);
  g_clear_object(&out);if(temporary)g_unlink(temporary);
  g_free(temporary);g_checksum_free(hash);return ref;
}

static inline gboolean oma_source_verify(const char *ref,GError **error)
{
  guint64 length=0;gchar *path=oma_source_path(ref);
  if(!path || !oma_source_ref_parse(ref,&length,NULL)) {
    g_free(path);g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid Smart Object cache reference.");return FALSE;
  }
  GFile *file=g_file_new_for_path(path);g_free(path);
  GFileInputStream *in=g_file_read(file,NULL,error);g_object_unref(file);
  if(!in)return FALSE;
  GChecksum *hash=g_checksum_new(G_CHECKSUM_SHA256);guint8 block[OMA_SOURCE_CHUNK];guint64 total=0;
  gssize got;gboolean ok=TRUE;
  while((got=g_input_stream_read(G_INPUT_STREAM(in),block,sizeof block,NULL,error))>0) {
    total+=got;g_checksum_update(hash,block,got);
    oma_source_progress();
    if(total>length) {ok=FALSE;break;}
  }
  ok=ok && got>=0 && total==length && !strncmp(ref,g_checksum_get_string(hash),64);
  if(!ok && (!error || !*error))g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Smart Object disk cache is missing or damaged.");
  g_checksum_free(hash);g_object_unref(in);return ok;
}

static inline gchar *oma_source_store_bytes(const void *data,gsize size,const char *ext,GError **error)
{
  GInputStream *in=g_memory_input_stream_new_from_data(data,size,NULL);
  gchar *ref=oma_source_store(in,size,ext,NULL,error);g_object_unref(in);return ref;
}

/* Whether any cache entry of this type has exactly length bytes. */
static inline gboolean oma_source_size_cached(guint64 length,const char *ext)
{
  gchar *directory=g_build_filename(oma_source_cache_directory(),"oma-smart-sources",NULL),*suffix=g_strconcat(".",ext,NULL);
  GDir *dir=g_dir_open(directory,0,NULL);const char *name;gboolean found=FALSE;
  while(dir && !found && (name=g_dir_read_name(dir))) {
    if(strlen(name)!=64+strlen(suffix) || !g_str_has_suffix(name,suffix))continue;
    gchar *path=g_build_filename(directory,name,NULL);GStatBuf st;
    found=!g_stat(path,&st) && (guint64)st.st_size==length;g_free(path);
  }
  if(dir)g_dir_close(dir);
  g_free(suffix);g_free(directory);return found;
}

/* Reopening a document finds its sources cached already. Hash a seekable
 * input without writing it, then compare the entry with the input byte for
 * byte: equal bytes are exactly what oma_source_verify accepts, without the
 * temporary copy, its unlink and a second hash. A miss, a damaged entry or a
 * short read rewinds and stores as before, so the reference, the published
 * entry and every error are unchanged. A size no entry has skips the probe. */
static inline gchar *oma_source_store_seekable(GInputStream *input,guint64 length,const char *ext,GError **error)
{
  GSeekable *seek=G_IS_SEEKABLE(input) ? G_SEEKABLE(input):NULL;
  if(!seek || !g_seekable_can_seek(seek) || !length || !oma_source_size_cached(length,ext))
    return oma_source_store(input,length,ext,NULL,error);
  const goffset start=g_seekable_tell(seek);
  GChecksum *hash=g_checksum_new(G_CHECKSUM_SHA256);
  guint8 *block=g_malloc(2*OMA_SOURCE_CHUNK),*other=block+OMA_SOURCE_CHUNK;
  guint64 remaining=length;gboolean same=TRUE;
  while(same && remaining) {
    gsize count=(gsize)MIN(remaining,OMA_SOURCE_CHUNK),got=0;
    same=g_input_stream_read_all(input,block,count,&got,NULL,NULL) && got==count;
    if(same) {g_checksum_update(hash,block,count);remaining-=count;}
    oma_source_progress();
  }
  gchar *ref=same ? g_strdup_printf("%s:%" G_GUINT64_FORMAT ":%s",g_checksum_get_string(hash),length,ext):NULL;
  gchar *path=ref ? oma_source_path(ref):NULL;
  GFile *file=path ? g_file_new_for_path(path):NULL;
  GFileInputStream *cached=file ? g_file_read(file,NULL,NULL):NULL;
  same=cached && g_seekable_seek(seek,start,G_SEEK_SET,NULL,NULL);
  for(remaining=length;same && remaining;) {
    gsize count=(gsize)MIN(remaining,OMA_SOURCE_CHUNK),got=0,had=0;
    same=g_input_stream_read_all(input,block,count,&got,NULL,NULL) && got==count &&
         g_input_stream_read_all(G_INPUT_STREAM(cached),other,count,&had,NULL,NULL) && had==count &&
         !memcmp(block,other,count);
    remaining-=count;
    oma_source_progress();
  }
  if(same) {gsize extra=0;same=g_input_stream_read_all(G_INPUT_STREAM(cached),other,1,&extra,NULL,NULL) && !extra;}
  g_clear_object(&cached);g_clear_object(&file);g_free(path);g_free(block);g_checksum_free(hash);
  if(same)return ref;
  g_free(ref);
  return g_seekable_seek(seek,start,G_SEEK_SET,NULL,error) ? oma_source_store(input,length,ext,NULL,error):NULL;
}
