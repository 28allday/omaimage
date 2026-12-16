/* ZIP channels of one layer are read in file order, then inflated together.
 * Each job runs the unchanged read_channel_data over its own copy of the
 * compressed bytes, so pixels, stream position and the first error in channel
 * order are those of the sequential decode. Only plain C and zlib run off the
 * main thread; libgimp is never called there. */
typedef struct
{
  PSDchannel *channel;
  guint16     bps, compression;
  guint32     length;
  gpointer    data;
  GError     *error;
  gint        result;
} OmaZipJob;

typedef struct
{
  GPtrArray *jobs;
  gint       next;
} OmaZipRun;

static void
oma_zip_job_free (gpointer data)
{
  OmaZipJob *job = data;
  g_free (job->data);g_clear_error (&job->error);g_free (job);
}

/* The read read_channel_data makes; a short read fails here as it would there. */
static gboolean
oma_zip_queue (GPtrArray *jobs, PSDchannel *channel, guint16 bps, guint16 compression,
               GInputStream *input, guint32 length, GError **error)
{
  gpointer data = g_malloc (length);
  if (psd_read (input, data, length, error) < length)
    {
      psd_set_error (error);g_free (data);return FALSE;
    }
  OmaZipJob *job = g_new0 (OmaZipJob, 1);
  job->channel = channel;job->bps = bps;job->compression = compression;
  job->length = length;job->data = data;
  g_ptr_array_add (jobs, job);
  return TRUE;
}

static gpointer
oma_zip_worker (gpointer data)
{
  OmaZipRun *run = data;
  gint i;
  while ((i = g_atomic_int_add (&run->next, 1)) < (gint) run->jobs->len)
    {
      OmaZipJob    *job = g_ptr_array_index (run->jobs, i);
      GInputStream *in  = g_memory_input_stream_new_from_data (job->data, job->length, NULL);
      job->result = read_channel_data (job->channel, job->bps, job->compression,
                                       NULL, in, job->length, &job->error);
      g_object_unref (in);g_clear_pointer (&job->data, g_free);
    }
  return NULL;
}

static gboolean
oma_zip_run (GPtrArray *jobs, GError **error)
{
  OmaZipRun run = { jobs, 0 };
  GThread  *threads[MAX_CHANNELS];
  guint     started = 0;
  const guint workers = MIN (jobs->len, (guint) g_get_num_processors ());
  /* A thread that cannot start leaves its share to the others. */
  for (guint i = 1; i < workers && started < G_N_ELEMENTS (threads); i++)
    {
      GThread *thread = g_thread_try_new ("psd-inflate", oma_zip_worker, &run, NULL);
      if (thread)threads[started++] = thread;
    }
  oma_zip_worker (&run);
  for (guint i = 0; i < started; i++)g_thread_join (threads[i]);
  for (guint i = 0; i < jobs->len; i++)
    {
      OmaZipJob *job = g_ptr_array_index (jobs, i);
      if (job->result < 1)
        {
          if (job->error)g_propagate_error (error, g_steal_pointer (&job->error));
          return FALSE;
        }
    }
  g_ptr_array_set_size (jobs, 0);
  return TRUE;
}
