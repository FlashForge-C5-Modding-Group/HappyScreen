#ifndef __HOMING_PANEL_H__
#define __HOMING_PANEL_H__

#include "lvgl/lvgl.h"
#include "button_container.h"
#include "websocket_client.h"
#include "selector.h"
#include "notify_consumer.h"
#include "position_page.h"

#include <array>
#include <mutex>
#include <string>

class HomingPanel : public NotifyConsumer {
 public:
  HomingPanel(KWebSocketClient &ws, std::mutex &);
  ~HomingPanel();

  void consume(json &data);
  lv_obj_t * get_container();
  // off while a print runs or Klipper is away
  void set_allowed(bool allowed);
  void foreground();
  // the page to send the nozzle somewhere, over all but the navigation
  void set_navigation(int thick) { navigation = thick; }
  void close_position() { position_page.close(); }
  void handle_callback(lv_event_t *event);
  void handle_selector_cb(lv_event_t *event);
  
  static void _handle_callback(lv_event_t *event) {
    HomingPanel *panel = (HomingPanel*)event->user_data;
    panel->handle_callback(event);
  };

  static void _handle_selector_cb(lv_event_t *event) {
    HomingPanel *panel = (HomingPanel*)event->user_data;
    panel->handle_selector_cb(event);
  };

 private:
  void update_controls();
  void step(int axis, int direction);
  void layout_wheel();
  void draw_wheel(lv_event_t *event);

  KWebSocketClient &ws;
  bool allowed = true;
  bool asks_home = false;  // the caption over the distances does
  int navigation = 0;
  PositionPage position_page;
  // Where the last step in X or Y ends, for the next tap: Klipper tells only
  // after a moment.
  std::array<double, 2> aim{};
  uint32_t aimed_at = 0;
  lv_obj_t *homing_cont;
  lv_obj_t *wheel_box;
  // the round XY pad: it draws four arc keys and the buttons lie on top
  lv_obj_t *wheel;
  ButtonContainer home_all_btn;
  ButtonContainer home_xy_btn;
  ButtonContainer y_up_btn;
  ButtonContainer y_down_btn;
  ButtonContainer x_up_btn;
  ButtonContainer x_down_btn;
  ButtonContainer z_up_btn;
  ButtonContainer z_down_btn;
  ButtonContainer motoroff_btn;
  // the coordinates, which open the page
  lv_obj_t *position_tile;
  lv_obj_t *position_label;
  Selector distance_selector;
};

#endif // __HOMING_PANEL_H__
