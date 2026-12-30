#ifndef __PLUGINS_PAGE_H__
#define __PLUGINS_PAGE_H__

#include "lvgl/lvgl.h"
#include "plugins.h"

#include <functional>

// The plugins there are, in Settings: a switch each, and what it uses. Turning
// one on says first what it can do.
class PluginsPage {
 public:
  // first: what the page starts with, made again with the rest
  PluginsPage(Plugins &plugins, lv_obj_t *page, std::function<void()> first);
  ~PluginsPage();
  // whether it is on the screen: only then it follows what they use
  void show(bool on);

 private:
  void build();
  void ask(const Plugins::Info &plugin);  // before it is turned on

  Plugins &plugins;
  lv_obj_t *page;
  std::function<void()> first;
  lv_timer_t *timer;
  lv_obj_t *question = nullptr;
  bool shown = false;
};

#endif  // __PLUGINS_PAGE_H__
