/* Bounded, streaming index of PSD FEid/FXid filter masks. Colour caches are indexed
 * without allocating their samples. The final extra plane is the shared Smart Filter mask,
 * indexed by the placement UUID, not the embedded source UUID. RLE rows use 32-bit lengths
 * even in a PSD (version 1). */
#pragma once
#include <gio/gio.h>
#include <string.h>
#include <zlib.h>

#define OMA_SMART_MASK_LIMIT (128u * 1024u * 1024u)
typedef struct {
  guint64 offset, length;
  guint16 compression;
  gboolean present;
} OmaSmartCacheChannel;

typedef struct {
  gint32 left, top, right, bottom;
  guint32 depth;
  guint16 compression;
  guint64 offset, length;
  guint64 cache_offset, cache_length;
  gint32 cache_left, cache_top, cache_right, cache_bottom;
  guint32 max_channels;
  OmaSmartCacheChannel rgba[4];
  gboolean present;
} OmaSmartMaskRecord;

typedef struct {
  GInputStream *stream;
  guint64 position, end;
  GError **error;
} OmaMaskReader;

static gboolean
oma_mask_invalid (OmaMaskReader *r)
{
  if (!r->error || !*r->error)
    g_set_error_literal (r->error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                         "Invalid PSD Smart Filter mask data.");
  return FALSE;
}

static gboolean
oma_mask_seek (OmaMaskReader *r, guint64 position)
{
  if (position > r->end || position > G_MAXINT64)
    return oma_mask_invalid (r);
  if (!g_seekable_seek (G_SEEKABLE (r->stream), position, G_SEEK_SET, NULL, r->error))
    return FALSE;
  r->position = position;
  return TRUE;
}

static gboolean
oma_mask_read (OmaMaskReader *r, void *bytes, gsize length)
{
  gsize got = 0;
  if (r->position > r->end || length > r->end - r->position)
    return oma_mask_invalid (r);
  if (!g_input_stream_read_all (r->stream, bytes, length, &got, NULL, r->error))
    return FALSE;
  if (got != length) return oma_mask_invalid (r);
  r->position += length;
  return TRUE;
}

static gboolean
oma_mask_uint (OmaMaskReader *r, guint bytes, guint64 *value)
{
  guint8 raw[8];
  if (bytes > sizeof raw || !oma_mask_read (r, raw, bytes)) return FALSE;
  *value = 0;
  for (guint i = 0; i < bytes; i++) *value = (*value << 8) | raw[i];
  return TRUE;
}

/* A failed index is discarded in full. Never mistake a truncated mask for
 * an all-white mask. No allocation depends on the colour-cache dimensions. */
