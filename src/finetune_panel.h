#ifndef __FINETINE_PANEL_H__
#define __FINETINE_PANEL_H__

#include "lvgl/lvgl.h"
#include "button_container.h"
#include "selector.h"
#include "theme.h"
#include "websocket_client.h"
#include "notify_consumer.h"

#include <mutex>

// Live tuning during a print: a card per parameter (Z offset, pressure advance,
// speed, flow) with its value between - and +, over the two step selectors.
class FineTunePanel : public NotifyConsumer {
 public:
  FineTunePanel(KWebSocketClient &, std::mutex &);
  ~FineTunePanel();
  void foreground();
  void background() { Theme::close_page(panel_cont); }
  lv_obj_t *get_container() { return panel_cont; }
  void consume(json &j);

 private:
  struct Row {
    lv_obj_t *card = NULL;
    lv_obj_t *value = NULL;
    lv_obj_t *down = NULL, *up = NULL, *reset = NULL;
  };
  void make_card(Row &r, int cell, const void *icon, const char *name, const char *initial);
  void update_values(const json &state);
  void handle_btn(lv_obj_t *btn);
  void handle_selector(lv_event_t *e);

  static void _handle_btn(lv_event_t *e) {
    static_cast<FineTunePanel *>(lv_event_get_user_data(e))->handle_btn(lv_event_get_current_target(e));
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
  Selector step_selector;        // Z offset and pressure advance step
  Selector multiplier_selector;  // speed and flow step
};

#endif  // __FINETINE_PANEL_H__
