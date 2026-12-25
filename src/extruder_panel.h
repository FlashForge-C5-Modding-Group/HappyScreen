#ifndef __EXTRUDER_PANEL_H__
#define __EXTRUDER_PANEL_H__

#include "websocket_client.h"
#include "heat_eta.h"
#include "notify_consumer.h"
#include "selector.h"
#include "numpad.h"
#include "button_container.h"
#include "mmu_backend.h"
#include "lvgl/lvgl.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class ExtruderPanel : public NotifyConsumer {
 public:
  ExtruderPanel(KWebSocketClient &ws, std::mutex &l);
  ~ExtruderPanel();

  void foreground();
  void background();
  lv_obj_t *get_container() { return panel_cont; }
  void consume(json &j);
  // The filament unit's slots, none without one. Each that shares a head gets a
  // button beside the heads', and Load and Unload are then for it. Caller holds
  // lv_lock.
  void set_slots(const std::vector<MmuSlot> &now);
  // asked about a slot, and told to load it or take it out
  std::function<bool(int slot)> can_load, can_unload;
  std::function<void(int slot)> load_slot, unload_slot;
  void handle_callback(lv_event_t *e);

  static void _handle_callback(lv_event_t *event) {
    static_cast<ExtruderPanel *>(event->user_data)->handle_callback(event);
  }

 private:
  KWebSocketClient &ws;
  lv_obj_t *panel_cont;
  std::vector<std::string> temp_options;
  std::vector<const char*> temp_option_map;
  uint32_t temp_default_idx;
  std::vector<std::string> length_options;
  std::vector<const char*> length_option_map;
  uint32_t length_default_idx;
  std::vector<std::string> speed_options;
  std::vector<const char*> speed_option_map;
  uint32_t speed_default_idx;

  ButtonContainer back_btn;
  lv_obj_t *body;
  lv_obj_t *heads;      // a button per tool, when there are several
  lv_obj_t *heat_card;  // the nozzle's temperature in a ring, and what it can be set to
  lv_obj_t *ring;
  lv_obj_t *temp_label;
  lv_obj_t *target_label;
  lv_obj_t *material_label;  // what the chosen tool has in it, on its colour
  lv_obj_t *presets;
  lv_obj_t *actions;
  ButtonContainer load_btn;
  ButtonContainer unload_btn;
  lv_obj_t *move_card;  // pushing or pulling an exact length
  Selector length_selector;
  Selector speed_selector;
  lv_obj_t *move_row;
  lv_obj_t *retract_btn;
  lv_obj_t *extrude_btn;
  lv_obj_t *heat_btn;  // in place of those two while the nozzle is cold
  std::string active_extruder = "extruder";
  // what can be loaded: a head with its own filament path, or a unit's slot
  struct Tool {
    std::string label;
    std::string extruder;
    int slot;            // -1 for a head
    int holds;           // the slot that says what filament is in it, -1 unknown
  };
  std::vector<std::string> extruders;
  std::vector<MmuSlot> slots;
  std::vector<Tool> tools;
  std::string shown_tools;   // the buttons there are
  std::string chosen_slot;   // the name of the last one picked
  uint32_t temp_idx;
  int temperature = 0;
  int target = 0;
  uint32_t moved_at = 0;

  void refresh_extruders();
  void set_active_extruder(const std::string &name);
  void build_tools();
  void show_tools();
  int current_tool() const;  // -1 before the first are known
  const MmuSlot *current_filament() const;  // null when nothing says
  void select_tool(size_t index);
  void select_extruder(const std::string &name);
  void show_heat();
  void show_material();
  void show_move();
  // what to heat to for moving filament: the heat that is on, or what suits the
  // filament, or the last preset picked here
  int moving_heat() const;
  void ask_temperature();
  // the head in use's min_temp or max_temp, or unknown
  double temp_limit(const char *key, double unknown) const;
  std::unique_ptr<Numpad> numpad;  // made when it is first asked for
  int shown_temperature = -1;  // what show_heat last drew
  int shown_target = -1;
  std::string shown_material;
  std::string shown_heat;  // on heat_btn, "" while it is hidden
  int melts = 170;         // filament moves from here on
  HeatEta eta;
  const char *chosen_temp() const;
};

#endif // __EXTRUDER_PANEL_H__
