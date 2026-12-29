#ifndef __LINUX_PANEL_H__
#define __LINUX_PANEL_H__

#include "lvgl/lvgl.h"

#include <utility>
#include <vector>

// The printer's screen: its framebuffer and its touch device.
namespace LinuxPanel {
  constexpr const char *TOUCH_DEVICE = "/dev/input/event0";

  // nullptr when there is no framebuffer to draw on
  lv_display_t *create_display();
  void blank();
  void unblank();
  // Half as many frames per second, as a print needs the processor more
  void spare_processor(bool spare);

  // A device that can't be opened leaves the screen without touch. LVGL's own
  // driver stops at the display's edge, where touch calibration needs the whole
  // panel, and keeps to itself what the main loop waits on.
  lv_indev_t *create_touch(const char *device);
  void read_touch(lv_indev_t *indev, lv_indev_data_t *data);
  int touch_fd();  // -1 without
  // Takes in what the device has. Whether a finger came down or up that LVGL has
  // not read yet: that can not wait for its next read, where a move can.
  bool touch_changed();
  // Every finger that is down, with a number it keeps, where it is on the screen.
  // LVGL has only the first one. A panel that does not tell them apart has one.
  std::vector<std::pair<int, lv_point_t>> fingers();
}

#endif // __LINUX_PANEL_H__
