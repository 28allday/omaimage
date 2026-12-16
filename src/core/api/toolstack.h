/* Native tool-stack C API for the Qt interface. The legacy numeric option,
 * modifier and response values remain stable for saved sessions and callers. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

int  oma_ts_enabled (void);              /* getenv, cached */
int  oma_ts_edit_pending(void);          /* active drag, crop, transform, polygon or foreground draft */

/* Compatibility lifecycle hook: the native bridge owns the active document.
 * Both arguments are unused; retained for ABI compatibility. */
void oma_ts_set_document (void *engine, void *image);

/* Viewport mirror: CanvasView pushes zoom/pan so the shell's transforms
 * agree with viewToImage to the pixel. offset = -pan. */
void oma_ts_viewport (double scale, double offset_x, double offset_y,
                      int disp_width, int disp_height);

/* Tool selection by OmaTool id (bridge.h); only tools the engine has
 * registered take effect. Returns 0 if the tool stack now owns input. */
int  oma_ts_select_tool (int oma_tool);

/* Pointer dispatch, image coordinates, GDK modifier bits in state.
 * press returns 0 when the tool accepted the stroke. */
int  oma_ts_button_press   (double x, double y, unsigned time_ms, unsigned state);
void oma_ts_motion         (double x, double y, unsigned time_ms, unsigned state);
void oma_ts_button_release (double x, double y, unsigned time_ms, unsigned state);
/* Tablet dispatch. The entry points above retain full mouse pressure. */
int  oma_ts_button_press_pressure   (double x, double y, double pressure, unsigned time_ms, unsigned state);
void oma_ts_motion_pressure         (double x, double y, double pressure, unsigned time_ms, unsigned state);
void oma_ts_button_release_pressure (double x, double y, double pressure, unsigned time_ms, unsigned state);

/* Hover dispatch (m2): oper_update drives the brush outline / line
 * preview. proximity 0 (a leave event) clears them. */
void oma_ts_hover (double x, double y, unsigned state, int proximity);

/* Tool options (m5): set/get a named property on the CURRENT tool's
 * options (feather, feather-radius, antialias, ...). Returns 0 on
 * success, 1 when the tool has no such property. */
int oma_ts_option_set_bool   (const char *name, int value);
int oma_ts_option_set_double (const char *name, double value);
int oma_ts_option_get_bool   (const char *name, int *value);
int oma_ts_option_get_double (const char *name, double *value);
/* int and enum properties (enums cross as their integer value) */
int oma_ts_option_set_int    (const char *name, int value);
int oma_ts_option_get_int    (const char *name, int *value);
int oma_ts_option_reset      (const char *name); /* property's declared default */

/* Foreground Select (OMA_TOOL_FGSELECT). QML drives Cancel / Select and
 * Preview mask through these calls. State: 0 drawing the outline,
 * 1 painting the trimap, 2 previewing the mask, -1 not the active tool. */
int  oma_ts_fg_state       (void);
int  oma_ts_fg_preview_get (void);
int  oma_ts_fg_preview_set (int on);          /* 1 if the toggle is insensitive */
int  oma_ts_gui_response   (int response_id); /* -10 apply (Select), -6 cancel */
int  oma_ts_gui_apply_ok   (void);            /* the Select button's sensitivity */


/* Session recovery (BACKLOG "pending crop, transform and selection").
 * A pending tool edit lives in tool state outside the committed document,
 * so an ordinary snapshot cannot carry it. kind() says what is pending;
 * OMA_TS_PENDING_DRAG means a pointer is still down and the caller must
 * defer rather than capture, exactly as for the pen. */
enum {
  OMA_TS_PENDING_NONE      = 0,
  OMA_TS_PENDING_DRAG      = 1,  /* pointer down: settle first, never capture */
  OMA_TS_PENDING_CROP      = 2,
  OMA_TS_PENDING_TRANSFORM = 3,
  OMA_TS_PENDING_POLYGON   = 4,
  OMA_TS_PENDING_FOREGROUND= 5
};
int  oma_ts_pending_kind (void);
/* The pending crop rectangle in image coordinates. 0 when one exists. */
int  oma_ts_crop_get (double *x1, double *y1, double *x2, double *y2);
/* Rebuild a pending crop rectangle on the current document. The crop tool
 * must already be selected and nothing may be pending. 0 on success. */
int  oma_ts_crop_restore (double x1, double y1, double x2, double y2);
/* A pending transform is the grid's TransInfo — 17 doubles whose meaning
 * belongs to the specific transform tool, so the tool is captured with it
 * and a restore into a different tool is refused. `count` is the caller's
 * buffer size; the number actually written is returned, 0 when none. */
#define OMA_TS_TRANS_INFO 17
int  oma_ts_transform_get (double *info, int count, int *oma_tool);
int  oma_ts_transform_selection (void); /* current target, including a pending grid */
int  oma_ts_transform_selection_begin (void); /* selected transform tool; start its grid immediately */
/* A pending polygon selection is the vertices placed so far. There is no
 * public setter for them, so a restore replays one press per vertex —
 * which is how the user made it, and leaves the tool's own state genuine.
 * get() returns the number of points written (x,y pairs). */
