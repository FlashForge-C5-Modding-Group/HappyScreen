#include "calibration_page.h"

#include "config.h"
#include "i18n.h"
#include "print_panel.h"
#include "setting_panel.h"
#include "simple_dialog.h"
#include "state.h"
#include "theme.h"

#include <algorithm>
#include <cctype>

namespace {

struct Known {
  const char *gcode;
  const char *title;
  const char *detail;
  bool asks;   // it has a question of its own before it does anything
  bool usual;  // shown until others are chosen
  // one of Klipper's own commands: the section of its config that brings it
  const char *section = nullptr;
  bool homes = false;  // only works on a homed printer
  bool saves = false;  // leaves a result for SAVE_CONFIG
};

// In the order one would do them.
const Known KNOWN[] = {
  {"C5_FIRST_SETUP", "First-time setup", "Asks the questions of the first start again", true, false},
  {"LEVEL_SAVE_MENU", "Bed mesh", "Measures the shape of the bed and saves it", true, true},
  {"C5_SCREWS_TILT", "Bed screws", "Shows how far to turn each screw to level the bed", false, true},
  {"TOOL_OFFSETS_MENU", "Tool offsets", "After a nozzle change, so that the tools line up", true, true},
  {"CAL_DOCK_MENU", "Tool docks", "When a tool is not picked up or parked cleanly", true, true},
  {"SHAPER_MENU", "Input shaper", "Less ringing after sharp corners", true, true},
  {"VFA_MENU", "Motor ripple (VFA)", "Fewer fine vertical lines on walls", true, true},
  {"C5_PID_CALIBRATE", "Nozzle temperature", "Steadier heat, after a heater was changed", false, true},
  {"C5_COLD_PULL", "Cold pull", "Cleans a partly clogged nozzle", true, true},
  {"C5_MAINTENANCE", "Maintenance", "Print hours since the last one, and what to do", true, true},
  // what Klipper itself has, for printers without the ones above
  {"QUAD_GANTRY_LEVEL", "Gantry level", "Levels the gantry with its motors", false, true, "quad_gantry_level", true},
  {"Z_TILT_ADJUST", "Z tilt", "Levels the bed with its motors", false, true, "z_tilt", true},
  {"SCREWS_TILT_CALCULATE", "Bed screws", "Shows how far to turn each screw to level the bed", false, true,
   "screws_tilt_adjust", true},
  {"BED_MESH_CALIBRATE", "Bed mesh", "Measures the shape of the bed and saves it", false, true, "bed_mesh", true, true},
  {"SHAPER_CALIBRATE", "Input shaper", "Less ringing after sharp corners", false, true, "resonance_tester", true, true},
  {"PID_CALIBRATE HEATER=extruder TARGET=210", "Nozzle temperature", "Steadier heat, after a heater was changed",
   false, true, "extruder", false, true},
  {"PID_CALIBRATE HEATER=heater_bed TARGET=60", "Bed temperature", "Steadier heat, after a heater was changed",
   false, true, "heater_bed", false, true},
};

const Known *known(const std::string &gcode) {
  const auto found = std::find_if(std::begin(KNOWN), std::end(KNOWN),
                                  [&gcode](const Known &k) { return gcode == k.gcode; });
  return found == std::end(KNOWN) ? nullptr : &*found;
}

const json &printer_settings() {
  return State::get_instance()->get_data("/printer_state/configfile/settings"_json_pointer);
}

bool has_section(const char *name) {
  const json &settings = printer_settings();
  return settings.is_object() && settings.contains(name);
}

const char *tilt_section() { return has_section("z_tilt_ng") ? "z_tilt_ng" : "z_tilt"; }  // Kalico's other one

bool has_macro(const std::string &gcode) {
  std::string section = "gcode_macro " + gcode.substr(0, gcode.find(' '));
  std::transform(section.begin(), section.end(), section.begin(), [](unsigned char c) { return std::tolower(c); });
  return has_section(section.c_str());
}

bool printer_has(const std::string &gcode) {
  const Known *k = known(gcode);
  if (k == nullptr || k->section == nullptr) {
    return has_macro(gcode);
  }
  // OpenCreator's do the same and more
  if (std::any_of(std::begin(KNOWN), std::end(KNOWN),
                  [](const Known &own) { return own.section == nullptr && has_macro(own.gcode); })) {
    return false;
  }
  const std::string section = std::string(k->section) == "z_tilt" ? tilt_section() : k->section;
  if (!has_section(section.c_str())) {
    return false;
  }
  if (gcode.rfind("PID_CALIBRATE ", 0) == 0) {  // it would replace any other control
    const json &heater = printer_settings()[section];
    const auto control = heater.find("control");
    return control != heater.end() && control->is_string() && control->get<std::string>().rfind("pid", 0) == 0;
  }
  return true;
}

// With what has to come before one of Klipper's commands, and after it.
std::string script(const Known &k) {
  const std::string gcode = k.gcode;
  std::string out;
  if (k.homes) {
    const json &homed = State::get_instance()->get_data("/printer_state/toolhead/homed_axes"_json_pointer);
    if (!homed.is_string() || homed.get<std::string>().size() < 3) {
      out = "G28\n";
    }
  }
  const bool mesh = gcode == "BED_MESH_CALIBRATE";  // of a level bed, as it is in a print
  if (gcode == "QUAD_GANTRY_LEVEL" || (mesh && has_section("quad_gantry_level"))) {
    out += "QUAD_GANTRY_LEVEL\nG28 Z\n";
  } else if (gcode == "Z_TILT_ADJUST" || (mesh && has_section(tilt_section()))) {
    out += "Z_TILT_ADJUST\nG28 Z\n";
  }
  if (gcode == "QUAD_GANTRY_LEVEL" || gcode == "Z_TILT_ADJUST") {
    out.pop_back();
    return out;
  }
  return out + gcode;
}

MacroButton entry(const std::string &gcode) {
  MacroButton button = make_macro_button(gcode);
  if (const Known *k = known(gcode)) {
    button.name = I18n::tr(k->title);
  }
  return button;
}

std::vector<MacroButton> usual() {
  std::vector<MacroButton> out;
  for (const Known &k : KNOWN) {
    if (k.usual && printer_has(k.gcode)) {
      out.push_back(entry(k.gcode));
    }
  }
  return out;
}

}  // namespace

