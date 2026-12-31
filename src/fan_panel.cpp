#include "fan_panel.h"
#include "state.h"
#include "utils.h"
#include "logger.h"
#include "theme.h"
#include "icons.h"

#include <algorithm>
#include <cmath>

using namespace Theme;

FanPanel::FanPanel(KWebSocketClient &websocket_client, std::mutex &lock)
  : NotifyConsumer(lock)
  , ws(websocket_client)
  , fanpanel_cont(create_screen(NULL))
  , back_btn(fanpanel_cont, Icons::BACK, "Fans", [](lv_event_t *e) {
      static_cast<FanPanel *>(lv_event_get_user_data(e))->background();
    }, this)
  , body(create_row(fanpanel_cont))
  , dials(body, Icons::FAN, theme_primary(), [this](const std::string &key, int percent) {
      ws.gcode_script(fan_gcode(key, percent / 100.0));
    })
  , none(lv_label_create(body))
{
  lv_label_set_text(none, "None found");
  lv_obj_set_ignore_layout(none, true);
  lv_obj_center(none);
  back_btn.use_header("Fans");
  style_subpage(fanpanel_cont, body);
  close_page(fanpanel_cont);
  ws.register_notify_update(this);
}

FanPanel::~FanPanel() {
  ws.unregister_notify_update(this);
  lv_obj_delete(fanpanel_cont);
}

int FanPanel::read_percent(const json &fan) {
  if (fan.is_object()) {
    // an output_pin used as a fan has a value instead of a speed
    for (const char *field : {"speed", "value"}) {
      const auto it = fan.find(field);
      if (it != fan.end() && it->is_number()) {
        return static_cast<int>(std::lround(it->get<double>() * 100));
      }
    }
  }
  return -1;
}

void FanPanel::show(const std::string &key, const json &fan) {
  const int percent = read_percent(fan);
  if (percent >= 0) {
    dials.show(key, percent);
  }
  if (fan.is_object()) {
    const auto rpm = fan.find("rpm");
    if (rpm != fan.end()) {
      // the last digit is never still
      dials.show_note(key, rpm->is_number() ? fmt::format("{} rpm", std::lround(rpm->get<double>() / 10) * 10) : "");
    }
  }
}

void FanPanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  const auto params = j.find("params");
  if (params == j.end() || !params->is_array() || params->empty() || !params->front().is_object()) {
    return;
  }
  const json &status = params->front();
  for (const auto &fan : fans) {
    const auto it = status.find(fan);
    if (it != status.end()) {
      show(fan, *it);
    }
  }
}

// the part fan, SET_FAN_SPEED's and SET_PIN's; the rest follow a temperature
bool FanPanel::settable(const std::string &key) {
  if (key == "fan_generic pcb_fan" || key == "fan_generic heat_ctl_fan") {
    // c5_board_fans sets these two again every second
    const json &objects = State::get_instance()->get({"printer_objs", "objects"});
    return std::find(objects.begin(), objects.end(), "c5_board_fans") == objects.end();
  }
  return key == "fan" || key.rfind("fan_generic ", 0) == 0 || key.rfind("output_pin ", 0) == 0;
}

// A line each: the language's own short name, or else the name without a first
// word that several have. Of "Chamber Cooling" and "Chamber Exhaust" a tile only
// has room for "Chamber", but in other languages the first word can be the one
// that tells them apart.
static std::string short_names(const std::vector<std::string> &english) {
  std::vector<std::string> names;
  for (const auto &name : english) {
    names.push_back(I18n::tr(name.c_str()));
  }
  const auto first_word = [](const std::string &name) {
    const size_t space = name.find(' ');
    return space == std::string::npos ? "" : name.substr(0, space + 1);
  };
  std::string lines;
  for (size_t i = 0; i < names.size(); i++) {
    const std::string key = english[i] + " (short)";
    const std::string brief = I18n::tr(key.c_str());
    if (brief != key) {
      lines += (lines.empty() ? "" : "\n") + brief;
      continue;
    }
    const std::string &name = names[i];
    const std::string first = first_word(name);
    const bool shared = !first.empty() && std::count_if(names.begin(), names.end(), [&](const std::string &other) {
      return first_word(other) == first;
    }) > 1;
    lines += (lines.empty() ? "" : "\n") + (shared ? name.substr(first.size()) : name);
  }
  return lines;
}

void FanPanel::create_fans(json &f) {
  std::lock_guard<std::mutex> lock(lv_lock);
  dials.clear();
  fans.clear();
  std::vector<std::string> names;
  for (auto &item : f.items()) {
    const std::string name = item.value()["display_name"].template get<std::string>();
    const bool by_hand = settable(item.key());
    if (by_hand) {
      names.push_back(name);
    }
    fans.push_back(item.key());
    dials.add(item.key(), name, by_hand ? DialList::Control::Percent : DialList::Control::None);
  }
  fan_names = short_names(names);
  dials.finish();
  lv_obj_set_hidden(none, !fans.empty());
}

std::string FanPanel::percentages() const {
  std::string lines;
  for (const auto &fan : fans) {
    if (settable(fan)) {
      const int percent = std::max(0, read_percent(State::get_instance()->get({"printer_state", fan})));
      lines += fmt::format("{}{}%", lines.empty() ? "" : "\n", percent);
    }
  }
  return lines;
}

void FanPanel::foreground() {
  for (const auto &fan : fans) {
    show(fan, State::get_instance()->get_data(json::json_pointer(fmt::format("/printer_state/{}", fan))));
  }
  open_page(fanpanel_cont);
}

void FanPanel::background() {
  close_page(fanpanel_cont);
}

std::string FanPanel::fan_gcode(const std::string &key, double fraction) {
  const std::string name = KUtils::get_obj_name(key);
  if (key == "fan") {
    return fmt::format("M106 S{}", fraction * 255);
  }
  if (key.rfind("output_pin ", 0) == 0) {
    return fmt::format("SET_PIN PIN={} VALUE={}", name, fraction * 255);
  }
  return fmt::format("SET_FAN_SPEED FAN={} SPEED={}", name, fraction);
}
