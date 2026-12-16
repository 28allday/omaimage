#pragma once
// GrabCut on a disposable analysis image (OpenCV core and imgproc only), for Quick and Object Select.
#ifdef __cplusplus
extern "C" {
#endif
/* GrabCut works on a disposable analysis image. It never receives writable
 * document pixels. Labels: 0 background, 1 foreground, 2 probable background,
 * 3 probable foreground. The caller provides both classes and handles offsets.
 * Progress returns nonzero to cancel. Output is scalar coverage, 0 or 255. */
int oma_segment_mask (const unsigned char *rgb, const unsigned char *labels,
                      int width, int height, unsigned char *result,
                      int (*progress)(double, void *), void *user);
#ifdef __cplusplus
}
#endif
