#ifndef __SMOOTH_GRADIENT_H__
#define __SMOOTH_GRADIENT_H__

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// LVGL's own drawing, but for gradients from top to bottom. A tile's goes
// through some thirty shades: a stripe of fifteen pixels each on a phone. Here
// the pixels between two shades are a fine mix of both.
void smooth_gradient_ctx_init(lv_disp_drv_t *drv, lv_draw_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif  // __SMOOTH_GRADIENT_H__
