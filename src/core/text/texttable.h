/* The document's Txt2 text table, C entry points (texttable.c). Returned strings are g_malloc'd. */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Insertion points and counts of fonts, character sheets, paragraph sheets, frames and stories. */
int oma_txt2_read(const unsigned char *data, size_t size, size_t insert[5], unsigned count[5], int *fractional);
/* The table with entries (binary: UTF-16 literals hold NULs) appended to those five arrays, padded to four bytes with spaces. */
char *oma_txt2_extend(const unsigned char *data, size_t size, const size_t insert[5], const unsigned count[5],
                      const char *const entries[5], const size_t lengths[5], size_t *length);
/* The table without self or dangling sheet parents (PSD loops on them); null when unreadable. */
char *oma_txt2_repair(const unsigned char *data, size_t size, size_t *length);
#ifdef __cplusplus
}
#endif
