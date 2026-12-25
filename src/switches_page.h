#ifndef __SWITCHES_PAGE_H__
#define __SWITCHES_PAGE_H__

#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

// The printer's virtual switches (purge, bed leveling, dock on cancel...), in
// Settings. Its rows exist only while it is looked at.
class SwitchesPage {
 public:
  SwitchesPage(KWebSocketClient &c, std::mutex &l, lv_obj_t *p);

  // An output_pin the config does not have is one of these: it looks like an
  // output, but drives no pin. In the order they are shown.
  static std::vector<std::string> names();

  // all hold the LVGL lock
  void open();
  void close();
  void consume(const json &status);

 private:
  void toggled(lv_obj_t *control);
  void show(const std::string &name, bool on);

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  lv_obj_t *page;
  std::map<std::string, lv_obj_t *> controls;  // empty while closed
};

#endif  // __SWITCHES_PAGE_H__
