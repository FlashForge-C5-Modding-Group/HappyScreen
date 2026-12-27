#ifndef __SMOOTH_GRADIENT_H__
#define __SMOOTH_GRADIENT_H__

#ifdef __cplusplus
extern "C" {
#endif

// Takes over gradients from top to bottom from LVGL's own drawing. A tile's goes
// through some thirty shades: a stripe of fifteen pixels each on a phone. Here
// the pixels between two shades are a fine mix of both. Once, after lv_init().
void smooth_gradient_init(void);

#ifdef __cplusplus
}
#endif

#endif  // __SMOOTH_GRADIENT_H__
