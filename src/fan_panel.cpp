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
{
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

void FanPanel::create_fans(json &f) {
  std::lock_guard<std::mutex> lock(lv_lock);
  dials.clear();
  fans.clear();
  for (auto &item : f.items()) {
    fans.push_back(item.key());
    dials.add(item.key(), item.value()["display_name"].template get<std::string>(),
              settable(item.key()) ? DialList::Control::Percent : DialList::Control::None);
  }
  dials.finish();
}

int FanPanel::speed() const {
  int fastest = -1;
  for (const auto &fan : fans) {
    if (settable(fan)) {
      fastest = std::max({fastest, 0, read_percent(State::get_instance()->get({"printer_state", fan}))});
    }
  }
  return fastest;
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
