#ifndef __PREHEAT_POPOUT_H__
#define __PREHEAT_POPOUT_H__

#include "button_container.h"
#include "numpad.h"
#include "selector.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <memory>
#include <string>
#include <vector>

// "PLA 220/60, PETG 240/75": a name, then the nozzle and bed temperatures.
// Entries that do not read that way are left out.
struct PreheatPreset {
  std::string name;
  int nozzle;
  int bed;
};
std::vector<PreheatPreset> parse_preheat_presets(const std::string &text);
std::string preheat_presets_text(const std::vector<PreheatPreset> &presets);
// the user's, or the ones a new printer comes with
std::vector<PreheatPreset> preheat_presets();

// A page that heats the nozzle in use, the bed or both for a material, showing
// how far they are.
class PreheatPopout {
 public:
  explicit PreheatPopout(KWebSocketClient &ws) : ws(ws) {}
  ~PreheatPopout();

  // caller holds lv_lock for all of these
  void open(int navigation);  // from x to the right edge, beside the sidebar
  void close();
  // the temperatures or targets changed
  void update();

 private:
  void choose(size_t index);
  void cool_down();
  std::string extruder() const;

  KWebSocketClient &ws;
  lv_obj_t *page = nullptr;
  std::unique_ptr<ButtonContainer> header;
  lv_obj_t *nozzle_label = nullptr;
  lv_obj_t *bed_label = nullptr;
  std::unique_ptr<Selector> parts;
  std::vector<lv_obj_t *> cards;
  std::vector<PreheatPreset> presets;
};

// The page for changing the presets' temperatures, each saved as it is typed.
class PreheatEditor {
 public:
  ~PreheatEditor();
  void open();
  void close();

 private:
  void edit(lv_event_t *e);

  lv_obj_t *page = nullptr;
  std::unique_ptr<ButtonContainer> header;
  std::unique_ptr<Numpad> numpad;
  std::vector<PreheatPreset> presets;
};

#endif  // __PREHEAT_POPOUT_H__
