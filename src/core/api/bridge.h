/* Native engine C API used by the Qt interface. Historical operation IDs,
 * format strings and numeric enum values remain stable for callers. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OMA_MSG_INFO = 0, OMA_MSG_WARNING = 1, OMA_MSG_ERROR = 2 } OmaMsgSeverity;

typedef void (*OmaMessageFunc) (int severity, const char *domain,
                                const char *message, void *user_data);
typedef void (*OmaBusyFunc)    (int busy, void *user_data);
/* Fired whenever a region of the projection changed (paint, undo, ...). */
typedef void (*OmaDirtyFunc)   (int x, int y, int w, int h, void *user_data);
/* File open/export progress. fraction is 0..1, or -1 for a pulse
 * (indeterminate). text is non-empty only when it changed. */
typedef void (*OmaProgressFunc) (int active, double fraction,
                                 const char *text, void *user_data);
/* Fired when the current document's canvas SIZE changed (crop, undo of
 * a crop). Fires from inside engine signals — receivers must queue. */
typedef void (*OmaResizedFunc)  (void *user_data);

void oma_engine_set_message_handler (OmaMessageFunc fn, void *user_data);
void oma_engine_set_busy_handler    (OmaBusyFunc fn, void *user_data);
void oma_engine_set_dirty_handler   (OmaDirtyFunc fn, void *user_data);
void oma_engine_set_progress_handler (OmaProgressFunc fn, void *user_data);
/* The running operation: whether one is on, whether it can stop, asking it
 * to, and whether the last one was stopped. Cancel takes effect at the
 * operation's next step: a cancelled open yields no document, a cancelled
 * filter leaves the layer as it was, a cancelled export writes nothing. */


typedef int (*OmaGpuBlurHook) (float *rgba, int width, int height, double sigma_x, double sigma_y, int right, int bottom, void *user_data);
void oma_gpu_set_blur_hook (OmaGpuBlurHook fn, void *user_data);
/* Native engine: choose job dimensions before staging pixels. Return 0 to
 * permit a job, 1 to use CPU. The legacy engine retains its own bands. */
typedef int (*OmaGpuBlurPlanHook) (int width, int height, int *tile_width, int *tile_height, void *user_data);
void oma_gpu_set_blur_plan_hook (OmaGpuBlurPlanHook fn, void *user_data);
/* An adaptive planner also returns OMA_GPU_BLUR_COMPARE after tile admission.
 * The engine then times actual full CPU and device updates for this workload.
 * Returning 0 still allows an unmeasured tile to queue its device warm-up. */
enum { OMA_GPU_BLUR_COMPARE = 2 };
void oma_gpu_set_blur_admission_hook (OmaGpuBlurPlanHook fn, void *user_data);
int  oma_gpu_blur_enable   (int on);
int  oma_gpu_blur_enabled  (void);
void oma_gpu_blur_last_band (int *width, int *height, int *accepted);
int  oma_progress_active      (void);
int  oma_progress_cancellable (void);
void oma_progress_cancel      (void);
int  oma_progress_cancelled   (void);
void oma_engine_set_resized_handler  (OmaResizedFunc fn, void *user_data);

int         oma_engine_init     (const char *argv0);
const char *oma_engine_version  (void);
void        oma_engine_shutdown (void);

/* ---- documents (tab strip) ----
 * Several documents stay open at once; the oma_doc_* calls below always
 * operate on the CURRENT one. Open appends and selects. */
int  oma_docs_count   (void);
int  oma_docs_current (void);                    /* -1 when none open */
int  oma_docs_select  (int index);               /* 0 ok */
int  oma_docs_close   (int index);               /* 0 ok; selects a neighbour */
const char *oma_docs_path (int index);           /* "" when out of range */
/* The document's file as it was read or last saved (inode:size:mtime), and
 * the input space it was decoded under; "" when unknown or since replaced. */
const char *oma_docs_source_identity (int index);
const char *oma_docs_open_input (int index);
int  oma_docs_is_dirty (int index);
int  oma_docs_id (int index);                   /* stable while this image is open */
uint64_t oma_docs_revision(int index);          /* changes, undo/redo and saved state */
int oma_docs_needs_save_as(int index);          /* recovered and untitled masters need a destination */
int oma_docs_is_untitled(int index);
int oma_docs_revert(int index);                /* decode before replacing; preserves tab position */
int oma_docs_reorder(int from,int to);          /* keeps the active image selected */
int oma_doc_open_recovery(const char *snapshot,const char *original_path);
/* Private recovery file: destination must not exist. Does not select, clean,
 * rename or edit the source. Call on the engine thread between interactions. */
int oma_docs_checkpoint(int index,const char *path,char *error,int error_size);
/* Text-aware primitive: an independent image copy restores the editor's
 * temporarily hidden text layer. Other pending operations still block it.
 * Callers must separately preserve the staged text controls before allowing
 * automatic recovery during an edit. */
int oma_docs_checkpoint_text(int index,const char *path,char *error,int error_size);
/* Text- and pen-aware primitive. An open pen stroke needs no special copy —
 * its anchors are already in the image — but the pen's own state is not in
 * the file, so the caller must preserve it alongside (oma_pen_index_path and
 * the calls beside it). A live press or anchor drag still blocks every
 * checkpoint. */
int oma_docs_checkpoint_edits(int index,const char *path,char *error,int error_size);
int oma_layer_index_path(int layer_id,int *indexes,int capacity); /* depth, or -1 */
int oma_layer_from_index_path(const int *indexes,int depth);      /* layer ID in current document, or -1 */

/* ---- current document ---- */
int  oma_doc_open   (const char *path);          /* 0 ok; appends + selects */
int  oma_doc_open_layers(const char *path);      /* current canvas; one undo step */
/* Background: transparent, white, foreground, background colour (0..3).
 * 1..100000 px/axis, at most 268435456 pixels; 1..9600 ppi. */
int  oma_doc_new(int width,int height,double resolution,int background);
/* On-canvas text preview: reversible source edits, one undo on commit. */
int oma_text_edit_begin (int layer_id, int resume);
int oma_text_edit_add (double x, double y, double w, double h, const char *utf8);
int oma_text_edit_end (int cancel);
int  oma_doc_width  (void);
int  oma_doc_height (void);
int  oma_doc_is_open(void);
/* Render every pending projection chunk NOW (the update signals fire
 * synchronously). The demo recorder calls it before each frame grab so
 * no frame shows a half-rendered stroke or filter. */
void oma_doc_sync (void);
void oma_doc_invalidate_all (void);   /* diagnostics: re-composite the whole image */
/* stop the projection's chunk renderer; lossless, it redraws on the next
   flush. Call it around any event-loop pump that happens inside an
   engine operation — see the comment on the definition. */
/* Colors > Auto > Equalize. Its own call because "gimp:equalize" needs a
   histogram handed to it at construction — see the definition. */
int  oma_equalize   (void);
/* 1 if the op takes an object at construction, so the generic filter path
   (create by name, set nothing) would run it with that object NULL. */
int  oma_op_needs_construct_object (const char *op);
int  oma_doc_save   (void);                      /* save in place (same file) */
int  oma_doc_save_as(const char *path);          /* PSD/PSB; updates path only on success */
int  oma_doc_save_copy(const char *path);        /* PSD/PSB; keeps path and dirty state */
/* File information: title, authors (one per line), description, keywords
 * (one per line), copyright. Returned strings are malloc-owned. */
char *oma_doc_metadata_field(int field);
char **oma_doc_metadata_tags(void);             /* NULL-terminated; release with function below */
void oma_doc_metadata_tags_free(char **tags);
char *oma_doc_metadata_value(const char *tag);
int oma_doc_set_metadata_fields(const char *const fields[5],int clear_other,char *error,int error_size);
int  oma_doc_saving_working(void); /* internal export callback: preserve PSD metadata */
int  oma_doc_psd_depth(void);      /* imported PSD sample depth, zero for other sources */


int  oma_doc_psd_reopen_quantize(float *rgba,int pixels);
/* The whole canvas as a Save at the document depth and a reopen return it,
 * for any layer stack (paint, masks and opacity bytes), width*height RGBA. */
int  oma_doc_psd_reopen_expected(float *dest);
int  oma_doc_export (const char *path);          /* save-a-copy to any format */
int  oma_doc_undo   (void);
int  oma_doc_redo   (void);
int  oma_doc_is_dirty (void);
const char *oma_doc_path (void);

/* Copy a region of the projection as premultiplied BGRA into dest
 * (stride = w*4, dest must hold w*h*4 bytes). Clamped to image bounds. */
int  oma_doc_read_region (int x, int y, int w, int h, unsigned char *dest);
/* Colour contract v1: unassociated linear Rec.709/sRGB D65 float RGBA.
 * Working pixels already use this space. No clipping or viewing transform;
 * The engine supplies the requested straight float layout from the projection. */
int  oma_doc_read_linear (int x, int y, int w, int h, float *dest);
int  oma_doc_thumbnail_linear(int max_w,int max_h,float *dest,int *out_w,int *out_h); /* document thread only */
/* The current document's composite on the interface's device brought up to
   date (projection flushed, CPU-rendered rects mirrored, filled when new):
   1 when it holds the whole image. */
int  oma_doc_device_sync (void);
unsigned long long oma_doc_device_document (void);   /* the composite's id, 0 none */
const char *oma_doc_profile_name (void);
/* Information panel facts: the layer precision's own description and the
   engine's accounting of the document's memory in bytes (0 without one). */
const char *oma_doc_precision_name (void);
double      oma_doc_memsize (void);
void oma_doc_set_colour_metadata (const char *json);
const char *oma_doc_colour_metadata (void);
/* OCIO owns import/output processors. The engine only decodes/encodes files
 * and stores/composites the resulting 32-bit linear working buffers. */
typedef void *(*OmaColourInputFunc)(const unsigned char *icc, int size, int working, const char *path,
                                   char *error, int error_size, void *user);
typedef int (*OmaColourApplyFunc)(void *processor, float *rgba, int pixels);
typedef void (*OmaColourFreeFunc)(void *processor);
typedef int (*OmaColourExportFunc)(const char *path, void *user);
typedef int (*OmaColourFileInfoFunc)(const char *path,int image_id,char *error,int error_size,void *user);
typedef void *(*OmaColourProfileFunc)(const unsigned char *icc,int size,int output,
                                     char *error,int error_size,void *user);
void oma_colour_set_pipeline(OmaColourInputFunc input, OmaColourApplyFunc apply,
                             OmaColourFreeFunc release, OmaColourExportFunc output,OmaColourFileInfoFunc info,void *user);
void oma_colour_set_profile_processor(OmaColourProfileFunc processor);
/* Default-deny policy for deferred native-colour imports. The callback reads
 * the current input choice; it never changes the document or pipeline. */
typedef int (*OmaColourNativePreviewFunc)(void *user);
void oma_colour_set_native_preview_policy(OmaColourNativePreviewFunc policy);
/* The input colour space a file decodes under now (the pipeline's name for
 * it). Read when a document opens, so recovery can reopen it the same way. */
#define OMA_COLOUR_INPUT_AUTOMATIC "Automatic (ICC)"
typedef const char *(*OmaColourInputNameFunc)(void *user);
void oma_colour_set_input_name(OmaColourInputNameFunc name);
/* Read-only diagnostics: trusted lazy original remains deferred, without I/O. */
int oma_doc_native_preview_deferred(void);
/* Derived neutral PSD clipping adapter; diagnostic query does not mutate. */
int oma_layer_psd_clipping_adapter(int layer_id);
void oma_colour_set_assumed_cmyk_profile(const char *path);
char *oma_colour_assumed_cmyk_profile(void); /* release with oma_free */
const unsigned char *oma_doc_source_profile(int *size);
int oma_doc_is_float_linear(void);
int oma_doc_psd_linear_blending(void);
int oma_doc_psd_layered_duotone(void); /* Ink blending needs Source profile and eight-bit codes. */
int oma_doc_write_output(const char *path, const float *rgba,
                          const unsigned char *icc, int icc_size, int linear);