static GHashTable *
oma_smart_mask_index_records (GInputStream *input, guint64 offset, guint64 length,
                              gboolean has_version, GError **error)
{
  OmaMaskReader r = { input, offset, offset, error };
  guint64 version;
  GHashTable *index = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  if (offset > G_MAXINT64 || length > (guint64) G_MAXINT64 - offset)
    goto invalid;
  r.end = offset + length;
  if (!oma_mask_seek (&r, offset)) goto failed;
  if (has_version)
    {
      if (!oma_mask_uint (&r, 4, &version)) goto failed;
      if (version < 1 || version > 3) goto invalid;
    }
  while (r.position < r.end)
    {
      guint64 record_size, id_length, record_version, body_size, value;
      gchar id[256];
      if (g_hash_table_size (index) >= 4096) goto invalid;
      if (!oma_mask_uint (&r, 8, &record_size)) goto failed;
      const guint64 start = r.position;
      if (record_size > r.end - start) goto invalid;
      const guint64 global_end = r.end, end = start + record_size;
      r.end = end;
      if (!oma_mask_uint (&r, 1, &id_length)) goto failed;
      if (!id_length || id_length > 255 ||
          !oma_mask_read (&r, id, id_length)) goto invalid;
      id[id_length] = 0;
      if (memchr (id, 0, id_length) || !g_utf8_validate (id, id_length, NULL) ||
          g_hash_table_contains (index, id)) goto invalid;
      if (!oma_mask_uint (&r, 4, &record_version) ||
          !oma_mask_uint (&r, 8, &body_size)) goto failed;
      if (record_version > 1 || body_size < 24 || body_size > r.end - r.position)
        goto invalid;
      const guint64 body_end = r.position + body_size;
      OmaSmartMaskRecord record = { 0 };
      gint32 *cache_edges[] = { &record.cache_top, &record.cache_left,
                               &record.cache_bottom, &record.cache_right };
      r.end = body_end;
      for (guint i = 0; i < 4; i++)
        {
          if (!oma_mask_uint (&r, 4, &value)) goto failed;
          *cache_edges[i] = (gint32) (guint32) value;
        }
      if (!oma_mask_uint (&r, 4, &value)) goto failed;
      record.depth = value;
      record.cache_offset = start - 8;
      record.cache_length = 8 + record_size + (4 - record_size % 4) % 4;
      if (!oma_mask_uint (&r, 4, &value)) goto failed;
      if (value > 64) goto invalid;
      record.max_channels = value;
      for (guint c = 0; c < record.max_channels + 2; c++)
        {
          guint64 written, channel_length;
          if (!oma_mask_uint (&r, 4, &written)) goto failed;
          if (written > 1) goto invalid;
          if (!written) continue;
          if (!oma_mask_uint (&r, 8, &channel_length)) goto failed;
          if (!channel_length) continue;
          if (channel_length < 2 || channel_length > r.end - r.position) goto invalid;
          if (!oma_mask_uint (&r, 2, &value)) goto failed;
          const gint slot = c < 3 ? (gint) c : c == record.max_channels + 1 ? 3 : -1;
          if (slot >= 0)
            record.rgba[slot] = (OmaSmartCacheChannel) { r.position, channel_length - 2,
                                                        value, TRUE };
          if (!oma_mask_seek (&r, r.position + channel_length - 2)) goto failed;
        }
      if (r.position != body_end) goto invalid;
      r.end = end;
      if (!oma_mask_seek (&r, body_end)) goto failed;
      if (r.position < end)
        {
          if (!oma_mask_uint (&r, 1, &value)) goto failed;
          if (value > 1) goto invalid;
          record.present = value;
          if (record.present)
            {
              gint32 *edges[] = { &record.top, &record.left, &record.bottom, &record.right };
              for (guint i = 0; i < 4; i++)
                {
                  if (!oma_mask_uint (&r, 4, &value)) goto failed;
                  *edges[i] = (gint32) (guint32) value;
                }
              if (!oma_mask_uint (&r, 8, &record.length)) goto failed;
              if (record.length < 2 || record.length > r.end - r.position)
                goto invalid;
              if (!oma_mask_uint (&r, 2, &value)) goto failed;
              record.compression = value;
              record.offset = r.position;
              record.length -= 2;
              const gint64 w = (gint64) record.right - record.left;
              const gint64 h = (gint64) record.bottom - record.top;
              if (w <= 0 || h <= 0 || w > 100000 || h > 100000 ||
                  (guint64) w * h > OMA_SMART_MASK_LIMIT ||
                  record.length > OMA_SMART_MASK_LIMIT) goto invalid;
            }
        }
      g_hash_table_insert (index, g_strdup (id), g_memdup2 (&record, sizeof record));
      r.end = global_end;
      const guint64 padding = (4 - record_size % 4) % 4;
      if (padding > r.end - end) goto invalid;
      if (!oma_mask_seek (&r, end + padding)) goto failed;
    }
  return index;
invalid:
  oma_mask_invalid (&r);
failed:
  g_hash_table_unref (index);
  return NULL;
}

static inline GHashTable *
oma_smart_mask_index (GInputStream *input, guint64 offset, guint64 length,
                      GError **error)
{
  return oma_smart_mask_index_records (input, offset, length, TRUE, error);
}

/* Decode one plane into big-endian channel bytes. The caller decides whether an unsupported depth or
 * compression is editable; a NULL result must retain the saved appearance. */
