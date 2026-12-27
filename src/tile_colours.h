#ifndef __TILE_COLOURS_H__
#define __TILE_COLOURS_H__

#include "colour_picker.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <string>
#include <vector>

// The colours of the control page's tiles, and the popout that changes them.
// It exists only while it is open. All hold the LVGL lock.
class TileColours {
 public:
  struct Tile {
    const char *id;
    const char *name;
    const lv_image_dsc_t *icon;
    lv_color_t usual;
  };

  ~TileColours() { close(); }

  // the one chosen for a tile, or else its usual one
  static lv_color_t of(const std::string &id, lv_color_t usual);

  void open(const std::string &id);
  void close();

  std::vector<Tile> tiles;
  std::function<void(const Tile &)> changed;  // a tile has another colour now

 private:
  void choose(const std::string &hex);  // "" for the usual one
  void refresh();

  lv_obj_t *overlay = nullptr;
  lv_obj_t *title = nullptr;
  lv_obj_t *reset = nullptr;
  lv_obj_t *strip = nullptr;
  lv_obj_t *swatches = nullptr;
  size_t selected = 0;
  ColourPicker picker;
};

#endif  // __TILE_COLOURS_H__
