#ifndef __CALIBRATION_PAGE_H__
#define __CALIBRATION_PAGE_H__

#include "macro_editor.h"
#include "macro_panel.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <mutex>
#include <string>
#include <vector>

// The printer's calibrations, in Settings: what each is for, and a button that
// starts it. Which ones, and in what order, can be chosen; any macro can be one.
// Its rows exist only while it is looked at. All hold the LVGL lock.
class CalibrationPage {
 public:
  CalibrationPage(KWebSocketClient &c, std::mutex &l, lv_obj_t *p);

  // the ones chosen, or those the printer has
  static std::vector<MacroButton> shown();
  // all there could be, those first
  static std::vector<MacroButton> candidates();
  static bool any();

  void open();
  void close();

 private:
  void start(const std::string &gcode);
  void run(const std::string &gcode);
  void ask_to_save(const std::string &title);
  void choose();

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  lv_obj_t *page;
  std::vector<MacroButton> rows;  // empty while closed
  std::string asked;              // what the question on the screen is about
  MacroEditor editor;
};

#endif  // __CALIBRATION_PAGE_H__
