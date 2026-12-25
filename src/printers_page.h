#ifndef __PRINTERS_PAGE_H__
#define __PRINTERS_PAGE_H__

#include "button_container.h"
#include "config.h"
#include "lvgl/lvgl.h"

#include <memory>
#include <string>

// The two printers this screen can show, from Settings: which one it does, and
// where each of them is. It exists only while it is open.
class PrintersPage {
 public:
  ~PrintersPage();
  void open();
  // only the address of one of them, without the page
  void edit(int number);

  // "192.168.1.50", "printer.local:7125", or pasted with http:// and a slash.
  // false when it cannot be an address; nothing at all is an empty host.
  static bool parse(const std::string &text, Config::Printer *printer);
  // as it is typed, without the usual port
  static std::string text(const Config::Printer &printer);

 private:
  void close();
  void build();
  void close_editor();
  void save();
  static void use(int number);

  lv_obj_t *page = nullptr;
  lv_obj_t *body = nullptr;
  std::unique_ptr<ButtonContainer> header;
  lv_obj_t *editor = nullptr;
  lv_obj_t *input = nullptr;
  lv_obj_t *hint = nullptr;
  int editing = 1;
};

#endif  // __PRINTERS_PAGE_H__
