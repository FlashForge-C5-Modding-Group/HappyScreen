#ifndef __EXCLUDE_OBJECT_PANEL_H__
#define __EXCLUDE_OBJECT_PANEL_H__

#include "button_container.h"
#include "notify_consumer.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <string>
#include <vector>

// The objects of the running print on the bed and in a list. Tapping one in
// either selects it; the button, or holding it on the bed, excludes it.
class ExcludeObjectPanel : public NotifyConsumer {
 public:
  ExcludeObjectPanel(KWebSocketClient &ws, std::mutex &l);
  ~ExcludeObjectPanel();

  void foreground();
  void consume(json &j);

 private:
  struct Point {
    double x;
    double y;
  };
  struct Object {
    std::string name;   // Klipper's
    std::string label;  // the model's
    std::vector<Point> outline;  // on the bed, in mm
    Point low, high;             // the box round it
    bool excluded;
    bool printing;
  };

  void close();
  void load_bed_bounds();
  void load_objects();  // from State, and shows them
  void fit_view();
  void set_zoom(double z);
  void clamp_view();
  void update_buttons();
  void select(const std::string &name);
  double px_per_mm() const;
  // where a point of the bed is on the screen
  lv_point_t to_px(const Point &p) const;
  const Object *hit_test(const lv_point_t &point) const;
  const Object *selected() const;
  void draw_plate(lv_event_t *e);
  void draw_rows(lv_event_t *e);
  void draw_row(lv_layer_t *ctx, uint32_t index, const lv_area_t &row);
  void touch(lv_event_t *e);
  void confirm_exclude();

  static void on_back(lv_event_t *e);
  static void on_plate(lv_event_t *e);
  static void on_list(lv_event_t *e);
  static void on_zoom(lv_event_t *e);
  static void on_exclude(lv_event_t *e);

  KWebSocketClient &ws;
  lv_obj_t *panel_cont;
  ButtonContainer back_btn;
  lv_obj_t *body;
  lv_obj_t *plate;  // drawn by draw_plate
  lv_obj_t *zoom_out_btn;
  lv_obj_t *zoom_in_btn;
  lv_obj_t *side;
  lv_obj_t *list;   // one empty cell per object; draw_row paints them
  lv_obj_t *exclude_btn;
  lv_obj_t *empty_label;
  lv_obj_t *confirm_mbox = nullptr;

  bool is_foreground = false;
  std::vector<Object> objects;
  std::string selected_name;
  std::string pending_name;  // being asked about

  Point bed_low = {0, 0};
  Point bed_high = {220, 220};
  // a zoom factor, 1 for the whole bed, and the bed point in the middle
  double zoom = 1;
  Point view = {110, 110};

  // the current touch on the plate
  bool dragged = false;
  bool held = false;
  lv_point_t press_point = {0, 0};
  Point press_view = {0, 0};
};

#endif // __EXCLUDE_OBJECT_PANEL_H__