typedef struct {
  int format;       /* 0 PNG, 1 JPEG, 2 WebP, 3 TIFF, 4 OpenEXR */
  int quality;      /* 0..100 */
  int bits;         /* 8, 16, 32 */
  int compression;  /* PNG 0..9; TIFF none/LZW/Deflate; EXR none/ZIP/PIZ */
  int progressive, lossless;
  int metadata;     /* 0 none, 1 authored description fields, 2 all */
  int alpha;        /* preserve alpha; otherwise caller supplies opaque pixels */
  int source_profile; /* explicit Source profile request; other outputs are 0 */
} OmaExportOptions;
/* Layered export (PSD). A duplicate of the document with every layer
 * effect rendered into its layer (PSD has no form for ours), each
 * layer's pixels handed to `convert` (working linear RGBA float -> output
 * encoding, in place), the copy tagged with `icc`, quantised to `bits` (8,
 * 16, or 32 = float) and written by the engine's PSD plug-in. Layers,
 * groups, masks, blend modes, opacity, visibility, lock alpha and offsets
 * are kept. Supported Levels and Smart Objects retain editable records;
 * unchanged imported type retains its original descriptors. Other text is
 * rendered as pixels with a warning. Unsupported group effects are refused. 0 ok. */
typedef int (*OmaLayerConvertFunc)(float *rgba,int pixels,void *user);
enum { OMA_LAYERED_EXPORT_CLIPPING = 2, OMA_LAYERED_EXPORT_TEXT_COMPOSITION = 3 };
/* Scope a final destination while a synchronous export writes a staging file.
 * End always restores the original image, even if the selected tab changed. */
void *oma_doc_export_destination_begin(const char *path);
void oma_doc_export_destination_end(void *context);
/* Main-thread publication of an already encoded export. The opaque scope
 * keeps the normal progress/input shield and projection guard active while
 * the caller copies bounded chunks. Begin refuses a concurrent operation;
 * step returns 0 on cancellation. End is mandatory, including on failure.
 * Finish the last step before the atomic destination commit. */
void *oma_doc_export_publish_begin(const char *path);
int oma_doc_export_publish_step(void *context,uint64_t bytes,uint64_t total);
/* Only after successful atomic commit: disable cancellation before dispatching
 * finish progress. May be repeated after cleanup; never reports late Cancel
 * as a failed publication. Keep the scope active until staging cleanup ends. */
void oma_doc_export_publish_committed(void *context);
void oma_doc_export_publish_end(void *context);
/* Bounded tracing with static stage labels on the engine thread. */
uint64_t oma_save_trace_begin(const char *stage,uint64_t bytes);
void oma_save_trace_end(uint64_t token,int result);
void oma_save_trace_gap(uint64_t microseconds);
void oma_save_trace_dump(void);
int oma_doc_export_layered(const char *path,const unsigned char *icc,int icc_size,int linear,int bits,
                           OmaLayerConvertFunc convert,void *user,const OmaExportOptions *options);
/* Encode a sized region. The input is packed RGBA at exactly width by height. */
int oma_pixels_write_output(const char *path,const float *rgba,int width,int height,
                            const unsigned char *icc,int icc_size,int linear,const OmaExportOptions *options);
int oma_doc_write_output_options(const char *path,const float *rgba,
                                 const unsigned char *icc,int icc_size,int linear,
                                 const OmaExportOptions *options);
int oma_file_preview_linear(const char *path,int max_w,int max_h,float *dest,int *out_w,int *out_h);
char *oma_doc_metadata_xml(void); /* malloc-owned */
int oma_image_import_file_info(int image_id,double xres,double yres,const char *xml,const char *const fields[5]);
int oma_layer_thumbnail_linear (int layer_id, int max_w, int max_h,
                                float *dest, int *out_w, int *out_h);
int oma_res_thumbnail_linear (int kind, int index, int max_w, int max_h,
                              float *dest, int *out_w, int *out_h);
/* Pattern creation snapshots the visible composite. Caller frees captured
 * float pixels. Selection mode crops to its bounds and multiplies coverage. */
typedef struct OmaPatternDraft OmaPatternDraft;
float *oma_pattern_capture (int selection, int *w, int *h,
                            char *message, int message_size);
float *oma_brush_capture (int selection, int *w, int *h,
                          char *message, int message_size);
OmaPatternDraft *oma_pattern_draft_new (const unsigned char *rgba, int w, int h);
OmaPatternDraft *oma_pattern_draft_edit (int index);
int oma_pattern_draft_can_update (OmaPatternDraft *draft);
unsigned char *oma_pattern_draft_pixels (OmaPatternDraft *draft, int *w, int *h);
int oma_pattern_draft_replace (OmaPatternDraft *draft, const unsigned char *rgba, int w, int h);
void oma_pattern_draft_reset (OmaPatternDraft *draft);
void oma_pattern_draft_free (OmaPatternDraft *draft);
int oma_pattern_draft_preview (OmaPatternDraft *draft, int max_w, int max_h,
                               float *dest, int *w, int *h);
int oma_pattern_draft_save (OmaPatternDraft *draft, const char *name, int as_copy,
                            char *message, int message_size);
int oma_pattern_draft_checkpoint(OmaPatternDraft *,const char *path,char *error,int error_size);
OmaPatternDraft *oma_pattern_draft_restore(const char *path,char *error,int error_size);

/* ---- instrumentation (perf work; cheap counters, always on) ---- */
typedef struct {
  long update_signals;   /* projection "update" emissions seen */
  long read_regions;     /* projection reads through the document API */
  long read_pixels;      /* pixels copied out of the projection */
  long flushes;          /* projection preparation calls made by readers, including cached reads */
  long max_reentry;      /* deepest re-entry into read_region */
  long flush_micros;     /* time preparing the projection, including any pending engine render */
} OmaStats;

void oma_stats_reset (void);
void oma_stats_get   (OmaStats *out);

/* ---- tools ---- */
typedef enum {
  OMA_TOOL_BRUSH      = 0,
  OMA_TOOL_ERASER     = 1,
  OMA_TOOL_PICKER     = 2,
  OMA_TOOL_PENCIL     = 3,
  OMA_TOOL_AIRBRUSH   = 4,
  OMA_TOOL_SMUDGE     = 5,
  OMA_TOOL_CLONE      = 6,
  /* Tool-stack-only tools: no direct-path
   * implementation exists — the UI only offers them when
   * oma_ts_enabled(), and the canvas never falls back to
   * oma_stroke_begin for them. */
  OMA_TOOL_RECTSELECT = 7,
  OMA_TOOL_MOVE       = 8,
  OMA_TOOL_ELLIPSESELECT = 9,
  OMA_TOOL_LASSO      = 10,
  OMA_TOOL_CROP       = 11,
  OMA_TOOL_TRANSFORM  = 12,   /* the reference editor’s Free Transform (Ctrl+T) */
  OMA_TOOL_SCALE      = 13,   /* Edit > Transform > ... */
  OMA_TOOL_ROTATE     = 14,
  OMA_TOOL_PERSPECTIVE = 15,
  /* bridge-level click/drag tools (neither stack nor stroke) */
  OMA_TOOL_BUCKET     = 16,
  OMA_TOOL_GRADIENT   = 17,
  OMA_TOOL_TEXT       = 18,
  OMA_TOOL_SHAPE      = 19,   /* bridge drag tool: rectangle / ellipse shape layer */
  OMA_TOOL_PEN        = 20,   /* bridge click/drag tool: bezier path anchors */
  /* view-only tool: the canvas rotates its view, the engine never sees a press */
  OMA_TOOL_ROTATE_VIEW = 21,
  /* retouch brushes on the direct paint path */
  OMA_TOOL_HEAL       = 22,   /* heal: a source brush like Clone, blends */
  OMA_TOOL_DODGEBURN  = 23,   /* dodge-burn */
  OMA_TOOL_CONVOLVE   = 24,   /* convolve: Blur / Sharpen */
  /* view-only tool: the canvas draws a ruler line, the engine never sees a press */
  OMA_TOOL_MEASURE    = 25,
  /* tool-stack-only: Foreground Select (outline → paint trimap → preview → Select) */
  OMA_TOOL_FGSELECT   = 26,
  OMA_TOOL_INK        = 27,   /* ink: a calligraphic nib, direct path */
  OMA_TOOL_HANDLE     = 28,   /* handle transform: up to four handles, tool stack */
  OMA_TOOL_PCLONE     = 29,   /* perspective clone: set a plane, then clone along it; tool stack */
  OMA_TOOL_WARP       = 30,   /* warp transform: push pixels around, tool stack */
  OMA_TOOL_HAND       = 31,   /* view-only pan */
  OMA_TOOL_ZOOM       = 32,   /* view-only point zoom */
  OMA_TOOL_WAND       = 33,   /* colour region selection, both dispatch paths */
  OMA_TOOL_QUICKSELECT = 34,  /* brush-guided graph-cut selection */
  OMA_TOOL_OBJECTSELECT = 35, /* rectangle-guided graph-cut selection */
  OMA_TOOL_REMOVE     = 36, /* local texture synthesis along a brush stroke */
  OMA_TOOL_MAGNETIC   = 37,
  OMA_TOOL_PATCH      = 38,
  OMA_TOOL_AWARE_MOVE = 39,
  OMA_TOOL_EXTEND     = 40,
  OMA_TOOL_HISTORY_BRUSH = 41,
  OMA_TOOL_PATTERN_STAMP = 42,
  OMA_TOOL_SPONGE = 43,
  OMA_TOOL_BACKGROUND_ERASER = 44,
  OMA_TOOL_MAGIC_ERASER = 45,
  OMA_TOOL_RED_EYE = 46,
  OMA_TOOL_SINGLE_ROW = 47,
  OMA_TOOL_SINGLE_COLUMN = 48,
  OMA_TOOL_LAST = OMA_TOOL_SINGLE_COLUMN
} OmaTool;

void oma_tool_set (int tool);
int  oma_tool_get (void);
/* 1 if the current tool paints a stroke, 0 if it samples/does something else */
int  oma_tool_is_paint (int tool);



int  oma_sel_bounds (int *x, int *y, int *w, int *h);  /* 1 = a selection
                                                          exists */
int  oma_sel_none   (void);                  /* the reference editor’s Ctrl+D; 0 ok */
int  oma_sel_reselect (void);                /* Ctrl+Shift+D, per-document */
int  oma_sel_can_reselect (void);
int  oma_sel_all    (void);                  /* Ctrl+A; 0 ok */
int  oma_sel_invert (void);                  /* Ctrl+Shift+I; 0 ok */
int  oma_sel_rect   (int x, int y, int w, int h);  /* replace-mode rect; 0 ok */


double oma_sel_value (int x, int y);

const char *oma_sel_mask_format (void);
/* Select ▸ Modify: each grows/softens the current selection by px, one
 * undo step; a no-op (no selection) returns 1. border style 0 hard,
 * 1 smooth, 2 feathered. */
int  oma_sel_grow    (int radius);
int  oma_sel_shrink  (int radius);
int  oma_sel_border  (int radius, int style);
int  oma_sel_feather (double radius);
int  oma_sel_sharpen (void);
int  oma_sel_smooth (int radius); /* 1..100 px, median coverage, 2 cancelled */
/* Colours under >=50% selection seed an exact RGB tolerance match. Grow
 * connects matching regions; Similar includes disconnected ones. Existing
 * coverage is retained. Transparent source pixels never seed or match.
 * 0 success, 1 no usable selection/source, 2 cancelled, 3 workspace limit. */
int oma_sel_extend_color (int contiguous,double tolerance,int sample_merged,int diagonal);
/* Magic Wand: image coordinates; operation 0 replace, 1 add, 2 subtract,
 * 3 intersect. Options are independent of the paint/bucket tools. */
