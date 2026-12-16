/* PSD layer protection (`lspf`) and Background identity. Every layer stores a protection
 * word; the header's transparency flag is set for transparency, pixel and All locks; All
 * (bit 31) is stored apart from three individual locks (7); bit 3 is artboard
 * auto-nesting, which has no native equivalent and is carried. */
#pragma once
#include <glib.h>
#include <string.h>

#define OMA_PSD_PROTECTION_TAG "oma-psd-protection-v1"
#define OMA_PSD_BACKGROUND_TAG "oma-psd-background-v1"

enum {
  OMA_PSD_LOCK_ALPHA=1,OMA_PSD_LOCK_CONTENT=2,OMA_PSD_LOCK_POSITION=4,
};
#define OMA_PSD_PROTECT_AUTONEST 0x8u
#define OMA_PSD_PROTECT_ALL 0x80000000u

/* Native alpha/content/position locks a source word implies. */
static inline guint
oma_psd_protection_locks(guint32 word)
{
  guint locks=0;
  if(word & (1u|2u|OMA_PSD_PROTECT_ALL))locks|=OMA_PSD_LOCK_ALPHA;
  if(word & (2u|OMA_PSD_PROTECT_ALL))locks|=OMA_PSD_LOCK_CONTENT;
  if(word & (4u|OMA_PSD_PROTECT_ALL))locks|=OMA_PSD_LOCK_POSITION;
  return locks;
}

static inline gboolean
oma_psd_protection_source(const void *data,guint32 size,guint32 *word)
{
  if(!data || size!=4)return FALSE;
  guint32 value;memcpy(&value,data,4);*word=GUINT32_FROM_BE(value);
  return TRUE;
}

/* The word to save: the source word while the native locks still match it,
 * so All, autonest and Background's 0x0d survive untouched; otherwise the
 * current individual locks, keeping only the source's autonest bit. */
static inline guint32
oma_psd_protection_word(gboolean known,guint32 source,guint locks)
{
  if(known && oma_psd_protection_locks(source)==locks)return source;
  return (locks & 7u) | (known ? source & OMA_PSD_PROTECT_AUTONEST : 0);
}

static inline gboolean
oma_psd_protection_header_alpha(guint32 word)
{
  return (word & (1u|2u|OMA_PSD_PROTECT_ALL))!=0;
}
