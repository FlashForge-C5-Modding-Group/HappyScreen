#ifndef __FINETINE_PANEL_H__
#define __FINETINE_PANEL_H__

#include "lvgl/lvgl.h"
#include "button_container.h"
#include "selector.h"
#include "theme.h"
#include "websocket_client.h"
#include "notify_consumer.h"

#include <functional>
#include <map>
#include <mutex>
#include <string>

// one value of what Klipper reports, null when it does not
json printer_value(const std::string &path);

// Live tuning during a print: a card per parameter (Z offset, pressure advance,
// speed, flow) with its value between - and +, over the two step selectors.
// What differs from its default is in the accent colour and can be reset.
class FineTunePanel : public NotifyConsumer {
 public:
  FineTunePanel(KWebSocketClient &, std::mutex &);
  ~FineTunePanel();
  void foreground();
  void background() { Theme::close_page(panel_cont); }
  lv_obj_t *get_container() { return panel_cont; }
  void consume(json &j);
  void new_print();  // forget what was changed during the last one

 private:
  struct Row {
    lv_obj_t *card = NULL;
    lv_obj_t *value = NULL;
    lv_obj_t *down = NULL, *up = NULL, *reset = NULL;
    lv_obj_t *note = NULL;  // with the value, for the lower two
    // what was asked for, shown at once and counted on from by the next tap:
    // a printing Klipper takes its time to answer
    double target = 0;
    int waiting = 0;
  };
  void make_card(Row &r, int cell, const void *icon, const char *name, const char *initial);
  void update_values(const json &state);
  void show(Row &r, const std::string &text, bool changed, const std::string &note = "");
  void show_z();
  // answered is told, under the lock, whether Klipper took it
  void run(const std::string &gcode, std::function<void(bool)> answered);
  // set r to target with this command, unless it is refused
  void send(Row &r, double target, const std::string &gcode);
  // the default is what the config has
  void show_value(Row &r, double value);
  void handle_btn(lv_obj_t *btn);
  void handle_selector(lv_event_t *e);

  static void _handle_btn(lv_event_t *e) {
    static_cast<FineTunePanel *>(lv_event_get_user_data(e))->handle_btn(lv_event_get_current_target_obj(e));
  }
  static void _handle_selector(lv_event_t *e) {
    static_cast<FineTunePanel *>(lv_event_get_user_data(e))->handle_selector(e);
  }
  static void _handle_back(lv_event_t *e) {
    static_cast<FineTunePanel *>(lv_event_get_user_data(e))->background();
  }

  KWebSocketClient &ws;
  lv_obj_t *panel_cont;
  ButtonContainer back_btn;
  lv_obj_t *body;
  Row z, pa, speed, flow;
  // A Creator 5 sets each nozzle's Z offset itself and saves every step, so
  // there it is the change in this print that counts: thousandths, by extruder
  std::map<std::string, int> z_steps;
  Selector step_selector;        // Z offset and pressure advance step
  Selector multiplier_selector;  // speed and flow step
};

#endif  // __FINETINE_PANEL_H__
