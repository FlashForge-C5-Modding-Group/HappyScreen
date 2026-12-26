#ifndef __BACKGROUND_H__
#define __BACKGROUND_H__

#include "lvgl/lvgl.h"

#include <string>

// The optional moving background, drawn behind the cards. The printer shares
// its processor with the screen, so every style is a few small things of which
// only the spots they cross are drawn again, and they stand still while the
// display sleeps and, unless told not to, during a print. All under lv_lock.
namespace Background {

struct Style {
  const char *name;  // in the config
  const char *text;  // on the screen
  int count;
  int step_ms;
};
// The first goes by the season and the day, as set_date() has it. The last two
// are not offered: a secret, for whoever finds it, and one that has its day.
extern const Style STYLES[11];
constexpr int OFFERED = 9;

// one of their names; any other is none
void set_style(const std::string &name);
int style();     // the index of the one that was set
bool enabled();  // it is not none
// today, or zeros while the clock is not right
void set_date(int year, int month, int day);
const char *shown();  // the name of the one drawn, never that of the first
void set_printing(bool printing);
void set_pause_in_print(bool pause);
void set_asleep(bool asleep);
// another style for as long as the screensaver is up, nullptr for the usual one
void set_screensaver(const char *name);
bool moving();
// draws it on this page's own background
void add_page(lv_obj_t *page);

}  // namespace Background

#endif  // __BACKGROUND_H__
