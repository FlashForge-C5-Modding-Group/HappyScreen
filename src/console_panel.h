#ifndef __CONSOLE_PANEL_H__
#define __CONSOLE_PANEL_H__

#include "button_container.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <mutex>
#include <string>
#include <vector>

class ConsolePanel {
 public:
  ConsolePanel(KWebSocketClient &ws, std::mutex &lock, lv_obj_t *parent);
  ~ConsolePanel();

  lv_obj_t *get_container();
  void set_gcode_input_enabled(bool enabled);
  void append_output(const std::string &text);
  void handle_macro_response(json &d);
  void handle_delete_btn(lv_event_t *event);
  void handle_input(lv_event_t *event);

  static void _handle_delete_btn(lv_event_t *event) {
    ConsolePanel *panel = (ConsolePanel*)event->user_data;
    panel->handle_delete_btn(event);
  };

  static void _handle_input(lv_event_t *event) {
    static_cast<ConsolePanel *>(event->user_data)->handle_input(event);
  };

 private:
  void append_gcode(const std::string &gcode);
  void add_line(const std::string &line);
  void send(const std::string &gcode);
  void open_keyboard();
  void close_keyboard();
  void follow();
  void handle_scroll();
  void open_history();
  void close_history();
  void update_history_btn();
  void open_eggs();
  std::string colourize(const std::string &text) const;
  KWebSocketClient &ws;
  std::mutex &lv_lock;
  lv_obj_t *console_cont;
  lv_obj_t *top_cont;
  lv_obj_t *output;
  lv_obj_t *lower_cont;   // the entry row and its keyboard
  lv_obj_t *bottom_cont;  // the entry row: gcode line and the clear tile
  lv_obj_t *input;
  lv_obj_t *kb;
  ButtonContainer eggs_btn;  // once there is one that was found
  ButtonContainer history_btn;
  ButtonContainer messages_btn;
  ButtonContainer delete_btn;
  lv_obj_t *newest_btn = nullptr;  // made when the log is first scrolled up
  lv_obj_t *history_sheet = nullptr;
  std::vector<std::string> sent;  // what was typed here, newest first
  bool reading = false;  // scrolled up: new lines leave the log where it is
  bool gcode_input_enabled = false;
  bool colours = true;
};

#endif // __CONSOLE_PANEL_H__
