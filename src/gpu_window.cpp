// The phone's GPU drawing (android/app/src/main/cpp/gpu_screen.c) in a window on a
// PC, to work on it without a phone: make GUPPY_SDL=true GUPPY_GPU=true
#if defined(GUPPY_SDL) && defined(GUPPY_GPU)
#include "gpu_window.h"

#include "../android/app/src/main/cpp/gpu_screen.h"
#include "../android/app/src/main/cpp/smooth_gradient.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>

#include <cstdlib>

static EGLNativeWindowType window;

static void flush(lv_display_t *display, const lv_area_t *, uint8_t *) {
  if (lv_display_flush_is_last(display)) {
    gpu_screen_show(window, 0);
  }
  lv_display_flush_ready(display);
}

void GpuWindow::before_window() {
  setenv("EGL_PLATFORM", "x11", 1);
  SDL_SetHintWithPriority(SDL_HINT_VIDEODRIVER, "x11", SDL_HINT_OVERRIDE);
  // LVGL's own window drawing would open an OpenGL of its own, in place of ours
  SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0", SDL_HINT_OVERRIDE);
}

void GpuWindow::draw_in(lv_display_t *display) {
  SDL_SysWMinfo info;
  SDL_VERSION(&info.version);
  const char *off = std::getenv("GPU_OFF");  // as where there is no GPU
  if ((off != nullptr && off[0] == '1') || !SDL_GetWindowWMInfo(lv_sdl_window_get_window(display), &info) ||
      !gpu_screen_init(lv_display_get_horizontal_resolution(display), lv_display_get_vertical_resolution(display))) {
    smooth_gradient_init();
    return;
  }
  window = info.info.x11.window;
  lv_display_set_flush_cb(display, flush);
  gpu_screen_attach(display);
}
#endif
