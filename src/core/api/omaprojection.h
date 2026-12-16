#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
  uint64_t identity, revision;
  const float *rgba;      /* ext_w*ext_h*4 floats, the layer within the rect; omitted only when cached */
  float opacity;
  int mode;               /* oma::gpu::ProjectionLayer::Mode */
  int composite_space;    /* 0 linear, 1 sRGB TRC (non-linear/perceptual), 2 PSD type gamma 1.45 */
  int blend_space;        /* 0 linear, 1 sRGB TRC: where the blend function runs */
  int composite_mode;     /* 0 union, 1 clip to backdrop */
  int ext_x, ext_y, ext_w, ext_h;   /* the layer's extent in image coordinates: the resident tile */
  int upd_x, upd_y, upd_w, upd_h;   /* the part of it rgba holds (tight rows); the whole extent on a first upload */
  int kind;               /* 0 layer, 1 group begin, 2 group end, 3 group mask (right after a begin; alpha holds the mask) */
  int pass_through;       /* group begin: children composite onto the backdrop, then replace by opacity*mask */
  int quantise;           /* group begin: bits the engine's group buffer holds (0 float, 8, 16), applied in the composite space at the end */
  float fill;             /* PSD Fill: weights the colour operation of the engine's fill-weighted modes (1 = none) */
  int adjust;             /* group begin: an adjustment applied to the pass-through backdrop before the end (0 none, 1 brightness-contrast, 2 gradient map, 3 color lookup, 4 color balance) */
  float adj[12];          /* its parameters: brightness-contrast = brightness/2, slant; color lookup = Vibrance's saturation factor, 1 for Vibrance;
                             color balance = input black, input white, gamma per channel at 0, 4 and 8 */
  int adj_space;          /* the space the adjustment works in (0 linear, 1 sRGB TRC) */
  const float *adj_table; /* gradient map: adj_table_len RGB rows along luminosity; color lookup: an adj_table_len^3 cube, red fastest; both in adj_space */
  int adj_table_len;
} OmaProjectionLayer;
typedef struct {
  uint64_t gpu_blocks, cpu_blocks, uploaded, downloaded;
  /* Blocks answered without rendering anything: the handler's own cache still
     stood for the rect (cached), and calls into the handler at all (validates).
     A read that renders nothing and reads nothing shows up here. */
  uint64_t cached_blocks, validates, validate_buffers, invalidations;
  /* Source reads taken across a write to that source, and read again. */
  uint64_t unsettled_reads;
  double cpu_ms, gpu_ms, max_error;
  int admitted;
} OmaProjectionStats;
typedef int (*OmaProjectionAvailable)(void *);
/* A permanent device precision refusal, distinct from a transient cache failure. */
enum { OMA_PROJECTION_NATIVE_PRECISION_UNAVAILABLE = 2 };
typedef int (*OmaProjectionCached)(void *, const OmaProjectionLayer *, int, int, int, int, int, uint64_t *revisions); /* per layer: the resident tile's revision, 0 when absent */
typedef int (*OmaProjectionRender)(void *, const OmaProjectionLayer *, int, int, int, int, int, float *, uint64_t *, uint64_t *);
void oma_projection_set_hooks(OmaProjectionAvailable, OmaProjectionCached, OmaProjectionRender, void *);
/* The document composite on the interface's device (oma::gpu::Projection::
   mirror/drop): a validated rect goes to it, from the render just before
   (pixels NULL) or from the engine's pixels. 0 done, 1 failed, 2 done on a
   composite just created (nothing else in it valid). */
typedef int (*OmaProjectionMirror)(void *, uint64_t document, int image_w, int image_h, int x, int y, int w, int h, const float *pixels, size_t stride);
typedef void (*OmaProjectionDrop)(void *, uint64_t document);
/* A rect of the composite downloaded (0 done): the engine's pixels where the
   compositor rendered on the device only. */
typedef int (*OmaProjectionRead)(void *, uint64_t document, int x, int y, int w, int h, float *pixels, size_t stride);
void oma_projection_set_device_hooks(OmaProjectionMirror, OmaProjectionDrop, OmaProjectionRead);
/* Mirroring on (the canvas takes pixels from the device) or off. */
void oma_projection_set_mirroring(int);
/* The image's composite brought up to date: its projection flushed, rects the
   engine rendered on the CPU mirrored, the whole image filled when the
   composite is missing, new or incomplete. 1 when it holds the whole image. */
int oma_projection_device_sync(void *image);
/* The id the composite is kept under (the image's id), 0 without a handler. */
uint64_t oma_projection_device_document(void *image);
typedef struct { uint64_t gpu_mirrors, cpu_mirrors, fills; uint64_t mirrored_pixels;
                 uint64_t device_only_blocks, device_reads, device_read_pixels; } OmaProjectionDeviceStats;
void oma_projection_device_stats(OmaProjectionDeviceStats *);
int oma_projection_set_enabled(int);
void oma_projection_stats(OmaProjectionStats *);
void oma_projection_reset_stats(void);
/* Resident host projection buffers, shared across documents. Active readers
 * pin their cache until the validate callback finishes; a budget decrease
 * releases idle buffers immediately and active buffers when readers leave. */
typedef struct {uint64_t budget,bytes,peak,evictions;} OmaProjectionHostStats;
void oma_projection_set_host_budget(size_t bytes);
void oma_projection_host_stats(OmaProjectionHostStats *);
#ifdef __cplusplus
}
#endif
