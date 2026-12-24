#include "homing_panel.h"
#include "state.h"
#include "logger.h"
#include "config.h"
#include "icons.h"
#include "theme.h"

#include <algorithm>
#include <cstdlib>

using namespace Theme;

HomingPanel::HomingPanel(KWebSocketClient &websocket_client, std::mutex &lock)
  : NotifyConsumer(lock)
  , ws(websocket_client)
  , homing_cont(create_screen(NULL))
  , wheel_box(create_row(homing_cont))
  , wheel(create_row(wheel_box))
  , home_all_btn(homing_cont, Icons::HOME, "Home All", &HomingPanel::_handle_callback, this)
  , home_xy_btn(wheel, Icons::HOME, "XY", &HomingPanel::_handle_callback, this)
  , y_up_btn(wheel, Icons::ARROW_UP, "Y+", &HomingPanel::_handle_callback, this)
  , y_down_btn(wheel, Icons::ARROW_DOWN, "Y-", &HomingPanel::_handle_callback, this)
  , x_up_btn(wheel, Icons::ARROW_RIGHT, "X+", &HomingPanel::_handle_callback, this)
  , x_down_btn(wheel, Icons::ARROW_LEFT, "X-", &HomingPanel::_handle_callback, this)
  , z_up_btn(homing_cont, Icons::Z_CLOSER, "Z+", &HomingPanel::_handle_callback, this)
  , z_down_btn(homing_cont, Icons::Z_FARTHER, "Z-", &HomingPanel::_handle_callback, this)
  , motoroff_btn(homing_cont, Icons::MOTOR_OFF_IMG, "Motors Off", &HomingPanel::_handle_callback, this)
  // the keys fill whatever the row leaves below the title; the trailing "" is
  // the btnmatrix map terminator
  , distance_selector(homing_cont, "Move Distance (mm)",
		     {".1", ".5", "1", "5", "10", "25", "50", ""}, 2, &HomingPanel::_handle_selector_cb, this)
{
  static lv_coord_t grid_main_row_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  static lv_coord_t grid_main_col_dsc[] = {LV_GRID_FR(3), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};

  // upright: the wheel, the four buttons two by two, the distance
  static lv_coord_t tall_rows[] = {LV_GRID_FR(5), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  static lv_coord_t tall_cols[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  const bool upright = tall();
  lv_obj_set_grid_dsc_array(homing_cont, upright ? tall_cols : grid_main_col_dsc, upright ? tall_rows : grid_main_row_dsc);

  // a page of the home screen, which pads it
  lv_obj_set_style_pad_all(homing_cont, 0, 0);
  // XY wheel | Z | Home All and Motors Off, over the distance
  lv_obj_set_grid_cell(wheel_box, LV_GRID_ALIGN_STRETCH, 0, upright ? 2 : 1, LV_GRID_ALIGN_STRETCH, 0, upright ? 1 : 2);
  ButtonContainer *tiles[] = {&z_up_btn, &home_all_btn, &z_down_btn, &motoroff_btn};
  for (int i = 0; i < 4; i++) {
    tiles[i]->use_plain();
    lv_obj_set_style_pad_hor(tiles[i]->get_container(), gap() / 2, 0);
    lv_obj_set_grid_cell(tiles[i]->get_container(), LV_GRID_ALIGN_STRETCH, (upright ? 0 : 1) + i % 2, 1,
                         LV_GRID_ALIGN_STRETCH, (upright ? 1 : 0) + i / 2, 1);
  }
  lv_obj_set_grid_cell(distance_selector.get_container(), LV_GRID_ALIGN_STRETCH, 0, upright ? 2 : 3, LV_GRID_ALIGN_END,
                       upright ? 3 : 2, 1);

  lv_obj_set_align(wheel, LV_ALIGN_CENTER);
  lv_obj_add_event_cb(wheel, [](lv_event_t *e) {
    static_cast<HomingPanel *>(lv_event_get_user_data(e))->draw_wheel(e);
  }, LV_EVENT_DRAW_MAIN, this);
  for (ButtonContainer *b : {&home_xy_btn, &y_up_btn, &y_down_btn, &x_up_btn, &x_down_btn}) {
    b->use_bare();
    // a press repaints the whole key, not only the part under the button
    for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) {
      lv_obj_add_event_cb(b->get_container(), [](lv_event_t *e) {
        lv_obj_invalidate(static_cast<lv_obj_t *>(lv_event_get_user_data(e)));
      }, code, wheel);
    }
  }
  lv_obj_add_event_cb(wheel_box, [](lv_event_t *e) {
    static_cast<HomingPanel *>(lv_event_get_user_data(e))->layout_wheel();
  }, LV_EVENT_SIZE_CHANGED, this);
  layout_wheel();

  ws.register_notify_update(this);
}

HomingPanel::~HomingPanel() {
}

// share of the wheel's diameter taken by the ring of arc keys, per side
static constexpr int RING_PCT = 31;

void HomingPanel::layout_wheel() {
  const int d = std::min(lv_obj_get_content_width(wheel_box), lv_obj_get_content_height(wheel_box));
  lv_obj_set_size(wheel, d, d);
  const int ring = d * RING_PCT / 100;
  const int across = d * 42 / 100;
  const int out = (d - ring) / 2 - d * 2 / 100;  // off the rim, which curves away from the corners
  const auto place = [](ButtonContainer &b, int w, int h, int x, int y) {
    lv_obj_set_size(b.get_container(), w, h);
    lv_obj_align(b.get_container(), LV_ALIGN_CENTER, x, y);
  };
  place(home_xy_btn, d * 30 / 100, d * 30 / 100, 0, 0);
  place(y_up_btn, across, ring, 0, -out);
  place(y_down_btn, across, ring, 0, out);
  place(x_up_btn, ring, across, out, 0);
  place(x_down_btn, ring, across, -out, 0);
}

void HomingPanel::draw_wheel(lv_event_t *event) {
  auto *ctx = lv_event_get_draw_ctx(event);
  const int d = lv_obj_get_width(wheel);
  const lv_point_t centre = {static_cast<lv_coord_t>(wheel->coords.x1 + d / 2),
                             static_cast<lv_coord_t>(wheel->coords.y1 + d / 2)};
  const auto fill = [](ButtonContainer &b) {
    auto *btn = b.get_container();
    return lv_obj_has_state(btn, LV_STATE_DISABLED) ? lv_color_mix(col(RAISED), col(BG), LV_OPA_40)
           : lv_obj_has_state(btn, LV_STATE_PRESSED) ? theme_primary() : col(RAISED);
  };
  lv_draw_arc_dsc_t arc;
  lv_draw_arc_dsc_init(&arc);
  arc.width = d * RING_PCT / 100;
  // clockwise from three o'clock, a sliver of the page between two keys
  ButtonContainer *keys[] = {&x_up_btn, &y_down_btn, &x_down_btn, &y_up_btn};
  for (int i = 0; i < 4; i++) {
    arc.color = fill(*keys[i]);
    lv_draw_arc(ctx, &arc, &centre, d / 2, (i * 90 + 317) % 360, (i * 90 + 43) % 360);
  }
  lv_draw_rect_dsc_t hub;
  lv_draw_rect_dsc_init(&hub);
  hub.radius = LV_RADIUS_CIRCLE;
  hub.bg_color = fill(home_xy_btn);
  const lv_coord_t r = d * 17 / 100;
  const lv_area_t area = {static_cast<lv_coord_t>(centre.x - r), static_cast<lv_coord_t>(centre.y - r),
                          static_cast<lv_coord_t>(centre.x + r), static_cast<lv_coord_t>(centre.y + r)};
  lv_draw_rect(ctx, &hub, &area);
}

void HomingPanel::set_allowed(bool now) {
  allowed = now;
  foreground();
}

void HomingPanel::update_homing_controls(const std::string &homed_axes) {
  if (!allowed) {
    for (ButtonContainer *b : {&home_all_btn, &home_xy_btn, &y_up_btn, &y_down_btn, &x_up_btn, &x_down_btn,
                               &z_up_btn, &z_down_btn, &motoroff_btn}) {
      b->disable();
    }
    lv_obj_invalidate(wheel);
    return;
  }
  // a finished or idle machine can always be homed again; a paused print cannot
  // be, with the part in the way
  const auto state = State::get_instance()->get_data("/printer_state/print_stats/state"_json_pointer);
  const bool paused = state.is_string() && state.template get<std::string>() == "paused";
  for (ButtonContainer *b : {&home_all_btn, &home_xy_btn, &motoroff_btn}) {
    if (paused) {
      b->disable();
    } else {
      b->enable();
    }
  }
  const bool x_axis_homed = homed_axes.find("x") != std::string::npos;
  const bool y_axis_homed = homed_axes.find("y") != std::string::npos;
  const bool z_axis_homed = homed_axes.find("z") != std::string::npos;

  if (x_axis_homed) {
    x_up_btn.enable();
    x_down_btn.enable();
  } else {
    x_up_btn.disable();
    x_down_btn.disable();
  }

  if (y_axis_homed) {
    y_up_btn.enable();
    y_down_btn.enable();
  } else {
    y_up_btn.disable();
    y_down_btn.disable();
  }

  if (z_axis_homed) {
    z_up_btn.enable();
    z_down_btn.enable();
  } else {
    z_up_btn.disable();
    z_down_btn.disable();
  }
  lv_obj_invalidate(wheel);
}

void HomingPanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  auto v = j["/params/0/toolhead/homed_axes"_json_pointer];
  if (!v.is_null()) {
    std::string homed_axes = v.template get<std::string>();

    LOG_DEBUG("homed_axes is {}", homed_axes);

    update_homing_controls(homed_axes);
  }

  if (!j["/params/0/print_stats/state"_json_pointer].is_null()) {
    foreground();
  }
}

