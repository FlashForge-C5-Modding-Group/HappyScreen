#ifndef __PLUGIN_STAGE_H__
#define __PLUGIN_STAGE_H__

#include "hv/json.hpp"
#include "lvgl/lvgl.h"
#include "plugin_fingers.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Where a plugin has things that move: a game, a drawing. The plugin says what
// there is and how fast it goes; moving, edges, hits and drawing are done here,
// for each picture. In units of the plugin's own, that fill the page. Call with
// the LVGL lock held.
class PluginStage {
 public:
  using json = nlohmann::json;
  static constexpr size_t MOST = 300;  // things on it

  // emit is given what happens on it, without the "id" of the stage
  // room: what the page has for it
  PluginStage(lv_obj_t *parent, const lv_point_t &room, const json &props, std::string folder, std::function<void(json)> emit);
  ~PluginStage();
  PluginStage(const PluginStage &) = delete;
  PluginStage &operator=(const PluginStage &) = delete;

  lv_obj_t *get_container() { return obj; }
  void set(const json &props);
  // "" when it worked
  std::string add(int id, const std::string &shape, const json &props);
  bool set(int id, const json &props);
  bool animate(int id, const json &to, int ms);
  bool remove(int id);

  void run(bool on);             // its page is open
  void set_printing(bool on);    // fewer pictures, and none for the plugin
  void step(float dt);           // s; the timer's

 private:
  struct Slide {
    float from, to;
  };
  struct Sprite {
    std::string shape;
    float x = 0, y = 0, w = 10, h = 10, vx = 0, vy = 0;
    lv_color_t colour;
    std::string text, group, edge, follow, align, file;
    int size = 14;
    float radius = 0;
    float opacity = 1;
    bool hidden = false;
    lv_obj_t *picture = nullptr;  // an image's
    std::map<char, Slide> slides;  // x, y, w, h, o
    float slide_time = 0, slid = 0;
  };
  struct Pair {
    std::string a, b;
    bool bounce;
  };

  void read(Sprite &sprite, const json &props);
  void place_picture(Sprite &sprite);
  lv_area_t area(const Sprite &sprite) const;
  void invalidate(const Sprite &sprite);
  float &value(Sprite &sprite, char which);
  bool move(int id, Sprite &sprite, float dt);
  void find_hits();
  void touched(lv_event_t *e);
  void say_touch(int finger, const lv_point_t &at, bool down);
  void draw(lv_layer_t *layer);
  void send(json event, std::initializer_list<int> moved);
  void wake();

  lv_obj_t *obj;
  std::string folder;
  std::function<void(json)> emit;
  lv_timer_t *timer;
  float width, height, scale;
  std::map<int, Sprite> sprites;
  std::vector<Pair> pairs;
  std::set<std::pair<int, int>> touching;
  bool wants_frame = false, wants_touch = false, wants_swipe = false, wants_edge = false;
  bool running = false, printing = false;
  float frame_time = 0;
  uint32_t stepped = 0;
  std::unique_ptr<PluginFingers> fingers;  // for one that wants more than one
};

#endif  // __PLUGIN_STAGE_H__
