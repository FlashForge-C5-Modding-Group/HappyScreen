#ifndef __FILAMENT_SETUP_H__
#define __FILAMENT_SETUP_H__

#include "mmu_backend.h"
#include "numpad.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Says what filament a slot holds, one question per screen: material, brand,
// colour, how much is left. Nothing is sent before Save. All calls need lv_lock.
class FilamentSetup {
 public:
  struct Filament {
    std::string material;
    std::string colour;
    int weight = 0;        // grams left, 0 unknown
    std::string vendor;
  };

  ~FilamentSetup();

  // inserted: the filament just went in, so ask first whether to set it up;
  // before is what the slot held last ("" material if unknown)
  void open(MmuBackend *backend, int slot, const std::vector<std::string> &materials,
            const std::vector<std::string> &vendors,
            bool inserted, const Filament &before);
  void close(bool saved = false);
  bool is_open() const { return backend != NULL; }
  // the backend's slots changed: closes if the slot or its filament is gone
  void update();

  // shows a colour picker starting on a colour, then calls back with the pick
  std::function<void(const std::string &, std::function<void(const std::string &)>)> pick_colour;
  std::function<void(bool saved)> closed;

  static void _handle_tile(lv_event_t *e) { ((FilamentSetup*)e->user_data)->handle_tile(e); }
  static void _handle_footer(lv_event_t *e) { ((FilamentSetup*)e->user_data)->handle_footer(e); }

 private:
  enum class Step { Ask, Material, Vendor, Colour, Amount };
  enum Footer { BACK, LATER, SAVE, SAVE_LOAD, OTHER };

  void create();
  void show(Step step);
  void show_progress();
  void add_recent();
  void remember() const;
  lv_obj_t *add_tile(const char *text, int value, int cols, bool chosen);
  void add_footer(const char *text, Footer action, bool primary);
  void handle_tile(lv_event_t *e);
  void handle_footer(lv_event_t *e);
  void save(bool load);
  void set_weight(int grams);
  // one that is not in the list, on a keyboard
  void type_other();
  void take_typed();
  void close_typing();
  int slot_index() const;  // -1 once the slot is gone

  MmuBackend *backend = NULL;
  std::string slot_name;   // slots are rebuilt on every refresh
  std::vector<std::string> materials;
  std::vector<std::string> vendors;  // the ones in use first
  std::vector<Filament> recent;      // set up lately, the newest first
  Filament before, draft;
  // draft.weight is what the screen shows; sent only once chosen
  bool weight_chosen = false;
  bool inserted = false;
  bool had_filament = false;
  Step step = Step::Ask;

  lv_obj_t *cont = NULL;
  lv_obj_t *typing = NULL;
  lv_obj_t *typed = NULL;  // the entry on it
  lv_obj_t *title = NULL;
  lv_obj_t *progress = NULL;  // a mark for each step, beside the title
  lv_obj_t *body = NULL;
  lv_obj_t *footer = NULL;
  std::unique_ptr<Numpad> numpad;  // a child of cont
};

#endif // __FILAMENT_SETUP_H__
