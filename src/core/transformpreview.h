// Optional display-side preview for a pending transform. Calls run on the
// document thread; the display retains its own image and transform for painting.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int document, layer;
    int x, y, width, height;
    int floating;                  // selected pixels, over the unselected backdrop
    double quad[8];                 // top left, top right, bottom left, bottom right
} OmaCoreTransformPreview;

// The first call captures the original layer. Later calls change only its
// quad. A null preview releases it. Return zero to use the document renderer.
typedef int (*OmaCoreTransformPreviewFunc)(const OmaCoreTransformPreview *preview, void *data);
void oma_core_transform_preview_handler(OmaCoreTransformPreviewFunc fn, void *data);
// Display/proof changes may require the display to capture the source again.
void oma_core_transform_preview_refresh(void);
int oma_core_transform_preview_active(void);
// Read the captured source through the original selection, in float linear
// Rec.709. The display can recapture it after colour/proof changes.
int oma_core_transform_preview_read(int x, int y, int width, int height, float *rgba);

#ifdef __cplusplus
}
#endif
