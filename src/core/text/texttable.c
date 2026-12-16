/* The document's Txt2 text table: insertion points for new fonts, sheets, frames and stories,
 * and their extension, over the old engine's lossless span reader (text-table.h). */
#include <glib.h>
#include <string.h>

#include "text-table.h"
#include "texttable.h"

int oma_txt2_read(const unsigned char *data, size_t size, size_t insert[5], unsigned count[5], int *fractional)
{
  OmaTextTable table = {0};
  if (!oma_text_table_read(data, size, &table)) return 0;
  for (int i = 0; i < 5; i++) { insert[i] = table.insert[i]; count[i] = table.count[i]; }
  *fractional = table.fractional;
  return 1;
}

char *oma_txt2_extend(const unsigned char *data, size_t size, const size_t insert[5], const unsigned count[5],
                      const char *const entries[5], const size_t lengths[5], size_t *length)
{
  OmaTextTable table = {0};
  for (int i = 0; i < 5; i++) { table.insert[i] = insert[i]; table.count[i] = count[i]; }
  GString *strings[5];
  for (int i = 0; i < 5; i++) strings[i] = g_string_new_len(entries[i], (gssize) lengths[i]);
  GString *out = oma_text_table_extend(data, size, &table, strings);
  for (int i = 0; i < 5; i++) g_string_free(strings[i], TRUE);
  if (!out) return NULL;
  *length = out->len;
  return g_string_free(out, FALSE);
}

char *oma_txt2_repair(const unsigned char *data, size_t size, size_t *length)
{
  GBytes *fixed = oma_text_table_repair_parents(data, size);
  if (!fixed) return NULL;
  gsize n = 0;
  const void *bytes = g_bytes_get_data(fixed, &n);
  char *out = g_malloc(n + 1);
  memcpy(out, bytes, n);
  out[n] = 0;
  *length = n;
  g_bytes_unref(fixed);
  return out;
}