typedef struct {
  double tolerance, feather;
  int contiguous, sample_merged, antialias, transparent, diagonal;
} OmaWandOptions;
void oma_wand_get_options (OmaWandOptions *options);
int  oma_wand_set_options (const OmaWandOptions *options);
int  oma_sel_color (int x, int y, int operation);
int  oma_tool_click (int x, int y, int operation);
/* Index in the History panel, from zero (oldest state) through the current state. */
int  oma_history_brush_source (int index);
/* Borrowed until the next edit. Empty if the selected layer has no compatible source. */
const char *oma_history_brush_source_name (void);
int  oma_sponge_saturate (void);
void oma_sponge_set_saturate (int on);
/* Detached Color Range session. Source and original selection are snapshots;
 * preview/cancel never consume history. End every session, including failures.
 * Colours are unassociated encoded sRGB floats (HDR values are retained).
 * Mode: 0 samples, 1 shadows, 2 midtones, 3 highlights. Low/high and fuzziness
 * use a 0..255 scale; operation matches Magic Wand. At most 32 of each sample.
 * Apply returns 2 on cancellation, 1 on invalid/stale input, 0 on success. */
typedef struct {
  int mode, operation, invert, positive_count, negative_count;
  double fuzziness, low, high;
  float positive[32][3], negative[32][3];
} OmaColorRangeOptions;
void *oma_color_range_begin (int sample_merged);
void oma_color_range_end (void *session);
int oma_color_range_sample (void *session, double x, double y, float rgb[3]); /* normalized image coordinates */
float *oma_color_range_image (void *session, int max_size, int *width, int *height); /* linear RGBA, caller free */
unsigned char *oma_color_range_preview (void *session, const OmaColorRangeOptions *options,
                                       int max_size, int *width, int *height); /* scalar coverage, caller free */
int oma_color_range_apply (void *session, const OmaColorRangeOptions *options);
/* Detached Select and Mask workspace. Brush mode: 0 foreground, 1 background,
 * 2 unknown/refine. Coordinates are normalized; diameter is document pixels.
 * update calculates full-resolution output, which preview and Apply share.
 * Output: 0 selection, 1 mask on source (requires no existing mask), 2 new
 * raster layer with mask, hiding the original. Colour cleanup requires 2.
 * Status: 0 success, 1 invalid/stale, 2 cancelled, 3 matting workspace limit,
 * 4 matting needs both foreground and background seeds. */
typedef struct {
  int radius, smooth, shift;
  double feather, contrast, decontaminate;
  int color_radius;
} OmaSelectMaskOptions;
void *oma_select_mask_begin (void);
void oma_select_mask_end (void *session);
int oma_select_mask_stroke (void *session,const double *xy,int points,double diameter,int mode);
int oma_select_mask_undo_brush (void *session);
int oma_select_mask_reset_brush (void *session);
int oma_select_mask_update (void *session,const OmaSelectMaskOptions *options);
float *oma_select_mask_preview (void *session,int original,int max_size,int *width,int *height);
unsigned char *oma_select_mask_preview_mask (void *session,int max_size,int *width,int *height);
int oma_select_mask_apply (void *session,int output);
/* Refine a copy of the selection. Preview returns an aspect-fit scalar mask
 * (one byte/pixel, caller free); it never edits the document or undo history.
 * Shift is signed pixels, contrast 0..100. Output 0 selection, 1 new layer mask. */
unsigned char *oma_sel_refine_preview (double feather, int shift, double contrast,
                                      int max_size, int *width, int *height);
int oma_sel_refine (double feather, int shift, double contrast, int output);
/* Brush points, or two opposite rectangle corners, in image coordinates.
 * Analyse visible layers together. One native selection undo on success;
 * return 2 for cancellation, 1 for invalid/insufficient seeds. */
int oma_sel_segment (const double *xy, int points, double diameter,
                     int rectangular, int operation);
/* Begin the existing foreground/matting brush from a selection-derived trimap.
 * The selection remains unchanged until Select; the normal foreground journal
 * owns recovery and Cancel. Requires one visible image layer and the tool stack. */
int oma_sel_refine_brush (int radius);
/* Detached AI Fill and texture repair. Input/result are linear float RGBA.
 * AI context 0 chooses the crop automatically. The worker sees a bounded
 * view of the region. Apply uses the native mask including any AI object
 * removal margin shared with Delete. */
typedef struct OmaFill OmaFill;
OmaFill *oma_fill_begin (int margin);
OmaFill *oma_ai_fill_begin (int margin);
OmaFill *oma_remove_begin (const double *xy, int points, double diameter, int margin);
OmaFill *oma_ai_remove_begin (const double *xy, int points, double diameter);
void oma_fill_free (OmaFill *fill);
const float *oma_fill_input (const OmaFill *fill, int *width, int *height);
int oma_fill_receive (OmaFill *fill, const float *pixels, size_t count);
float *oma_fill_preview (const OmaFill *fill, int after, int max_size, int *width, int *height);
int oma_fill_apply (OmaFill *fill);
/* Quick Mask (the reference editor’s Q): legacy core turns the selection into a red
 * "Qmask" channel that becomes the paint target — black masks, white
 * selects — and turning it off makes the channel the selection again.
 * Each switch is one undo step (undo re-syncs the state). set returns
 * 0 ok, 1 no image / already in that state / mid-stroke. */
int  oma_quick_mask_get (void);
int  oma_quick_mask_set (int on);
/* Quick Mask Options: the overlay colour (alpha = its opacity; legacy's
 * default red at 0.5) and whether the colour marks the SELECTED areas
 * instead of the masked ones (the legacy engine’s "inverted"). Changing either while
 * the mask is on repaints it — the colour undoably, the inversion as
 * one Invert Channel step. Off, both just set the image's defaults. */
int  oma_quick_mask_get_color (double *r, double *g, double *b, double *a);
int  oma_quick_mask_set_color (double r, double g, double b, double a);
int  oma_quick_mask_get_inverted (void);
int  oma_quick_mask_set_inverted (int on);

/* Layer offset in image coordinates (the move tool changes it). */
int  oma_layer_get_offset (int layer_id, int *x, int *y);
int  oma_layer_set_offset (int layer_id, int x, int y);    /* undoable */
/* Move-drag preview. A layer as the composite shows it, less its blend
   mode: its pixels through its effects, then its mask and opacity. The box
   is its bounding box in image coordinates (an effect can reach past the
   pixels). Pixels are RGBA float, straight alpha, linear sRGB, w*h*4. */
int  oma_layer_render_bounds (int layer_id, int *x, int *y, int *w, int *h);
/* The rect the Properties panel's X, Y, W and H show: a Smart Object's placement box; otherwise
   what the layer's paint covers (its pixels where they are not clear, a group's contents; masks
   and effects do not count). 1 when it covers nothing. */
int  oma_layer_paint_bounds (int layer_id, int *x, int *y, int *w, int *h);
/* 1 when that preview is faithful: Normal, full Fill, unclipped, in plain groups. */
int  oma_layer_previews_flat (int layer_id);
void oma_layer_debug_modes (int layer_id, char *out, int size);   /* diagnosis */
/* Counts the layer's pixel/effect changes (the drawable's own update
   signal), quiet during opacity, visibility, mode and lock changes: the
   panel keys its thumbnails on it, so those never re-render one. */
unsigned long oma_layer_content_revision (int layer_id);
int  oma_layer_render_linear (int layer_id, int x, int y, int w, int h, float *dest);
/* Take a layer out of the composite and put it back: no undo step, and the
   panel is not told. 3 = already out (leave it alone). */
int  oma_layer_set_composited (int layer_id, int on);

/* ---- clipboard (the reference editor’s Ctrl+C/X/V) ----
 * Copy/cut take the selected region of the selected drawables (the
 * whole drawable when nothing is selected); paste lands as a NEW
 * LAYER, selected — the engine's clipboard, not the system one. */
int  oma_edit_copy      (void);   /* 0 ok */
int  oma_edit_copy_merged (void);
int  oma_edit_cut       (void);   /* 0 ok; undoable */
int  oma_edit_paste     (void);   /* 0 ok; undoable */
int  oma_edit_paste_in_place (void);
int  oma_edit_can_paste (void);
int  oma_edit_fill      (int fill_type); /* 0 fg, 1 bg, 2 the context pattern; fills selection; undoable */
int  oma_edit_clear     (void);   /* PS Delete: hole with alpha, bg colour flat */
/* System-clipboard bridge: straight R'G'B'A u8. Export returns a
   malloc'd w*h*4 block (caller free()s), NULL if clipboard empty.
   Import replaces the engine clipboard with external pixels. */
unsigned char *oma_clip_export (int *w, int *h);
int            oma_clip_import (const unsigned char *rgba, int w, int h);
float *oma_clip_export_linear(int *w,int *h); /* caller free()s */
int oma_clip_import_linear(const float *rgba,int w,int h);
int    oma_bucket_fill  (double x, double y, int fill_type); /* image coords; 0 fg, 1 bg, 2 the context pattern */
void   oma_bucket_set_fill_mode (int m);  /* the tool's setting: 0 fg, 1 bg, 2 pattern */
int    oma_bucket_get_fill_mode (void);
void   oma_bucket_set_tolerance (double t);  /* PS 0..255 scale */
double oma_bucket_get_tolerance (void);
int  oma_gradient_draw     (double x0, double y0, double x1, double y1);
void oma_gradient_set_type (int t);  /* 0 linear, 1 radial */
int  oma_gradient_get_type (void);
/* 1 = draw with the context's gradient (the Gradients panel's pick),
   0 = foreground to background */
void oma_gradient_set_library (int on);
int  oma_gradient_get_library (void);

/* ---- preferences (Edit > Preferences) ----------------------------
   History states caps undo steps per document. Interpolation is the Image
   Size default. Cache and thread settings retain their existing numeric API. */
int  oma_prefs_get_history_states (void);
void oma_prefs_set_history_states (int n);       /* 1..1000 */
int  oma_prefs_get_interpolation  (void);        /* InterpolationType */
void oma_prefs_set_interpolation  (int t);
int  oma_prefs_get_tile_cache_mb  (void);
void oma_prefs_set_tile_cache_mb  (int mb);
int  oma_prefs_system_memory_mb  (void);
int  oma_prefs_max_memory_mb     (void);
const char *oma_prefs_cache_path (void);
/* Main-thread maintenance only; excludes open documents and other sessions. */
int  oma_cache_cleanup_begin    (void);
void oma_cache_cleanup_end      (void);
int  oma_prefs_get_threads        (void);
int  oma_engine_gegl_threads      (void);   /* compatibility name for the thread setting */
void oma_engine_set_gegl_threads  (int n);
const char *oma_doc_projection_format (void); /* compatibility format name of the projection */
void oma_prefs_set_threads        (int n);

/* ---- resource libraries: the Brushes / Patterns / Gradients panels ----
   kind 0 brushes, 1 patterns, 2 gradients — the engine's data factories.
   Selecting sets the user context's brush / pattern / gradient: the
   paint cores (both paths) take the brush (and its size), the bucket
   fill in pattern mode takes the pattern, the gradient tool takes the
   gradient once oma_gradient_set_library is on (select turns it on). */
int          oma_res_count     (int kind);
const char * oma_res_name      (int kind, int i);
int          oma_res_current   (int kind);          /* index in the library, -1 none */
int          oma_res_select    (int kind, int i);   /* 0 ok */
/* Staged native brush editing. A session owns a private tip;
   the library and current paint settings change only after a successful save. */
typedef struct OmaBrushEditor OmaBrushEditor;
/* Private native draft files. Checkpoints require a new destination and leave
 * the scratch data, source resource and library alone. Restores return owned
 * scratch copies with no update target; UI/reset state is stored separately. */
