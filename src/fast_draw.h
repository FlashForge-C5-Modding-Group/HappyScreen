#ifndef __FAST_DRAW_H__
#define __FAST_DRAW_H__

#include "lvgl/lvgl.h"

// LVGL's drawing with the parts that touch every pixel done four pixels at a
// time. They are GCC's portable vectors: MSA on Ingenic's XBurst2, NEON on ARM, SSE
// on a PC. Without any of these LVGL draws alone. The picture is the same to the bit.
// lv_conf.h declares these and has LVGL call them. LV_RESULT_INVALID is "draw it
// yourself".

#endif  // __FAST_DRAW_H__
