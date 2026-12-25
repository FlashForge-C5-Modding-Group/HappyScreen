#include "finetune_panel.h"
#include "state.h"
#include "logger.h"
#include "config.h"
#include "icons.h"
#include "theme.h"

#include <algorithm>
#include <cmath>

using namespace Theme;

json printer_value(const std::string &path) {
  const json &state = State::get_instance()->get_data("/printer_state"_json_pointer);
  return state.is_object() ? state.value(json::json_pointer(path), json()) : json();
}

namespace {

// "{:.5}" can come out in exponent form for a tiny offset; show that as zero
std::string fmt_offset(double v, const char *unit) {
  std::string s = fmt::format("{:.5} {}", v, unit);
  return s.find_first_of("eE") == std::string::npos ? s : fmt::format("0.0 {}", unit);
}

std::string fmt_pct(double percent) {
  return fmt::format("{:.0f}%", percent);
}

// the head that prints: pressure advance and a Creator 5's Z offset are its own
std::string active_extruder() {
  const json name = printer_value("/toolhead/extruder");
  return name.is_string() && !name.get<std::string>().empty() ? name.get<std::string>() : "extruder";
}

double default_pa() {
  const json v = printer_value("/configfile/settings/" + active_extruder() + "/pressure_advance");
  return v.is_number() ? v.get<double>() : 0;
}

bool is_creator5() { return printer_value("/creator5_toolchanger/dock_positions").is_array(); }

}  // namespace

