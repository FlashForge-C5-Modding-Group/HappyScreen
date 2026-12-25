#ifndef __SETUP_WIZARD_H__
#define __SETUP_WIZARD_H__

#include "first_config.h"
#include "printers_page.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <string>
#include <vector>

// The first start without a config: the language, where the printer is, and
// which of its heaters, fans and lights to show. Over all else until it is done. What is
// chosen on the first two steps restarts the screen, which comes back to the
// same step. All hold the LVGL lock.
class SetupWizard {
 public:
  ~SetupWizard();

  void open();  // unless the config is complete
  bool is_open() const { return page != nullptr; }

  // from the connection: what it waits for or what is wrong, and what the
  // printer has once Klipper is up
  void status(const std::string &text, bool error);
  void found(const std::vector<std::string> &klipper_objects);

  std::function<void()> closed;

  void next();
  void back();
  void skip();  // the rest as it is

 private:
  enum Step { LANGUAGE, PRINTER, HEATERS, FANS, CHANGER, FINISH, STEPS };

  void show(int which);
  void add_languages();
  void add_printer();
  void show_count();
  void show_status();
  void add_parts(bool heaters);
  void add_changer();
  void finish();
  void close();

  lv_obj_t *page = nullptr;
  lv_obj_t *title = nullptr;
  lv_obj_t *about = nullptr;
  lv_obj_t *count = nullptr;
  lv_obj_t *body = nullptr;
  lv_obj_t *back_btn = nullptr;
  lv_obj_t *skip_btn = nullptr;
  lv_obj_t *next_btn = nullptr;
  lv_obj_t *state_label = nullptr;  // on the printer's step
  int step = LANGUAGE;
  bool ready = false;  // the printer said what it has
  std::string state = "Connecting to the printer";
  bool state_bad = false;
  std::vector<std::string> objects;  // Klipper's
  std::vector<FirstConfig::Part> parts;
  std::string changer;  // its step is only there with one
  PrintersPage printers;
};

#endif  // __SETUP_WIZARD_H__
