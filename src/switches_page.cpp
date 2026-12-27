#include "switches_page.h"

#include "logger.h"
#include "setting_panel.h"
#include "state.h"
#include "theme.h"
#include "utils.h"

#include <algorithm>
#include <cctype>

namespace {

struct Known {
  const char *name;
  const char *title;
  const char *detail;
};

// A Creator 5's, in the order of a print. Others follow under their own name.
const Known KNOWN[] = {
  {"purge", "Purge before a print", nullptr},
  {"purge_line", "Purge line", nullptr},
  {"purge_line_all_tools", "Purge line for every tool", nullptr},
  {"purge_wipe", "Wipe the nozzle after a purge", "Needs a wipe pad"},
  {"bed_leveling", "Level the bed before a print", nullptr},
  {"bed_soak", "Bed soak", "Waits on the hot bed before leveling"},
  {"chamber_wait", "Wait for a warm chamber", nullptr},
  {"chamber_heat_fan_full", "Chamber heater fan at full speed", nullptr},
  {"gentle_toolchange", "Gentle tool changes", "Softer, about a second longer each"},
  {"clog_detection", "Clog detection", "Pauses when the filament stops moving"},
  {"runout_delay", "Keep printing after a runout", "Uses up what is left, then waits for a refill"},
  {"dock_on_cancel", "Dock the tool after a cancel", nullptr},
  {"lower_bed_on_end", "Lower the bed after a print", nullptr},
  {"park_carriage_on_end", "Park the carriage after a print", nullptr},
  {"door_notify", "Warn about an open door", nullptr},
  {"quiet_mode", "Mute the buzzer", nullptr},
};
const char PREFIX[] = "output_pin ";

size_t place_of(const std::string &name) {
  return std::find_if(std::begin(KNOWN), std::end(KNOWN),
                      [&name](const Known &k) { return name == k.name; }) - std::begin(KNOWN);
}

bool is_on(const json &object) {
  const auto value = object.find("value");
  return value != object.end() && value->is_number() && value->get<double>() > 0;
}

bool is_on_now(const std::string &name) {
  const json &objects = State::get_instance()->get_data("/printer_state"_json_pointer);
  const auto object = objects.is_object() ? objects.find(PREFIX + name) : objects.end();
  return objects.is_object() && object != objects.end() && is_on(*object);
}

}  // namespace

SwitchesPage::SwitchesPage(KWebSocketClient &c, std::mutex &l, lv_obj_t *p)
  : ws(c)
  , lv_lock(l)
  , page(p)
{
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  Theme::manage_scroll(page);
}

std::vector<std::string> SwitchesPage::names() {
  std::vector<std::string> found;
  const json &settings = State::get_instance()->get_data("/printer_state/configfile/settings"_json_pointer);
  if (!settings.is_object()) {
    return found;  // a real output could not be told apart
  }
  for (const std::string &object : State::get_instance()->get_output_pins()) {
    std::string section = object;  // Klipper gives its settings in lower case
    std::transform(section.begin(), section.end(), section.begin(), [](unsigned char c) { return std::tolower(c); });
    const std::string name = object.substr(sizeof(PREFIX) - 1);
    // a print start no longer looks at this one
    if (!settings.contains(section) && name != "flow_calibration") {
      found.push_back(name);
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const std::string &a, const std::string &b) {
    return place_of(a) < place_of(b);
  });
  return found;
}

void SwitchesPage::open() {
  const int32_t scrolled = lv_obj_get_scroll_y(page);
  close();
  for (const std::string &name : names()) {
    const size_t place = place_of(name);
    const bool known = place < sizeof(KNOWN) / sizeof(KNOWN[0]);
    std::string title = name;
    if (!known) {
      std::replace(title.begin(), title.end(), '_', ' ');
      title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
    }
    lv_obj_t *row = create_setting_row(page, known ? KNOWN[place].title : title.c_str(),
                                       known ? KNOWN[place].detail : nullptr);
    lv_obj_t *control = lv_switch_create(row);
    lv_obj_set_size(control, Theme::scale_r(44), Theme::scale_r(24));
    take_line(control);
    controls[name] = control;
    show(name, is_on_now(name));
    lv_obj_add_event_cb(control, [](lv_event_t *e) {
      static_cast<SwitchesPage *>(lv_event_get_user_data(e))->toggled(lv_event_get_target_obj(e));
    }, LV_EVENT_VALUE_CHANGED, this);
  }
  Theme::refresh_scroll(page);
  lv_obj_scroll_to_y(page, scrolled, LV_ANIM_OFF);
}

void SwitchesPage::close() {
  controls.clear();
  lv_obj_clean(page);
}

void SwitchesPage::show(const std::string &name, bool on) {
  const auto control = controls.find(name);
  if (control == controls.end() || lv_obj_has_state(control->second, LV_STATE_CHECKED) == on) {
    return;
  }
  if (on) {
    lv_obj_add_state(control->second, LV_STATE_CHECKED);
  } else {
    lv_obj_remove_state(control->second, LV_STATE_CHECKED);
  }
}

void SwitchesPage::consume(const json &status) {
  if (controls.empty() || !status.is_object()) {
    return;
  }
  for (const auto &control : controls) {
    const auto object = status.find(PREFIX + control.first);
    if (object != status.end() && object->contains("value")) {
      show(control.first, is_on(*object));
    }
  }
}

void SwitchesPage::toggled(lv_obj_t *control) {
  const auto found = std::find_if(controls.begin(), controls.end(),
                                  [control](const std::pair<const std::string, lv_obj_t *> &c) { return c.second == control; });
  if (found == controls.end()) {
    return;
  }
  const std::string name = found->first;
  const json params = {{"script", fmt::format("SET_PIN PIN={} VALUE={}", name,
                                              lv_obj_has_state(control, LV_STATE_CHECKED) ? 1 : 0)}};
  ws.send_jsonrpc("printer.gcode.script", params, [this, name](json &reply) {
    if (reply.contains("error")) {  // refused, and Klipper's message says why
      LOG_ERROR("could not set {}: {}", name, reply["error"].dump());
      std::lock_guard<std::mutex> lock(lv_lock);
      show(name, is_on_now(name));
    }
  });
}
