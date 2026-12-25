#include "led_panel.h"
#include "state.h"
#include "utils.h"
#include "logger.h"
#include "theme.h"
#include "icons.h"

#include <algorithm>
#include <cctype>
#include <cmath>

using namespace Theme;

namespace {
// What Klipper's config says of a light. Its sections are in lower case.
json klipper_settings(std::string key) {
  std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
  const json &settings = State::get_instance()->get_data("/printer_state/configfile/settings"_json_pointer);
  const auto it = settings.is_object() ? settings.find(key) : settings.end();
  return settings.is_object() && it != settings.end() ? *it : json::object();
}

// The config's word; without one, Klipper's: an output_pin dims when it is set
// up for it, an LED always does.
bool is_dimmable(const json &led, const std::string &key) {
  const auto pwm = led.find("pwm");
  if (pwm != led.end() && pwm->is_boolean()) {
    return pwm->get<bool>();
  }
  return key.rfind("output_pin ", 0) != 0 || klipper_settings(key).value("pwm", true);
}

// Which of red, green, blue and white a light has: a [led] by its pins, a strip
// by its colour order.
bool has_channel(const std::string &key, char channel) {
  const json settings = klipper_settings(key);
  if (key.rfind("led ", 0) == 0) {
    const char *pin = channel == 'R' ? "red_pin" : channel == 'G' ? "green_pin" : channel == 'B' ? "blue_pin" : "white_pin";
    const auto it = settings.find(pin);
    return it != settings.end() && it->is_string() && !it->get_ref<const std::string &>().empty();
  }
  if (key.rfind("neopixel ", 0) == 0 || key.rfind("dotstar ", 0) == 0 || key.rfind("pca9632 ", 0) == 0) {
    const auto it = settings.find("color_order");
    // one order, or one per LED of a chain
    const json order = it == settings.end() ? json() : it->is_array() && !it->empty() ? it->front() : *it;
    const std::string text = order.is_string() ? order.get<std::string>()
                             : key.rfind("pca9632 ", 0) == 0 ? "RGBW" : "GRB";
    return text.find(channel) != std::string::npos;
  }
  return false;
}

struct Swatch {
  uint32_t shown;
  std::array<double, 3> colour;
};
const Swatch SWATCHES[] = {
  {0xFFFFFF, {1, 1, 1}},    {0xFFC98A, {1, 0.62, 0.28}}, {0xE53935, {1, 0, 0}},   {0xFB8C00, {1, 0.35, 0}},
  {0xFDD835, {1, 0.75, 0}}, {0x43A047, {0, 1, 0}},       {0x00ACC1, {0, 1, 0.8}}, {0x1E88E5, {0, 0.2, 1}},
  {0x8E24AA, {0.6, 0, 1}},  {0xEC407A, {1, 0, 0.45}}};

std::string get_led_display_name(const json &led, const std::string &fallback) {
  auto display_name_it = led.find("display_name");
  if (display_name_it != led.end() && display_name_it->is_string()) {
    return display_name_it->template get<std::string>();
  }
  return fallback;
}
} // namespace

