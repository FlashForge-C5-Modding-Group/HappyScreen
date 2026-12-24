#include "finetune_panel.h"
#include "state.h"
#include "logger.h"
#include "config.h"
#include "icons.h"
#include "theme.h"

#include <algorithm>


using namespace Theme;

namespace {

// "{:.5}" can come out in exponent form for a tiny offset; show that as zero
std::string fmt_offset(double v, const char *unit) {
  std::string s = fmt::format("{:.5} {}", v, unit);
  return s.find_first_of("eE") == std::string::npos ? s : fmt::format("0.0 {}", unit);
}

std::string fmt_pct(double factor) {
  return fmt::format("{}%", static_cast<int>(factor * 100));
}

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
  make_card(pa, 3, Icons::PA_PLUS_IMG, "Pressure adv.", "0.0 mm/s");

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
  lv_obj_set_size(r.reset, scale_w(54), LV_PCT(100));
  lv_obj_set_style_pad_hor(r.reset, 0, 0);

  auto *value_row = line();
  lv_obj_set_flex_grow(value_row, 1);
  r.down = create_text_btn(value_row, LV_SYMBOL_MINUS, &FineTunePanel::_handle_btn, this);
  r.value = lv_label_create(value_row);
  lv_label_set_text(r.value, initial);
  lv_obj_set_style_text_font(r.value, scale_font(18), 0);
  lv_obj_set_style_text_align(r.value, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_flex_grow(r.value, 1);
  fit_text(r.value);
  r.up = create_text_btn(value_row, LV_SYMBOL_PLUS, &FineTunePanel::_handle_btn, this);
  for (lv_obj_t *btn : {r.down, r.up}) {
    lv_obj_set_size(btn, scale_w(54), LV_PCT(100));
    lv_obj_set_style_text_font(lv_obj_get_child(btn, 0), scale_font(18), 0);
    paint(btn, theme_primary());
  }
}

void FineTunePanel::foreground() {
  update_values(State::get_instance()->get_data("/printer_state"_json_pointer));
  open_page(panel_cont);
}

void FineTunePanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  update_values(j["/params/0"_json_pointer]);
}

// the same four fields whether they come from the full state or an update;
// a label is only rewritten (and redrawn) when its text actually changes
void FineTunePanel::update_values(const json &state) {
  auto set = [](lv_obj_t *label, const json &v, std::string (*fmt)(double)) {
    if (v.is_null()) {
      return;
    }
    const std::string s = fmt(v.template get<double>());
    if (s != lv_label_get_text(label)) {
      lv_label_set_text(label, s.c_str());
    }
  };
  set(z.value, state.value("/gcode_move/homing_origin/2"_json_pointer, json()),
      [](double v) { return fmt_offset(v, "mm"); });
  set(pa.value, state.value("/extruder/pressure_advance"_json_pointer, json()),
      [](double v) { return fmt_offset(v, "mm/s"); });
  set(speed.value, state.value("/gcode_move/speed_factor"_json_pointer, json()), fmt_pct);
  set(flow.value, state.value("/gcode_move/extrude_factor"_json_pointer, json()), fmt_pct);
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
  State *state = State::get_instance();
  const char *step = lv_btnmatrix_get_btn_text(step_selector.get_selector(), step_selector.get_selected_idx());
  const char *mult = lv_btnmatrix_get_btn_text(multiplier_selector.get_selector(),
                                               multiplier_selector.get_selected_idx());

  if (btn == z.reset) {
    ws.gcode_script("SET_GCODE_OFFSET Z=0 MOVE=1");
  } else if (btn == z.up || btn == z.down) {
    ws.gcode_script(fmt::format("SET_GCODE_OFFSET Z_ADJUST={}{} MOVE=1", btn == z.up ? "+" : "-", step));

  } else if (btn == pa.reset) {
    auto v = state->get_data("/printer_state/configfile/settings/extruder/pressure_advance"_json_pointer);
    if (!v.is_null()) {
      ws.gcode_script(fmt::format("SET_PRESSURE_ADVANCE ADVANCE={}", v.template get<double>()));
    }
  } else if (btn == pa.up || btn == pa.down) {
    auto cur = state->get_data("/printer_state/extruder/pressure_advance"_json_pointer);
    if (!cur.is_null()) {
      const double d = btn == pa.up ? std::stod(step) : -std::stod(step);
      ws.gcode_script(fmt::format("SET_PRESSURE_ADVANCE ADVANCE={}", std::max(0.0, cur.template get<double>() + d)));
    }

  } else if (btn == speed.reset) {
    ws.gcode_script("M220 S100");
  } else if (btn == speed.up || btn == speed.down) {
    auto cur = state->get_data("/printer_state/gcode_move/speed_factor"_json_pointer);
    if (!cur.is_null()) {
      const int d = btn == speed.up ? std::stoi(mult) : -std::stoi(mult);
      ws.gcode_script(fmt::format("M220 S{}", std::max(1, static_cast<int>(cur.template get<double>() * 100) + d)));
    }

  } else if (btn == flow.reset) {
    ws.gcode_script("M221 S100");
  } else if (btn == flow.up || btn == flow.down) {
    auto cur = state->get_data("/printer_state/gcode_move/extrude_factor"_json_pointer);
    if (!cur.is_null()) {
      const int d = btn == flow.up ? std::stoi(mult) : -std::stoi(mult);
      ws.gcode_script(fmt::format("M221 S{}", std::max(1, static_cast<int>(cur.template get<double>() * 100) + d)));
    }
  }
}