const char *oma_brush_editor_extension(OmaBrushEditor *);
int oma_brush_editor_checkpoint(OmaBrushEditor *,const char *path,char *error,int error_size);
OmaBrushEditor *oma_brush_editor_restore(const char *path,char *error,int error_size);
typedef struct {
  int shape, spikes, spacing;       /* circle/square/diamond, 2..20, percent */
  double diameter, hardness, aspect, angle;
} OmaBrushSpec;
int             oma_brush_editable (int i);
OmaBrushEditor * oma_brush_editor_new (int i);   /* -1: new parametric; otherwise static tip */
/* Bitmap tips are coverage masks, painted in the current foreground colour. */
OmaBrushEditor * oma_brush_editor_from_mask (const unsigned char *mask, int w, int h,
                                           int spacing);
int             oma_brush_editor_set_spacing (OmaBrushEditor *editor, int spacing);
int             oma_brush_is_bitmap (int i);
int             oma_brush_is_pipe (int i);
/* GIH editor: private frames and native 1..4-dimensional selection layout. */
OmaBrushEditor * oma_brush_pipe_new (int tip_index);
OmaBrushEditor * oma_brush_editor_clone (OmaBrushEditor *editor);
int             oma_brush_pipe_count (OmaBrushEditor *editor);
OmaBrushEditor * oma_brush_pipe_frame (OmaBrushEditor *editor, int frame);
int             oma_brush_pipe_set_frame (OmaBrushEditor *editor, int frame, OmaBrushEditor *tip); /* -1 appends */
int             oma_brush_pipe_remove (OmaBrushEditor *editor, int frame);
int             oma_brush_pipe_move (OmaBrushEditor *editor, int from, int to);
int             oma_brush_pipe_get_layout (OmaBrushEditor *editor, int *ranks, int *modes);
int             oma_brush_pipe_set_layout (OmaBrushEditor *editor, int dimensions, const int *ranks, const int *modes);
int             oma_brush_pipe_spacing (OmaBrushEditor *editor);
int             oma_brush_pipe_set_spacing (OmaBrushEditor *editor, int spacing);
int             oma_brush_pipe_pick (OmaBrushEditor *editor, double pressure, double direction,
                                     double velocity, double xtilt, double ytilt, int reset);
/* Additional pointer axes, scoped by the canvas around one dispatched event. */
void oma_pointer_axes_set (double direction, double velocity, double xtilt, double ytilt);
/* Stylus pressure shaping: pressure^gamma before any tool sees it, on both
   paint paths. 1 leaves the stylus alone; below 1 makes a light hand
   count for more, above 1 for less. */
void   oma_pointer_pressure_gamma_set (double gamma);
double oma_pointer_pressure_gamma_get (void);
double oma_pointer_pressure_shape     (double pressure);
void oma_pointer_axes_get (double *direction, double *velocity, double *xtilt, double *ytilt);
/* malloc-owned straight sRGB RGBA; a mask-only brush has black RGB. */
unsigned char * oma_brush_editor_pixels (OmaBrushEditor *editor, int *w, int *h, int *color, int *spacing);
int             oma_brush_editor_replace (OmaBrushEditor *editor, const unsigned char *rgba, int w, int h, int color);
void            oma_brush_editor_free (OmaBrushEditor *editor);
int             oma_brush_editor_can_update (OmaBrushEditor *editor);
void            oma_brush_editor_get (OmaBrushEditor *editor, OmaBrushSpec *spec);
int             oma_brush_editor_set (OmaBrushEditor *editor, const OmaBrushSpec *spec);
int             oma_brush_editor_preview (OmaBrushEditor *editor, int max_size,
                                         unsigned char *dest, int *w, int *h);
int             oma_brush_editor_save (OmaBrushEditor *editor, const char *name,
                                      int as_copy, char *error, int error_size);

/* Private native gradient draft. Stops are segment boundaries; side 0 edits
   both colours at a boundary, 1 the incoming colour, 2 the outgoing colour.
   Unedited segment curves, hard edges and FG/BG colour sources are preserved. */
typedef struct OmaGradientEditor OmaGradientEditor;
int oma_gradient_editor_checkpoint(OmaGradientEditor *,const char *path,char *error,int error_size);
OmaGradientEditor *oma_gradient_editor_restore(const char *path,char *error,int error_size);
int oma_gradient_editor_preview_linear (OmaGradientEditor *editor, int width,
                                        int height, float *dest);
typedef struct {
  double position, left_rgba[4], right_rgba[4], midpoint;
  int blend, coloring, left_source, right_source;
} OmaGradientStop;
OmaGradientEditor * oma_gradient_editor_new (int i);
void oma_gradient_editor_free (OmaGradientEditor *editor);
int  oma_gradient_editor_can_update (OmaGradientEditor *editor);
int  oma_gradient_editor_count (OmaGradientEditor *editor);
int  oma_gradient_editor_get (OmaGradientEditor *editor, int stop, OmaGradientStop *spec);
int  oma_gradient_editor_move (OmaGradientEditor *editor, int stop, double position);
int  oma_gradient_editor_color (OmaGradientEditor *editor, int stop, int side,
                                const double rgba[4], int opacity_only);
int  oma_gradient_editor_add (OmaGradientEditor *editor, double position); /* new index, -1 failure */
int  oma_gradient_editor_remove (OmaGradientEditor *editor, int stop);
int  oma_gradient_editor_transition (OmaGradientEditor *editor, int stop,
                                     int blend, int coloring, double midpoint);
int  oma_gradient_editor_preview (OmaGradientEditor *editor, int width, int height,
                                  unsigned char *dest); /* premultiplied BGRA */
int  oma_gradient_editor_save (OmaGradientEditor *editor, const char *name,
                               int as_copy, char *error, int error_size);
/* premultiplied BGRA aspect-fit thumbnail, like oma_layer_thumbnail */
int          oma_res_thumbnail (int kind, int i, int max_w, int max_h,
                                unsigned char *dest, int *out_w, int *out_h);
/* Import a file into the library (brush .gbr/.gih/.vbr/.abr, pattern
   .pat or any image, gradient .ggr/.svg): copied into the library's
   writable folder, loaded, selected. Returns its index or -1 (a
   message says why). Delete removes an imported (deletable) entry and
   its file. */
/* Swatches: the engine's palettes are resource kind 3 for oma_res_count /
   oma_res_name. Entries are sRGB 0..1 with a name. A stock palette is read
   only; oma_palette_new makes a writable one in the user's folder, and
   every edit is saved to it at once. */
int          oma_palette_entry_count (int p);
int          oma_palette_entry     (int p, int i, double *r, double *g, double *b, const char **name);
int          oma_palette_writable  (int p);
int          oma_palette_add       (int p, double r, double g, double b, const char *name);   /* index or -1 */
int          oma_palette_remove    (int p, int i);                                          /* 0 ok */
int          oma_palette_set_entry (int p, int i, double r, double g, double b, const char *name);
int          oma_palette_new       (const char *name);                                      /* index or -1 */
int          oma_res_import    (int kind, const char *path);
int          oma_res_deletable (int kind, int i);
int          oma_res_delete    (int kind, int i);

/* Text layers. add creates at image coords with the current fg colour
   and default size, returns the layer id (-1 fail; first call waits on
   the async font load). get returns a pointer valid until the next
   get. set_size with an unknown id still updates the default. */
int          oma_text_add        (double x, double y, const char *utf8);
int          oma_text_composition_version(int layer_id); /* effective persistent policy, native flag or PSD resources; -1 if not editable text */
int          oma_text_is         (int layer_id);
/* 0 horizontal, 1 vertical, 2 selected path, 3..17 PSD Warp Text presets. */
int          oma_text_shape(int layer_id,double *bend);
int          oma_text_set_shape(int layer_id,int kind,double bend);
/* Name of a linked whole-layer style. An empty name detaches it without changing the drawing. */
const char  *oma_text_style_link(int layer_id);
int          oma_text_set_style_link(int layer_id,const char *name);
/* Serialized rendering policy: 0 legacy, 1 PSD decorations, -1 no text. */
int          oma_text_layout_version (int layer_id);
const char * oma_text_get        (int layer_id);
int          oma_text_set_string (int layer_id, const char *utf8);
const char *oma_text_markup(int layer_id);
int oma_text_set_markup(int layer_id,const char *markup);
int oma_text_edit_current(void);
int oma_text_set_color(int layer_id,double r,double g,double b,double a);
int oma_text_caret(int layer_id,int utf8_index,double *x,double *y,double *height);
int oma_text_caret_line(int layer_id,int utf8_index,double line[4]); /* top x,y then bottom x,y */
int oma_text_markup_valid(const char *markup);
const char *oma_text_font_without_size(const char *value,double *size,int *pixels);
int oma_text_run_color(int layer_id,int to_srgb,double *r,double *g,double *b);
const char *oma_font_lookup_field(const char *name,int field); /* 0 name, 1 alias, 2 family, 3 style, 4 file */
/* Variable font axes of a native font alias: JSON [{"tag","name","min","max","value"}]; "[]" when static. */
const char *oma_font_axes(const char *alias);

double       oma_text_get_size   (int layer_id);
int          oma_text_set_size   (int layer_id, double px);
void         oma_text_reset_defaults (void); /* new text only; existing layers untouched */
int          oma_text_pick       (double x, double y, double pad); /* topmost padded text hit or -1 */
/* Font manager: all Fontconfig system/user faces, refreshed without changing text. */
const char *oma_text_font_field_at(int index,int field);
int oma_text_font_face_at(int index);
int oma_fonts_can_refresh(void);
int oma_fonts_refresh(void);
typedef void (*OmaFontUsageFunc)(int doc,int layer,const char *layer_name,const char *font,const char *file,int missing,void *user);
void oma_fonts_usage(OmaFontUsageFunc visit,void *user);
int oma_fonts_replace(const char *required,const char *replacement);
int oma_font_preview(const char *name,const char *file,int face,const char *text,int size,int width,int height,unsigned char *pixels);
int          oma_text_font_count   (void);     /* waits for the async font load */
const char * oma_text_font_name_at (int index);
const char * oma_text_get_font     (int layer_id); /* layer's, else the default */
int          oma_text_set_font     (int layer_id, const char *name);
/* Paragraph + spacing. justify: 0 left, 1 right, 2 centre, 3 fill
   (engine enum order). Getters read the layer, else the default for
   new text; setters always update that default and apply to the layer
   when it is text (own undo step). Spacing is in image pixels. */
int          oma_text_get_justify        (int layer_id);
int          oma_text_set_justify        (int layer_id, int justify);
double       oma_text_get_letter_spacing (int layer_id);
int          oma_text_set_letter_spacing (int layer_id, double px);
double       oma_text_get_line_spacing   (int layer_id);
int          oma_text_set_line_spacing   (int layer_id, double px);
int          oma_text_get_color (int layer_id, double *r, double *g, double *b, double *a); /* 0 ok */
/* Text box: mode 0 = dynamic (the layer grows with the text), 1 = fixed
 * (w x h px, lines wrap at w, the layer is exactly the box). Setting a
 * fixed box on the selected layer is one undo step; oma_text_add_box
 * creates a new fixed-box layer at x,y in ONE step (the reference editor’s Type
 * drag = paragraph text). */
int          oma_text_get_box (int layer_id, int *mode, double *w, double *h); /* 0 ok */
int          oma_text_set_box (int layer_id, int mode, double w, double h);
int          oma_text_add_box (double x, double y, double w, double h, const char *utf8);
/* Move + resize a text layer's box in ONE undo step (on-canvas handles). */
int          oma_text_set_box_rect (int layer_id, double x, double y, double w, double h);
/* On-canvas editing: the canvas draws the text itself while a layer is
 * being edited, so the layer's own rendering is hidden WITHOUT an undo
 * step; oma_layer_get_visible keeps reporting the real flag meanwhile.
 * hide=1 hides layer_id (restoring any other), hide=0 restores.
 * oma_text_edit_hidden = the hidden layer's id, -1 none. */
int          oma_text_edit_hide   (int layer_id, int hide);
int          oma_text_edit_hidden (void);

