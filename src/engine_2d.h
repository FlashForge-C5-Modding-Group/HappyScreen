#ifndef __ENGINE_2D_H__
#define __ENGINE_2D_H__

#include "c5_2d.h"
#include "lvgl/lvgl.h"

#include <cstddef>
#include <cstdint>

// The Creator 5's 2D graphics engine, through the driver of c5-2d-module. It draws
// next to the processor: what it was given is done once wait() has returned.
namespace Engine2D {
  // Whether there is one. When it fails later on this turns false, and stays so.
  bool ready();

  // Memory the engine reaches, or nullptr. As long as there is room it is in the
  // screen's second picture, which nobody sees and which takes no other memory.
  uint8_t *allocate(size_t size);
  size_t free_of_charge();  // bytes left there, or 0
  void release(uint8_t *pixels);
  // The surface that starts there. False when the engine can't use it.
  bool surface(const uint8_t *pixels, int32_t w, int32_t h, uint32_t stride, uint32_t format, c5_2d_surface *to);
  uint32_t screen_size();  // bytes of C5_2D_SCREEN

  // Hands over jobs, or false: then none of them will be drawn.
  bool submit(const c5_2d_job *jobs, size_t count);
  // For all of them. False when the engine failed, and what it had is not drawn.
  bool wait();

  // A picture in the engine's memory if there is any, and elsewhere if not
  lv_draw_buf_t *create_picture(uint32_t w, uint32_t h, lv_color_format_t format = LV_COLOR_FORMAT_ARGB8888);
  // Makes one picture as large as another, both XRGB8888: each pixel the nearest, or a mix
  // when smooth, which takes three times as long. False when it can't, or its driver is
  // older. Until wait(), leave from alone and draw to only with the engine.
  bool scale(const lv_draw_buf_t *from, const lv_draw_buf_t *to, bool smooth);
  // The same for a picture of a byte a pixel, each one of 256 colours 0xRRGGBB. from has to
  // be from allocate(), its stride a multiple of 16.
  bool palettes();  // whether the driver can
  bool scale(const uint8_t *from, int32_t w, int32_t h, uint32_t stride, const uint32_t *colours, const lv_draw_buf_t *to);
  // Has LVGL leave previews and pictures as above to the engine, on a display that draws
  // into its memory
  void draw_pictures();
}

#endif // __ENGINE_2D_H__
