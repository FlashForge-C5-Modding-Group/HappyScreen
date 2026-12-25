#include "sensor_container.h"
#include "i18n.h"
#include "logger.h"
#include "preheat_popout.h"
#include "state.h"
#include "theme.h"
#include "utils.h"
#include <cctype>
#include <string>

using namespace Theme;

std::string heat_eta_text(const HeatEta &eta) {
  const int minutes = eta.minutes();
  return minutes == 0 ? "" : minutes == 1 ? I18n::tr("<1 min") : fmt::format(I18n::tr("~{} min"), minutes);
}

SensorContainer::SensorContainer(KWebSocketClient &c,
				 lv_obj_t *parent,
				 const void *img,
				 const char *text,
				 lv_color_t color,
				 bool can_edit,
				 bool show_target,
				 Numpad &np,
				 std::string name,
				 lv_obj_t *chart_chart,
				 lv_chart_series_t *chart_series)
  : ws(c)
  , sensor_cont(lv_obj_create(parent))
  , mark(lv_obj_create(sensor_cont))
  , sensor_img(lv_img_create(sensor_cont))
  , sensor_label(lv_label_create(sensor_cont))
  , value_label(lv_label_create(sensor_cont))
  , value(0)
  , divider_label(lv_label_create(sensor_cont))
  , target_label(lv_label_create(sensor_cont))
  , target(-1)
  , numpad(np)
  , id(name)
  , chart(chart_chart)
  , series(chart_series)
  , last_updated_ts(std::time(nullptr))
{
    // A row card laid out with flex instead of seven hand-tuned offsets from
    // the right edge: the name takes the slack, so the row fills whatever
    // width it is given at any resolution and nothing collides.
    lv_obj_clear_flag(sensor_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_style(sensor_cont, &styles().row_card, 0);
    lv_obj_set_width(sensor_cont, LV_PCT(100));
    // one line tall unless the panel says otherwise (the home column stretches
    // its rows to share the space above the chart)
    lv_obj_set_height(sensor_cont, scale_r(34));
    lv_obj_set_flex_flow(sensor_cont, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sensor_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(sensor_cont, gap(), 0);
    // half the card gap top and bottom: a 30px row has no room for a full one
    const lv_coord_t pad_v = gap() / 2;
    lv_obj_set_style_pad_ver(sensor_cont, pad_v, 0);

    // The sensor's colour, which is also its trace on the graph.
    lv_obj_add_style(mark, &styles().row, 0);
    lv_obj_set_size(mark, scale_r(3), scale_r(12));
    lv_obj_set_style_radius(mark, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(mark, color, 0);
    lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
    lv_obj_clear_flag(mark, LV_OBJ_FLAG_CLICKABLE);

    // The icon is drawn at a shade under three fifths of the bitmap, the size
    // these rows have always shown, and it stays there: fitting it to the row
    // instead leaves it at whatever height the row happened to have when it was
    // first laid out, which is the minimum, not the height it ends up with.
    lv_img_set_src(sensor_img, img);
    style_icon(sensor_img);
    fit_img(sensor_img, 0, 0, 150);

    lv_label_set_text(sensor_label, text);
    lv_obj_set_flex_grow(sensor_label, 1);
    Theme::fit_text(sensor_label);  // the values keep their room

    lv_label_set_text(value_label, "--");
    lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_RIGHT, 0);

    lv_label_set_text(divider_label, "/");

    if (show_target || can_edit) {
      lv_label_set_text(target_label, "0");
      lv_obj_set_style_text_align(target_label, LV_TEXT_ALIGN_CENTER, 0);
    } else {
      lv_obj_add_flag(target_label, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(divider_label, LV_OBJ_FLAG_HIDDEN);
    }

    if (can_edit) {
      // The editable target is outlined rather than filled, the way it always
      // has been: a thin box round the number says "you can change this"
      // without turning a temperature readout into a button.
      lv_obj_set_style_radius(target_label, radius_md(), 0);
      lv_obj_set_style_border_width(target_label, scale_r(2), 0);
      lv_obj_set_style_border_color(target_label, col(DISABLED), 0);
      // accent while the numpad is open for this row
      lv_obj_set_style_border_color(target_label, theme_primary(), LV_STATE_CHECKED);
      lv_obj_set_style_pad_hor(target_label, gap(), 0);
      lv_obj_set_style_pad_ver(target_label, gap() / 3, 0);
      lv_obj_set_style_min_width(target_label, scale_w(36), 0);

      LOG_DEBUG("sensor cb registered name {}", id);
      lv_obj_add_event_cb(sensor_cont, &SensorContainer::_handle_edit, LV_EVENT_CLICKED, this);
      lv_obj_add_style(sensor_cont, &styles().card_pressed, LV_STATE_PRESSED);
    } 
}

SensorContainer::~SensorContainer() {
  if (sensor_cont != NULL) {
    LOG_DEBUG("deleting sensor {}", id);
    numpad.release_if_target(highlight());
    lv_obj_del(sensor_cont);
    sensor_cont = NULL;
  }

  if (series != NULL && chart != NULL) {
    lv_chart_remove_series(chart, series);
    series = NULL;
  }
}

lv_obj_t *SensorContainer::get_sensor() {
  return sensor_cont;
}

// an ember of the colour of a heater that is on
static lv_style_t *cooling_style() {
  static lv_style_t style = [] {
    lv_style_t ember;
    lv_style_init(&ember);
    paint(&ember, lv_color_mix(heat_colour(), col(SURFACE), LV_OPA_40));
    return ember;
  }();
  return &style;
}

void SensorContainer::card(bool upright) {
  is_card = true;
  lv_obj_add_style(sensor_cont, &styles().heat, LV_STATE_USER_1);
  lv_obj_add_style(sensor_cont, cooling_style(), LV_STATE_USER_2);
  lv_obj_set_flex_flow(sensor_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(sensor_cont, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_ver(sensor_cont, scale_r(2), 0);
  lv_obj_set_style_pad_row(sensor_cont, 0, 0);
  // the outline takes no room, so the numbers stay put when it appears
  lv_obj_set_style_outline_color(sensor_cont, col(TEXT), LV_STATE_CHECKED);
  lv_obj_set_style_outline_width(sensor_cont, scale_r(1), LV_STATE_CHECKED);
  lv_obj_set_style_outline_pad(sensor_cont, 0, LV_STATE_CHECKED);

  const auto line = [this] {
    auto *row = create_row(sensor_cont);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);  // taps reach the card
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
  };
  auto *head = line();
  auto *temps = line();

  if (series == NULL) {
    lv_obj_add_flag(mark, LV_OBJ_FLAG_HIDDEN);  // no trace for it to name
  }
  lv_obj_set_parent(mark, head);
  lv_obj_set_parent(sensor_label, head);
  // LONG_DOT only shortens text that runs past the label's height
  lv_obj_set_height(sensor_label, lv_font_get_line_height(lv_obj_get_style_text_font(sensor_label, 0)));
  time_left_label = lv_label_create(head);
  lv_label_set_text(time_left_label, "");
  lv_obj_add_flag(sensor_img, LV_OBJ_FLAG_HIDDEN);
  // a card has no divider; its label says that the heater is cooling
  lv_obj_add_flag(divider_label, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(divider_label, "Cooling");
  lv_obj_set_style_text_font(divider_label, scale_font(12), 0);
  if (upright) {
    lv_obj_add_flag(divider_label, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_width(divider_label, LV_PCT(100));
    fit_text(divider_label);
    lv_obj_align(divider_label, LV_ALIGN_TOP_LEFT, 0, scale_r(16));
  }

  lv_obj_set_parent(value_label, temps);
  lv_obj_set_style_text_font(value_label, figure_font(), 0);
  lv_obj_set_flex_grow(value_label, 1);  // the target stays at the right edge
  lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_LEFT, 0);
  fit_text(value_label);
  if (!upright) {
    lv_obj_set_parent(divider_label, temps);  // where the target is while it has one
  }
  lv_obj_set_parent(target_label, temps);
  lv_obj_set_style_border_width(target_label, 0, 0);
  lv_obj_set_style_pad_all(target_label, 0, 0);
  lv_obj_set_style_min_width(target_label, 0, 0);
  lv_obj_add_flag(target_label, LV_OBJ_FLAG_HIDDEN);  // until there is a target
}

void SensorContainer::set_enabled(bool enabled) {
  if (enabled) {
    lv_obj_clear_state(sensor_cont, LV_STATE_DISABLED);
  }
  else {
    lv_obj_add_state(sensor_cont, LV_STATE_DISABLED);
  }
}

void SensorContainer::show_cooling() {
  // only what burns a finger; a warm chamber or board is no news. It ends a
  // little lower than it starts, or a reading in between would blink.
  const bool now = is_card && target == 0 && value >= (cooling ? 47 : 50) &&
                   (id == "heater_bed" || id.rfind("extruder", 0) == 0);
  if (now == cooling) {
    return;
  }
  cooling = now;
  if (cooling) {
    lv_obj_clear_flag(divider_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_state(sensor_cont, LV_STATE_USER_2);
  } else {
    lv_obj_add_flag(divider_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_state(sensor_cont, LV_STATE_USER_2);
  }
}

void SensorContainer::update_target(int new_target) {
  if (new_target >= 0 && new_target != target) {
    target = new_target;
    if (!is_card) {
      lv_label_set_text(target_label, fmt::format("{}°", new_target).c_str());
      return;
    }
    lv_label_set_text(target_label, fmt::format("/ {}°", new_target).c_str());
    if (target > 0) {
      lv_obj_clear_flag(target_label, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_state(sensor_cont, LV_STATE_USER_1);
    } else {
      lv_obj_add_flag(target_label, LV_OBJ_FLAG_HIDDEN);
      lv_obj_clear_state(sensor_cont, LV_STATE_USER_1);
    }
    show_cooling();
    show_time_left();
  }
}

void SensorContainer::show_time_left() {
  // a fan's target cools, and a plain sensor has none
  if (time_left_label == nullptr || target < 0 || id.rfind("temperature_fan", 0) == 0) {
    return;
  }
  eta.update(value, target, lv_tick_get());
  set_label_if_changed(time_left_label, heat_eta_text(eta).c_str());
}

void SensorContainer::update_value(int new_value) {
  if (value != new_value) {
    value = new_value;
    lv_label_set_text(value_label, fmt::format("{}°", new_value).c_str());
    show_cooling();
    show_time_left();
  }
}

void SensorContainer::set_id(const std::string &name, const char *text) {
  id = name;
  lv_label_set_text(sensor_label, text);
  // the next readings belong to the new object, show them whatever they are
  value = -1;
  target = -1;
  eta = HeatEta();
}

void SensorContainer::update_series(int v) {
  if (series != NULL && chart != NULL) {
    auto delta = std::time(nullptr) - last_updated_ts;
    if (delta > 3) {
      // The first reading fills the whole history. lv_chart's dense-points
      // mode seeds its running min/max from the point before the first real
      // one, and an unset point there drew every trace as a spike from the top.
      if (!series_seeded) {
        lv_chart_set_all_value(chart, series, v);
        series_seeded = true;
      }
      lv_chart_set_next_value(chart, series, v);
      last_updated_ts = std::time(nullptr);
    }
  }
}

// The materials' temperatures for this heater, and off while it is on. Not
// during a print, where a wrong tap would cost it.
std::vector<std::pair<std::string, int>> SensorContainer::pad_presets(double max_temp) const {
  std::vector<std::pair<std::string, int>> out;
  const json &state = State::get_instance()->get_data("/printer_state/print_stats/state"_json_pointer);
  if (state == "printing" || state == "paused") {
    return out;
  }
  const bool nozzle = id.rfind("extruder", 0) == 0;
  if (nozzle || id == "heater_bed") {
    for (const auto &preset : preheat_presets()) {
      const int temperature = nozzle ? preset.nozzle : preset.bed;
      if (temperature > 0 && temperature <= max_temp && out.size() < 5) {
        out.push_back({fmt::format("{} {}°", preset.name, temperature), temperature});
      }
    }
  }
  if (target > 0) {
    out.push_back({I18n::tr("Off"), 0});
  }
  return out;
}

void SensorContainer::handle_edit(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
    LOG_TRACE("sensor callback this {}, {}, {}", id, fmt::ptr(this), fmt::ptr(&numpad));
    // klipper refuses a target outside the configured range
    auto &settings = State::get_instance()->get_data("/printer_state/configfile/settings"_json_pointer);
    double min_temp = std::numeric_limits<double>::lowest();
    double max_temp = std::numeric_limits<double>::max();
    // configfile settings key sections in lower case, the object name keeps its case
    std::string section;
    for (char c : id) {
      section.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (settings.contains(section)) {
      min_temp = settings[section].value("min_temp", min_temp);
      max_temp = settings[section].value("max_temp", max_temp);
    }
    numpad.set_callback([this](double v) {
      std::string heater_name = KUtils::get_obj_name(id);
      if (id.find("temperature_fan") != std::string::npos) {
        ws.gcode_script(fmt::format("SET_TEMPERATURE_FAN_TARGET TEMPERATURE_FAN={} TARGET={}", heater_name, v));
      } else {
        ws.gcode_script(fmt::format("SET_HEATER_TEMPERATURE HEATER={} TARGET={}", heater_name, v));
      }
    }, min_temp, max_temp);
    numpad.set_presets(pad_presets(max_temp));
    numpad.set_highlight_target(highlight());
    numpad.foreground_reset();
  }
}
