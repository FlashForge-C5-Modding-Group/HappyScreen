#ifndef __AUTO_LIGHT_H__
#define __AUTO_LIGHT_H__

#include <algorithm>
#include <cstdint>

// When the light goes off by itself and comes back: it is on for a print, off
// once nobody has touched the screen for a while after it, and on again for a
// touch or the next print. One that was switched off by hand waits for a print.
class AutoLight {
 public:
  enum class Do { Nothing, Off, Back, On };

  struct Now {
    uint32_t tick;   // all in ms
    uint32_t idle;   // since the last touch
    uint32_t after;  // when to turn it off, 0 for never
    bool printing;   // or paused
    bool on;
    bool out;        // this turned it off, and nothing turned it on since
  };

  Do tick(const Now &now) {
    // a screen that starts during a print did not see it start
    const bool started = known && now.printing && !was_printing;
    if (!known || now.printing != was_printing || (now.on && !was_on)) {
      since = now.tick;
    }
    known = true;
    was_printing = now.printing;
    was_on = now.on;
    if (now.after == 0) {
      return now.out ? Do::Back : Do::Nothing;
    }
    if (now.out) {
      return now.printing || now.idle < now.after ? Do::Back : Do::Nothing;
    }
    if (now.printing) {
      return started && !now.on ? Do::On : Do::Nothing;
    }
    return now.on && std::min(now.tick - since, now.idle) >= now.after ? Do::Off : Do::Nothing;
  }

 private:
  bool known = false;
  bool was_printing = false;
  bool was_on = false;
  uint32_t since = 0;
};

#endif  // __AUTO_LIGHT_H__
