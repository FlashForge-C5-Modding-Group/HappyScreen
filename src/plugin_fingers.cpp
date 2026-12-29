#ifdef HAPPY_PLUGINS
#include "plugin_fingers.h"

#include <algorithm>
#include <iterator>

static constexpr uint32_t PERIOD = 16;  // ms

std::function<std::vector<std::pair<int, lv_point_t>>()> PluginFingers::all;

PluginFingers::PluginFingers(lv_obj_t *on, int m, Told t)
  : obj(on)
  , most(static_cast<size_t>(std::max(m, 1)))
  , told(std::move(t))
  , timer(lv_timer_create([](lv_timer_t *timer) {
      static_cast<PluginFingers *>(lv_timer_get_user_data(timer))->look();
    }, PERIOD, this))
{
  lv_timer_pause(timer);
}

PluginFingers::~PluginFingers() {
  lv_timer_delete(timer);
}

void PluginFingers::run(bool on) {
  held.clear();
  on ? lv_timer_resume(timer) : lv_timer_pause(timer);
}

void PluginFingers::look() {
  const auto down = all();
  for (auto one = held.begin(); one != held.end();) {
    const bool gone = std::none_of(down.begin(), down.end(), [&](const auto &finger) { return finger.first == one->first; });
    if (gone) {
      told(one->first, one->second, false);
    }
    one = gone ? held.erase(one) : std::next(one);
  }
  for (const auto &[finger, at] : down) {
    const auto before = held.find(finger);
    if (before == held.end()) {
      // it has to come down here, and not on something that is over it
      lv_point_t point = at;
      if (held.size() >= most || lv_indev_search_obj(lv_layer_top(), &point) != nullptr ||
          lv_indev_search_obj(lv_screen_active(), &point) != obj) {
        continue;
      }
      held[finger] = at;
    } else if ((before->second.x == at.x && before->second.y == at.y) || (busy && busy())) {
      continue;
    } else {
      before->second = at;
    }
    told(finger, at, true);
  }
}
#endif
