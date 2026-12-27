#include "first_config.h"

#include "config.h"
#include "logger.h"
#include "utils.h"

#include <fmt/format.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <sstream>

namespace {

// happyscreen.cfg, put here by the Makefile
constexpr const char *DEFAULTS =
#include "default_config.inc"
;

bool starts(const std::string &text, const char *with) { return text.rfind(with, 0) == 0; }

// Klipper's lights, and an output that is called one
bool is_light(const std::string &object) {
  for (const char *kind : {"led ", "neopixel ", "dotstar ", "pca9533 ", "pca9632 "}) {
    if (starts(object, kind)) {
      return true;
    }
  }
  if (!starts(object, "output_pin ")) {
    return false;
  }
  std::string words = KUtils::to_title(KUtils::get_obj_name(object));  // "Case Light"
  std::transform(words.begin(), words.end(), words.begin(), [](unsigned char c) { return std::tolower(c); });
  if (words.find("light") != std::string::npos || words.find("lamp") != std::string::npos) {
    return true;
  }
  std::istringstream in(words);
  for (std::string word; in >> word;) {  // not "disabled"
    if (word.substr(0, word.find_first_of("0123456789")) == "led" || word == "leds") {
      return true;
    }
  }
  return false;
}

// "chamber_led": "Chamber Light"
std::string light_name(const std::string &object) {
  std::istringstream in(KUtils::to_title(KUtils::get_obj_name(object)));
  std::string name;
  for (std::string word; in >> word;) {
    name += (name.empty() ? "" : " ") + (word == "Led" ? "Light" : word);
  }
  return name;
}

// a command of a printer this is not
std::string command_here(const std::string &line) {
  const size_t colon = line.find(':');
  std::istringstream words(line.substr(colon + 1));
  std::string program;
  if (!(words >> program) || program[0] != '/' || access(program.c_str(), X_OK) == 0) {
    return line;
  }
  const std::string key = line.substr(0, colon + 1);
  return key == "gui_restart_cmd:" && access("/run/systemd/system", F_OK) == 0
             ? key + " systemctl restart happyscreen" : key;
}

}  // namespace

std::string FirstConfig::default_value(const std::string &key) {
  std::istringstream defaults(DEFAULTS);
  for (std::string line; std::getline(defaults, line);) {
    if (starts(line, (key + ": ").c_str())) {
      return line.substr(key.size() + 2);
    }
  }
  return "";
}

bool FirstConfig::write(const std::string &path) {
  std::istringstream defaults(DEFAULTS);
  std::string text;
  bool hardware = false;
  for (std::string line; std::getline(defaults, line);) {
    if (starts(line, "[")) {
      hardware = starts(line, "[fan ") || starts(line, "[led ") || starts(line, "[monitored_sensor ");
    }
    if (hardware) {
      continue;  // of the printers the defaults are for
    }
    if (starts(line, "extrude:") || starts(line, "retract:") || starts(line, "load_filament:") ||
        starts(line, "unload_filament:")) {
      line.erase(line.find(':') + 1);  // macros of OpenCreator
    } else if (starts(line, "display_rotate:")) {
      line = "display_rotate: 0";
    } else if (line.find("_cmd:") != std::string::npos && !starts(line, "#")) {
      line = command_here(line);
    }
    text += (starts(line, "first_setup:") ? "first_setup: true" : line) + "\n";
  }
  std::ofstream file(path);
  file << text;
  file.close();
  return !file.fail();
}

bool FirstConfig::pending() {
  const Config *conf = Config::get_instance();
  for (const char *section : {"/monitored_sensor", "/fan", "/led", "/macro"}) {
    if (!conf->get_objects(section).empty()) {
      return false;  // somebody set this one up
    }
  }
  return conf->get<bool>("/ui/first_setup", false);
}

std::string FirstConfig::changer(const std::vector<std::string> &objects) {
  for (const std::string &object : objects) {
    if (object == "AFC") {
      return "AFC";
    }
    if (object == "mmu") {
      return "Happy Hare";
    }
  }
  return "";
}

std::vector<FirstConfig::Part> FirstConfig::parts(const std::vector<std::string> &objects) {
  std::vector<Part> nozzles, bed, fans, lights;
  for (const std::string &object : objects) {
    const std::string number = starts(object, "extruder") ? object.substr(8) : "-";
    if (number.find_first_not_of("0123456789") == std::string::npos) {  // none for the first
      nozzles.push_back({object, number.empty() ? "Extruder" : "Extruder " + number, Kind::HEATER});
    } else if (object == "heater_bed") {
      bed.push_back({object, "Bed", Kind::HEATER});
    } else if (object == "fan" || starts(object, "fan_generic ")) {  // the others run by themselves
      const std::string name = KUtils::get_obj_name(object);
      const bool part = object == "fan" || name.find("M106") != std::string::npos;
      fans.push_back({object, part ? "Part Cooling" : KUtils::to_title(name), Kind::FAN});
    } else if (is_light(object)) {
      lights.push_back({object, light_name(object), Kind::LIGHT});
    }
  }
  for (const auto *more : {&bed, &fans, &lights}) {
    nozzles.insert(nozzles.end(), more->begin(), more->end());
  }
  return nozzles;
}

bool FirstConfig::finish(const std::vector<Part> &parts, const std::vector<std::string> &objects) {
  // red, green, amber, cyan and lime; numbers are LVGL's palette
  static constexpr const char *COLOURS[] = {"red", "9", "13", "7", "11"};
  Config *conf = Config::get_instance();
  std::string text;
  size_t nozzles = 0;
  for (const Part &part : parts) {
    if (!part.on) {
      continue;
    }
    if (part.kind != Kind::HEATER) {
      text += fmt::format("\n[{} \"{}\"]\ndisplay_name: {}\n", part.kind == Kind::FAN ? "fan" : "led", part.id, part.name);
      continue;
    }
    const char *colour = part.id == "heater_bed" ? "purple" : COLOURS[nozzles++ % std::size(COLOURS)];
    text += fmt::format("\n[monitored_sensor \"{}\"]\ndisplay_name: {}\ncolor: {}\ncontrollable: true\n", part.id,
                        part.name, colour);
  }
  if (!conf->append(text)) {
    LOG_ERROR("Could not add the printer's hardware to {}", conf->get_path());
    return false;
  }
  for (const auto &macro : {std::pair<const char *, const char *>{"load_filament", "LOAD_FILAMENT"},
                            {"unload_filament", "UNLOAD_FILAMENT"}}) {
    if (conf->get<std::string>(std::string("/default_macros/") + macro.first).empty() &&
        std::find(objects.begin(), objects.end(), std::string("gcode_macro ") + macro.second) != objects.end()) {
      conf->set_default_macro(macro.first, macro.second + std::string(" EXTRUDER_TEMP={}"));
    }
  }
  return conf->set_ui("first_setup", "false");
}