/* ---- live filters (Image > Adjustments, Filter menu) ---------------
   One session at a time on the selected layer: begin shows the operation
   live on the projection, clipped to the selection. Property changes
   re-render, commit records one undo step, and cancel restores the layer.
   The native filter registry supplies the supported operations/properties. */
int          oma_filter_begin      (const char *op, const char *undo_desc); /* 0 ok, 1 no layer, 2 no such op */
int          oma_filter_active     (void);
int          oma_filter_prop_count (void);
/* type: 0 double, 1 int (incl. random seeds), 2 bool, 3 enum (value =
   choice index), 4 colour (via the _color calls), -1 other */
int          oma_filter_prop_info  (int i, const char **name, const char **label,
                                    int *type, double *min, double *max,
                                    double *value, int *n_choices);
const char * oma_filter_prop_choice (int i, int k);
int          oma_filter_prop_set   (int i, double value);
/* A slider move updates its setting immediately. When ticket is nonzero on
 * return, post oma_filter_preview_flush(ticket) to the document thread.
 * Further moves can share that preview. A null ticket requests a synchronous draw. */
int          oma_filter_prop_set_live (int i, double value, uint64_t *ticket);
void         oma_filter_preview_flush (uint64_t ticket);
/* Optional PSD authoring grid for exact Levels/Color Balance adjustment
 * sessions. Query is read-only. set_code is only for explicit UI actions. */
int          oma_filter_prop_code_grid (int i, int *minimum, int *maximum, int *divisor);
int          oma_filter_prop_set_code (int i, double code);
int          oma_filter_prop_get_color (int i, double *r, double *g, double *b, double *a);
int          oma_filter_prop_set_color (int i, double r, double g, double b, double a);
int          oma_filter_prop_reset (void);       /* all back to defaults */
int          oma_filter_commit     (void);          /* destructive merge */
/* non_destructive = keep the filter live on the layer (PSD Smart
   Filter); while editing a layer effect (oma_layer_filter_edit) commit
   always writes back into that effect. Both are ONE undo step. */
int          oma_filter_commit_mode (int non_destructive);
int          oma_filter_editing     (void);          /* session edits an existing effect */
int          oma_filter_native_preview(void);        /* preview replaces a preserved reference rendering */
/* PSD Edit > Fade: the last destructive filter commit can be
   re-opened as a live session to re-blend (opacity/mode). Available
   until anything else touches the undo stack; commit re-commits, cancel
   restores the original (and keeps the stash for another Fade). */
int          oma_fade_available     (void);
const char * oma_fade_title         (void);          /* commit's undo name; "" when unavailable */
int          oma_fade_begin         (void);
int          oma_fade_active        (void);          /* the open session is a Fade */
const char * oma_filter_op          (void);          /* "" when idle */
/* Stable session identity, independent of the node's execution backend.
   Also accepts operation names written by older recovery capsules. */
const char * oma_filter_canonical_op (const char *op);
const char * oma_filter_title       (void);          /* the session's undo name; "" when idle */
/* Which layer effect an existing-effect session is editing: its index in
   the layer's effect list (the order oma_layer_filter_* use) and that
   layer; -1 for a fresh session. */
int          oma_filter_existing_index (int *layer_id);
int          oma_filter_channel     (void);          /* config "channel" enum value, 0 if none */
/* Input histogram of the session's layer (its own pixels, perceptual),
   resampled to n_out bins and normalised to max 1. channel < 0 = the
   config's current channel (HistogramChannel). 1 when idle. */
int          oma_filter_histogram   (int channel, double *out, int n_out);
/* The document's own histogram, any time (the reference editor’s Histogram panel).
   source 0 = the selected layer with its effects, 1 = the whole image as
   shown; channel = the engine's HistogramChannel (0 value, 1 red,
   2 green, 3 blue, 4 alpha, 5 luminance), unknown falls back to value.
   Bins are normalised to the tallest; stats are on the 0..1 scale and the
   pixel count is the whole source. Perceptual, like the Levels input. */
int          oma_doc_histogram       (int source, int channel, double *out, int n_out);
int          oma_doc_histogram_stats (int source, int channel, double *mean, double *std_dev,
                                      double *median, double *pixels);
/* Curves (gimp:curves sessions only; else available = 0). Points are
   (x, y) in 0..1 on the config's current channel; the curve is smooth,
   two end points by default. Any edit re-renders the preview. */
/* Levels (gimp:levels sessions only). which: 0 black, 1 grey, 2 white
   point; x, y image coords sampled on the session's layer. */
int          oma_levels_available    (void);
int          oma_levels_auto         (void);
int          oma_levels_pick         (int which, int x, int y);
/* PSD point-model capability is separate from legacy sampled curves.
 * Getter is allocated (oma_free); strict setter preserves canonical bytes or
 * refuses atomically. Code APIs quantize only an explicit user edit.
 * Add/replacement code APIs author at most 16 points per channel; strict raw
 * models retain the 19-point file capacity. Editing/deleting existing points
 * never silently reduces a larger retained model. */
int          oma_curve_point_model_available (void);
char *       oma_curve_point_model_get (void);
int          oma_curve_point_model_set (const char *model);
int          oma_curve_point_add_code (double input, double output);
int          oma_curve_point_set_code (int index, double input, double output);
int          oma_curve_set_code_points (const double *xy_codes, int count);
int          oma_curve_available     (void);
int          oma_curve_point_count   (void);
int          oma_curve_point_get     (int i, double *x, double *y);
int          oma_curve_point_add     (double x, double y);        /* index or -1 */
int          oma_curve_point_set     (int i, double x, double y);
int          oma_curve_point_delete  (int i);
int          oma_curve_set_points    (const double *xy, int n);  /* replace all: n (x,y) pairs */
int          oma_curve_auto          (void);   /* per-channel stretch onto R/G/B curves */
int          oma_curve_get_type      (void);   /* 0 smooth, 1 freehand; -1 idle */
int          oma_curve_set_type      (int free_mode);
int          oma_curve_draw          (double x1, double y1, double x2, double y2); /* freehand segment */
int          oma_curve_point_closest (double x, double y, double max_distance); /* -1 none */
double       oma_curve_map           (double x);                 /* curve(x) */
int          oma_curve_pick          (int x, int y, double *value); /* on-image point add; index or -1 */
/* Layer effects: the layer's non-destructive filter list, engine order.
   The eye is not an undo step (engine convention); remove/edit/merge are. */
int          oma_layer_filter_count       (int layer_id);
int          oma_layer_filter_is_preserved (int layer_id, int i);
const char * oma_layer_filter_name        (int layer_id, int i);
int          oma_layer_filter_get_visible (int layer_id, int i);
int          oma_layer_filter_set_visible (int layer_id, int i, int visible);
int          oma_layer_filter_remove      (int layer_id, int i);
/* Filter mask v1 (selection-shaped, not undo steps): the ND commit
   already freezes the commit-time selection in as the mask. */
int          oma_layer_filter_has_mask    (int layer_id, int i);
int          oma_layer_filter_mask_from_selection (int layer_id, int i);
int          oma_layer_filter_mask_clear  (int layer_id, int i);
/* the reference editor’s shared Smart Filter mask. Getters return -1 for other filters. */
int          oma_layer_filter_mask_get_enabled (int layer_id, int i);
int          oma_layer_filter_mask_set_enabled (int layer_id, int i, int enabled);
int          oma_layer_filter_mask_get_linked  (int layer_id, int i);
int          oma_layer_filter_mask_set_linked  (int layer_id, int i, int linked);
/* paint target: while set, everything that acts on the selected
   drawable acts on this effect's mask instead (see the link wrap) */
int          oma_layer_filter_mask_edit_set    (int layer_id, int i);
void         oma_layer_filter_mask_edit_clear  (void);
int          oma_layer_filter_mask_edit_active (void);
int          oma_layer_filter_edit        (int layer_id, int i);   /* opens a session */
int          oma_layer_filter_edit_native (int layer_id, int i);   /* explicit preview of a supported preserved filter */
int          oma_layer_filter_merge_all   (int layer_id);          /* rasterize effects */
/* Blending options (PSD Fade / Smart Filter blending): opacity
   0..1 and the PS-ordered blend index (oma_blend_mode_*). On the live
   session they preview and ride the commit; on an effect they are
   undoable. raise = toward the head (up in the panel). */
double       oma_filter_get_opacity     (void);
int          oma_filter_set_opacity     (double opacity);
int          oma_filter_get_blend_index (void);
int          oma_filter_set_blend_index (int i);
double       oma_layer_filter_get_opacity     (int layer_id, int i);
int          oma_layer_filter_set_opacity     (int layer_id, int i, double opacity);
int          oma_layer_filter_get_blend_index (int layer_id, int i);
int          oma_layer_filter_set_blend_index (int layer_id, int i, int blend);
int          oma_layer_filter_raise           (int layer_id, int i);
int          oma_layer_filter_lower           (int layer_id, int i);
/* Layer Styles (PSD Layer > Layer Style). Each effect is one
   non-destructive filter named after it (Drop Shadow, Outer Glow, Stroke,
   Bevel & Emboss, Inner Shadow, Inner Glow, Color Overlay), kept at the
   head of the layer's filter list in that pipeline order, selection
   ignored, clip off. A dialog SESSION wraps edits in one undo group
   "Layer Style": begin, enable/disable/set, end(commit) = ONE step;
   end(cancel) undoes it all. Props are the op's own names (dropshadow:
   x y radius grow-radius opacity; bevel (our own oma:bevel op): size
   depth angle altitude highlight shadow down; stroke (our oma:stroke op): size position(0 outside 1 inside 2 centre); inner-glow: x y radius grow-radius opacity;
   gradient-overlay (our own oma:gradient-overlay op): style(0 linear 1 radial 2 angle
   3 reflected 4 diamond) angle scale reverse align + color1/color2) plus "fx-opacity"
   (filter opacity 0..1) and "fx-blend" (PS blend index); enums cross as
   the index into their value list. Getters retain an authored disabled
   effect's settings; absent effects return defaults. */
