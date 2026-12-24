#ifndef __DRYER_PANEL_H__
#define __DRYER_PANEL_H__

#include "hv/json.hpp"
#include "lvgl/lvgl.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

using json = nlohmann::json;

// The boxes that dry filament: Anycubic's ACE units and the two chambers of
// FlashForge's VDS. A printer uses one or the other, an ACE before a VDS, and it
// has a page beside the filament one, on a strip of tabs over it. Everything here holds lv_lock.
class DryerPanel {
 public:
  explicit DryerPanel(std::function<void(const std::string &)> send) : send(std::move(send)) {}

  struct Box {
    std::string name;     // Klipper's: a chamber's letter, or an ACE's unit
    std::string title;    // on its card
    bool connected = false;
    std::string problem;  // instead of what it does, "" when nothing is wrong
    bool drying = false;
    int temperature = 0;
    int target = 0;       // 0 when it does not say
    int humidity = -1;    // -1 without a sensor
    int minutes_left = 0;
    int hottest = 85;
    struct Spool {
      std::string material;
      std::string vendor;
      std::string colour;
      bool filled;
      bool operator==(const Spool &other) const {
        return material == other.material && vendor == other.vendor && colour == other.colour && filled == other.filled;
      }
    };
    std::vector<Spool> spools;
  };

  // Looks for them in what Klipper reports: call it on every connect. One that
  // is set up but has not answered since the start is not there.
  void detect();
  // one of them answered for the first time
  std::function<void()> found;
  bool available() const { return !aces.empty() || !chambers.empty(); }
  // the strip and the pages, on tab; filament: there is a page of that too
  void attach(lv_obj_t *tab, bool filament);
  void show_filament();
  // a status update of Klipper's, already in State
  void consume(const json &update);

  // tests
  const std::vector<Box> &units(bool vds) const { return vds ? chambers : aces; }
  void show(bool vds);
  void start(const Box &box, int temperature, int hours, bool keep_dry);
  // starts, or first says so when that is too hot for what is in the box
  void ask(const Box &box, int temperature, int hours, bool keep_dry);
  // the hottest a material is to be dried at, 0 for one it does not know
  static int limit_of(const std::string &material);

 private:
  enum class Page { Filament, Ace, Vds };
  struct Card {
    lv_obj_t *status;
    lv_obj_t *temperature;
    lv_obj_t *humidity;
    lv_obj_t *button;
  };

  void read();
  void open(Page page);
  void build();
  void refresh();
  void add_card(size_t index);
  void press(size_t index);
  void stop(const Box &box);
  void open_sheet(const Box &box);
  void close_sheet();
  void warn(const std::string &material, int limit);
  void show_numbers();
  Box both() const;
  std::vector<Box> &shown() { return page == Page::Vds ? chambers : aces; }

  std::function<void(const std::string &)> send;
  std::vector<Box> aces;
  std::vector<Box> chambers;
  std::vector<Box::Spool> loaded;  // on a printer with a VDS; in which chamber is not known
  std::set<std::string> ace_seconds;  // count their time left in seconds
  std::set<std::string> answered;     // by Klipper's name for the object
  std::vector<bool> kept_dry;     // chambers told to stay dry since the start

  Page page = Page::Filament;
  std::vector<Page> pages;  // as they are on the strip
  std::vector<std::string> names;
  std::vector<const char *> map;
  lv_obj_t *tab = nullptr;
  lv_obj_t *strip = nullptr;
  lv_obj_t *body = nullptr;
  std::vector<Card> cards;
  lv_obj_t *dry_both = nullptr;
  lv_obj_t *stop_both = nullptr;
  // told to start or stop, and not there yet
  uint32_t asked_at = 0;
  std::string asked;
  bool asked_to_dry = false;

  // the sheet to start from
  lv_obj_t *sheet = nullptr;
  Box chosen;
  int temperature = 55;
  int hours = 8;
  bool keep_dry = false;
  lv_obj_t *temperature_label = nullptr;
  lv_obj_t *hours_label = nullptr;
  lv_obj_t *keep_switch = nullptr;
};

#endif  // __DRYER_PANEL_H__
