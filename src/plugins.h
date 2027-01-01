#ifndef __PLUGINS_H__
#define __PLUGINS_H__

#include "hv/json.hpp"
#include "plugin_process.h"
#include "plugin_ui.h"
#include "plugin_uses.h"
#include "websocket_client.h"

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <sys/types.h>
#include <thread>
#include <utility>
#include <vector>

// HappyPlugins: what others add to the screen. Each is a folder in plugins/ with
// a plugin.json and Lua code, and runs in a process of its own, so that one that hangs, crashes
// or takes too much is ended and nothing else is. A thread here reads what they
// say; the screen never waits for one. Without a plugin that is on there is no
// thread and nothing is followed. See docs/plugins.md.
//
// None runs before it was turned on by hand, also not the ones that are just put
// into the folder. What it can do beyond its own pages (G-code, Moonraker, apps) is
// allowed with that. All of it goes through apply_one(), which stops what was not.
class Plugins {
 public:
  struct Info {
    std::string id, name, version, description;
    bool enabled;
    bool runs;
    std::string problem;  // why it does not
    double processor;     // percent of a core, lately
    long memory_kb;       // that it does not share
    bool has_page;
    bool asks;        // it is on, but wants more than was allowed: it waits for allow()
    PluginUses uses;  // what there is to allow
  };

  // next to the program, or where HAPPY_PLUGINS_DIR says
  static std::string default_folder();
  static bool any(const std::string &folder);
  static std::vector<std::string> folders(const std::string &folder);  // of plugins, in it

  Plugins(KWebSocketClient &ws, std::mutex &lv_lock, PluginHome home, std::string folder);
  ~Plugins();  // without the lock

  // The rest with the LVGL lock held. Every few seconds: what is new in the
  // folder, has changed or is gone. false when there is nothing left in it.
  bool tend();
  bool tell_new = false;  // whether it says so when there is another one
  static void forget_all();  // which were on, when there is none left
  void klipper_ready();  // all of its values are new
  void consume(const json &status);  // these are
  void set_screen(const std::string &state);  // "awake", "screensaver" or "sleep"
  // what of the printer has to be asked for, only while a plugin runs that shows it
  PluginUi::Wanted wanted() const;
  std::vector<Info> list() const;
  // Off forgets what was allowed: turning it on asks again
  void enable(const std::string &id, bool on);
  void allow(const std::string &id, const PluginUses &uses);  // and turns it on
  void open(const std::string &id);
  std::function<void()> changed;  // the list
  // before this program becomes another: it keeps its number, so they would not notice
  static void end_all();
  static inline double patience = 1;  // a test has less

 private:
  struct Watch {
    std::string object;
    std::vector<std::string> fields;
    double every = 0.5;
    double due = 0;
    json last;
    bool waiting = false;  // there is something newer than last
  };
  struct Plugin {
    std::string id, folder, name, version, description, main, stamp, problem;
    bool found = true, enabled = false, reload = false, asks = false;
    std::set<std::string> allowed;
    PluginUses uses, caught;  // the latter is in the former too, and was not seen in the code
    pid_t pid = 0;
    PluginProcess::Talk talk;
    std::deque<json> events;
    bool busy = false;        // has not answered the last events
    bool answered = false;    // it did once
    double asked = 0;         // when it was given them
    double start_at = 0;      // not before
    std::deque<double> ends;    // when it went wrong
    std::deque<double> errors;  // of its own
    double checked = 0, used = 0, processor = 0;
    long memory_kb = 0;
    std::map<int, Watch> watches;
    std::unique_ptr<PluginUi> ui;
  };
  struct Leaving {
    pid_t pid;
    double kill_at;
  };

  void scan();
  bool check_allowed(Plugin &plugin);
  bool may(Plugin &plugin, const std::string &kind, const std::string &name);
  bool any_to_run() const;
  void run();
  void start(Plugin &plugin, double now);
  void end(Plugin &plugin, bool at_once);
  void went_wrong(Plugin &plugin, const std::string &why, bool for_good);
  void reap(double now);
  void apply(Plugin &plugin, const json &ops);
  std::string apply_one(Plugin &plugin, const json &op, bool *follows);
  void answer(const std::string &id, pid_t pid, int reply, json &data);
  void give(Plugin &plugin, json event);
  void pump(Plugin &plugin);
  void check_use(Plugin &plugin, double now);
  void offer(Plugin &plugin, int id, Watch &watch, double now);
  void follow_objects();
  void refresh();  // what is fresh, from State
  void show_to(Plugin &plugin, const std::string &object);
  void show(const std::string &object);
  void wake();

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  PluginHome home;
  const std::string folder;
  std::map<std::string, std::unique_ptr<Plugin>> plugins;
  std::vector<Leaving> leaving;
  std::shared_ptr<int> alive = std::make_shared<int>(0);  // answers can come after the end
  // the printer's objects that are looked at, and their values as they are
  std::set<std::string> followed, fresh;
  json values = json::object();
  bool printing = false;
  std::string screen = "awake";
  bool stopping = false;
  bool active = false;  // the thread is
  int wake_pipe[2] = {-1, -1};
  std::thread thread;
};

#endif  // __PLUGINS_H__