lv_obj_t *HomingPanel::get_container() {
  return homing_cont;
}

void HomingPanel::foreground() {
  auto v = State::get_instance()->get_data("/printer_state/toolhead/homed_axes"_json_pointer);
  // nothing known, nothing homed
  update_homing_controls(v.is_string() ? v.template get<std::string>() : std::string());

  const char *invert_env = std::getenv("INVERT_Z_ICON");
  const bool inverted = invert_env != nullptr
      ? std::string(invert_env) == "true"
      : Config::get_instance()->get<bool>("/ui/invert_z_icon");

  if (inverted) {
    // UP arrow
    z_up_btn.set_image(Icons::Z_FARTHER);
    z_down_btn.set_image(Icons::Z_CLOSER);
  } else {
    // DOWN arrow
    z_up_btn.set_image(Icons::Z_CLOSER);
    z_down_btn.set_image(Icons::Z_FARTHER);
  }

}

void HomingPanel::handle_callback(lv_event_t *event) {
  lv_obj_t *btn = lv_event_get_current_target(event);  
  const char * distance = lv_btnmatrix_get_btn_text(distance_selector.get_selector(),
						    distance_selector.get_selected_idx());
  if (btn == home_all_btn.get_container()) {
    if (!home_all_btn.start_pressed_transition(2000)) {
      return;
    }
    LOG_DEBUG("home all pressed");
    ws.gcode_script("G28");
  } else if (btn == home_xy_btn.get_container()) {
    if (!home_xy_btn.start_pressed_transition(2000)) {
      return;
    }
    LOG_DEBUG("home xy pressed");
    ws.gcode_script("G28 X Y");
  } else if (btn == y_up_btn.get_container()) {
    LOG_DEBUG("y up pressed");
    ws.gcode_script(fmt::format("_CLIENT_LINEAR_MOVE Y={} F=7800", distance));
  } else if (btn == y_down_btn.get_container()) {
    LOG_DEBUG("y down pressed");
    ws.gcode_script(fmt::format("_CLIENT_LINEAR_MOVE Y=-{} F=7800", distance));
  } else if (btn == x_up_btn.get_container()) {
    LOG_DEBUG("x up pressed");
    ws.gcode_script(fmt::format("_CLIENT_LINEAR_MOVE X={} F=7800", distance));
  } else if (btn == x_down_btn.get_container()) {
    LOG_DEBUG("x down pressed");
    ws.gcode_script(fmt::format("_CLIENT_LINEAR_MOVE X=-{} F=7800", distance));
  } else if (btn == z_up_btn.get_container()) {
    LOG_DEBUG("z up pressed");
    ws.gcode_script(fmt::format("_CLIENT_LINEAR_MOVE Z={} F=600", distance));
  } else if (btn == z_down_btn.get_container()) {
    LOG_DEBUG("z down pressed");
    ws.gcode_script(fmt::format("_CLIENT_LINEAR_MOVE Z=-{} F=600", distance));
  } else if (btn == motoroff_btn.get_container()) {
    if (!motoroff_btn.start_pressed_transition(1000)) {
      return;
    }
    LOG_DEBUG("motor off pressed");
    ws.gcode_script("M84");
  } else {
    LOG_DEBUG("Unknown action button pressed");
  }
}

void HomingPanel::handle_selector_cb(lv_event_t *event) {
  lv_obj_t * obj = lv_event_get_target(event);
  uint32_t idx = lv_btnmatrix_get_selected_btn(obj);
  distance_selector.set_selected_idx(idx);
  LOG_DEBUG("selector move distance index {}", idx);
}
