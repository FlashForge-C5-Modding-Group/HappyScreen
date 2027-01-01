#ifndef __DRYER_PANEL_H__
#define __DRYER_PANEL_H__

#include "hv/json.hpp"
#include "lvgl/lvgl.h"

#include <functional>
#include <map>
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
    int percent = -1;     // of the drying done, -1 when it is not known how long it takes
    int hottest = 85;
    // An ACE 2 that Kalico can have dry by itself from some humidity on: 0 for the others
    int dry_from = 0;
    int dry_at = -1;       // what it was told for that: 0 goes by the material, -1 cannot be told
    bool dries_itself = false;
    bool gave_up = false;  // still humid after a few times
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
    lv_obj_t *progress;  // the row of the two below, only while it dries
    lv_obj_t *bar;
    lv_obj_t *finish;
    int64_t finish_at;
  };

  void read();
  void open(Page page);
  void build();
  void refresh();
  void add_card(size_t index);
  // more than fit one under the other: two side by side, with less said
  bool compact() const { return page == Page::Ace && aces.size() > 2; }
  void show_progress(Card &card, const Box &box);
  void press(size_t index);
  void stop(const Box &box);
  // on the sheet of a box that can dry by itself
  void add_automatic(lv_obj_t *on, int32_t third);
  void set_automatic();
  void show_automatic();
  void open_sheet(const Box &box);
  void close_sheet();
  void warn(const std::string &material, int limit);
  // what is in the box, as far as that is known
  const std::vector<Box::Spool> &inside(const Box &box) const;
  // the one of them that can take the least heat, nullptr when none is known
  const Box::Spool *most_delicate(const Box &box) const;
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
  // The VDS only says what is left: the longest that was since it began, 0
  // while idle. None for a chamber that was already drying at the first look.
  std::map<std::string, int> whole;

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
  lv_obj_t *automatic_switch = nullptr;
  lv_obj_t *automatic_humidity = nullptr;
  lv_obj_t *automatic_temperature = nullptr;
};

#endif  // __DRYER_PANEL_H__
