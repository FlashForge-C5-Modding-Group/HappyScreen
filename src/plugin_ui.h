#ifndef __PLUGIN_UI_H__
#define __PLUGIN_UI_H__

#include "button_container.h"
#include "home_pages.h"
#include "hv/json.hpp"
#include "lvgl/lvgl.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <sys/types.h>
#include <vector>

class PluginApp;
class PluginStage;

// The home screen and the control page, as a plugin's tiles need them
struct PluginHome {
  lv_obj_t *shelf = nullptr;
  std::function<void(HomeWidget)> add;
  std::function<void(const std::string &id)> remove;
  // the same tile once more, on the control page: always there, also when the user has none on a home page
  std::function<void(const std::string &id, lv_obj_t *tile)> add_control;
  std::function<void(const std::string &id)> remove_control;
};

// Everything on the screen that is one plugin's: tiles, and pages with what is on
// them. All of it goes with this. Call with the LVGL lock held.
class PluginUi {
 public:
  using json = nlohmann::json;
  static constexpr size_t MOST = 400;  // things, those on a stage apart

  struct Links {
    std::function<void(json)> emit;   // an event for the plugin
    std::function<void()> wake;       // the thread that has the apps' processes
    std::function<void(pid_t)> left;  // an app's that is about to end
    std::string data;                 // the folder for what the apps keep
  };
  PluginUi(std::string plugin, std::string folder, PluginHome &home, Links links);
  ~PluginUi();
  PluginUi(const PluginUi &) = delete;
  PluginUi &operator=(const PluginUi &) = delete;

  // new, set, animate, remove, open, close, send, start and stop; "" or what is wrong
  std::string apply(const json &op);
  // The printer's objects that something here shows a value of, with the fields it
  // needs, and those values
  using Wanted = std::map<std::string, std::set<std::string>>;
  void objects(Wanted &wanted) const;
  void show_values(const std::string &object, const json &values);
  void set_printing(bool on);
  void set_screen(const std::string &state);
  std::vector<PluginApp *> apps() const;
  bool has_page() const;
  void open_first_page();

  static std::string text_of(const json &value);
  // "%.1f°" or "%s": one value, and nothing that printf could trip over
  static std::string format(const json &value, const std::string &format);
  // "#ff8800", or one of the theme's by name
  static lv_color_t colour_of(const std::string &text, lv_color_t usual);
  // a file of the plugin's own, "" when it is not
  static std::string file_in(const std::string &folder, const std::string &name);

 private:
  struct Binding {
    std::string property, object, field, of, format;
    double scale = 1, offset = 0;
  };
  struct Item {
    PluginUi *ui;
    int id;
    std::string kind;
    int parent = 0;
    bool full = false;  // a page that is the whole screen
    int page = 0;                          // a tile's: opened by a tap
    lv_obj_t *obj = nullptr;
    lv_obj_t *control = nullptr;           // the switch, slider, bar, table or chart
    lv_obj_t *value = nullptr;             // its figure
    lv_obj_t *body = nullptr;              // a page's
    std::string key, name, format;
    double low = 0, high = 100;
    std::set<std::string> events;
    std::vector<Binding> bindings;
    std::unique_ptr<ButtonContainer> button;
    std::unique_ptr<ButtonContainer> twin;  // a tile's, on the control page
    lv_obj_t *twin_bar = nullptr;
    std::unique_ptr<PluginStage> stage;
    std::unique_ptr<PluginApp> app;
    bool open = false;
    // a graph's
    std::vector<lv_chart_series_t *> series;
    std::vector<double> latest;
    std::vector<lv_obj_t *> figures;
    std::vector<std::string> formats;
    lv_timer_t *sampler = nullptr;
    bool fixed_range = false;
    ~Item();
  };

  std::string create(int id, const std::string &kind, int parent, const json &props);
  std::string create_tile(Item &item, const json &props);
  std::string create_app(std::unique_ptr<Item> item, const Item *page, const json &props);
  void create_page(Item &item, const json &props);
  void create_graph(Item &item, lv_obj_t *parent, const json &props);
  std::string set(Item &item, const json &props);
  void set_value(Item &item, const json &value);
  static void set_tile_text(Item &item, const std::string &text);
  static void set_progress(lv_obj_t *tile, lv_obj_t *&bar, const json &value);
  void bind(Item &item, const std::string &property, const json &binding);
  void sample(Item &item);
  void open(Item &item);
  void close(Item &item);
  void remove(int id);
  void tell(const Item &item, const char *event, json value = nullptr);
  lv_obj_t *line(lv_obj_t *parent);

  std::string plugin;
  std::string folder;
  PluginHome &home;
  Links links;
  std::map<int, std::unique_ptr<Item>> items;
  std::map<int, int> stage_of;  // what is on a stage, and on which
  bool printing = false;
  std::string screen = "awake";
};

#endif  // __PLUGIN_UI_H__