CalibrationPage::CalibrationPage(KWebSocketClient &c, std::mutex &l, lv_obj_t *p)
  : ws(c)
  , lv_lock(l)
  , page(p)
{
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  Theme::manage_scroll(page);
}

std::vector<MacroButton> CalibrationPage::shown() {
  const std::string chosen = Config::get_instance()->get<std::string>("/ui/calibrations");
  if (chosen.empty()) {
    return usual();
  }
  std::vector<MacroButton> out;
  if (chosen != "none") {
    for (const std::string &gcode : split_macros(chosen)) {
      if (printer_has(gcode)) {
        out.push_back(entry(gcode));
      }
    }
  }
  return out;
}

std::vector<MacroButton> CalibrationPage::candidates() {
  std::vector<MacroButton> out = shown();
  const auto add = [&out](const MacroButton &button) {
    if (std::none_of(out.begin(), out.end(), [&button](const MacroButton &b) { return b.gcode == button.gcode; })) {
      out.push_back(button);
    }
  };
  for (const Known &k : KNOWN) {
    if (printer_has(k.gcode)) {
      add(entry(k.gcode));
    }
  }
  for (const MacroButton &button : macro_candidates()) {
    if (printer_has(button.gcode)) {
      add(button);
    }
  }
  return out;
}

// also with none shown: they are chosen on the page
bool CalibrationPage::any() {
  return !candidates().empty();
}

