#ifndef __GPU_WINDOW_H__
#define __GPU_WINDOW_H__

#include "lvgl/lvgl.h"

namespace GpuWindow {
void before_window();
// has the GPU draw in LVGL's SDL window, or the processor where it can't
void draw_in(lv_display_t *display);
}  // namespace GpuWindow

#endif  // __GPU_WINDOW_H__
