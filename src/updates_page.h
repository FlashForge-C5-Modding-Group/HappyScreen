#ifndef __UPDATES_PAGE_H__
#define __UPDATES_PAGE_H__

#ifndef COSMOS

#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <mutex>
#include <string>
#include <vector>

// What Moonraker's update manager can update, in Settings. It exists only while
// it is looked at: nothing is asked, kept or drawn before open() or after
// close(), and Moonraker is told to look for updates only by its button.
class UpdatesPage {
 public:
  UpdatesPage(KWebSocketClient &c, std::mutex &l, lv_obj_t *p);

  // both hold the LVGL lock
  void open();
  void close();
  // Moonraker is back, perhaps after updating itself
  void reconnected();

  // Moonraker updating Klipper can take over 200 MB, which a printer with 256 MB
  // does not have: there it is warned about first.
  bool small_memory;

  // what an update brings, a line each: the subjects of its commits, or the
  // packages of the system
  static std::string changes_of(const json &info);

 private:
  struct Entry {
    std::string name;  // Moonraker's
    std::string detail;
    std::string changes;
    bool available;
    bool broken;
  };

  void request_status();
  void handle_status(json &j);
  void render();
  void show_message(const std::string &text);
  void check_next();
  void show_changes(size_t index);
  void close_changes();
  void ask(const std::string &name);
  void update();
  void handle_progress(json &j);

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  lv_obj_t *page;
  bool is_open = false;
  bool listening = false;
  std::vector<Entry> entries;
  std::vector<std::string> to_check;  // still to look up, last first
  std::string chosen;    // the one asked about
  std::string updating;  // stays over close()
  std::string error;     // of the last check or update
  lv_obj_t *summary = nullptr;
  lv_obj_t *sheet = nullptr;    // the changes of the chosen one
  lv_obj_t *progress = nullptr;  // the line under the one that is updating
};

#endif
#endif  // __UPDATES_PAGE_H__
