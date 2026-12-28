#ifndef __INIT_PANEL_H__
#define __INIT_PANEL_H__

#include "lvgl/lvgl.h"
#include "websocket_client.h"
#include "main_panel.h"
#include "print_status_panel.h"

#include <mutex>
#include <cstdint>

class InitPanel {
 public:
  InitPanel(MainPanel &mp, std::mutex &l);
  ~InitPanel();

  // A Moonraker websocket can open before Klipper is ready. Keep that event
  // separate from notify_klippy_ready so startup has one owner.
  void websocket_connected(KWebSocketClient &ws);
  void klippy_ready(KWebSocketClient &ws);
  void klippy_disconnected(KWebSocketClient &ws);
  void klippy_shutdown(KWebSocketClient &ws);
  void websocket_disconnected(KWebSocketClient &ws);
  void waiting_for_moonraker();

 private:
  enum class Lifecycle {
    WaitingForKlipper,
    Initializing,
    Ready,
  };

  void start_initialization(KWebSocketClient &ws);
  bool initialization_active(uint64_t generation);
  bool initialization_current(uint64_t generation);
  void wait_for_klipper(uint64_t generation);
  // what printer.info says of Klipper: an error is put on the screen with a way
  // to restart; true when it is ready
  bool show_klippy_state(json &printer_info);
  void ask_klippy_state();
  void restart_klipper(bool service);
  void show_error(const std::string &title, const std::string &message);
  void initialization_complete(uint64_t generation);
#ifdef HAPPY_PLUGINS
  // adds to the objects and fields to subscribe to; false when all of it is there
  bool add_wanted(json &objects) const;
  void ask_more();
  json subscribed;  // as it was asked for last
#endif
  void begin_waiting(const char *what, const char *detail, bool firmware_restart_available);
  void set_message(const char *what, const char *detail);
  void update_visibility();
  static void _tabview_event_cb(lv_event_t *event);
  lv_obj_t *cont;
  lv_obj_t *title;
  lv_obj_t *label;
  lv_obj_t *reason;  // Klipper's own words, under plain ones
  lv_obj_t *buttons;
  lv_obj_t *firmware_btn;
  lv_obj_t *klipper_btn;
  lv_timer_t *poll_timer = nullptr;
  KWebSocketClient *connection = nullptr;  // while Moonraker is there
  const char *step = nullptr;              // what set_message() shows
  uint32_t step_since = 0;
  bool hinted = false;                     // that it takes long
  std::string error;                       // the one on the screen
  bool service_down = false;               // Moonraker cannot reach Klipper at all
  uint32_t down_since = 0;
  uint32_t restarted_at = 0;               // an error older than a restart is not news
  MainPanel &main_panel;
  std::mutex &lv_lock;
  bool waiting = true;
  Lifecycle lifecycle = Lifecycle::WaitingForKlipper;
  uint64_t lifecycle_generation = 0;
};

#endif // __INIT_PANEL_H__