enum {
  OMA_STYLE_DROP_SHADOW = 0, OMA_STYLE_OUTER_GLOW, OMA_STYLE_STROKE,
  OMA_STYLE_BEVEL, OMA_STYLE_INNER_SHADOW, OMA_STYLE_INNER_GLOW,
  OMA_STYLE_COLOR_OVERLAY, OMA_STYLE_GRADIENT_OVERLAY, OMA_STYLE_SATIN,
  OMA_STYLE_PATTERN_OVERLAY, OMA_STYLE_COUNT
};
const char * oma_style_name        (int kind);
int          oma_style_kind        (int layer_id, int i);     /* effect i's kind, -1 plain filter */
int          oma_style_begin_at    (int layer_id, int index); /* exact fill/style instance */
int          oma_style_index       (int layer_id, int kind);  /* effect index, -1 none */
int          oma_style_count       (int layer_id);            /* style effects on the layer */
int          oma_style_begin       (int layer_id);            /* 0 ok */
int          oma_style_active      (void);
int          oma_style_layer       (void);                    /* -1 idle */
int          oma_style_get_visible (void);                    /* whole style; individual flags stay unchanged */
int          oma_style_set_visible (int visible);
int          oma_style_get_enabled (int kind);
int          oma_style_set_enabled (int kind, int on);        /* retain settings while off; defaults only when absent */
int          oma_style_get         (int kind, const char *prop, double *value);
int          oma_style_set         (int kind, const char *prop, double value);
int          oma_style_set_offset  (int kind, double angle, double distance); /* atomic shadow geometry; propagates global light in this style session */
const char * oma_style_choice      (int kind, const char *prop, int k);  /* enum names, NULL past the end */
int          oma_style_get_color   (int kind, double *r, double *g, double *b);
int          oma_style_set_color   (int kind, double r, double g, double b);
int          oma_style_get_color2  (int kind, double *r, double *g, double *b); /* second colour (Gradient Overlay) */
int          oma_gradient_preset_count (void);
const char * oma_gradient_preset_name  (int i);
int          oma_style_apply_gradient_preset (int i);   /* set colour1/2 on the active gradient effect; 0 ok */
int          oma_style_set_color2  (int kind, double r, double g, double b);
int          oma_style_reset       (int kind);                /* defaults again */
int          oma_style_end         (int commit);              /* 0 cancel */
int          oma_style_blend_if_get (int channel,int underlying,int values[4]); /* Gray/R/G/B, four split endpoints 0..255 */
int          oma_style_blend_if_set (int channel,int underlying,const int values[4]); /* live preview in the style session */
int          oma_style_blend_if_reset (void);
int          oma_style_clear       (int layer_id);            /* remove all; count or -1; one undo step */
int          oma_style_copy        (int layer_id);            /* effects captured; 0 = nothing (clipboard kept) */
int          oma_style_can_paste   (void);
int          oma_style_paste       (int layer_id);            /* replaces the layer's styles; pasted or -1; one step */
int          oma_style_global_light_get (double *angle, double *altitude); /* stored document light; legacy effect fallback, else 120 / 30 */
int          oma_style_global_light_set (double angle, double altitude);   /* document + global shadows / bevels; at least 1 on success, -1 error; one step */
int          oma_style_preset_count (void);
const char * oma_style_preset_name  (int i);
int          oma_style_apply_preset (int layer_id, int preset);   /* replaces the layer's styles; applied or -1; one step */
int          oma_pattern_count      (void);                       /* available patterns */
const char * oma_pattern_name       (int i);
int          oma_style_get_pattern  (int kind);                   /* pattern index for a pattern effect, -1 none */
int          oma_style_set_pattern  (int kind, int index);        /* choose the pattern; 0 ok */
int          oma_style_save_preset      (int layer_id, const char *name);  /* persist the layer's styles; count or -1 */
int          oma_user_preset_count      (void);
const char * oma_user_preset_name       (int i);
int          oma_style_apply_user_preset (int layer_id, int i);   /* applied or -1 */
int          oma_style_delete_user_preset (int i);                /* 0 or -1 */
int          oma_filter_cancel     (void);
/* Split view of the live preview: the original on one side of a line
   through `position`, the filtered result on the other. vertical = a
   left/right split, else top/bottom. 0 ok, 1 no session. */
int          oma_filter_set_split  (int on, int vertical, int position);
int          oma_filter_apply_now  (const char *op, const char *undo_desc); /* begin+commit */
int          oma_image_rotate      (int quarter_turns_cw);   /* 1, 2, 3 */
/* Rotate one layer by an arbitrary angle about its own centre (degrees,
   positive turns clockwise on screen), growing the layer to keep every
   pixel (Adjust). One undo step, "Straighten". The Measure tool's
   Straighten Layer button; groups are refused. */
int          oma_layer_rotate      (int layer_id, double degrees);
int          oma_image_flip        (int vertical);
int          oma_auto_contrast     (void);      /* levels stretch on the selected layer */
/* Image Size / Canvas Size. Interpolation is InterpolationType
   (0 none, 1 linear, 2 cubic, 3 nohalo, 4 lohalo); resolution <= 0
   leaves it alone; scale is ONE undo step. Resize offsets are where the
   old canvas lands inside the new one; fill < 0 = transparent (layers
   untouched), else a FillType applied to image-sized layers. */
int          oma_doc_undo_depth       (void);
int          oma_image_get_resolution (double *xres, double *yres);
int          oma_image_set_resolution (double xres, double yres);
int          oma_image_scale          (int w, int h, int interpolation, double resolution);
int          oma_image_resize         (int w, int h, int offset_x, int offset_y, int fill);
int          oma_layer_selected_id (void);             /* first selected, -1 none */
int          oma_layer_get_size  (int layer_id, int *w, int *h);
int oma_workspace_ready(void);
/* Select 2–16 photographs. 0 align copies, 1 feather in place, 2 stitch
 * panorama, 3 align and blend focused detail. Returns 2 on cancellation. */
int oma_photo_stack(int mode);
int oma_workspace_layer_locked(int layer_id,int position);
int oma_workspace_geometry(int layer_id,int x,int y,int width,int height);
uint64_t oma_history_token(void);
int oma_action_ready(void);
void oma_history_finish_merge(void);
int oma_action_begin(const char *name);
int oma_action_end(int cancel);
double oma_text_get_indent(int layer_id);
int oma_text_set_indent(int layer_id,double pixels);

/* Sample the composite at image coords into 0..1 sRGB. `a` may be NULL,
 * but callers that can meet a transparent pixel must pass it — an erased
 * pixel keeps its old RGB and only alpha says so. 0 ok, 1 out of bounds
 * / no document. */
int  oma_doc_pick_color (int x, int y, double *r, double *g, double *b, double *a);

/* ---- clone stamp source (image coordinates) ----
 * Alt-click sets it, PSD-style: the source pins to the selected
 * drawable at that moment. A clone stroke without a source fails with a
 * message. */
int  oma_clone_set_source (double x, double y);  /* 0 ok; the Heal brush shares it */
int  oma_clone_has_source (void);

/* ---- retouch options ----
 * Dodge/Burn: burn 0/1, range 0 shadows 1 midtones 2 highlights, exposure
 * 0..100. Blur/Sharpen: sharpen 0/1, rate 0..100. Read at stroke start. */
void oma_dodge_set    (int burn, int range, double exposure);
void oma_dodge_get    (int *burn, int *range, double *exposure);
void oma_convolve_set (int sharpen, double rate);
void oma_convolve_get (int *sharpen, double *rate);

/* ---- interactive brush stroke (image coordinates) ---- */
int  oma_stroke_begin  (double x, double y, double pressure);
void oma_stroke_motion (double x, double y, double pressure);
void oma_stroke_end    (void);
void oma_stroke_cancel (void);  /* abandon the current stroke, preserving undo and redo */

/* Brush dynamics are tool settings, separate from a saved tip. Pressure
 * is a bitmask: 1 size, 2 opacity. Scatter is in tip radii, angle in degrees.
 * The paint-options helper is shared by the direct and tool-stack paths;
 * call it once per stroke, after restoring the native brush angle. */
int    oma_dynamics_get_enabled (void);
void   oma_dynamics_set_enabled (int enabled);
int    oma_dynamics_get_pressure (void);
void   oma_dynamics_set_pressure (int mode);
double oma_dynamics_get_min_size (void);
void   oma_dynamics_set_min_size (double fraction);
double oma_dynamics_get_scatter (void);
void   oma_dynamics_set_scatter (double amount);
double oma_dynamics_get_angle (void);
void   oma_dynamics_set_angle (double degrees);
/* Piecewise-linear pressure response, separate size/opacity curves; 2..17 points. */
int    oma_dynamics_get_curve (int output, double *xy);
int    oma_dynamics_set_curve (int output, const double *xy, int count);
double oma_dynamics_curve_value (int output, double pressure);
void   oma_brush_apply_dynamics (void *paint_options);

/* ---- layers (current document) ----
 * Layers are addressed by stable integer IDs, valid until the layer
 * is removed. The changed handler fires from inside engine
 * signals — treat it exactly like the dirty handler: queue, never call
 * back into the engine from it. */
typedef void (*OmaLayersChangedFunc) (void *user_data);
void oma_layers_set_changed_handler (OmaLayersChangedFunc fn, void *user_data);

int  oma_layer_top_count   (void);               /* top-level layers */
int  oma_layer_top_psd_ids(uint32_t *ids, int count);
int  oma_layer_top_at      (int i);              /* id, top first; -1 bad */
int  oma_layer_child_count (int layer_id);       /* 0 unless a group */
int  oma_layer_child_at    (int layer_id, int i);
const char *oma_layer_name (int layer_id);       /* "" for a bad id */
int  oma_layer_is_group    (int layer_id);
/* Layers panel view state for the current tab. Pass -1 to expand or collapse every group. */
int  oma_layer_group_collapsed(int layer_id);
void oma_layer_set_group_expanded(int layer_id, int expanded);
void oma_layer_reveal_in_panel(int layer_id); /* expand only this layer's ancestors */
int  oma_layer_get_visible (int layer_id);
int  oma_layer_is_pass_through (int layer_id); /* exact group blend mode */
/* Colour label (the reference editor’s layer colour): the engine's colour tag, 0 none,
   then blue, green, yellow, orange, brown, red, violet, gray. Undoable and
   saved with the document. */
int  oma_layer_get_color_tag (int layer_id);
int  oma_layer_set_color_tag (int layer_id, int tag);   /* 0 ok */
void oma_layer_set_visible (int layer_id, int visible);      /* undoable */
double oma_layer_get_opacity (int layer_id);     /* 0..1 */
double oma_layer_get_fill    (int layer_id);     /* 0..1, independent of styles */
int    oma_layer_set_fill    (int layer_id, double fill); /* undoable */
int    oma_layers_set_fill   (double fill);      /* selected set, one undo */
void oma_layer_set_opacity (int layer_id, double opacity);   /* undoable */
void oma_layers_set_opacity (double opacity, int extend_entry); /* selected set, one undo */
int  oma_layer_is_selected (int layer_id);
int  oma_layer_select      (int layer_id);       /* single selection, PS-style */
int  oma_layer_has_alpha   (int layer_id);
int  oma_layer_add_alpha   (int layer_id);       /* no-op if it has one */
/* the reference editor’s fill layers: a layer drawn from its fill record (Solid Color,
   Gradient or Pattern Fill), above the selection. kind 0 solid (the
   foreground colour), 1 gradient (foreground to background), 2 pattern.
   One undo step; id or -1. */
int  oma_layer_new_fill    (int kind);
/* 1 Solid Color, 2 Gradient, 3 Pattern Fill; 0 for any other layer. */
int  oma_layer_fill_kind   (int layer_id);
/* Opens a fill layer's fill for the Layer Style calls, as the overlay that
   draws it: OMA_STYLE_COLOR_OVERLAY, _GRADIENT_OVERLAY or _PATTERN_OVERLAY.
   Each change draws the layer again from its record; oma_style_end(1) keeps
   the edits as one undo step, oma_style_end(0) drops them. The layer's own
   effects are a separate record, edited with oma_style_begin. 0 ok. */
int  oma_fill_layer_begin  (int layer_id);
int  oma_fill_layer_active (void);   /* a fill (not a style) is being edited */
int  oma_layer_new         (const char *name);   /* transparent, above the
                                                    selection; id or -1 */
int  oma_layer_remove      (int layer_id);       /* undoable */
/* Several layers at once (the panel's Ctrl/Shift clicks). */
int  oma_layers_set_selected (const int *ids, int count);   /* 0 ok; count 0 clears selection */
int  oma_layers_selected_count (void);
int  oma_layers_selected_at (int i);                        /* layer id, -1 past the end */
/* Layer ▸ Align / Distribute (PSD). edge: 0 left, 1 horizontal
   centre, 2 right, 3 top, 4 vertical centre, 5 bottom. Align moves every
   selected layer to the selection's bounds when there is a selection, else
   to the selected layers' own bounding box (one layer or more). Distribute
   spaces the chosen edges evenly between the two outermost layers (three or
   more). Position-locked layers stay. One undo step; layers moved, or -1. */
int  oma_layers_align      (int edge);
int  oma_layers_distribute (int edge);
int  oma_layers_nudge (int dx, int dy); /* unlocked selected roots, one undo */
int  oma_layers_blend (int index); /* selected set, one undo */

int  oma_layer_rename (int layer_id, const char *name);  /* undoable */
int  oma_layer_background_id (void);                    /* protected bottom layer, -1 if absent */
/* the reference editor’s Layer > Arrange: one step through the stacking order,
 * within the layer's own group. Undoable. */
int  oma_layer_raise (int layer_id);                     /* Bring Forward */
int  oma_layer_lower (int layer_id);                     /* Send Backward */
/* Drag-reorder: put the layer at index (0 = top) inside parent_id
 * (-1 = top level). Refuses a group into itself or its descendants.
 * One undo step. The index is the FINAL position in that parent. */
