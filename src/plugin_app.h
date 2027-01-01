#ifndef __PLUGIN_APP_H__
#define __PLUGIN_APP_H__

#include "hv/json.hpp"
#include "lvgl/lvgl.h"
#include "plugin_fingers.h"
#include "plugin_process.h"

#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

// A Python or native program that a plugin's Lua has started. The two send each
// other messages, and it can have an area on a page: it draws into memory that the
// screen shows, and is told where that is touched. adapters/ has the program's side,
// docs/plugins.md what is said. Call with the LVGL lock held.
class PluginApp {
 public:
  using json = nlohmann::json;
  struct Links {
    std::function<void(const char *event, json value)> tell;  // Lua
    std::function<void()> wake;        // the thread that calls tend()
    std::function<void(pid_t)> left;   // has closed connections and may take a moment to end
    std::string data;                  // the plugin's folder for what is kept
  };

  // parent: nullptr for one without a picture. "" or what is wrong with the props
  static std::string wrong_with(const json &props, const std::string &folder);
  // room: what the page has for it
  PluginApp(lv_obj_t *parent, const lv_point_t &room, const json &props, std::string folder, Links links);
  ~PluginApp();
  PluginApp(const PluginApp &) = delete;
  PluginApp &operator=(const PluginApp &) = delete;

  lv_obj_t *get_container() { return obj; }
  void open(bool on);  // its page
  void start();
  void stop();
  std::string send(json value);  // to the program; "" or why not
  void set_printing(bool on);
  void set_screen(const std::string &state);
  void set_arguments(const json &list);  // from its next start on

  // For the thread that has the processes. Starts, ends and limits it, and asks for
  // the next picture; when to call again
  double tend(double now, double look_every);
  bool runs() const { return pid != 0; }
  pid_t process() const { return pid; }
  void heard(const std::vector<json> &lines);
  void gone(const std::string &why);  // by itself; "" when nothing was wrong
  double processor = 0;  // percent of a core, lately
  long memory_kb = 0;
  PluginProcess::Talk talk;

 private:
  std::string begin();
  void end();
  void failed(const std::string &why);
  void say(json event);
  void show(const json &op);
  bool enlarge();
  void read_row(int y, uint32_t *to) const;
  void copy(int x1, int y1, int x2, int y2);
  void touched(lv_event_t *e);
  void say_touch(int finger, const lv_point_t &at, bool down);
  lv_point_t in_picture(const lv_point_t &at) const;
  void hint_text(const std::string &text);
  double period() const;

  const std::string folder, run;
  const Links links;
  std::vector<std::string> arguments;
  int width = 0, height = 0;          // of its picture
  int shown_w = 0, shown_h = 0;       // on the screen
  double pictures = 30;               // a second, at most
  long most_memory_kb;
  const bool palette;                 // a pixel is a byte: which of the 256 colours before them
  bool smooth;                        // where the 2D engine makes it larger
  bool background;

  lv_obj_t *obj = nullptr, *image = nullptr, *hint = nullptr;
  lv_draw_buf_t *shown = nullptr;     // a copy: what it draws meanwhile is not seen
  lv_draw_buf_t *unscaled = nullptr;  // another that the 2D engine makes the first of, if it can
  uint8_t *numbers = nullptr;         // the same for one with a palette
  const uint32_t *drawn = nullptr;    // the memory it draws in
  std::vector<uint32_t> colours;      // its palette when it was last shown
  size_t drawn_size = 0;
  std::vector<int> columns;           // the picture's, for each of the screen's

  pid_t pid = 0;
  bool wanted = false, visible = false, printing = false;
  std::string screen = "awake";
  bool asked = false;                 // for a picture that has not come
  json early;                         // one that came without, until its turn
  double next_picture = 0;
  double checked = 0, used = 0;
  int heavy = 0;
  int last_x = -1, last_y = -1;
  std::unique_ptr<PluginFingers> fingers;  // for one that wants more than one
};

#endif  // __PLUGIN_APP_H__
