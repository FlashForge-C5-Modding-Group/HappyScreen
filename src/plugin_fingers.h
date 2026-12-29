#ifndef __PLUGIN_FINGERS_H__
#define __PLUGIN_FINGERS_H__

#include "lvgl/lvgl.h"

#include <functional>
#include <map>
#include <utility>
#include <vector>

// The fingers on something, each with a number that it keeps while it is down. LVGL
// has only one. Looks for them while it runs. Call with the LVGL lock held.
class PluginFingers {
 public:
  // All that are down, on the screen. Not set where there is only a mouse: then there
  // is nothing to follow, and LVGL's events have to do.
  static std::function<std::vector<std::pair<int, lv_point_t>>()> all;

  using Told = std::function<void(int finger, const lv_point_t &at, bool down)>;
  PluginFingers(lv_obj_t *on, int most, Told told);
  ~PluginFingers();
  PluginFingers(const PluginFingers &) = delete;
  PluginFingers &operator=(const PluginFingers &) = delete;

  void run(bool on);
  std::function<bool()> busy;  // moves can wait: what came before has not been read

 private:
  void look();

  lv_obj_t *obj;
  size_t most;
  Told told;
  lv_timer_t *timer;
  std::map<int, lv_point_t> held;  // where they were last
};

#endif  // __PLUGIN_FINGERS_H__
