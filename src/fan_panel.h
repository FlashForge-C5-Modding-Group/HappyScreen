#ifndef __FAN_PANEL_H__
#define __FAN_PANEL_H__

#include "lvgl/lvgl.h"
#include "websocket_client.h"
#include "notify_consumer.h"
#include "button_container.h"
#include "dial_list.h"

#include <mutex>
#include <string>
#include <vector>

class FanPanel : public NotifyConsumer {
 public:
  FanPanel(KWebSocketClient &ws, std::mutex &lock);
  ~FanPanel();

  void consume(json &j);

  lv_obj_t *get_container() { return fanpanel_cont; }
  void create_fans(json &f);
  void foreground();
  void background();
  // the fastest of those that can be set, in percent, or -1 without one
  int speed() const;
  // whether it is set by hand: the others follow a temperature by themselves
  static bool settable(const std::string &key);

 private:
  // the gcode that sets one fan to a fraction, by the kind of object it is
  static std::string fan_gcode(const std::string &key, double fraction);
  // a fan's speed in a status object, -1 when it says nothing about it
  static int read_percent(const json &fan);
  // its percentage, and its rpm if it measures that
  void show(const std::string &key, const json &fan);

  KWebSocketClient &ws;
  lv_obj_t *fanpanel_cont;
  ButtonContainer back_btn;
  lv_obj_t *body;
  DialList dials;
  std::vector<std::string> fans;
};

#endif // __FAN_PANEL_H__
