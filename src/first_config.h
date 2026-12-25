#ifndef __FIRST_CONFIG_H__
#define __FIRST_CONFIG_H__

#include <string>
#include <vector>

// happyscreen.cfg for a printer that has none: the defaults at the first start,
// then the nozzles, the bed, the fans and the lights that were chosen in the setup. One that
// is there is never touched.
namespace FirstConfig {

enum class Kind { HEATER, FAN, LIGHT };

struct Part {
  std::string id;  // Klipper's
  std::string name;
  Kind kind;
  bool on = true;
};

bool write(const std::string &path);
// what happyscreen.cfg comes with for a key, "" for none
std::string default_value(const std::string &key);

// written, and the setup not done yet. Never for a config that names any
// hardware or macro, or that does not say
bool pending();
// the filament changer among Klipper's objects, "" for none. It needs no setup
std::string changer(const std::vector<std::string> &objects);
// what there is for the screen among Klipper's objects: nozzles, bed, fans, lights
std::vector<Part> parts(const std::vector<std::string> &objects);
// adds those that are on to the file, and what the printer has to load filament
// with, so that it is complete. Hold the LVGL lock, the config is read under it
bool finish(const std::vector<Part> &parts, const std::vector<std::string> &objects);

}  // namespace FirstConfig

#endif  // __FIRST_CONFIG_H__
