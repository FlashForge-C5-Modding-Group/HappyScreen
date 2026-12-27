#pragma once

#include "lvgl/lvgl.h"

#include <vector>

uint32_t custom_tick_get(void);

// A display that goes nowhere, or to flush: a few rows of 32 bit pixels at a time.
inline lv_display_t *create_test_display(int width, int height, lv_display_flush_cb_t flush = nullptr) {
  constexpr int ROWS = 60;
  static std::vector<uint32_t> pixels;
  pixels.resize(width * ROWS);
  lv_display_t *display = lv_display_create(width, height);
  lv_display_set_buffers(display, pixels.data(), nullptr, pixels.size() * sizeof(pixels[0]),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_dpi(display, LV_DPI_DEF * width / 480);
  lv_display_set_flush_cb(display, flush != nullptr ? flush : [](lv_display_t *d, const lv_area_t *, uint8_t *) {
    lv_display_flush_ready(d);
  });
  lv_tick_set_cb(&custom_tick_get);
  return display;
}