void CalibrationPage::open() {
  const int32_t scrolled = lv_obj_get_scroll_y(page);
  close();
  rows = shown();
  const auto add_row = [this](const char *title, const char *detail, const char *action, lv_event_cb_t cb) {
    lv_obj_t *row = create_setting_row(page, title, detail);
    lv_obj_t *button = Theme::create_text_btn(row, action, cb, this);
    lv_obj_set_size(button, Theme::scale_w(76), Theme::scale_r(34));
    take_line(button);
  };
  for (const MacroButton &m : rows) {
    const Known *k = known(m.gcode);
    add_row(m.name.c_str(), k != nullptr ? k->detail : m.gcode.c_str(), "Start", [](lv_event_t *e) {
      auto *self = static_cast<CalibrationPage *>(lv_event_get_user_data(e));
      const uint32_t row = lv_obj_get_index(lv_obj_get_parent(lv_event_get_current_target_obj(e)));
      if (row < self->rows.size()) {
        self->start(self->rows[row].gcode);
      }
    });
  }
  add_row("Choose calibrations", "What is on this page, in the order you add them", "Edit", [](lv_event_t *e) {
    static_cast<CalibrationPage *>(lv_event_get_user_data(e))->choose();
  });
  Theme::refresh_scroll(page);
  lv_obj_scroll_to_y(page, scrolled, LV_ANIM_OFF);
}

void CalibrationPage::close() {
  rows.clear();
  lv_obj_clean(page);
}

void CalibrationPage::choose() {
  editor.open("Choose calibrations", candidates(), shown(),
              [](const std::vector<std::string> &gcodes) { return save_macro_list("calibrations", gcodes); },
              [this] { open(); });
}

void CalibrationPage::start(const std::string &gcode) {
  const Known *k = known(gcode);
  const std::string title = entry(gcode).name;
  if (PrintPanel::printer_busy()) {
    create_simple_dialog(lv_layer_top(), title.c_str(), "Not while something is printing.", true, true);
    return;
  }
  if (k != nullptr && k->asks) {
    ws.gcode_script(gcode);
    return;
  }
  asked = gcode;
  static const char *buttons[] = {"Cancel", "Start", ""};
  SimpleDialogOptions options;
  options.buttons = buttons;
  options.user_data = this;
  options.result_cb = [](lv_obj_t *, uint32_t button, void *user_data) {
    auto *self = static_cast<CalibrationPage *>(user_data);
    if (button == 1 && !PrintPanel::printer_busy()) {
      self->run(self->asked);
    }
  };
  create_configurable_dialog(lv_layer_top(), title.c_str(),
                             "The printer can move and heat up. Is the bed clear?", options);
}

void CalibrationPage::run(const std::string &gcode) {
  const Known *k = known(gcode);
  if (k == nullptr || k->section == nullptr) {
    ws.gcode_script(gcode);
    return;
  }
  if (!k->saves) {
    ws.gcode_script(script(*k));
    return;
  }
  // Klipper answers once it is done
  const std::string title = entry(gcode).name;
  ws.gcode_script(script(*k), [this, title](json &reply) {
    if (reply.contains("error")) {
      return;  // it has said why
    }
    std::lock_guard<std::mutex> lock(lv_lock);
    if (!PrintPanel::printer_busy()) {
      ask_to_save(title);
    }
  });
}

void CalibrationPage::ask_to_save(const std::string &title) {
  static const char *buttons[] = {"Not now", "Save", ""};
  SimpleDialogOptions options;
  options.buttons = buttons;
  options.user_data = this;
  options.result_cb = [](lv_obj_t *, uint32_t button, void *user_data) {
    if (button == 1 && !PrintPanel::printer_busy()) {
      static_cast<CalibrationPage *>(user_data)->ws.gcode_script("SAVE_CONFIG");
    }
  };
  create_configurable_dialog(lv_layer_top(), title.c_str(),
                             "Finished. Save the result? The printer restarts for this.", options);
}
