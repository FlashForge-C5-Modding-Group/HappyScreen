#ifndef __SCREENSAVER_H__
#define __SCREENSAVER_H__

#include "lvgl/lvgl.h"

#include <string>

// What is left on the screen once nobody has touched it for a while: whose it
// is and, during a print, how far that is, going from wall to wall like the logo
// of a DVD player. It covers everything, so the touch that ends it presses
// nothing else.
class Screensaver {
 public:
  struct Info {
    std::string name;
    std::string time;   // "" without a clock
    std::string ip;     // "" when it is not to be shown
    int percent = -1;   // of the print, -1 without one
    std::string print;  // when it will be done, or that it is paused
  };

  Screensaver();
  ~Screensaver();
  void show(const Info &info);
  void hide();
  bool shown() const;
  void update(const Info &info);
  // the display is off, or on again: nothing moves behind it
  void set_asleep(bool asleep);
  static bool testing;  // it is wanted now, until a touch

 private:
  void move();
  void next_colour();

  lv_obj_t *cover;
  lv_obj_t *box;
  lv_obj_t *name;
  lv_obj_t *time;
  lv_obj_t *half;  // am or pm, in a font that has letters
  lv_obj_t *ip;
  lv_obj_t *percent;
  lv_obj_t *bar;
  lv_obj_t *print;
  lv_timer_t *timer;
  int dx = 1;
  int dy = 1;
  uint8_t colour = 0;
  int party = 0;  // steps left of having hit a corner
};

#endif  // __SCREENSAVER_H__
