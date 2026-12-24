#ifndef __MACRO_EDITOR_H__
#define __MACRO_EDITOR_H__

#include "button_container.h"
#include "macro_panel.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <memory>
#include <vector>

// Which macros have a button, from Settings: a tap on one gives it one or takes
// it away. It exists only while it is open.
class MacroEditor {
 public:
  ~MacroEditor();
  void open(std::function<void()> changed);
  void toggle(size_t row);

 private:
  void close();
  void draw_row(lv_event_t *e);

  lv_obj_t *page = nullptr;
  lv_obj_t *list = nullptr;
  std::unique_ptr<ButtonContainer> header;
  std::vector<MacroButton> macros;   // in the order they had when it was opened
  std::vector<std::string> chosen;   // in the order of their buttons
  std::function<void()> changed;
  bool edited = false;
};

#endif  // __MACRO_EDITOR_H__
