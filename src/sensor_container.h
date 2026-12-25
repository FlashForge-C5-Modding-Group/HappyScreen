#ifndef __SENSOR_CONTAINER_H__
#define __SENSOR_CONTAINER_H__

#include "websocket_client.h"
#include "heat_eta.h"
#include "numpad.h"
#include "lvgl/lvgl.h"

#include <ctime>
#include <string>

// "~2 min", "" while there is nothing to say
std::string heat_eta_text(const HeatEta &eta);

class SensorContainer {
 public:
  SensorContainer(KWebSocketClient &c,
		  lv_obj_t *parent,
		  const void *img,
		  const char *text,
		  lv_color_t color,
		  bool editable,
		  bool show_target,
		  Numpad &np,
		  std::string name,
		  lv_obj_t *chart,
		  lv_chart_series_t *chart_series);

  ~SensorContainer();

  lv_obj_t *get_sensor();
  const char *get_name() const { return lv_label_get_text(sensor_label); }
  int get_value() const { return value; }
  int get_target() const { return target; }
  lv_chart_series_t *get_series() const { return series; }
  // home screen card: the name over a large reading, warm while it is heating
  // and while it is off but still hot; upright ones say so under the name, the
  // others beside the reading
  void card(bool upright = false);
  void set_enabled(bool enabled);
  void update_target(int new_target);
  void update_value(int new_value);
  void update_series(int value);
  // follow another object, e.g. the extruder panel switching extruder
  void set_id(const std::string &name, const char *text);
  void handle_edit(lv_event_t *event);

  static void _handle_edit(lv_event_t *event) {
    SensorContainer *panel = (SensorContainer*)event->user_data;
    panel->handle_edit(event);
  };

 private:
  std::vector<std::pair<std::string, int>> pad_presets(double max_temp) const;
  KWebSocketClient &ws;
  lv_obj_t *sensor_cont;
  lv_obj_t *mark;
  lv_obj_t *sensor_img;
  lv_obj_t *sensor_label;
  lv_obj_t *value_label;
  int value;
  lv_obj_t *divider_label;
  lv_obj_t *target_label;
  int target;
  bool is_card = false;
  bool cooling = false;
  void show_cooling();
  lv_obj_t *time_left_label = nullptr;  // on a card, at the right, while it heats
  HeatEta eta;
  void show_time_left();
  // what lights up while the numpad is open for this sensor
  lv_obj_t *highlight() const { return is_card ? sensor_cont : target_label; }
  Numpad &numpad;
  std::string id;
  lv_obj_t *chart;
  lv_chart_series_t *series;
  bool series_seeded = false;
  std::time_t last_updated_ts;
  
};

#endif // __SENSOR_CONTAINER_H__
