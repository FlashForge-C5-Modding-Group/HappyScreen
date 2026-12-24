#ifndef __COLOUR_PICKER_H__
#define __COLOUR_PICKER_H__

#include "lvgl/lvgl.h"

#include <functional>
#include <string>

// A popout with a hue wheel and saturation and brightness sliders. It exists
// only while it is open.
class ColourPicker {
 public:
  ~ColourPicker() { close(); }

  // start: "RRGGBB", or anything else to start on the accent. picked gets
  // "RRGGBB", and is not called on Cancel.
  void open(const std::string &start, std::function<void(const std::string &)> picked);
  void close();

 private:
  static void on_event(lv_event_t *e);
  lv_color_t colour() const;

  lv_obj_t *overlay = NULL;
  lv_obj_t *wheel = NULL;
  lv_obj_t *saturation = NULL;
  lv_obj_t *brightness = NULL;
  lv_obj_t *preview = NULL;
  lv_obj_t *save_btn = NULL;
  std::function<void(const std::string &)> done;
};

#endif // __COLOUR_PICKER_H__
