#ifndef __FILAMENT_CARD_H__
#define __FILAMENT_CARD_H__

#include "mmu_backend.h"
#include "lvgl/lvgl.h"

#include <string>
#include <vector>

// Home screen card: every slot as a disc of its filament's colour, the loaded
// one ringed and named underneath.
class FilamentCard {
 public:
  FilamentCard(lv_obj_t *parent, lv_event_cb_t cb, void *user_data);

  lv_obj_t *get_container() { return cont; }
  // loaded: index into slots, -1 for none; detail names it
  void update(const std::vector<MmuSlot> &slots, int loaded, const std::string &detail);

 private:
  // the discs as big as there is room for all of them
  void fit();

  lv_obj_t *cont;
  lv_obj_t *title;
  lv_obj_t *discs;
  lv_obj_t *detail_label;
  // what is on screen, so the frequent status updates redraw nothing
  std::string shown;
};

#endif  // __FILAMENT_CARD_H__
