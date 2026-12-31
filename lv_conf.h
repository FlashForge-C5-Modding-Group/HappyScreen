/**
 * LVGL's configuration, for v9.6: only what differs from its defaults, which are
 * in lvgl/lv_conf_template.h.
 */

#ifndef LV_CONF_H
#define LV_CONF_H

/* 32 bit colour, without alpha on the screen itself */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_XRGB8888

#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

#define LV_DEF_REFR_PERIOD      30      /*[ms] the display, touch reads and animations*/
#define LV_DPI_DEF              90

/* The app reads a few things LVGL keeps to itself: lvgl_private.h */
#define LV_USE_PRIVATE_API      1

/*=====================
 *  DRAWING
 *=====================*/

/* Only the pixels that occur here: a 32 bit screen, a 16 bit panel, pictures
 * with alpha, and icons that are nothing but alpha */
#define LV_DRAW_SW_SUPPORT_RGB565               1
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED       0
#define LV_DRAW_SW_SUPPORT_RGB565A8             0
#define LV_DRAW_SW_SUPPORT_RGB888               1
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8                   0
#define LV_DRAW_SW_SUPPORT_AL88                 0
#define LV_DRAW_SW_SUPPORT_I1                   0

/* fast_draw.c does the pixels four at a time. LVGL asks these macros first, and
 * draws itself what they turn down. Without a processor's own instructions for
 * that, what GCC makes of it is five times slower than LVGL. */
#if !defined(__mips_msa) && !defined(__SSE2__) && !defined(__ARM_NEON) && !defined(FAST_DRAW_OFF)
#define FAST_DRAW_OFF
#endif
#if !defined(__ASSEMBLY__) && !defined(FAST_DRAW_OFF)
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct _lv_draw_sw_blend_fill_dsc_t;
struct _lv_draw_sw_blend_image_dsc_t;
int fast_draw_fill(const struct _lv_draw_sw_blend_fill_dsc_t *dsc, uint32_t dest_px_size);
int fast_draw_opaque_image(const struct _lv_draw_sw_blend_image_dsc_t *dsc, uint32_t dest_px_size, uint32_t src_px_size);
int fast_draw_alpha_image(const struct _lv_draw_sw_blend_image_dsc_t *dsc, uint32_t dest_px_size);
int fast_draw_rotate(const uint32_t *in, uint32_t *out, int32_t w, int32_t h, int32_t in_stride, int32_t out_stride,
                     int is_270);
#ifdef __cplusplus
}
#endif
#define LV_DRAW_SW_COLOR_BLEND_TO_RGB888_WITH_OPA(dsc, dest)                    fast_draw_fill(dsc, dest)
#define LV_DRAW_SW_COLOR_BLEND_TO_RGB888_WITH_MASK(dsc, dest)                   fast_draw_fill(dsc, dest)
#define LV_DRAW_SW_COLOR_BLEND_TO_RGB888_MIX_MASK_OPA(dsc, dest)                fast_draw_fill(dsc, dest)
#define LV_DRAW_SW_RGB888_BLEND_NORMAL_TO_RGB888_WITH_OPA(dsc, dest, src)       fast_draw_opaque_image(dsc, dest, src)
#define LV_DRAW_SW_RGB888_BLEND_NORMAL_TO_RGB888_WITH_MASK(dsc, dest, src)      fast_draw_opaque_image(dsc, dest, src)
#define LV_DRAW_SW_RGB888_BLEND_NORMAL_TO_RGB888_MIX_MASK_OPA(dsc, dest, src)   fast_draw_opaque_image(dsc, dest, src)
#define LV_DRAW_SW_ARGB8888_BLEND_NORMAL_TO_RGB888(dsc, dest)                   fast_draw_alpha_image(dsc, dest)
#define LV_DRAW_SW_ARGB8888_BLEND_NORMAL_TO_RGB888_WITH_OPA(dsc, dest)          fast_draw_alpha_image(dsc, dest)
#define LV_DRAW_SW_ARGB8888_BLEND_NORMAL_TO_RGB888_WITH_MASK(dsc, dest)         fast_draw_alpha_image(dsc, dest)
#define LV_DRAW_SW_ARGB8888_BLEND_NORMAL_TO_RGB888_MIX_MASK_OPA(dsc, dest)      fast_draw_alpha_image(dsc, dest)
#define LV_DRAW_ROTATE90_ARGB8888(in, out, w, h, in_stride, out_stride)   fast_draw_rotate(in, out, w, h, in_stride, out_stride, 0)
#define LV_DRAW_ROTATE270_ARGB8888(in, out, w, h, in_stride, out_stride)  fast_draw_rotate(in, out, w, h, in_stride, out_stride, 1)
#endif

