#ifndef __PREHEAT_POPOUT_H__
#define __PREHEAT_POPOUT_H__

#include "button_container.h"
#include "numpad.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <memory>
#include <string>
#include <vector>

// "PLA 220/60, ABS 250/100/65": a name, then the nozzle, bed and chamber
// temperatures, the last only where it is not the material's usual one.
// Entries that do not read that way are left out.
struct PreheatPreset {
  std::string name;
  int nozzle;
  int bed;
  int chamber = 0;  // 0: none
};
std::vector<PreheatPreset> parse_preheat_presets(const std::string &text);
std::string preheat_presets_text(const std::vector<PreheatPreset> &presets);
// the user's, or the ones a new printer comes with
std::vector<PreheatPreset> preheat_presets();

// "heater_generic chamber_heater", or "" on a printer without one
std::string chamber_heater();

// The nozzles that can be heated apart, by number. Only real toolheads: many
// filaments in one nozzle (an ACE, any MMU) have T commands but no heater each.
std::vector<std::string> nozzle_heaters();

// A page that heats for a material what is chosen of the nozzles, the bed and
// the chamber, showing how far they are.
class PreheatPopout {
 public:
  explicit PreheatPopout(KWebSocketClient &ws) : ws(ws) {}
  ~PreheatPopout();

  // caller holds lv_lock for all of these
  void open(int navigation);  // from x to the right edge, beside the sidebar
  void close();
  // the temperatures or targets changed
  void update();
  // Klipper is starting again, with its own idle timeout
  void reset();

 private:
  enum class Part { Nozzle, Bed, Chamber };
  struct Heater {
    std::string id;
    Part part;
    lv_obj_t *card;
    lv_obj_t *value;
  };

  void add_heaters(lv_obj_t *body);
  void add_endless(lv_obj_t *body);
  void toggle(lv_obj_t *card);
  void set_endless(bool on);
  void show_endless();
  static int wanted(const Heater &heater, const PreheatPreset &preset);
  void choose(size_t index);
  void cool_down();

  KWebSocketClient &ws;
  lv_obj_t *page = nullptr;
  std::unique_ptr<ButtonContainer> header;
  std::vector<Heater> heaters;
  lv_obj_t *endless_switch = nullptr;  // none where Klipper has no idle timeout
  lv_obj_t *endless_detail = nullptr;
  bool endless = false;    // as last asked for
  uint32_t asked_at = 0;   // ms, 0 once Klipper has said so
  std::vector<lv_obj_t *> cards;
  std::vector<PreheatPreset> presets;
};

// The page for the presets: which there are, what they are called and how hot
// each is. Every change is saved at once.
class PreheatEditor {
 public:
  ~PreheatEditor();
  void open();
  void close();

 private:
  void build();
  void edit(lv_event_t *e);
  void save();
  void open_name(size_t index);  // presets.size() for another one
  void take_name();
  void close_name();
  void move(int by);
  void show_place();
  void remove();
  void ask_restore();

  lv_obj_t *page = nullptr;
  lv_obj_t *body = nullptr;
  lv_obj_t *naming = nullptr;    // the keyboard's popout
  lv_obj_t *typed = nullptr;
  lv_obj_t *place = nullptr;     // "2 / 6": the popout covers the list
  lv_obj_t *question = nullptr;
  size_t named = 0;
  std::unique_ptr<ButtonContainer> header;
  std::unique_ptr<Numpad> numpad;
  std::vector<PreheatPreset> presets;
};

#endif  // __PREHEAT_POPOUT_H__
