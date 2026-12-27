// LVGL's drawing as it is without fast_draw, for test_fast_draw to compare with.
#define FAST_DRAW_OFF
#define lv_draw_sw_blend_color_to_rgb888 plain_blend_color
#define lv_draw_sw_blend_image_to_rgb888 plain_blend_image
#include "lvgl/src/draw/sw/blend/lv_draw_sw_blend_to_rgb888.c"
