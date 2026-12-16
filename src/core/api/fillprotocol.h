#pragma once
#include <stdint.h>

/* Private pipe protocol between this build's editor and fill worker. Pixel
 * data is native IEEE float RGBA; neither files nor network services are used. */
#define OMA_FILL_MAGIC 0x31464d4fu
/* LaMa receives a bounded, aspect-preserving view with alpha zero at
 * unknown pixels. The reply records which backend produced the preview. */
#define OMA_LAMA_MAGIC 0x31414d4cu
#define OMA_LAMA_GPU 0x32414d4cu
#define OMA_LAMA_SIDE 512
#define OMA_FILL_MAX_PIXELS (1024u * 1024u)
#define OMA_FILL_MAX_HOLES (256u * 1024u)
typedef struct { uint32_t magic, width, height, radius; } OmaFillHeader;
