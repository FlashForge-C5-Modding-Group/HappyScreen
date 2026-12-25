#include "tile_colours.h"

#include "accent.h"
#include "config.h"
#include "i18n.h"
#include "mmu_panel.h"  // create_popout, parse_colour
#include "theme.h"

#include <fmt/core.h>

#include <map>
#include <sstream>

using namespace Theme;

namespace {

constexpr const char *KEY = "tile_colours";
constexpr const char *GREY = "424951";

using Chosen = std::map<std::string, std::string>;

// "fans 3B93C4, light D9A21B"
Chosen chosen() {
  Chosen out;
  std::istringstream text(Config::get_instance()->get<std::string>(std::string("/ui/") + KEY));
  for (std::string part; std::getline(text, part, ',');) {
    std::istringstream words(part);
    std::string id, hex;
    if (words >> id >> hex) {
      out[id] = hex;
    }
  }
  return out;
}

std::string swatch_hex(size_t i) {
  return i < std::size(Accent::PRESETS) ? Accent::PRESETS[i] + 2 : GREY;
}

std::string hex_of(lv_color_t colour) {
  lv_color32_t c;
  c.full = lv_color_to32(colour);
  return fmt::format("{:02X}{:02X}{:02X}", c.ch.red, c.ch.green, c.ch.blue);
}

}  // namespace

lv_color_t TileColours::of(const std::string &id, lv_color_t usual) {
  const Chosen all = chosen();
  const auto found = all.find(id);
  lv_color_t colour;
  return found != all.end() && parse_colour(found->second, &colour) ? colour : usual;
}

void TileColours::open(const std::string &id) {
  close();
  selected = 0;
  for (size_t i = 0; i < tiles.size(); i++) {
    if (id == tiles[i].id) {
      selected = i;
    }
  }
  const auto cb = [](lv_event_t *e) { static_cast<TileColours *>(lv_event_get_user_data(e))->close(); };
  lv_obj_t *box = create_popout(&overlay, cb, this);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, 2 * gap(), 0);
  const auto add_row = [box] {
    lv_obj_t *row = create_row(box);
    lv_obj_set_size(row, LV_PCT(100), scale_r(38));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
  };
  const auto add_box = [this](lv_obj_t *row, lv_event_cb_t clicked) {
    lv_obj_t *button = lv_btn_create(row);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_set_style_border_color(button, col(TEXT), 0);
    lv_obj_add_event_cb(button, clicked, LV_EVENT_CLICKED, this);
    return button;
  };

  lv_obj_t *head = add_row();
  title = lv_label_create(head);
  lv_obj_set_flex_grow(title, 1);
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  reset = create_text_btn(head, "Reset", [](lv_event_t *e) {
    static_cast<TileColours *>(lv_event_get_user_data(e))->choose("");
  }, this);
  lv_obj_set_size(reset, scale_w(90), LV_PCT(100));

  strip = add_row();
  for (const Tile &tile : tiles) {
    lv_obj_t *button = add_box(strip, [](lv_event_t *e) {
      auto *self = static_cast<TileColours *>(lv_event_get_user_data(e));
      self->selected = lv_obj_get_index(lv_event_get_current_target(e));
      self->refresh();
    });
    lv_obj_t *icon = lv_img_create(button);
    lv_img_set_src(icon, tile.icon);
    lv_obj_set_style_img_recolor_opa(icon, LV_OPA_COVER, 0);
    lv_obj_set_style_img_recolor(icon, col(ON_PRIMARY), 0);
    fit_img(icon, scale_r(24), scale_r(24));
    lv_obj_center(icon);
  }

  swatches = add_row();
  for (size_t i = 0; i <= std::size(Accent::PRESETS); i++) {
    const std::string hex = swatch_hex(i);
    lv_obj_t *swatch = add_box(swatches, [](lv_event_t *e) {
      static_cast<TileColours *>(lv_event_get_user_data(e))->choose(
          swatch_hex(lv_obj_get_index(lv_event_get_current_target(e))));
    });
    lv_color_t colour;
    parse_colour(hex, &colour);
    paint(swatch, colour);
  }
  lv_obj_t *custom = add_box(swatches, [](lv_event_t *e) {
    auto *self = static_cast<TileColours *>(lv_event_get_user_data(e));
    const Tile &tile = self->tiles[self->selected];
    self->picker.open(hex_of(of(tile.id, tile.usual)), [self](const std::string &hex) {
      if (self->overlay != nullptr) {
        self->choose(hex);
      }
    });
  });
  lv_obj_t *plus = lv_label_create(custom);
  (lv_label_set_text)(plus, LV_SYMBOL_PLUS);
  lv_obj_center(plus);

  lv_obj_t *done = create_text_btn(box, "Done", cb, this);
  lv_obj_set_size(done, LV_PCT(100), scale_r(38));
  paint(done, theme_primary());
  refresh();
  show_popout(overlay);
}

void TileColours::close() {
  picker.close();
  if (overlay != nullptr) {
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(overlay);  // one of its own buttons may be closing it
    overlay = nullptr;
  }
}

void TileColours::choose(const std::string &hex) {
  const Tile &tile = tiles[selected];
  Chosen all = chosen();
  if (hex.empty()) {
    all.erase(tile.id);
  } else {
    all[tile.id] = hex;
  }
  std::string text;
  for (const auto &[id, colour] : all) {
    text += (text.empty() ? "" : ", ") + id + " " + colour;
  }
  if (Config::get_instance()->set_ui(KEY, text)) {
    changed(tile);
    refresh();
  }
}

void TileColours::refresh() {
  const Chosen all = chosen();
  const auto mark = [](lv_obj_t *button, bool on) {
    lv_obj_set_style_border_width(button, on ? scale_r(2) : 0, 0);
  };
  for (size_t i = 0; i < tiles.size(); i++) {
    lv_obj_t *button = lv_obj_get_child(strip, i);
    paint(button, of(tiles[i].id, tiles[i].usual));
    mark(button, i == selected);
  }
  const auto mine = all.find(tiles[selected].id);
  const size_t count = std::size(Accent::PRESETS) + 1;
  bool preset = false;
  for (size_t i = 0; i < count; i++) {
    const bool on = mine != all.end() && mine->second == swatch_hex(i);
    preset = preset || on;
    mark(lv_obj_get_child(swatches, i), on);
  }
  mark(lv_obj_get_child(swatches, count), mine != all.end() && !preset);
  lv_label_set_text(title, tiles[selected].name);
  if (mine != all.end()) {
    lv_obj_clear_state(reset, LV_STATE_DISABLED);
  } else {
    lv_obj_add_state(reset, LV_STATE_DISABLED);
  }
}
