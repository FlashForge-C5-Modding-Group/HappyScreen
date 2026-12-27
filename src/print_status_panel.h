#ifndef __PRINT_STATUS_PANEL_H__
#define __PRINT_STATUS_PANEL_H__

#include "websocket_client.h"
#include "notify_consumer.h"
#include "button_container.h"
#include "exclude_object_panel.h"
#include "image_label.h"
#include "finetune_panel.h"
#include "mini_print_status.h"
#include "lvgl/lvgl.h"

#include <mutex>
#include <ctime>
#include <functional>
#include <map>
#include <memory>

class PrintStatusPanel : public NotifyConsumer {
 public:
  PrintStatusPanel(KWebSocketClient &ws, std::mutex &lock, lv_obj_t *mini_parent);
  ~PrintStatusPanel();

  void init(json &fans);
  void reset();
  void populate();
  void foreground();
  void background();
  lv_obj_t *get_container() { return status_cont; }
  bool is_foreground() const;
  // "Done at 14:35", what is left without a clock, or "" when that is unknown
  std::string finish_text(bool or_left);
  // Klipper's print state: told at once, also while the display sleeps. What consume()
  // gets on waking up only has the last one, not that another print began meanwhile.
  void note_state(const std::string &state);
  // it went away by itself: Back, or the print stopped
  std::function<void()> closed;

  void handle_metadata(const std::string &gcode_file, json &j);
  void handle_callback(lv_event_t *event);
  
  static void _handle_callback(lv_event_t *event) {
    PrintStatusPanel *panel = (PrintStatusPanel*)event->user_data;
    panel->handle_callback(event);
  };

  void consume(json &j);
  void update_time_progress(uint32_t time_passed);
  void update_flow_rate(double filament_used);
  void update_layers(const json &info);
  int max_layer(const json &info);
  int current_layer(const json &info);

  FineTunePanel &get_finetune_panel();
  // the small printing chip shown on the main tab
  lv_obj_t *get_mini_status() { return mini_print_status.get_container(); }
  // what the home screen shows in the chip's place when nothing is printing
  void set_idle_card(lv_obj_t *card) { mini_print_status.set_idle_card(card); }

 private:
  void close();
  KWebSocketClient &ws;
  FineTunePanel finetune_panel;
  ExcludeObjectPanel exclude_object_panel;
  MiniPrintStatus mini_print_status;
  lv_obj_t *status_cont;
  ButtonContainer back_btn;
  lv_obj_t *body;
  lv_obj_t *buttons_cont;
  ButtonContainer finetune_btn;
  ButtonContainer objects_btn;
  ButtonContainer pause_btn;
  ButtonContainer resume_btn;
  ButtonContainer cancel_btn;
  ButtonContainer again_btn;
  ButtonContainer cool_btn;
  lv_obj_t *thumbnail_cont;
  lv_obj_t *thumbnail;
  // how far it is, over the readings
  lv_obj_t *progress_card;
  lv_obj_t *file_label;
  lv_obj_t *progress_row;
  lv_obj_t *progress_label;
  lv_obj_t *progress_bar;
  lv_obj_t *time_row;
  lv_obj_t *readings;
  lv_obj_t *heat_row;
  lv_obj_t *motion_row;

  ImageLabel extruder_temp;
  ImageLabel bed_temp;
  ImageLabel chamber_temp;
  ImageLabel print_speed;
  ImageLabel flow_rate;
  ImageLabel layers;
  ImageLabel fans;
  ImageLabel elapsed;
  /* ImageLabel fan1; */
  ImageLabel time_left;
  std::unique_ptr<ImageLabel> filament_used;  // only once the print is done
  lv_obj_t *finish_label;  // when it will be done, while there is a clock
  /* ImageLabel fan2; */

  /* json &metadata; */
  uint32_t estimated_time_s;
  int32_t remaining_s = -1;  // -1 unknown
  int64_t finish_at = 0;     // as shown; heating and pauses move it
  int64_t finished_at = 0;   // 0 while it is not, or when that was not seen
  std::string noted_state_;
  bool new_print_ = false;   // begun, and not on this page yet

  // flow rate
  std::time_t flow_ts;
  double last_filament_used;
  double filament_diameter;
  double flow;
  int extruder_target;
  std::string active_extruder_;
  int heater_bed_target;
  void update_active_extruder(const json &update);
  void show_filename();
  void show_fans();
  void show_motion(const json &motion);
  void show_progress(int percent);
  void show_filament_used();
  void show_cooldown();
  void show_finish();
  // the state above the file name, and the buttons that go with it
  void show_print_state(const std::string &state);
  void show_title(const std::string &state);
  // why it is paused, "" when nothing says so
  std::string pause_reason();
  json current_file;
  std::string filename;

  std::map<std::string, int> fan_speeds;
  std::string chamber_sensor_key_;
  bool is_foreground_ = false;
  std::string print_state_;
  bool paused_here_ = false;   // with this page's button
  bool resumed_ = false;       // at least once in this print
  std::string pause_message_;  // M117 while paused, as an M600 macro sends
};

#endif // __PRINT_STATUS_PANEL_H__