LedPanel::LedPanel(KWebSocketClient &websocket_client, std::mutex &lock)
  : NotifyConsumer(lock)
  , ws(websocket_client)
  , ledpanel_cont(create_screen(NULL))
  , back_btn(ledpanel_cont, Icons::BACK, "LED", [](lv_event_t *e) {
      static_cast<LedPanel *>(lv_event_get_user_data(e))->background();
    }, this)
  , body(create_row(ledpanel_cont))
  , dials(body, Icons::LIGHT_IMG, col(WARNING), [this](const std::string &key, int percent) {
      Led *led = find(key);
      if (led != nullptr) {
        ws.gcode_script(led_gcode(*led, percent / 100.0));
        show(*led, percent / 100.0);
      }
    })
  , swatches(dials.add_line())
{
  back_btn.use_header("LED");
  style_subpage(ledpanel_cont, body);
  close_page(ledpanel_cont);
  lv_obj_set_height(swatches, scale_r(30));
  lv_obj_set_flex_flow(swatches, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(swatches, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(swatches, scale_r(2), 0);
  lv_obj_add_flag(swatches, LV_OBJ_FLAG_HIDDEN);
  for (size_t i = 0; i < sizeof(SWATCHES) / sizeof(SWATCHES[0]); i++) {
    auto *swatch = lv_btn_create(swatches);
    lv_obj_add_style(swatch, &styles().swatch, 0);
    lv_obj_set_style_bg_color(swatch, lv_color_hex(SWATCHES[i].shown), 0);
    lv_obj_set_style_bg_grad_dir(swatch, LV_GRAD_DIR_NONE, 0);
    lv_obj_set_size(swatch, 0, LV_PCT(100));
    lv_obj_set_flex_grow(swatch, 1);
    lv_obj_set_user_data(swatch, reinterpret_cast<void *>(i));
    lv_obj_add_event_cb(swatch, [](lv_event_t *e) {
      static_cast<LedPanel *>(lv_event_get_user_data(e))->choose_colour(
          reinterpret_cast<size_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
    }, LV_EVENT_CLICKED, this);
  }
  dials.chosen = [this](const std::string &key) { show_swatches(key); };
  ws.register_notify_update(this);
}

LedPanel::~LedPanel() {
  ws.unregister_notify_update(this);
  lv_obj_del(ledpanel_cont);
}

LedPanel::Led *LedPanel::find(const std::string &key) {
  const auto it = std::find_if(leds.begin(), leds.end(), [&](const Led &led) { return led.key == key; });
  return it == leds.end() ? nullptr : &*it;
}

void LedPanel::read(Led &led, const json &status) {
  if (!status.is_object()) {
    return;
  }
  const auto value = status.find("value");  // an output_pin
  if (value != status.end() && value->is_number()) {
    show(led, value->get<double>());
    return;
  }
  const auto data = status.find("color_data");  // [[r, g, b, w]], one for each LED of a chain
  if (data == status.end() || !data->is_array() || data->empty() || !data->front().is_array() ||
      data->front().size() < 4) {
    return;
  }
  std::array<double, 4> channels = {0, 0, 0, 0};
  for (size_t i = 0; i < channels.size(); i++) {
    if (!data->front()[i].is_number()) {
      return;
    }
    channels[i] = data->front()[i].get<double>();
  }
  double brightness = channels[3];
  if (led.coloured) {
    const double most = std::max({channels[0], channels[1], channels[2]});
    if (most > 0) {
      led.colour = {channels[0] / most, channels[1] / most, channels[2] / most};
    } else if (channels[3] > 0) {
      led.colour = {0, 0, 0};
    }  // off keeps its colour for the next time
    brightness = std::max(most, channels[3]);
  }
  show(led, brightness);
}

// The colours of a light that has them; the dial takes the one it is in.
void LedPanel::show_swatches(const std::string &key) {
  const Led *led = find(key);
  const bool coloured = led != nullptr && led->coloured;
  if (coloured) {
    lv_obj_clear_flag(swatches, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(swatches, LV_OBJ_FLAG_HIDDEN);
  }
  lv_color_t ring = col(WARNING);
  double nearest = 0.1;
  int chosen = -1;
  if (coloured) {
    const bool white = led->colour == std::array<double, 3>{0, 0, 0};
    const auto &now = white ? SWATCHES[0].colour : led->colour;
    ring = lv_color_make(static_cast<uint8_t>(now[0] * 255), static_cast<uint8_t>(now[1] * 255),
                         static_cast<uint8_t>(now[2] * 255));
    for (size_t i = 0; i < sizeof(SWATCHES) / sizeof(SWATCHES[0]); i++) {
      double distance = 0;
      for (size_t c = 0; c < 3; c++) {
        distance += std::abs(now[c] - SWATCHES[i].colour[c]);
      }
      if (distance < nearest) {
        nearest = distance;
        chosen = static_cast<int>(i);
      }
    }
  }
  dials.set_colour(ring);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(swatches); i++) {
    auto *swatch = lv_obj_get_child(swatches, i);
    lv_obj_set_style_border_color(swatch, static_cast<int>(i) == chosen ? col(TEXT) : col(DISABLED), 0);
    lv_obj_set_style_border_width(swatch, static_cast<int>(i) == chosen ? scale_r(3) : border_w(), 0);
  }
}

// At the brightness it has, or the last it had.
void LedPanel::choose_colour(size_t swatch) {
  Led *led = find(dials.current());
  if (led == nullptr) {
    return;
  }
  led->colour = swatch == 0 && led->white ? std::array<double, 3>{0, 0, 0} : SWATCHES[swatch].colour;
  const double value = led->value > 0 ? led->value : led->last_on;
  ws.gcode_script(led_gcode(*led, value));
  show(*led, value);
}

void LedPanel::show(Led &led, double value) {
  if (value < 0) {
    return;
  }
  led.value = value;
  if (value > 0) {
    led.last_on = value;
    led.rested = false;
  }
  dials.show(led.key, static_cast<int>(std::lround(value * 100)));
  if (led.key == dials.current()) {
    show_swatches(led.key);
  }
}

void LedPanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  const auto params = j.find("params");
  if (params == j.end() || !params->is_array() || params->empty() || !params->front().is_object()) {
    return;
  }
  const json &status = params->front();
  for (auto &led : leds) {
    const auto it = status.find(led.key);
    if (it != status.end()) {
      read(led, *it);
    }
  }
}

void LedPanel::settings_arrived() {
  json again = config;
  init(again);
}

void LedPanel::init(json &l) {
  config = l;
  dials.clear();
  leds.clear();
  for (auto &led : l) {
    const auto id = led.find("id");
    if (id == led.end() || !id->is_string()) {
      if (get_log_level() <= LogLevel::DEBUG) {
        LOG_DEBUG("skipping malformed LED config entry: {}", led.dump());
      }
      continue;
    }
    const std::string key = id->template get<std::string>();
    if (std::any_of(leds.begin(), leds.end(), [&](const Led &known) { return known.key == key; })) {
      continue;
    }
    const bool dimmable = is_dimmable(led, key);
    const bool coloured = dimmable && has_channel(key, 'R') && has_channel(key, 'G') && has_channel(key, 'B');
    leds.push_back({key, dimmable, coloured, has_channel(key, 'W')});
    if (coloured && !leds.back().white) {
      leds.back().colour = SWATCHES[0].colour;
    }
    dials.add(key, get_led_display_name(led, KUtils::get_obj_name(key)),
              dimmable ? DialList::Control::Percent : DialList::Control::Switch);
  }
  dials.finish();
  for (auto &led : leds) {
    read(led, State::get_instance()->get_data(json::json_pointer(fmt::format("/printer_state/{}", led.key))));
  }
}

bool LedPanel::is_on() const {
  return std::any_of(leds.begin(), leds.end(), [](const Led &led) { return led.value > 0; });
}

bool LedPanel::has_page() const {
  return leds.size() > 1 || std::any_of(leds.begin(), leds.end(), [](const Led &led) { return led.dimmable; });
}

std::string LedPanel::value_text() const {
  double brightest = 0;
  for (const auto &led : leds) {
    if (led.dimmable) {
      brightest = std::max(brightest, led.value);
    }
  }
  return brightest > 0 ? fmt::format("{}%", std::lround(brightest * 100)) : is_on() ? "On" : "Off";
}

void LedPanel::toggle() {
  const bool on = !is_on();
  for (auto &led : leds) {
    const double value = !on ? 0.0 : led.dimmable ? led.last_on : 1.0;
    set(led, value);
  }
}

void LedPanel::set(Led &led, double value) {
  ws.gcode_script(led_gcode(led, value));
  show(led, value);
}

void LedPanel::rest() {
  for (auto &led : leds) {
    if (led.value > 0) {
      set(led, 0);
      led.rested = true;
    }
  }
  tell_klipper();
}

void LedPanel::restore() {
  for (auto &led : leds) {
    if (led.rested) {
      set(led, led.dimmable ? led.last_on : 1.0);
    }
  }
  tell_klipper();
}

bool LedPanel::rests() const {
  return std::any_of(leds.begin(), leds.end(), [](const Led &led) { return led.rested; });
}

// Klipper takes nothing from the screen while it heats for a print, so there
// OpenCreator's print start turns the light on, if it knows to.
void LedPanel::tell_klipper() {
  const Led *led = find("led chamber_led");
  const json &objects = State::get_instance()->get_data("/printer_objs/objects"_json_pointer);
  if (led != nullptr && objects.is_array() && std::find(objects.begin(), objects.end(), "gcode_macro _OC_LIGHT") != objects.end()) {
    ws.gcode_script(fmt::format("SET_GCODE_VARIABLE MACRO=_OC_LIGHT VARIABLE=back VALUE={}", led->rested ? led->last_on : 0));
  }
}

void LedPanel::foreground() {
  for (auto &led : leds) {
    read(led, State::get_instance()->get_data(json::json_pointer(fmt::format("/printer_state/{}", led.key))));
  }
  open_page(ledpanel_cont);
}

void LedPanel::background() {
  close_page(ledpanel_cont);
}

std::string LedPanel::led_gcode(const Led &led, double fraction) {
  const std::string name = KUtils::get_obj_name(led.key);
  if (led.key.rfind("output_pin ", 0) == 0) {
    return fmt::format("SET_PIN PIN={} VALUE={}", name, fraction);
  }
  if (!led.coloured) {
    return fmt::format("SET_LED LED={} WHITE={}", name, fraction);
  }
  const bool white = led.colour == std::array<double, 3>{0, 0, 0};
  return fmt::format("SET_LED LED={} RED={:.3g} GREEN={:.3g} BLUE={:.3g} WHITE={:.3g}", name, led.colour[0] * fraction,
                     led.colour[1] * fraction, led.colour[2] * fraction, white ? fraction : 0.0);
}
