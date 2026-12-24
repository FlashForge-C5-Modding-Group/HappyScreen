#ifndef __FAST_DRAW_H__
#define __FAST_DRAW_H__

#include "lvgl/lvgl.h"
#include "lvgl/src/draw/sw/lv_draw_sw.h"

#ifdef __cplusplus
extern "C" {
#endif

// LVGL's drawing with the parts that touch every pixel done four pixels at a
// time. They are GCC's portable vectors: MSA on the Creator 5, SSE on a PC, and
// ordinary code where there is no SIMD. The picture is the same to the bit.

// for lv_disp_drv_t::draw_ctx_init
void fast_draw_ctx_init(lv_disp_drv_t *drv, lv_draw_ctx_t *draw_ctx);
void fast_draw_blend(lv_draw_ctx_t *draw_ctx, const lv_draw_sw_blend_dsc_t *dsc);

// Turns w by h pixels a quarter, into h by w ones: LV_DISP_ROT_90 or 270.
void fast_draw_rotate(const lv_color_t *in, lv_color_t *out, int32_t w, int32_t h, bool is_270);

// Has the display turned a quarter by the above and not by LVGL, which hands
// its flush a few rows at a time. Call it once flush_cb and rotated are set.
void fast_draw_use_rotation(lv_disp_drv_t *drv);

#ifdef __cplusplus
}
#endif

#endif  // __FAST_DRAW_H__