static GBytes *
oma_smart_mask_decode (const OmaSmartMaskRecord *record, const guint8 *data,
                       gsize length, GError **error)
{
  const gint64 w = (gint64) record->right - record->left;
  const gint64 h = (gint64) record->bottom - record->top;
  if (!record->present || (record->depth != 8 && record->depth != 16 && record->depth != 32) || w <= 0 || h <= 0 ||
      w > 100000 || h > 100000 || (guint64) w * h * (record->depth / 8) > OMA_SMART_MASK_LIMIT ||
      length != record->length || length > OMA_SMART_MASK_LIMIT ||
      record->compression > 3) goto invalid;
  const gsize row_size = w * (record->depth / 8), size = row_size * h;
  if (record->compression == 0)
    {
      if (length != size) goto invalid;
      return g_bytes_new (data, size);
    }
  if (record->compression == 1 && (gsize) h > length / 4) goto invalid;
  guint8 *pixels = g_try_malloc (size + 1);
  if (!pixels)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                           "Not enough memory for the PSD Smart Filter mask.");
      return NULL;
    }
  if (record->compression >= 2)
    {
      /* A zlib stream has two header bytes, deflated samples and an Adler-32 trailer. Some
       * PSD Smart Filter caches use a zero trailer. Validate any non-zero checksum. */
      if (length < 6 || (data[0] & 0x0f) != 8 || (data[1] & 0x20) ||
          (((guint) data[0] << 8) | data[1]) % 31) goto bad_rle;
      z_stream stream = { 0 };
      stream.next_in = (Bytef *) data + 2; stream.avail_in = length - 6;
      stream.next_out = pixels; stream.avail_out = size + 1;
      if (inflateInit2 (&stream, -15) != Z_OK) goto bad_rle;
      const int status = inflate (&stream, Z_FINISH);
      gboolean exact = status == Z_STREAM_END && stream.total_out == size &&
                       stream.total_in == length - 6;
      inflateEnd (&stream);
      if (exact)
        {
          const guint8 *t = data + length - 4;
          const guint32 stored = ((guint32) t[0] << 24) | ((guint32) t[1] << 16) | ((guint32) t[2] << 8) | t[3];
          exact = !stored || stored == (guint32) adler32 (adler32 (0, NULL, 0), pixels, size);
        }
      if (!exact) goto bad_rle;
      if (record->compression == 3)
        {
          guint8 *row_copy = record->depth == 32 ? g_try_malloc (row_size) : NULL;
          if (record->depth == 32 && !row_copy) goto bad_rle;
          for (gint64 y = 0; y < h; y++)
            {
              guint8 *row = pixels + y * row_size;
              if (record->depth == 16)
                {
                  guint16 previous = ((guint16) row[0] << 8) | row[1];
                  for (gint64 x = 1; x < w; x++)
                    {
                      previous += ((guint16) row[2*x] << 8) | row[2*x+1];
                      row[2*x] = previous >> 8; row[2*x+1] = previous;
                    }
                }
              else
                {
                  for (gsize x = 1; x < row_size; x++) row[x] += row[x-1];
                  if (record->depth == 32)
                    {
                      memcpy (row_copy, row, row_size);
                      for (gint64 x = 0; x < w; x++)
                        for (guint byte = 0; byte < 4; byte++) row[4*x+byte] = row_copy[byte*w+x];
                    }
                }
            }
          g_free (row_copy);
        }
      return g_bytes_new_take (pixels, size);
    }
  gsize position = h * 4;
  for (gint64 y = 0; y < h; y++)
    {
      const guint8 *p = data + y * 4;
      guint32 row_length = ((guint32) p[0] << 24) | ((guint32) p[1] << 16) |
                           ((guint32) p[2] << 8) | p[3];
      if (row_length > length - position) goto bad_rle;
      const gsize end = position + row_length;
      gsize x = 0;
      while (position < end)
        {
          gint control = (gint8) data[position++];
          if (control == -128) continue;
          const guint count = control >= 0 ? control + 1 : 1 - control;
          if (count > row_size - x) goto bad_rle;
          if (control >= 0)
            {
              if (count > end - position) goto bad_rle;
              memcpy (pixels + y * row_size + x, data + position, count);
              position += count;
            }
          else
            {
              if (position == end) goto bad_rle;
              memset (pixels + y * row_size + x, data[position++], count);
            }
          x += count;
        }
      if (x != row_size) goto bad_rle;
    }
  if (position != length) goto bad_rle;
  return g_bytes_new_take (pixels, size);
bad_rle:
  g_free (pixels);
invalid:
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                       "Unsupported or invalid PSD Smart Filter mask plane.");
  return NULL;
}
