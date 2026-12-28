#ifndef __PLUGINS_PAGE_H__
#define __PLUGINS_PAGE_H__

#include "lvgl/lvgl.h"
#include "plugins.h"

// The plugins there are, in Settings: a switch each, and what it uses.
class PluginsPage {
 public:
  PluginsPage(Plugins &plugins, lv_obj_t *page);
  ~PluginsPage();
  // whether it is on the screen: only then it follows what they use
  void show(bool on);

 private:
  void build();

  Plugins &plugins;
  lv_obj_t *page;
  lv_timer_t *timer;
  bool shown = false;
};

#endif  // __PLUGINS_PAGE_H__
