#ifndef __GPU_SCREEN_H__
#define __GPU_SCREEN_H__

#define EGL_NO_X11  // its macros are everywhere
#include <EGL/egl.h>
#include <stdbool.h>

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// The screen drawn by the GPU: LVGL's NanoVG renderer on OpenGL ES 3. For phones,
// and for a window on a PC to work on it (GUPPY_GPU, src/gpu_window.cpp).
// All of it on the thread that runs LVGL.

// false when this phone can't: nothing has changed then, and LVGL draws with
// the processor. After lv_display_create(): LVGL gives every layer made later a
// buffer of its own, and the screen would go to that.
bool gpu_screen_init(int w, int h);

// Has a display draw there, instead of into a buffer.
void gpu_screen_attach(lv_display_t *disp);

typedef enum {
  GPU_SHOWN,
  GPU_NO_WINDOW,  // there is none, or it is about to be replaced
  GPU_LOST,       // Android took the GPU away: only a new process gets it back
} gpu_shown_t;

// Puts what was drawn in the window. serial is another for every new one; the
// window has to stay until this returns.
gpu_shown_t gpu_screen_show(EGLNativeWindowType window, unsigned serial);

#ifdef __cplusplus
}
#endif

#endif  // __GPU_SCREEN_H__