FineTunePanel::FineTunePanel(KWebSocketClient &websocket_client, std::mutex &l)
  : NotifyConsumer(l)
  , ws(websocket_client)
  , panel_cont(create_screen(NULL))
  , back_btn(panel_cont, Icons::BACK, "Fine Tune", &FineTunePanel::_handle_back, this)
  , body(create_row(panel_cont))
  , step_selector(body, "Z / PA step (mm)", {"0.01", "0.05", "0.10", ""}, 0,
                  &FineTunePanel::_handle_selector, this)
  , multiplier_selector(body, "Speed / Flow step (%)", {"1", "5", "10", "25", ""}, 0,
                        &FineTunePanel::_handle_selector, this)
{
  close_page(panel_cont);
  back_btn.use_header("Fine Tune");
  style_subpage(panel_cont, body);

  static lv_coord_t col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t row_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  // upright: the four under each other, each pair over the steps it takes
  static lv_coord_t one_col[] = {LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t tall_rows[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_CONTENT, LV_GRID_FR(1), LV_GRID_FR(1),
                                   LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  lv_obj_set_grid_dsc_array(body, tall() ? one_col : col_dsc, tall() ? tall_rows : row_dsc);
  make_card(speed, 0, Icons::SPEED_UP_IMG, "Speed", "100%");
  make_card(flow, 1, Icons::FLOW_UP_IMG, "Flow", "100%");
  make_card(z, 2, Icons::HOME_Z, "Z offset", "0.0 mm");
  make_card(pa, 3, Icons::PA_PLUS_IMG, "Pressure adv.", "0.0 s");
  for (Row *r : {&speed, &flow}) {
    // a tap on the figure takes it back to 100%; Z would move, so not there
    lv_obj_add_flag(r->value, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(r->value, gap());
    lv_obj_add_event_cb(r->value, &FineTunePanel::_handle_btn, LV_EVENT_CLICKED, this);
  }
  for (Row *r : {&z, &pa}) {
    if (!tall() && lv_disp_get_hor_res(NULL) < 640) {
      break;  // no room for one
    }
    // upright the cards are too low for a second line: beside the name there
    r->note = lv_label_create(tall() ? lv_obj_get_parent(r->reset) : lv_obj_get_parent(r->value));
    lv_label_set_text(r->note, "");
    lv_obj_add_style(r->note, &styles().dim_label, 0);
    lv_obj_set_style_text_font(r->note, scale_font(9), 0);
    if (tall()) {
      lv_obj_move_to_index(r->note, lv_obj_get_index(r->reset));
    } else {
      lv_obj_set_width(r->note, LV_PCT(100));
      fit_text(r->note);
    }
    lv_obj_add_flag(r->note, LV_OBJ_FLAG_HIDDEN);
  }

  // each selector under the cards it is for would need two rows of them, so
  // the names say which is which
  for (Selector *s : {&multiplier_selector, &step_selector}) {
    s->seat_at_row_bottom();
  }
  lv_obj_set_grid_cell(multiplier_selector.get_container(), LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_END, 2, 1);
  lv_obj_set_grid_cell(step_selector.get_container(), LV_GRID_ALIGN_STRETCH, tall() ? 0 : 1, 1, LV_GRID_ALIGN_END,
                       tall() ? 5 : 2, 1);

  ws.register_notify_update(this);
}

FineTunePanel::~FineTunePanel() {
  if (panel_cont != NULL) {
    lv_obj_del(panel_cont);
    panel_cont = NULL;
  }
  ws.unregister_notify_update(this);
}

void FineTunePanel::make_card(Row &r, int cell, const void *icon, const char *name, const char *initial) {
  r.card = lv_obj_create(body);
  lv_obj_add_style(r.card, &styles().row_card, 0);
  lv_obj_clear_flag(r.card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(r.card, tall() ? gap() : gap() + gap() / 2, 0);
  lv_obj_set_style_pad_row(r.card, tall() ? gap() / 2 : gap(), 0);
  lv_obj_set_flex_flow(r.card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_grid_cell(r.card, LV_GRID_ALIGN_STRETCH, tall() ? 0 : cell % 2, 1, LV_GRID_ALIGN_STRETCH,
                       tall() ? cell + cell / 2 : cell / 2, 1);
  const auto line = [&r] {
    auto *row = create_row(r.card);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, gap(), 0);
    return row;
  };

  auto *head = line();
  lv_obj_set_height(head, scale_r(tall() ? 21 : 26));
  auto *image = lv_img_create(head);
  lv_img_set_src(image, icon);
  style_icon(image);
  fit_img(image, scale_r(tall() ? 18 : 22), scale_r(tall() ? 18 : 22));
  auto *label = lv_label_create(head);
  lv_label_set_text(label, name);
  lv_obj_set_flex_grow(label, 1);
  fit_text(label);
  r.reset = create_text_btn(head, "Reset", &FineTunePanel::_handle_btn, this);
  lv_obj_set_size(r.reset, LV_SIZE_CONTENT, LV_PCT(100));
  lv_obj_set_style_min_width(r.reset, scale_w(54), 0);
  lv_obj_set_style_pad_hor(r.reset, gap() / 2, 0);

  auto *value_row = line();
  lv_obj_set_flex_grow(value_row, 1);
  r.down = create_text_btn(value_row, LV_SYMBOL_MINUS, &FineTunePanel::_handle_btn, this);
  auto *middle = create_row(value_row);
  lv_obj_set_flex_grow(middle, 1);
  lv_obj_set_height(middle, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(middle, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(middle, 0, 0);
  lv_obj_set_style_text_align(middle, LV_TEXT_ALIGN_CENTER, 0);
  r.value = lv_label_create(middle);
  lv_label_set_text(r.value, initial);
  lv_obj_set_style_text_font(r.value, scale_font(18), 0);
  lv_obj_set_width(r.value, LV_PCT(100));
  fit_text(r.value);
  r.up = create_text_btn(value_row, LV_SYMBOL_PLUS, &FineTunePanel::_handle_btn, this);
  for (lv_obj_t *btn : {r.down, r.up}) {
    lv_obj_set_size(btn, scale_w(54), LV_PCT(100));
    lv_obj_set_style_text_font(lv_obj_get_child(btn, 0), scale_font(18), 0);
    paint(btn, theme_primary());
  }
}

void FineTunePanel::foreground() {
  for (Row *r : {&pa, &speed, &flow}) {
    r->waiting = 0;  // an answer can be lost with the connection
  }
  update_values(State::get_instance()->get_data("/printer_state"_json_pointer));
  open_page(panel_cont);
}

void FineTunePanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  if (!lv_obj_has_flag(panel_cont, LV_OBJ_FLAG_HIDDEN)) {  // it opens with all of them
    update_values(changed_status(j));
  }
}

void FineTunePanel::new_print() {
  z_steps.clear();
}

// the same four fields whether they come from the full state or an update
void FineTunePanel::update_values(const json &state) {
  const std::string extruder = active_extruder();
  if (state.contains("/gcode_move/homing_origin"_json_pointer) || state.contains("/toolhead/extruder"_json_pointer)) {
    show_z();
  }
  json v = state.value(json::json_pointer("/" + extruder + "/pressure_advance"), json());
  if (v.is_null() && state.contains("/toolhead/extruder"_json_pointer)) {
    v = printer_value("/" + extruder + "/pressure_advance");  // another head took over
  }
  const auto update = [this](Row &r, const json &value, double scale) {
    if (value.is_number() && r.waiting == 0) {
      r.target = value.get<double>() * scale;
      show_value(r, r.target);
    }
  };
  update(pa, v, 1);
  update(speed, state.value("/gcode_move/speed_factor"_json_pointer, json()), 100);
  update(flow, state.value("/gcode_move/extrude_factor"_json_pointer, json()), 100);
}

// a label is only rewritten (and redrawn) when its text actually changes
void FineTunePanel::show(Row &r, const std::string &text, bool changed, const std::string &note) {
  set_label_if_changed(r.value, text.c_str());
  if (changed == lv_obj_has_state(r.reset, LV_STATE_DISABLED)) {
    if (changed) {
      lv_obj_clear_state(r.reset, LV_STATE_DISABLED);
    } else {
      lv_obj_add_state(r.reset, LV_STATE_DISABLED);
    }
    // half way to the text colour: the accent alone is hard to read on a card
    lv_obj_set_style_text_color(r.value, changed ? lv_color_mix(theme_primary(), col(TEXT), LV_OPA_60) : col(TEXT), 0);
  }
  if (r.note != NULL) {
    set_label_if_changed(r.note, note.c_str());
    if (note.empty()) {
      lv_obj_add_flag(r.note, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_clear_flag(r.note, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

void FineTunePanel::show_value(Row &r, double value) {
  if (&r == &pa) {
    const double normal = default_pa();
    const bool changed = std::abs(value - normal) > 0.00005;
    show(r, fmt_offset(value, "s"), changed, changed ? fmt::format(I18n::tr("Default: {}"), normal) : "");
  } else {
    show(r, fmt_pct(value), std::lround(value) != 100);
  }
}

void FineTunePanel::show_z() {
  if (is_creator5()) {
    const int steps = z_steps[active_extruder()];
    show(z, steps == 0 ? "0 mm" : fmt::format("{:+.2f} mm", steps / 1000.0), steps != 0, steps != 0 ? I18n::tr("Saved") : "");
    return;
  }
  const json offset = printer_value("/gcode_move/homing_origin/2");
  if (offset.is_number()) {
    show(z, fmt_offset(offset.get<double>(), "mm"), offset != 0);
  }
}

void FineTunePanel::run(const std::string &gcode, std::function<void(bool)> answered) {
  ws.send_jsonrpc("printer.gcode.script", {{"script", gcode}}, [this, answered](json &d) {
    std::lock_guard<std::mutex> lock(lv_lock);
    answered(!d.contains("error"));
  });
}

void FineTunePanel::send(Row &r, double target, const std::string &gcode) {
  r.target = target;
  r.waiting++;
  show_value(r, target);
  run(gcode, [this, &r](bool done) {
    r.waiting = std::max(0, r.waiting - 1);
    if (r.waiting == 0 && !done) {
      update_values(State::get_instance()->get_data("/printer_state"_json_pointer));
    }
  });
}

void FineTunePanel::handle_selector(lv_event_t *e) {
  lv_obj_t *selector = lv_event_get_target(e);
  uint32_t idx = lv_btnmatrix_get_selected_btn(selector);
  for (Selector *s : {&step_selector, &multiplier_selector}) {
    if (selector == s->get_selector()) {
      s->set_selected_idx(idx);
    }
  }
}

void FineTunePanel::handle_btn(lv_obj_t *btn) {
  const std::string step = lv_btnmatrix_get_btn_text(step_selector.get_selector(), step_selector.get_selected_idx());
  const int percent = std::stoi(lv_btnmatrix_get_btn_text(multiplier_selector.get_selector(),
                                                          multiplier_selector.get_selected_idx()));
  for (Row *r : {&speed, &flow}) {
    const char *command = r == &speed ? "M220" : "M221";
    if (btn == r->reset || btn == r->value) {
      if (std::lround(r->target) != 100) {
        send(*r, 100, fmt::format("{} S100", command));
      }
    } else if (btn == r->up || btn == r->down) {
      const int target = std::max(1, static_cast<int>(std::lround(r->target)) + (btn == r->up ? percent : -percent));
      send(*r, target, fmt::format("{} S{}", command, target));
    }
  }

  if (btn == pa.reset) {
    send(pa, default_pa(), fmt::format("SET_PRESSURE_ADVANCE ADVANCE={}", default_pa()));
  } else if (btn == pa.up || btn == pa.down) {
    const double target = std::max(0.0, pa.target + (btn == pa.up ? std::stod(step) : -std::stod(step)));
    send(pa, target, fmt::format("SET_PRESSURE_ADVANCE ADVANCE={:.5g}", target));
  }

  if (btn != z.reset && btn != z.up && btn != z.down) {
    return;
  }
  if (!is_creator5()) {
    ws.gcode_script(btn == z.reset ? "SET_GCODE_OFFSET Z=0 MOVE=1"
                                   : fmt::format("SET_GCODE_OFFSET Z_ADJUST={}{} MOVE=1", btn == z.up ? "+" : "-", step));
    return;
  }
  // Never to zero: that is millimetres into the bed. Its own steps back instead.
  const int thousandths = static_cast<int>(std::lround(std::stod(step) * 1000));
  const int change = btn == z.reset ? -z_steps[active_extruder()] : btn == z.up ? thousandths : -thousandths;
  const std::string extruder = active_extruder();
  z_steps[extruder] += change;  // now: another tap on Reset must not take it back twice
  show_z();
  run(fmt::format("SET_GCODE_OFFSET Z_ADJUST={:+.3f} MOVE=1", change / 1000.0), [this, extruder, change](bool done) {
    if (!done) {
      z_steps[extruder] -= change;
      show_z();
    }
  });
}