int  oma_layer_reorder (int layer_id, int parent_id, int index);
/* the reference editor’s Ctrl+G: wrap all selected layers in a new group at their
 * common parent and select the group. One undo step. Returns group id / -1. */
int  oma_layer_group_selected (void);
int  oma_layer_can_group_selected (void);
/* PSD layer workflows; all mutations are one undo step. */
int  oma_layer_ungroup_selected (void);
int  oma_layer_via_selection (int cut); /* copies/duplicates all selected layers; no clipboard change */
int  oma_layer_merge_selected (void);  /* one selection: Merge Down; multiple: Merge Layers */
int  oma_layer_merge_visible (void);
int  oma_layer_stamp_visible (void);
int  oma_layer_stamp_selected (void);
int  oma_layer_toggle_clipping (void);
int  oma_layer_is_clipped (int layer_id);
int  oma_layer_is_clipping_base (int layer_id);
/* True adjustment over the live lower composite; owns a mask and is one
 * logical leaf even though its native representation is a pass-through group.
 * Creation is one undo step; the returned layer's filter 0 edits its settings. */
int  oma_layer_is_adjustment (int layer_id);
int  oma_adjustment_layer_new (const char *operation, const char *name); /* id, or -1 */
/* The boundary clips children; changing it does not scale their contents.
 * Coordinates are document pixels. Accepts an artboard or its bounds group.
 * Returns 0 on success; a resize, canvas expansion and automatic unnesting
 * form one Undo action. Background values use the source document RGB space. */
typedef struct {
  int x, y, width, height, background;
  double red, green, blue;
} OmaArtboardInfo;
/* Zero means the complete canvas / current layer arrangement. On failure
 * error, when supplied, receives a malloc-owned message. No live edits. */
int oma_design_read_linear(int board,unsigned int comp,int width,int height,float *dest,char **error);
int  oma_artboard_get (int layer_id, OmaArtboardInfo *info);
int  oma_artboard_resize (int layer_id, int x, int y, int width, int height);
int  oma_artboard_move (int layer_id, int x, int y);
/* New artboards use the document's automatic nesting/canvas settings. Returns
 * the new artboard id, or -1. Background: 1 white, 2 black, 3 transparent,
 * 4 custom; RGB is normalized in the source document's encoding. */
int  oma_artboard_create (const char *name, const OmaArtboardInfo *info);
int  oma_artboard_set_background (int layer_id, int background,
                                 double red, double green, double blue);
/* the parasite that marks a group as a Smart Object; the child is the engine's link layer */
#define OMA_SMART_OBJECT_TAG "oma-smart-object-v1"
int  oma_layer_is_smart (int layer_id);
int  oma_smart_place (const char *path, int linked); /* source layer id / -1 */
int  oma_smart_convert_selected (void); /* editable selected layers become one embedded object, id / -1 */
const char *oma_smart_link_path (int layer_id); /* empty for embedded */
enum { OMA_SMART_LINK_EMBEDDED=-1, OMA_SMART_LINK_CHECKING=0,
       OMA_SMART_LINK_CURRENT=1, OMA_SMART_LINK_MODIFIED=2,
       OMA_SMART_LINK_MISSING=3, OMA_SMART_LINK_ERROR=4 };
int  oma_smart_link_status (int layer_id); /* cached; no file IO */
int  oma_smart_poll_links (int update); /* all open documents; returns status/pixel change */
int  oma_smart_refresh_all (void); /* current document, one undo; missing sources are retained */
int  oma_smart_replace (int layer_id, const char *path);
int  oma_smart_refresh (int layer_id);
int  oma_smart_embed (int layer_id);
int  oma_smart_new_copy (int layer_id); /* independent copy of an embedded source, id / -1 */
int  oma_smart_rasterize (int layer_id); /* pixel layer id / -1 */
char *oma_smart_geometry_json (int layer_id); /* malloc-owned native source dimensions/affine placement, independent of cache bounds */
int  oma_smart_edit_contents (int layer_id); /* selects/opens source tab, index / -1 */
int  oma_docs_smart_owner (int index); /* live parent document ID / -1 */
const char *oma_docs_smart_key (int index);
int  oma_docs_smart_bind (int index, int owner_id, const char *source_key);

/* RAW Smart Objects. The application owns decoding and developing;
 * the engine asks for developed rows (linear Rec.709 RGBA float) when it has
 * no cached develop for a file and its settings. `settings` is the
 * application's canonical JSON, "{}" meaning its defaults; the engine stores
 * and compares it but never reads inside it. */
typedef int   (*OmaRawAcceptsFunc)(const char *path, void *user);
typedef void *(*OmaRawOpenFunc)(const char *path, const char *settings, int *width, int *height,
                                char *error, int error_size, void *user);
typedef int   (*OmaRawReadFunc)(void *source, int y, int rows, float *rgba, void *user);   /* 0 on success */
typedef void  (*OmaRawCloseFunc)(void *source, void *user);
void oma_raw_set_developer (OmaRawAcceptsFunc accepts, OmaRawOpenFunc open, OmaRawReadFunc read,
                            OmaRawCloseFunc close, void *user);
int  oma_layer_is_raw (int layer_id);
const char *oma_raw_settings (int layer_id);                  /* "" unless a camera RAW */
int  oma_raw_open  (const char *path, const char *settings);  /* new document; 0 on success */
int  oma_raw_place (const char *path, const char *settings);  /* layer id / -1 */
int  oma_raw_update (int layer_id, const char *settings);     /* every shared instance, one undo step */

/* Render a preview of the layer, aspect-fit inside max_w x max_h, into
 * dest as premultiplied BGRA with stride out_w*4 (same pixel format as
 * oma_doc_read_region). dest must hold max_w*max_h*4 bytes. 0 ok. */
int  oma_layer_thumbnail (int layer_id, int max_w, int max_h,
                          unsigned char *dest, int *out_w, int *out_h);

/* Blend modes as a standard list ("Normal" ... "Luminosity");
 * the LayerMode mapping stays inside the bridge. */
int  oma_blend_mode_count (void);
const char *oma_blend_mode_name (int i);         /* "" out of range */
int  oma_layer_get_blend_index (int layer_id);   /* -1 = exotic legacy mode */
int  oma_layer_set_blend_index (int layer_id, int i);   /* undoable */

/* ---- brush context ---- */
void   oma_brush_set_size  (double size_px);
double oma_brush_get_size  (void);
/* Paint options shared by every paint tool on both paint paths. Opacity
 * and blend index (the standard list) live on the user context;
 * hardness / force / spacing are paint-options properties mirrored into
 * whichever options object the stroke uses. */
void   oma_brush_set_opacity  (double opacity);    /* 0..1 */
double oma_brush_get_opacity  (void);
void   oma_brush_set_flow (double flow);          /* independent per-dab coverage, 0..1 */
double oma_brush_get_flow (void);
void   oma_brush_set_hardness (double hardness);   /* 0..1 */
double oma_brush_get_hardness (void);
/* Stroke smoothing (the reference editor’s brush Smoothing): the paint core averages
   the recent pointer positions. quality = samples 1..100, factor = weight
   3..1000 (the engine's own ranges and defaults, 20 and 50). */
/* Ink nib (OMA_TOOL_INK): the engine's blob type 0 circle, 1 square,
   2 diamond; aspect 1..10; angle and tilt in degrees -90..90. The nib size
   is the brush size. */
void   oma_ink_set (int blob_type, double aspect, double angle, double tilt);
void   oma_ink_get (int *blob_type, double *aspect, double *angle, double *tilt);
void   oma_brush_set_smoothing (int on, int quality, double factor);
void   oma_brush_get_smoothing (int *on, int *quality, double *factor);
void   oma_brush_set_force    (double force);      /* 0..1 */
double oma_brush_get_force    (void);
void   oma_brush_set_spacing  (double spacing);    /* 0.01..5, fraction of size */
double oma_brush_get_spacing  (void);
int    oma_brush_set_blend_index (int i);          /* 0 ok */
int    oma_brush_get_blend_index (void);
void   oma_brush_set_color (double r, double g, double b); /* 0..1 sRGB */
void   oma_brush_get_color (double *r, double *g, double *b);
/* Background colour — what the eraser paints on a flat layer. */
void   oma_bg_set_color    (double r, double g, double b); /* 0..1 sRGB */
void   oma_bg_get_color    (double *r, double *g, double *b);
void   oma_colors_swap     (void);   /* the reference editor’s X */
void   oma_colors_default  (void);   /* the reference editor’s D: black on white */

/* ---- layer masks, locks, duplicate (PSD Layers panel) ---- */
int  oma_layer_duplicate (int layer_id);        /* copy above; id or -1; undoable */
/* which: 0 transparency (alpha), 1 pixels (content), 2 position. */
int  oma_layer_get_lock  (int layer_id, int which);
int  oma_layer_set_lock  (int layer_id, int which, int on);   /* undoable */
int  oma_layer_has_mask  (int layer_id);
/* type: 0 reveal all (white), 1 hide all (black), 2 from selection,
 * 3 from alpha. The mask becomes the paint target. Undoable. */
int  oma_layer_mask_add  (int layer_id, int type);
int  oma_layer_mask_remove (int layer_id, int apply);  /* 1 apply, 0 discard; undoable */
int  oma_layer_mask_get_edit  (int layer_id);           /* mask is the paint target */
int  oma_layer_mask_set_edit  (int layer_id, int on);   /* not an undo step (upstream) */
int  oma_layer_mask_get_apply (int layer_id);           /* mask enabled */
int  oma_layer_mask_set_apply (int layer_id, int on);   /* undoable */
int  oma_layer_mask_get_show  (int layer_id);           /* view the mask alone */
int  oma_layer_mask_set_show  (int layer_id, int on);   /* undoable */
int  oma_layer_mask_thumbnail (int layer_id, int max_w, int max_h,
                               unsigned char *dest, int *out_w, int *out_h);

/* ---- history (the image's undo and redo stacks, read-only) ----
 * Undo entries: 0 = most recent. Redo entries: 0 = next to redo. */
int         oma_history_undo_count (void);
const char *oma_history_undo_name  (int i);   /* "" out of range */
int         oma_history_redo_count (void);
const char *oma_history_redo_name  (int i);

/* ---- channels (PSD Channels panel) ----
 * Components are the image's colour channels (ChannelType: 0 red,
 * 1 green, 2 blue, 3 gray, 5 alpha); saved selections are Channel
 * items addressed by item id, like layers. */
int         oma_component_count (void);
int         oma_component_type  (int i);
const char *oma_component_name  (int i);
int         oma_component_get_visible (int i);
int         oma_component_set_visible (int i, int on);   /* not an undo step (upstream) */
int         oma_component_get_active  (int i);
int         oma_component_set_active  (int i, int on);   /* not an undo step (upstream) */
int         oma_channel_count (void);
int         oma_channel_at    (int i);                   /* item id, top first */
const char *oma_channel_name  (int channel_id);
int         oma_channel_get_visible (int channel_id);
int         oma_channel_color (int channel_id, double *r, double *g, double *b, double *a);  /* overlay colour; 1 bad id */
int         oma_channel_set_visible (int channel_id, int on);   /* undoable */
int         oma_channel_to_selection (int channel_id);          /* replace; undoable */
int         oma_channel_to_selection_op (int channel_id, int op);  /* 0 replace 1 add 2 subtract 3 intersect (ChannelOps); undoable */
int         oma_channel_save_selection (void);           /* new channel from the selection; id / -1 */
int         oma_channel_remove (int channel_id);                /* undoable */

/* ---- layer comps ----
 * The JSON result contains comps [{id,name,comment,captured}], lastApplied, hasLastState,
 * and an optional error. Caller releases returned strings with oma_free.
 * Apply is one undo step; it preflights the whole document before mutation.
 * Returns 0 on success; on failure, *error (if supplied) is an owned message. */