int  oma_ts_polygon_get (double *xy, int max_points, int *oma_tool);
int  oma_ts_polygon_restore (int oma_tool, const double *xy, int points,
                             char *reason, int reason_size);

/* Items the pending transform has hidden for its live preview. A snapshot
 * taken now records them INVISIBLE, so a checkpoint has to correct them —
 * otherwise a recovered document comes back with the layer hidden even if
 * the transform itself is never restored. Same problem the text editor has
 * with its temporarily hidden text layer. */
int  oma_ts_transform_hidden_count (void);
int  oma_ts_transform_hidden_item  (int index);   /* item id, -1 out of range */

/* `reason` receives the tool's own explanation when it refuses; pass NULL
 * to ignore it. Swallowing that message is what made this hard to debug. */
int  oma_ts_transform_restore (int oma_tool, const double *info, int count,
                               char *reason, int reason_size);
int  oma_ts_transform_restore_target (int oma_tool, const double *info, int count,
                                      int selection, char *reason, int reason_size);

/* A pending foreground select is a painted trimap: a mask buffer over the
 * selected drawable's extent in the image's mask format. get() reports the
 * tool state (1 painting, 2 previewing the matte), the extent, bytes per
 * pixel, the compatibility format name and the tool's stroke undo/redo depths;
 * read() copies the trimap out row by row (size must be w*h*bpp);
 * restore() rebuilds the tool in that state on the current document: it
 * replays an outline to open the paint state, writes the trimap back,
 * seeds one foreground stroke so Select still works, and previews again
 * if that is where the user was. 0 on success; `reason` says why not. */
int  oma_ts_fg_get     (int *state, int *x, int *y, int *w, int *h, int *bpp,
                        const char **format, int *undo, int *redo);
int  oma_ts_fg_read    (void *dest, unsigned long size);
int  oma_ts_fg_restore (int state, int x, int y, int w, int h, const char *format,
                        const void *data, unsigned long size, char *reason, int reason_size);

/* Modifier sync (m5): call when the modifier set changes with no
 * press/release — mid-drag Shift constrains the marquee to a square,
 * exactly as a real display shell forwards it. */
void oma_ts_modifiers (unsigned state);
void oma_ts_transform_keep_ratio (int on);
int oma_ts_transform_quad (double *xy8); /* read-only preview, including a live drag */
/* A Move drag of layers in progress (the edit-selection tool is active for
 * the Move tool in its Layer mode; no floating selection): the layers it
 * translates, as item ids. Count, 0 when the drag is anything else. */
int oma_ts_move_items (int *ids, int max);

/* Key dispatch (m3.5): Esc cancels a pending tool widget, Enter
 * confirms it, arrows nudge (the selection tools translate the
 * selected layers). keyval takes the OMA_TS_KEY_* values below;
 * returns 1 when the tool consumed the key. Only key PRESSES drive
 * behaviour for these key values; releases are accepted and ignored. */
int  oma_ts_key (int press, unsigned keyval, unsigned state);

/* GDK key syms for the keys the tools act on (mirrored like the
 * modifier bits so the Qt side stays gdk-free). */
enum {
  OMA_TS_KEY_ESCAPE    = 0xff1b,
  OMA_TS_KEY_RETURN    = 0xff0d,
  OMA_TS_KEY_BACKSPACE = 0xff08,
  OMA_TS_KEY_LEFT      = 0xff51,
  OMA_TS_KEY_UP        = 0xff52,
  OMA_TS_KEY_RIGHT     = 0xff53,
  OMA_TS_KEY_DOWN      = 0xff54
};

/* Overlay (m2): CanvasView composites the tool's canvas items over the
 * image. render() draws into a caller-zeroed ARGB32-premultiplied buffer
 * in view coordinates and returns the number of items drawn. The
 * handler fires whenever the overlay needs repainting — it may be
 * called from inside engine signals, so it must only SCHEDULE a
 * repaint, never draw. */
typedef void (*OmaTsOverlayFunc) (void *user_data);
void oma_ts_set_overlay_handler (OmaTsOverlayFunc fn, void *user_data);
int  oma_ts_overlay_count  (void);
int  oma_ts_overlay_render (unsigned char *data, int width, int height,
                            int stride);

/* Qt <-> GDK modifier translation lives Qt-side; these are the GDK bit
 * values it must produce (mirrored here so canvasview.cpp does not
 * include gdk headers). */
enum {
  OMA_TS_SHIFT   = 1 << 0,   /* GDK_SHIFT_MASK   */
  OMA_TS_CONTROL = 1 << 2,   /* GDK_CONTROL_MASK */
  OMA_TS_ALT     = 1 << 3,   /* GDK_MOD1_MASK    */
  OMA_TS_BUTTON1 = 1 << 8    /* GDK_BUTTON1_MASK */
};

/* Sinks for tool chatter (optional; NULL = drop). */
typedef void (*OmaTsStatusFunc) (const char *text, void *user_data);
void oma_ts_set_status_handler (OmaTsStatusFunc fn, void *user_data);

#ifdef __cplusplus
}
#endif
