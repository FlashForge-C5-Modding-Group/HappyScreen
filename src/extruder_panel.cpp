#include "extruder_panel.h"
#include "state.h"
#include "config.h"
#include "i18n.h"
#include "logger.h"
#include "mmu_panel.h"
#include "mmu_tools.h"
#include "preheat_popout.h"
#include "sensor_container.h"
#include "icons.h"
#include "theme.h"
#include "utils.h"

using namespace Theme;

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>

namespace {

std::string trim_copy(std::string s) {
  auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
  s.erase(s.begin(), std::find_if(s.begin(), s.end(), [&](unsigned char c) { return !is_ws(c); }));
  s.erase(std::find_if(s.rbegin(), s.rend(), [&](unsigned char c) { return !is_ws(c); }).base(), s.end());
  return s;
}

std::vector<std::string> parse_selector_options(const std::string &csv) {
  std::vector<std::string> options;
  size_t start = 0;
  while (start <= csv.size()) {
    size_t end = csv.find(',', start);
    std::string token = trim_copy(csv.substr(start, end == std::string::npos ? std::string::npos : end - start));
    if (!token.empty()) {
      options.push_back(token);
    }
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  return options;
}

std::vector<std::string> load_selector_options(const std::string &config_key, size_t max_options) {
  Config *conf = Config::get_instance();
  auto options = parse_selector_options(conf->get<std::string>(config_key));
  if (options.size() > max_options) {
    LOG_INFO("{} has {} values; truncating to {}", config_key, options.size(), max_options);
    options.resize(max_options);
  }
  return options;
}

std::vector<const char*> build_selector_map(std::vector<std::string> &options) {
  std::vector<const char*> map;
  map.reserve(options.size() + 1);
  for (auto &option : options) {
    map.push_back(option.c_str());
  }
  map.push_back("");
  return map;
}

std::string read_config_value_as_string(const std::string &config_key) {
  Config *conf = Config::get_instance();
  std::string configured_value = trim_copy(conf->get<std::string>(config_key));
  if (!configured_value.empty()) {
    return configured_value;
  }

  int configured_int = conf->get<int>(config_key, std::numeric_limits<int>::min());
  if (configured_int != std::numeric_limits<int>::min()) {
    return std::to_string(configured_int);
  }

  return "";
}

uint32_t resolve_default_idx(const std::string &config_key,
                             const std::vector<std::string> &options) {
  std::string configured_value = read_config_value_as_string(config_key);
  if (!configured_value.empty()) {
    auto it = std::find(options.begin(), options.end(), configured_value);
    if (it != options.end()) {
      return static_cast<uint32_t>(std::distance(options.begin(), it));
    }
  }

  if (options.empty()) {
    return std::numeric_limits<uint32_t>::max();
  }

  return 0;
}

} // namespace

// a preset button's, beside the presets' own numbers
static constexpr intptr_t CUSTOM_TEMP = -2;

ExtruderPanel::ExtruderPanel(KWebSocketClient &websocket_client,
			     std::mutex &lock)
  : NotifyConsumer(lock)
  , ws(websocket_client)
  , panel_cont(create_screen(NULL))
  , temp_options(load_selector_options("/ui/extruder_temp_presets", 8))
  , temp_option_map(build_selector_map(temp_options))
  , temp_default_idx(resolve_default_idx("/ui/extruder_temp_default", temp_options))
  , length_options(load_selector_options("/ui/extruder_length_presets", 8))
  , length_option_map(build_selector_map(length_options))
  , length_default_idx(resolve_default_idx("/ui/extruder_length_default", length_options))
  , speed_options(load_selector_options("/ui/extruder_speed_presets", 8))
  , speed_option_map(build_selector_map(speed_options))
  , speed_default_idx(resolve_default_idx("/ui/extruder_speed_default", speed_options))
  , back_btn(panel_cont, Icons::BACK, "Extruder", &ExtruderPanel::_handle_callback, this)
  , body(create_row(panel_cont))
  , heads(create_row(body))
  , heat_card(lv_obj_create(body))
  , ring(lv_arc_create(heat_card))
  , temp_label(lv_label_create(heat_card))
  , target_label(lv_label_create(heat_card))
  , material_label(lv_label_create(heat_card))
  , presets(create_row(heat_card))
  , actions(create_row(body))
  , load_btn(actions, Icons::LOAD_FILAMENT_IMG, "Load", &ExtruderPanel::_handle_callback, this)
  , unload_btn(actions, Icons::UNLOAD_FILAMENT_IMG, "Unload", &ExtruderPanel::_handle_callback, this)
  , move_card(lv_obj_create(body))
  , length_selector(move_card, "Length (mm)", length_option_map, length_default_idx, &ExtruderPanel::_handle_callback, this)
  , speed_selector(move_card, "Speed (mm/s)", speed_option_map, speed_default_idx, &ExtruderPanel::_handle_callback, this)
  , move_row(create_row(move_card))
  , retract_btn(create_text_btn(move_row, "Retract", &ExtruderPanel::_handle_callback, this))
  , extrude_btn(create_text_btn(move_row, "Extrude", &ExtruderPanel::_handle_callback, this))
  , heat_btn(create_text_btn(move_row, "", &ExtruderPanel::_handle_callback, this))
  , temp_idx(temp_default_idx)
{
  close_page(panel_cont);
  back_btn.use_header("Extruder");
  style_subpage(panel_cont, body);

  // heads over: the heat at the left, loading and moving filament at the right
  static int32_t cols[] = {LV_GRID_FR(4), LV_GRID_FR(6), LV_GRID_TEMPLATE_LAST};
  static int32_t rows[] = {LV_GRID_CONTENT, LV_GRID_FR(2), LV_GRID_FR(5), LV_GRID_TEMPLATE_LAST};
  // or all of it in one column
  static int32_t one_col[] = {LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static int32_t tall_rows[] = {LV_GRID_CONTENT, LV_GRID_FR(6), LV_GRID_FR(2), LV_GRID_FR(5), LV_GRID_TEMPLATE_LAST};
  if (tall()) {
    lv_obj_set_grid_dsc_array(body, one_col, tall_rows);
    int row = 0;
    for (lv_obj_t *part : {heads, heat_card, actions, move_card}) {
      lv_obj_set_grid_cell(part, LV_GRID_ALIGN_STRETCH, 0, 1, part == heads ? LV_GRID_ALIGN_START : LV_GRID_ALIGN_STRETCH,
                           row++, 1);
    }
  } else {
    lv_obj_set_grid_dsc_array(body, cols, rows);
    lv_obj_set_grid_cell(heads, LV_GRID_ALIGN_STRETCH, 0, 2, LV_GRID_ALIGN_START, 0, 1);
    lv_obj_set_grid_cell(heat_card, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 1, 2);
    lv_obj_set_grid_cell(actions, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 1, 1);
    lv_obj_set_grid_cell(move_card, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 2, 1);
  }
  lv_obj_set_height(heads, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(heads, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_hidden(heads, true);

  for (lv_obj_t *card : {heat_card, move_card}) {
    lv_obj_add_style(card, &styles().row_card, 0);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_style_pad_all(card, gap(), 0);
  }

  // The ring fills towards the head's maximum; under it the presets, four a
  // row, with Off.
  lv_obj_set_clickable(ring, false);
  lv_obj_remove_style(ring, NULL, LV_PART_KNOB);
  lv_arc_set_rotation(ring, 135);
  lv_arc_set_bg_angles(ring, 0, 270);
  lv_arc_set_range(ring, 0, 300);
  lv_arc_set_value(ring, 0);
  for (const auto part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
    lv_obj_set_style_arc_width(ring, scale_r(9), part);
    lv_obj_set_style_arc_rounded(ring, true, part);
  }
  lv_obj_set_style_arc_color(ring, col(BG), LV_PART_MAIN);
  lv_label_set_text(temp_label, "");
  lv_obj_set_style_text_font(temp_label, figure_font(), 0);
  lv_label_set_text(target_label, "");
  lv_obj_add_style(target_label, &styles().dim_label, 0);
  lv_label_set_text(material_label, "");
  lv_obj_set_style_radius(material_label, radius_sm(), 0);
  lv_obj_set_style_pad_hor(material_label, gap(), 0);
  lv_obj_set_style_pad_ver(material_label, scale_r(1), 0);
  lv_obj_set_style_max_width(material_label, LV_PCT(60), 0);
  lv_label_set_long_mode(material_label, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(material_label, lv_font_get_line_height(lv_obj_get_style_text_font(material_label, LV_PART_MAIN)) + 2 * scale_r(1));
  lv_obj_set_hidden(material_label, true);
  lv_obj_set_width(presets, LV_PCT(100));
  lv_obj_set_flex_flow(presets, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_all(presets, 0, 0);
  lv_obj_set_style_pad_gap(presets, gap() / 2, 0);
  const auto add_preset = [this](const char *text, intptr_t index) {
    auto *button = create_text_btn(presets, text, [](lv_event_t *e) {
      auto *self = static_cast<ExtruderPanel *>(lv_event_get_user_data(e));
      const auto index = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      if (index == CUSTOM_TEMP) {
        self->ask_temperature();
        return;
      }
      if (index >= 0) {
        self->temp_idx = static_cast<uint32_t>(index);
      }
      self->ws.gcode_script(fmt::format("SET_HEATER_TEMPERATURE HEATER={} TARGET={}", self->active_extruder,
                                        index < 0 ? "0" : self->chosen_temp()));
      self->show_heat();
    }, this);
    lv_obj_set_user_data(button, reinterpret_cast<void *>(index));
    lv_obj_set_style_pad_hor(button, 0, 0);
    paint(button, heat_colour(), LV_STATE_CHECKED);
    lv_obj_set_size(button, tall() ? LV_PCT(24) : LV_PCT(23), scale_r(28));
  };
  for (size_t i = 0; i < temp_options.size(); i++) {
    add_preset(temp_options[i].c_str(), static_cast<intptr_t>(i));
  }
  add_preset("Custom", CUSTOM_TEMP);
  add_preset("Off", -1);
  lv_obj_set_height(presets, LV_SIZE_CONTENT);
  lv_obj_align(presets, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_event_cb(heat_card, [](lv_event_t *e) {
    auto *self = static_cast<ExtruderPanel *>(lv_event_get_user_data(e));
    const int32_t room = lv_obj_get_content_height(self->heat_card) - lv_obj_get_height(self->presets) - gap();
    const int32_t size = std::max<int32_t>(scale_r(60), std::min(room, lv_obj_get_content_width(self->heat_card)));
    lv_obj_set_size(self->ring, size, size);
    lv_obj_align(self->ring, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_align(self->temp_label, LV_ALIGN_TOP_MID, 0, size / 2 - lv_font_get_line_height(figure_font()) * 2 / 3);
    lv_obj_align(self->target_label, LV_ALIGN_TOP_MID, 0, size / 2 + lv_font_get_line_height(figure_font()) / 3);
    // in the ring's opening
    lv_obj_align(self->material_label, LV_ALIGN_TOP_MID, 0, size * 9 / 10 - lv_obj_get_style_height(self->material_label, LV_PART_MAIN) / 2);
  }, LV_EVENT_SIZE_CHANGED, this);

  lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
  for (ButtonContainer *b : {&load_btn, &unload_btn}) {
    b->use_plain();
    lv_obj_set_size(b->get_container(), 0, LV_PCT(100));
    lv_obj_set_flex_grow(b->get_container(), 1);
  }
  load_btn.tint(col(SUCCESS));
  unload_btn.tint(theme_primary());

  lv_obj_set_flex_flow(move_card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(move_card, 0, 0);
  for (Selector *selector : {&length_selector, &speed_selector}) {
    lv_obj_set_width(selector->get_container(), LV_PCT(100));
    lv_obj_set_flex_grow(selector->get_container(), 1);
    lv_obj_set_style_bg_opa(selector->get_container(), LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(selector->get_container(), 0, 0);
    lv_obj_set_style_pad_all(selector->get_container(), 0, 0);
    lv_obj_set_style_min_height(selector->get_selector(), 0, 0);
  }
  lv_obj_set_size(move_row, LV_PCT(100), scale_r(38));
  lv_obj_set_flex_flow(move_row, LV_FLEX_FLOW_ROW);
  for (lv_obj_t *button : {retract_btn, extrude_btn}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }
  paint(extrude_btn, heat_colour());
  lv_obj_set_size(heat_btn, LV_PCT(100), LV_PCT(100));
  paint(heat_btn, heat_colour());
  lv_obj_set_style_bg_opa(heat_btn, LV_OPA_TRANSP, LV_STATE_USER_1);  // it is heating: only the text
  lv_obj_set_flex_flow(heat_btn, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(heat_btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(heat_btn, 0, 0);
  lv_obj_set_style_pad_ver(heat_btn, 0, 0);
  auto *why = lv_label_create(heat_btn);
  lv_label_set_text(why, "Too cold to move filament");
  lv_obj_set_style_text_font(why, scale_font(11), 0);
  lv_obj_set_style_text_opa(why, LV_OPA_80, 0);
  lv_obj_set_hidden(heat_btn, true);
  show_heat();

  ws.register_notify_update(this);
}

ExtruderPanel::~ExtruderPanel() {
  numpad.reset();
  if (panel_cont != NULL) {
    lv_obj_delete(panel_cont);
    panel_cont = NULL;
  }
}

void ExtruderPanel::foreground() {
  refresh_extruders();
  open_page(panel_cont);
}

void ExtruderPanel::background() {
  if (numpad) {
    numpad->background();
  }
  close_page(panel_cont);
}

double ExtruderPanel::temp_limit(const char *key, double unknown) const {
  const json &settings = State::get_instance()->get_data(
      json::json_pointer("/printer_state/configfile/settings/" + active_extruder));
  return settings.is_object() && settings.contains(key) && settings[key].is_number() ? settings[key].get<double>()
                                                                                  : unknown;
}

// Beside the ring. Klipper refuses a target outside the head's own limits.
void ExtruderPanel::ask_temperature() {
  if (!numpad) {
    numpad = std::make_unique<Numpad>(panel_cont);
  }
  numpad->set_callback([this](double value) {
    ws.gcode_script(fmt::format("SET_HEATER_TEMPERATURE HEATER={} TARGET={}", active_extruder, static_cast<int>(value)));
  }, temp_limit("min_temp", std::numeric_limits<double>::lowest()),
     temp_limit("max_temp", std::numeric_limits<double>::max()));
  numpad->cover_from(lv_obj_get_width(panel_cont) * 2 / 5);
  numpad->foreground_reset();
}

int ExtruderPanel::moving_heat() const {
  if (target >= melts) {
    return target;
  }
  int heat = std::atoi(chosen_temp());
  const MmuSlot *filament = current_filament();
  if (filament != nullptr && mmu_has_filament(*filament) && !filament->material.empty()) {
    // PETG-CF as PETG, unless it has a preset of its own
    const std::string family = mmu_material_family(filament->material);
    const std::string plain = family.substr(0, family.find('-'));
    bool matched = false;
    for (const auto &preset : preheat_presets()) {
      const std::string name = mmu_material_family(preset.name);
      if (name == family) {
        heat = preset.nozzle;
        break;
      }
      if (name == plain) {
        heat = preset.nozzle;
        matched = true;
      }
      // A shared preset like ABS/ASA is a fallback for either material.
      if (!matched && preset.name.find('/') != std::string::npos) {
        for (const auto &alias : KUtils::split(preset.name, '/')) {
          const std::string material = mmu_material_family(alias);
          if (!material.empty() && (material == family || material == plain)) {
            heat = preset.nozzle;
            matched = true;
            break;
          }
        }
      }
    }
  }
  return std::max(heat, melts);
}

// Extruding with a cold nozzle would only leave the macro waiting for it, so
// there is a button to heat it instead.
void ExtruderPanel::show_move() {
  const bool heating = target >= melts;
  const std::string now = temperature >= melts
      ? "" : fmt::format(heating ? I18n::tr("Heating to {}°") : I18n::tr("Heat to {}°"), moving_heat());
  if (now == shown_heat) {
    return;
  }
  shown_heat = now;
  for (lv_obj_t *button : {retract_btn, extrude_btn, heat_btn}) {
    if (now.empty() == (button == heat_btn)) {
      lv_obj_set_hidden(button, true);
    } else {
      lv_obj_set_hidden(button, false);
    }
  }
  if (now.empty()) {
    return;
  }
  set_btn_label(heat_btn, now.c_str());
  if (heating) {
    lv_obj_add_state(heat_btn, LV_STATE_USER_1);
    lv_obj_set_clickable(heat_btn, false);
  } else {
    lv_obj_remove_state(heat_btn, LV_STATE_USER_1);
    lv_obj_set_clickable(heat_btn, true);
  }
}

void ExtruderPanel::show_material() {
  const MmuSlot *filament = current_filament();
  const bool filled = filament != nullptr && mmu_has_filament(*filament);
  const std::string now = filament == nullptr ? "" : filled ? filament->colour + "+" + filament->material : "-";
  if (now == shown_material) {
    return;
  }
  shown_material = now;
  if (now.empty()) {
    lv_obj_set_hidden(material_label, true);
    return;
  }
  lv_color_t colour;
  const bool coloured = filled && parse_colour(filament->colour, &colour);
  if (coloured) {
    paint_exact(material_label, colour);
  }
  lv_obj_set_style_bg_opa(material_label, coloured ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_text_color(material_label, coloured ? text_on(colour) : col(TEXT_DIM), 0);
  if (filled && !filament->material.empty()) {
    (lv_label_set_text)(material_label, filament->material.c_str());
  } else {
    lv_label_set_text(material_label, filled ? "Loaded" : "Empty");
  }
  lv_obj_set_hidden(material_label, false);
}

const char *ExtruderPanel::chosen_temp() const {
  return temp_idx < temp_options.size() ? temp_options[temp_idx].c_str() : "0";
}

void ExtruderPanel::show_heat() {
  if (temperature == shown_temperature && target == shown_target) {
    return;  // setting a style draws the whole ring again, whatever its value
  }
  shown_temperature = temperature;
  shown_target = target;
  eta.update(temperature, target, lv_tick_get());
  set_label_if_changed(temp_label, fmt::format("{}°", temperature).c_str());
  // a small ring has no room for it
  const bool roomy = lv_obj_get_width(ring) >= 9 * lv_font_get_line_height(lv_obj_get_style_text_font(target_label, LV_PART_MAIN));
  const std::string left = roomy ? heat_eta_text(eta) : "";
  set_label_if_changed(target_label, target > 0
      ? fmt::format("/ {}°{}{}", target, left.empty() ? "" : "   ", left).c_str() : I18n::tr("Off"));
  lv_arc_set_value(ring, temperature);
  // orange while it heats or is still hot, blue where it can be touched
  lv_obj_set_style_arc_color(ring, target > 0 || temperature >= 50 ? heat_colour() : theme_primary(), LV_PART_INDICATOR);
  show_move();
  const bool preset = std::find(temp_options.begin(), temp_options.end(), std::to_string(target)) != temp_options.end();
  for (uint32_t i = 0; i < lv_obj_get_child_count(presets); i++) {
    auto *button = lv_obj_get_child(presets, i);
    const auto index = reinterpret_cast<intptr_t>(lv_obj_get_user_data(button));
    const bool on = target > 0 && (index == CUSTOM_TEMP ? !preset
                                                        : index >= 0 && std::to_string(target) == temp_options[index]);
    if (on) {
      lv_obj_add_state(button, LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(button, LV_STATE_CHECKED);
    }
  }
}

// "extruder" is T0, "extruderN" is TN
static int extruder_tool(const std::string &name) {
  const std::string digits = name.substr(std::string("extruder").size());
  if (digits.empty()) {
    return 0;
  }
  if (!std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
    return -1;
  }
  return std::stoi(digits);
}

void ExtruderPanel::refresh_extruders() {
  std::vector<std::string> found = State::get_instance()->get_extruders();
  std::sort(found.begin(), found.end(), [](const std::string &a, const std::string &b) {
    return extruder_tool(a) < extruder_tool(b);
  });
  extruders = found;
  build_tools();
  json &active = State::get_instance()->get_data("/printer_state/toolhead/extruder"_json_pointer);
  set_active_extruder(active.is_string() ? active.template get<std::string>() : "extruder");
}

void ExtruderPanel::set_slots(const std::vector<MmuSlot> &now) {
  slots = now;
  if (!lv_obj_is_hidden(panel_cont)) {
    build_tools();  // or when the page opens
  } else {
    tools.clear();  // they point into the old ones
  }
}

// "T4" is 4, anything else -1
static int tool_number(const std::string &map) {
  if (map.size() < 2 || map.size() > 4 || map[0] != 'T' ||
      !std::all_of(map.begin() + 1, map.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
    return -1;
  }
  return std::stoi(map.substr(1));
}

void ExtruderPanel::build_tools() {
  std::vector<std::pair<int, Tool>> found;  // by the number to sort them by
  std::vector<std::string> fed;             // heads a unit has slots for
  for (size_t i = 0; i < slots.size(); i++) {
    const MmuSlot &slot = slots[i];
    const auto head = std::find_if(extruders.begin(), extruders.end(), [&slot](const std::string &name) {
      return extruder_tool(name) == std::max(0, slot.head);
    });
    if (slot.direct || head == extruders.end()) {
      continue;
    }
    fed.push_back(*head);
    const int number = tool_number(slot.map);
    found.push_back({number < 0 ? 1000 + static_cast<int>(i) : number,
                     {number < 0 ? slot.name : slot.map, *head, static_cast<int>(i), static_cast<int>(i)}});
  }
  for (const std::string &name : extruders) {
    if (std::find(fed.begin(), fed.end(), name) != fed.end()) {
      continue;
    }
    const int number = extruder_tool(name);
    const auto own = std::find_if(slots.begin(), slots.end(),
                                  [number](const MmuSlot &slot) { return slot.direct && slot.head == number; });
    found.push_back({number, {fmt::format("T{}", number), name, -1,
                              own == slots.end() ? -1 : static_cast<int>(own - slots.begin())}});
  }
  // a slot can be mapped to the number of another head: then its own name
  for (auto &tool : found) {
    if (tool.second.slot >= 0 && std::count_if(found.begin(), found.end(), [&tool](const auto &other) {
          return other.second.label == tool.second.label;
        }) > 1) {
      tool.second.label = slots[tool.second.slot].name;
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });

  tools.clear();
  std::string now;
  for (auto &tool : found) {
    now += tool.second.label + "\n";
    tools.push_back(std::move(tool.second));
  }
  if (now != shown_tools) {
    shown_tools = now;
    lv_obj_clean(heads);
    // eight fit in a row
    const size_t rows = (tools.size() + 7) / 8;
    const size_t per_row = rows == 0 ? 1 : (tools.size() + rows - 1) / rows;
    for (size_t i = 0; i < rows * per_row; i++) {
      lv_obj_t *button;
      if (i < tools.size()) {
        button = create_text_btn(heads, tools[i].label.c_str(), [](lv_event_t *e) {
          static_cast<ExtruderPanel *>(lv_event_get_user_data(e))->select_tool(
              reinterpret_cast<size_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        }, this);
        lv_obj_set_user_data(button, reinterpret_cast<void *>(i));
        lv_obj_set_style_pad_hor(button, gap() / 2, 0);
        paint(button, theme_primary(), LV_STATE_CHECKED);
      } else {
        button = create_row(heads);  // keeps the last row's as wide as the others
      }
      lv_obj_set_size(button, 0, scale_r(rows > 1 ? 28 : 34));
      lv_obj_set_flex_grow(button, 1);
      if (i > 0 && i % per_row == 0) {
        lv_obj_set_flex_in_new_track(button, true);
      }
    }
    if (tools.size() > 1) {
      lv_obj_set_hidden(heads, false);
    } else {
      lv_obj_set_hidden(heads, true);
    }
  }
  show_tools();
}

// The one picked last, while its head is the one in use; or what that head has
// loaded.
int ExtruderPanel::current_tool() const {
  int current = -1;
  for (size_t i = 0; i < tools.size(); i++) {
    const Tool &tool = tools[i];
    if (tool.extruder != active_extruder) {
      continue;
    }
    if (tool.slot < 0 || slots[tool.slot].name == chosen_slot) {
      return static_cast<int>(i);
    }
    if (current < 0 || slots[tool.slot].tool_loaded) {
      current = static_cast<int>(i);
    }
  }
  return current;
}

const MmuSlot *ExtruderPanel::current_filament() const {
  const int current = current_tool();
  return current < 0 || tools[current].holds < 0 ? nullptr : &slots[tools[current].holds];
}

void ExtruderPanel::show_tools() {
  const int current = current_tool();
  for (size_t i = 0; i < tools.size(); i++) {
    auto *button = lv_obj_get_child(heads, i);
    if (static_cast<int>(i) == current) {
      lv_obj_add_state(button, LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(button, LV_STATE_CHECKED);
    }
    // its filament, along the bottom
    const std::string hex = tools[i].holds < 0 ? "" : slots[tools[i].holds].colour;
    const bool known = hex.size() == 6 && hex.find_first_not_of("0123456789ABCDEFabcdef") == std::string::npos;
    lv_obj_set_style_border_width(button, known ? scale_r(3) : 0, 0);
    lv_obj_set_style_border_side(button, LV_BORDER_SIDE_BOTTOM, 0);
    if (known) {
      lv_obj_set_style_border_color(button, lv_color_hex(std::stoul(hex, nullptr, 16)), 0);
    }
  }
  const int slot = current < 0 ? -1 : tools[current].slot;
  const auto allow = [](ButtonContainer &button, bool allowed) {
    if (allowed) {
      button.enable();
    } else {
      button.disable();
    }
  };
  // a head's own path has the macros, which work whatever is in it
  const auto has_macro = [](const char *name) {
    return !Config::get_instance()->get<std::string>(std::string("/default_macros/") + name).empty();
  };
  allow(load_btn, slot < 0 ? has_macro("load_filament") : can_load && can_load(slot));
  allow(unload_btn, slot < 0 ? has_macro("unload_filament") : can_unload && can_unload(slot));
  show_material();
  show_move();
}

void ExtruderPanel::select_tool(size_t index) {
  if (index >= tools.size()) {
    return;
  }
  const Tool &tool = tools[index];
  chosen_slot = tool.slot < 0 ? "" : slots[tool.slot].name;
  if (tool.slot < 0 || tool.extruder != active_extruder) {
    select_extruder(tool.extruder);
  }
  show_tools();
}

// toolhead.extruder decides, so the page follows a tool change made anywhere,
// not only from here
void ExtruderPanel::set_active_extruder(const std::string &name) {
  if (name.empty()) {
    return;
  }
  if (name != active_extruder) {
    active_extruder = name;
    eta = HeatEta();
  }
  // Klipper's default where the config has switched its limit off
  const int coldest = static_cast<int>(temp_limit("min_extrude_temp", 0));
  melts = coldest > 0 ? coldest : 170;
  const int hottest = static_cast<int>(temp_limit("max_temp", 300));
  if (hottest > 0 && hottest != lv_arc_get_max_value(ring)) {
    lv_arc_set_range(ring, 0, hottest);
  }
  show_tools();
  json &state = State::get_instance()->get_data(json::json_pointer("/printer_state/" + name));
  if (state.is_object()) {
    target = state["target"].is_number() ? state["target"].template get<int>() : 0;
    temperature = state["temperature"].is_number() ? state["temperature"].template get<int>() : 0;
  }
  show_heat();
}

void ExtruderPanel::select_extruder(const std::string &name) {
  const int tool = extruder_tool(name);
  // a multi toolhead picks the head up with its T macro; otherwise only the
  // extruder Klipper drives changes
  if (Config::get_instance()->get<bool>("/ui/extruder_select_tool_change") && tool >= 0) {
    // AFC's T(n) follows its tool map and may load a lane, so it can bring
    // another head: ask its toolchanger for this one
    json &objects = State::get_instance()->get_data("/printer_objs/objects"_json_pointer);
    const bool afc_toolchanger = objects.is_array() &&
        std::any_of(objects.begin(), objects.end(), [](const json &o) {
          return o.is_string() && o.template get<std::string>().rfind("AFC_Toolchanger", 0) == 0;
        });
    ws.gcode_script(afc_toolchanger ? fmt::format("AFC_SELECT_TOOL TOOL={}", name)
                                    : fmt::format("T{}", tool));
  } else {
    ws.gcode_script(fmt::format("ACTIVATE_EXTRUDER EXTRUDER={}", name));
  }
}

void ExtruderPanel::consume(json& j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  const json &status = changed_status(j);
  const json &toolhead_extruder = json_at(status, {"toolhead", "extruder"});
  if (toolhead_extruder.is_string()) {
    set_active_extruder(toolhead_extruder.template get<std::string>());
  }

  const json &heater = json_at(status, {active_extruder});
  if (heater.is_object()) {
    const json new_target = heater.value("target", json());
    const json new_temperature = heater.value("temperature", json());
    if (new_target.is_number()) {
      target = new_target.get<int>();
    }
    if (new_temperature.is_number()) {
      temperature = new_temperature.get<int>();
    }
    show_heat();
  }

  const json &pstat_state = json_at(status, {"print_stats", "state"});
  if (!pstat_state.is_null() && pstat_state.template get<std::string>() == "printing") {
    background();
  }
}

void ExtruderPanel::handle_callback(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
    lv_obj_t *selector = lv_event_get_target_obj(e);
    const uint32_t idx = lv_buttonmatrix_get_selected_button(selector);
    for (Selector *sel : {&speed_selector, &length_selector}) {
      if (selector == sel->get_selector()) {
        sel->set_selected_idx(idx);
      }
    }
    return;
  }
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
    return;
  }
  lv_obj_t *btn = lv_event_get_current_target_obj(e);
  Config *conf = Config::get_instance();
  const std::string heat = std::to_string(moving_heat());
  const int current = current_tool();
  const int slot = current < 0 ? -1 : tools[current].slot;
  if (btn == back_btn.get_container()) {
    background();
  } else if (slot >= 0 && (btn == load_btn.get_container() || btn == unload_btn.get_container())) {
    // a second tap before the unit says it is busy is a bounce
    if (moved_at != 0 && lv_tick_elaps(moved_at) < 2000) {
      return;
    }
    moved_at = lv_tick_get();
    const auto &act = btn == load_btn.get_container() ? load_slot : unload_slot;
    if (act) {
      act(slot);
    }
  } else if (btn == load_btn.get_container()) {
    if (load_btn.start_pressed_transition(2000)) {
      ws.gcode_script(fmt::format(conf->get<std::string>("/default_macros/load_filament"), heat));
    }
  } else if (btn == unload_btn.get_container()) {
    if (unload_btn.start_pressed_transition(2000)) {
      ws.gcode_script(fmt::format(conf->get<std::string>("/default_macros/unload_filament"), heat));
    }
  } else if (btn == heat_btn) {
    ws.gcode_script(fmt::format("SET_HEATER_TEMPERATURE HEATER={} TARGET={}", active_extruder, heat));
  } else if (btn == extrude_btn || btn == retract_btn) {
    // one push at a time: a second tap is a bounce, not another length
    if (moved_at != 0 && lv_tick_elaps(moved_at) < 2000) {
      return;
    }
    moved_at = lv_tick_get();
    const auto selected = [](Selector &sel) {
      return lv_buttonmatrix_get_button_text(sel.get_selector(), sel.get_selected_idx());
    };
    const std::string macro = conf->get<std::string>(btn == extrude_btn ? "/default_macros/extrude"
                                                                       : "/default_macros/retract");
    const char *length = selected(length_selector);
    const int speed = std::stoi(selected(speed_selector)) * 60;
    if (macro.empty()) {  // the printer has none for it
      ws.gcode_script(fmt::format("SAVE_GCODE_STATE NAME=_happyscreen\nM109 S{}\nM83\nG1 E{}{} F{}\n"
                                  "RESTORE_GCODE_STATE NAME=_happyscreen",
                                  heat, btn == extrude_btn ? "" : "-", length, speed));
    } else {
      ws.gcode_script(fmt::format(macro, heat, length, speed));
    }
  }
}