char       *oma_layer_comps_json (void);
int         oma_layer_comp_apply (unsigned int comp_id, char **error);
/* Restore the separately retained Last Document State (comp record0), clear
 * lastApplied, and leave user comp definitions intact; same error convention. */
int         oma_layer_comp_restore_last (char **error);
/* Edit name/comment or delete a definition without changing current pixels.
 * Deletion preserves remaining sparse/aliased states and Last Document State.
 * Each operation is one undo step; same error convention as Apply. */
int         oma_layer_comp_edit (unsigned int comp_id, const char *name, const char *comment, char **error);
int         oma_layer_comp_remove (unsigned int comp_id, char **error);
/* Capture current properties without changing pixels. Create returns a new
 * nonzero identity; Update retains the definition's existing capture flags.
 * Both are atomic undo steps and preserve the independent Last Document State. */
int         oma_layer_comp_create (const char *name, const char *comment, unsigned int captured,
                                   unsigned int *comp_id, char **error);
int         oma_layer_comp_update (unsigned int comp_id, char **error);

/* ---- paths (PSD Paths panel) ----
 * Path items addressed by item id. The overlay reads interpolated
 * polylines in image pixels; everything else is undoable. */
int         oma_path_count (void);
int         oma_path_at    (int i);                     /* id, top first */
const char *oma_path_name  (int path_id);
int         oma_path_get_visible (int path_id);
int         oma_path_set_visible (int path_id, int on);
int         oma_path_is_selected (int path_id);
int         oma_path_select      (int path_id);
int         oma_path_new         (const char *name);    /* empty, selected; id / -1 */
int         oma_path_duplicate   (int path_id);         /* id / -1 */
int         oma_path_rename      (int path_id, const char *name);
int         oma_path_remove      (int path_id);
int         oma_path_raise       (int path_id);
int         oma_path_lower       (int path_id);
int         oma_path_to_selection   (int path_id);      /* replace */
int         oma_path_to_selection_mode (int path_id, int operation); /* replace/add/subtract/intersect */
int         oma_path_from_selection (void);             /* runs plug-in-sel2path; new id / -1 */
int         oma_path_stroke (int path_id, double width_px);  /* fg colour onto the selected layer */
int         oma_path_fill   (int path_id);                   /* fg colour */
int         oma_path_import_svg (const char *filename);
char       *oma_path_export_svg (int path_id);          /* g_malloc'd; free with oma_free */
void        oma_free (void *p);
int         oma_path_stroke_count  (int path_id);
/* Fills xy with up to max_points (x,y) pairs of stroke s; returns the
 * point count (0 when empty / bad). *closed tells whether to join. */
int         oma_path_stroke_points (int path_id, int s, double *xy, int max_points, int *closed);

/* ---- shape layers (the reference editor’s shape layers = legacy vector layers) ----
 * A vector layer renders a path as fill and/or stroke and re-renders
 * whenever its options change; it stays editable until rasterized. */
int  oma_layer_is_vector (int layer_id);        /* live (un-rasterized) vector layer */
/* kind 0 rectangle, 1 ellipse, 2 rounded rectangle, 3 polygon, 4 star
 * (their parameters below). Adds a closed bezier path named after the
 * shape (hidden in the Paths list, as legacy makes them) and a vector layer
 * above the selection: fill in the FOREGROUND colour, stroke in the
 * BACKGROUND colour, stroke_width px. One undo step. Layer id / -1. */
int  oma_shape_new (int kind, double x, double y, double w, double h,
                    int fill, int stroke, double stroke_width);
/* Exact native Bezier triples (in handle, anchor, out handle); malloc-owned. */
double *oma_shape_contour (int path_id, int stroke, int *points, int *closed);
int  oma_shape_custom (const double *xy, const int *points, const int *closed, int contours,
                       const char *name, double x, double y, double w, double h,
                       int fill, int stroke, double stroke_width);
void oma_shape_set_corner_radius (double px);   /* rounded rectangle */
void oma_shape_set_sides         (int n);       /* polygon sides / star points, 3..64 */
void oma_shape_set_star_inner    (double ratio);/* star: inner radius over outer, 0.05..0.95 */
/* kind 5, the reference editor’s Line tool: a filled band of weight px from
 * (x0,y0) to (x1,y1), as a four-corner path. */
int  oma_shape_new_line (double x0, double y0, double x1, double y1, double weight,
                         int fill, int stroke, double stroke_width);
int  oma_vector_layer_new (int path_id);         /* from an existing path; id / -1 */
/* The marquee as a shape layer: a fully selected rectangle becomes a
 * rectangle shape, any other outline is traced (sel2path) first. One
 * undo step. Layer id / -1 (no selection). */
int  oma_shape_from_selection (int fill, int stroke, double stroke_width);
int  oma_vector_path (int layer_id);             /* its path id / -1 */
int  oma_vector_get_fill   (int layer_id);
int  oma_vector_set_fill   (int layer_id, int on);                 /* undoable */
int  oma_vector_get_stroke (int layer_id);
int  oma_vector_set_stroke (int layer_id, int on);                 /* undoable */
double oma_vector_get_stroke_width (int layer_id);                 /* px; 0 for a bad id */
int  oma_vector_set_stroke_width   (int layer_id, double px);      /* undoable */
/* which 0 fill, 1 stroke; sRGB 0..1 */
int  oma_vector_get_color (int layer_id, int which, double *r, double *g, double *b);
int  oma_vector_set_color (int layer_id, int which, double r, double g, double b); /* undoable */
int  oma_vector_rasterize (int layer_id);        /* Rasterize Layer: type, fill, shape or Smart Object as plain pixels; one undo step */

/* ---- pen tool (the reference editor’s Pen: click = corner, drag = curve) ----
 * A press adds an anchor to the open bezier stroke (starting one — and a
 * new visible, selected path when the pen has none — on the first press);
 * the drag that follows pulls symmetric handles for that anchor. Every
 * press is one undo step ("Add Anchor"); close / cancel / delete-last are
 * steps of their own. Undo/redo ends the open stroke (the path's strokes
 * are replaced under it); the next press continues the pen's path with a
 * new stroke. */
int  oma_pen_active (void);                       /* a stroke is open */
int  oma_pen_path   (void);                       /* the pen's path id / -1 */
int  oma_pen_press  (double x, double y);         /* 0 ok */
int  oma_pen_drag   (double x, double y);         /* handles of the last anchor */
int  oma_pen_release (void);
int  oma_pen_hit_first (double x, double y, double tol); /* the open stroke's first anchor is within tol */
int  oma_pen_close  (void);                       /* close the open stroke; ends it */
int  oma_pen_finish (void);                       /* Enter: end the stroke open */
int  oma_pen_cancel (void);                       /* Esc: drop the open stroke (and an emptied path) */
int  oma_pen_delete_last (void);                  /* Backspace: drop the last anchor (or a 1-anchor stroke) */
/* Anchor positions (control points only) of stroke s as x,y pairs;
 * count. The pen's overlay draws them. */
int  oma_path_anchors (int path_id, int s, double *xy, int max_points);
/* The last anchor's in-handle, anchor, out-handle (6 doubles) of the open
 * stroke; 0 when no stroke is open. */
int  oma_pen_handles (double *xy6);
/* Editing existing anchors while no stroke is open (PSD folds
 * Direct Selection / Add / Delete / Convert into the pen). Hit kinds:
 * 0 none, 1 anchor, 2 in-handle, 3 out-handle (handles only on the
 * selected anchor), 4 segment. edit_begin(mode 0) selects + starts a
 * drag of the anchor or handle hit, or inserts an anchor on a segment
 * hit and drags that (returns 1); mode 1 (Alt) on an anchor starts a
 * convert (returns 4): the drag pulls symmetric handles out, retract
 * (no drag) folds them back to a corner. One undo step per edit. */
int  oma_pen_hit        (double x, double y, double tol);
int  oma_pen_edit_begin (double x, double y, double tol, int mode);  /* kind / 0 */
int  oma_pen_edit_drag  (double x, double y, int symmetric);        /* Shift on a handle mirrors */
int  oma_pen_edit_retract (void);
int  oma_pen_edit_end   (void);
int  oma_pen_edit_cancel(void);
int  oma_pen_delete_at  (double x, double y, double tol);            /* Ctrl-click: 0 deleted */
int  oma_pen_delete_selected (void);                                 /* Delete/Backspace */
int  oma_pen_selected   (double *xy6);                               /* in/anchor/out; 0 none */
int  oma_pen_deselect   (void);
int  oma_pen_nudge (double dx, double dy, int whole_path);
int  oma_pen_set_path   (int path_id);                               /* the pen adopts a path */
/* A press on the first/last anchor of an open stroke reopens it there
 * (reversed for the first anchor, one undo step); 0 when it did. */
int  oma_pen_continue_at (double x, double y, double tol);
/* Pen session recovery. A press already writes its anchors into the real
 * path through an undo step, so an ordinary snapshot carries the geometry;
 * these carry the pen's own state across it — the path it holds, whether a
 * stroke stays open for the next press, and the selected anchor.
 * Geometry is digested at float32, the precision XCF stores bezier
 * coordinates at, so the digest survives a save and reload. */
int  oma_pen_dragging   (void);   /* a press or anchor drag is in flight */
int  oma_pen_reset      (void);   /* put the pen down; the artwork stays */
int  oma_pen_index_path (int *indexes, int capacity);   /* depth / -1 */
int  oma_pen_open_stroke (void);                        /* stroke index / -1 */
int  oma_pen_selected_index (int *stroke, int *anchor); /* 1 when one is selected */
int  oma_pen_stroke_count (int *anchors);               /* strokes / -1; anchors total */
int  oma_pen_geometry_digest (char *hex, int size);     /* 65 bytes; 0 ok */
int  oma_pen_rebind (const int *indexes, int depth, int open_stroke,
                     int sel_stroke, int sel_anchor);   /* 0 ok */

/* ---- guides (engine-owned, undoable; the canvas draws and drags) ----
 * vertical[i] = 1 → a guide at x = pos[i]; 0 → at y = pos[i]. */
int  oma_guides         (int *ids, int *vertical, int *pos, int max);
int  oma_guide_add      (int vertical, int pos);        /* id / -1; one undo step */
int  oma_guide_drag_begin (int id);                     /* pushes the "Move Guide" step */
int  oma_guide_move     (int id, int pos);              /* no undo step of its own */
int  oma_guide_remove   (int id);                       /* one undo step */
int  oma_guides_clear   (void);                         /* one undo group */
void oma_engine_set_guides_handler (OmaResizedFunc fn, void *user_data);  /* any guide added/removed/moved */

/* ---- snapping (View > Snap / Snap To). eps in image px. The point/
 * rectangle forms mirror the original display snapping rules; the tool stack
 * asks per event with the tool's snap offsets, the direct-path tools ask
 * the canvas. 1 = snapped and *tx/*ty hold the new position. Targets:
 * guides, the image grid, the canvas edges, other visible layers' bounds. */
void oma_snap_set   (int on);                     /* the master switch */
int  oma_snap_get   (void);
void oma_snap_set_targets (int guides, int grid, int canvas, int layers, int paths);
/* Grid subdivisions (PSD: gridline every N px, M subdivisions):
 * a preference, not image data — the Grid keeps the major spacing
 * (it saves in XCF); the canvas draws minor lines at spacing/M and
 * snapping catches them too. 1 = none. */
void oma_grid_set_subdiv (int n);
int  oma_grid_get_subdiv (void);
/* ---- the image grid (Grid on the image; spacing/offset in px) ---- */
int  oma_grid_get (double *xspacing, double *yspacing, double *xoffset, double *yoffset);
int  oma_grid_set (double xspacing, double yspacing, double xoffset, double yoffset);   /* no undo step */
int  oma_snap_point (double x, double y, double eps, double *tx, double *ty);
int  oma_snap_rect  (double x1, double y1, double x2, double y2, double eps,
                     double *tx, double *ty);


#ifdef __cplusplus
}
#endif