/* On a phone the GPU draws (android/app/src/main/cpp/gpu_screen.c), and the
 * processor where it can't */
#if defined(__ANDROID__) || defined(GUPPY_GPU)
#define LV_USE_DRAW_NANOVG          1
#define LV_NANOVG_BACKEND           LV_NANOVG_BACKEND_GLES3
#define LV_USE_NANOVG               1
#define LV_USE_OPENGLES             1
#define LV_USE_MATRIX               1
#define LV_USE_FLOAT                1
#endif

/*=====================
 *  THE DISPLAY
 *=====================*/

/* linux_panel.cpp reads the touch device itself */
#ifdef GUPPY_SDL
#define LV_USE_SDL                  1
#define LV_SDL_INCLUDE_PATH         <SDL2/SDL.h>
#define LV_SDL_USE_EGL              0   /* src/gpu_window.cpp does that */
#define LV_SDL_ACCELERATED          0   /* what it takes is then the screen's own, as on a printer */
#elif !defined(__ANDROID__)
#define LV_USE_LINUX_FBDEV          1
/* an eighth of an 800x480 screen at a time: more only takes memory */
#define LV_LINUX_FBDEV_BUFFER_SIZE  60
#endif

/*=====================
 *  IMAGES AND FILES
 *=====================*/

#define LV_USE_LODEPNG              1
#define LV_USE_FS_STDIO             1
#define LV_FS_STDIO_LETTER          'A'
#define LV_USE_FS_MEMFS             1   /* the fonts in src/languages.cpp */
#define LV_FS_MEMFS_LETTER          'M'

/* [bytes] decoded pictures. One that does not fit is not shown at all, so there
 * has to be room for one the size of the screen. GuppyScreen::init() makes it
 * exactly that on a printer. */
#ifdef __ANDROID__
#define LV_CACHE_DEF_SIZE           (48 * 1024 * 1024)
#else
#define LV_CACHE_DEF_SIZE           (3 * 1024 * 1024)
#endif

/* sizes of pictures in files: or each is opened again whenever it is drawn */
#define LV_IMAGE_HEADER_CACHE_DEF_CNT 64

/*=====================
 *  TEXT
 *=====================*/

#define LV_FONT_MONTSERRAT_12       1
#define LV_FONT_MONTSERRAT_14       1
#define LV_FONT_MONTSERRAT_16       1
#define LV_FONT_MONTSERRAT_18       1
#define LV_FONT_MONTSERRAT_20       1
#define LV_FONT_MONTSERRAT_22       1
#define LV_FONT_MONTSERRAT_24       1
#define LV_FONT_MONTSERRAT_26       1
#define LV_FONT_MONTSERRAT_28       1
#define LV_FONT_DEFAULT             LV_FONT_DEFAULT_MONTSERRAT_16
#define LV_FONT_FMT_TXT_LARGE       1
#define LV_USE_FONT_COMPRESSED      1
#define LV_TXT_BREAK_CHARS          " ,.;:-_"

/*=====================
 *  WIDGETS AND THEMES
 *=====================*/

#define LV_WIDGETS_HAS_DEFAULT_VALUE 0

#define LV_USE_ANIMIMG              0
#define LV_USE_CALENDAR             0
#define LV_USE_CANVAS               0
#define LV_USE_CHECKBOX             0
#define LV_USE_IMAGEBUTTON          0
#define LV_USE_LED                  0
#define LV_USE_LINE                 0
#define LV_USE_LIST                 0
#define LV_USE_MENU                 0
#define LV_USE_MSGBOX               0   /*simple_dialog.h*/
#define LV_USE_ROLLER               0
#define LV_USE_SCALE                0
#define LV_USE_SPAN                 0
#define LV_USE_SPINBOX              0
#define LV_USE_TABVIEW              0   /*tabs.h*/
#define LV_USE_TILEVIEW             0
#define LV_USE_WIN                  0

#define LV_THEME_DEFAULT_DARK       1
#define LV_THEME_DEFAULT_GROW       0
#define LV_USE_THEME_SIMPLE         0
#define LV_USE_THEME_MONO           0

/*=====================
 *  THE REST
 *=====================*/

#define LV_USE_OBSERVER             0
#define LV_USE_ASSERT_NULL          1
#define LV_USE_ASSERT_MALLOC        1

#define LV_BUILD_EXAMPLES           0
#define LV_BUILD_DEMOS              0

#endif /*LV_CONF_H*/
