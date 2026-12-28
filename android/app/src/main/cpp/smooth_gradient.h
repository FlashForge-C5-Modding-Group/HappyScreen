#ifndef __SMOOTH_GRADIENT_H__
#define __SMOOTH_GRADIENT_H__

#include <stdbool.h>

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// Takes over gradients from top to bottom from LVGL's own drawing. A tile's goes
// through some thirty shades: a stripe of fifteen pixels each on a phone. Here
// the pixels between two shades are a fine mix of both. Once, after lv_init(),
// for drawing with the processor; gpu_screen.c uses what is below.
void smooth_gradient_init(void);

// whether it is one of those
bool smooth_gradient_suits(const lv_draw_fill_dsc_t *dsc);

// The mix repeats after this many pixels across.
#define SMOOTH_GRADIENT_W 8

// w pixels of line y of a gradient that is h high. x and screen_y are where they
// are on the screen, or anything that goes on from pixel to pixel.
void smooth_gradient_row(lv_color32_t *row, int32_t w, lv_color_t from, lv_color_t to, int32_t x, int32_t screen_y,
                         int32_t y, int32_t h);

#ifdef __cplusplus
}
#endif

#endif  // __SMOOTH_GRADIENT_H__
