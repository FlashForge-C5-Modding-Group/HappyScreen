#include "dial_list.h"
#include "logger.h"
#include "theme.h"

#include <sstream>
#include <algorithm>

using namespace Theme;

static lv_obj_t *create_note(lv_obj_t *parent) {
  auto *note = lv_label_create(parent);
  lv_label_set_text(note, "");
  lv_obj_set_style_text_font(note, scale_font(10), 0);
  lv_obj_set_style_text_color(note, col(TEXT_DIM), 0);
  lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
  return note;
}

static void set_note(lv_obj_t *note, const char *text) {
  set_label_if_changed(note, text);
  if (*text == '\0') {
    lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(note, LV_OBJ_FLAG_HIDDEN);
  }
}

DialList::DialList(lv_obj_t *body, const void *image, lv_color_t colour,
                   std::function<void(const std::string &, int)> set_percent)
  : set(std::move(set_percent))
  , side(create_row(body))
  , list(create_row(side))
  , card(lv_obj_create(body))
  , name_label(lv_label_create(card))
  , dial(nullptr)
  , value_label(nullptr)
  , note_label(nullptr)
  , presets(create_row(card))
{
  // the list, over the two buttons for all of it
  if (tall()) {
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_move_to_index(card, 0);
    lv_obj_set_size(side, LV_PCT(100), LV_PCT(45));
  } else {
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(side, LV_PCT(42), LV_PCT(100));
  }
  lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  manage_scroll(list);
  auto *all = create_row(side);
  lv_obj_set_size(all, LV_PCT(100), scale_r(36));
  lv_obj_set_flex_flow(all, LV_FLEX_FLOW_ROW);
  auto *all_off = create_text_btn(all, "All Off", [](lv_event_t *e) {
    static_cast<DialList *>(lv_event_get_user_data(e))->change_all(0);
  }, this);
  auto *all_on = create_text_btn(all, "All On", [](lv_event_t *e) {
    static_cast<DialList *>(lv_event_get_user_data(e))->change_all(100);
  }, this);
  for (lv_obj_t *button : {all_off, all_on}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }

  lv_obj_add_style(card, &styles().row_card, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(card, tall() ? LV_PCT(100) : 0, tall() ? 0 : LV_PCT(100));
  lv_obj_set_flex_grow(card, 1);
  lv_obj_set_style_pad_all(card, 2 * gap(), 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(card, gap(), 0);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_width(name_label, LV_PCT(100));
  lv_obj_set_height(name_label, lv_font_get_line_height(lv_obj_get_style_text_font(name_label, 0)));
  Theme::fit_text(name_label);
  lv_obj_set_style_text_align(name_label, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(name_label, "");

  auto *space = create_row(card);
  lv_obj_move_to_index(space, 1);
  lv_obj_set_width(space, LV_PCT(100));
  lv_obj_set_flex_grow(space, 1);
  lv_obj_set_size(presets, LV_PCT(100), scale_r(34));
  lv_obj_set_flex_flow(presets, LV_FLEX_FLOW_ROW);
  static constexpr struct {
    const char *text;
    int percent;
  } PRESETS[] = {{"Off", 0}, {"25%", 25}, {"50%", 50}, {"75%", 75}, {"Max", 100}};
  for (const auto &preset : PRESETS) {
    auto *button = create_text_btn(presets, preset.text, [](lv_event_t *e) {
      auto *self = static_cast<DialList *>(lv_event_get_user_data(e));
      const auto percent = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)));
      self->change(self->selected, static_cast<int>(percent));
    }, this);
    lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<intptr_t>(preset.percent)));
    lv_obj_set_style_pad_hor(button, 0, 0);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }

  // as big a circle as the space allows, dragged anywhere along its ring
  dial = lv_arc_create(space);
  lv_obj_center(dial);
  lv_arc_set_rotation(dial, 135);
  lv_arc_set_bg_angles(dial, 0, 270);
  lv_arc_set_range(dial, 0, 100);
  // How fast it may turn, in degrees a second: at the usual 720 it trails a quick finger.
  lv_arc_set_change_rate(dial, 8000);
  for (const auto part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
    lv_obj_set_style_arc_width(dial, scale_r(14), part);
    lv_obj_set_style_arc_rounded(dial, true, part);
  }
  lv_obj_set_style_arc_color(dial, col(BG), LV_PART_MAIN);
  lv_obj_set_style_arc_color(dial, colour, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(dial, lv_color_white(), LV_PART_KNOB);
  lv_obj_set_style_pad_all(dial, scale_r(3), LV_PART_KNOB);
  lv_obj_add_event_cb(space, [](lv_event_t *e) {
    auto *space = lv_event_get_target(e);
    const lv_coord_t size = std::min(lv_obj_get_content_width(space), lv_obj_get_content_height(space)) - scale_r(18);
    if (size > 0) {
      lv_obj_set_size(lv_obj_get_child(space, 0), size, size);
    }
  }, LV_EVENT_SIZE_CHANGED, nullptr);
  lv_obj_add_event_cb(dial, [](lv_event_t *e) {
    auto *self = static_cast<DialList *>(lv_event_get_user_data(e));
    self->show_dial(lv_arc_get_value(self->dial));
  }, LV_EVENT_VALUE_CHANGED, this);
  const auto released = [](lv_event_t *e) {
    auto *self = static_cast<DialList *>(lv_event_get_user_data(e));
    const auto item = self->items.find(self->selected);
    if (item == self->items.end()) {
      return;
    }
    const int percent = lv_arc_get_value(self->dial);
    if (percent != item->second.percent) {
      self->change(self->selected, percent);
    }
  };
  lv_obj_add_event_cb(dial, released, LV_EVENT_RELEASED, this);
  lv_obj_add_event_cb(dial, released, LV_EVENT_PRESS_LOST, this);

  auto *middle = create_row(space);
  lv_obj_clear_flag(middle, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(middle, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(middle, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(middle, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_center(middle);
  auto *icon = lv_img_create(middle);
  lv_img_set_src(icon, image);
  style_icon(icon);
  fit_img(icon, scale_r(28), scale_r(28));
  value_label = lv_label_create(middle);
  lv_obj_set_style_text_font(value_label, figure_font(), 0);
  note_label = create_note(middle);
  show_dial(0);
}

void DialList::clear() {
  lv_obj_clean(list);
  items.clear();
}

void DialList::add(const std::string &key, const std::string &name, Control control) {
  if (items.count(key) != 0) {
    return;
  }
  auto *row = lv_btn_create(list);
  lv_obj_set_size(row, LV_PCT(100), scale_r(42));
  paint(row, theme_primary(), LV_STATE_CHECKED);
  lv_obj_set_style_pad_hor(row, 2 * gap(), 0);
  lv_obj_set_style_pad_column(row, gap(), 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *label = lv_label_create(row);
  lv_label_set_text(label, name.c_str());
  lv_obj_set_flex_grow(label, 1);
  // a long name takes two lines before it gets hard to read
  lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_max_height(label, 2 * lv_font_get_line_height(scale_font(12)), 0);
  lv_obj_add_event_cb(label, [](lv_event_t *e) {
    auto *name = lv_event_get_target(e);
    const std::string text = lv_label_get_text(name);
    const lv_coord_t width = lv_obj_get_content_width(name);
    const auto *font = fit_font(text.c_str(), scale_font(14), width);
    if (font->line_height < scale_font(12)->line_height) {
      font = scale_font(12);
      std::istringstream words(text);
      for (std::string word; words >> word;) {  // each whole, with the space after it
        font = fit_font((word + " ").c_str(), font, width);
      }
    }
    if (font != lv_obj_get_style_text_font(name, LV_PART_MAIN)) {
      lv_obj_set_style_text_font(name, font, 0);
    }
  }, LV_EVENT_SIZE_CHANGED, nullptr);
  auto *figures = create_row(row);
  lv_obj_clear_flag(figures, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(figures, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(figures, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(figures, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(figures, 0, 0);
  auto *value = lv_label_create(figures);
  lv_label_set_text(value, "");
  lv_obj_set_style_text_font(value, scale_font(14), 0);
  auto *note = create_note(figures);
  lv_obj_add_event_cb(row, [](lv_event_t *e) {
    auto *self = static_cast<DialList *>(lv_event_get_user_data(e));
    for (const auto &item : self->items) {
      if (item.second.row == lv_event_get_current_target(e)) {
        self->select(item.first);
        break;
      }
    }
  }, LV_EVENT_CLICKED, this);
  if (control == Control::None) {
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(row, &styles().tile_disabled, 0);
    lv_obj_set_style_text_color(row, col(TEXT_DIM), 0);
  }
  items[key] = {name, row, value, note, -1, control};
}

void DialList::finish() {
  for (const auto &item : items) {
    show(item.first, 0);
  }
  if (items.size() > 1) {
    lv_obj_clear_flag(side, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(side, LV_OBJ_FLAG_HIDDEN);
  }
  // those with nothing to set come last, and the dial is never for them
  const auto settable = [](const auto &item) { return item.second.control != Control::None; };
  for (const auto &item : items) {
    if (!settable(item)) {
      lv_obj_move_foreground(item.second.row);
    }
  }
  const auto first = std::find_if(items.begin(), items.end(), settable);
  if (first == items.end()) {
    lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(card, LV_OBJ_FLAG_HIDDEN);
    const auto before = items.find(selected);
    select(before != items.end() && settable(*before) ? selected : first->first);
  }
  refresh_scroll(list);
}

void DialList::select(const std::string &key) {
  selected = key;
  for (const auto &entry : items) {
    const Item &item = entry.second;
    if (entry.first != key) {
      lv_obj_clear_state(item.row, LV_STATE_CHECKED);
      continue;
    }
    lv_obj_add_state(item.row, LV_STATE_CHECKED);
    set_label_if_changed(name_label, item.name.c_str());
    show_dial(item.percent);
    set_note(note_label, lv_label_get_text(item.note));
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(presets); i++) {
      auto *button = lv_obj_get_child(presets, i);
      const auto percent = reinterpret_cast<intptr_t>(lv_obj_get_user_data(button));
      if (item.control == Control::Percent || (item.control == Control::Switch && (percent == 0 || percent == 100))) {
        lv_obj_clear_flag(button, LV_OBJ_FLAG_HIDDEN);
      } else {
        lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
      }
      if (percent == 100) {
        set_btn_label(button, item.control == Control::Percent ? "Max" : "On");
      }
    }
    // a switch has nothing to turn
    if (item.control == Control::Percent) {
      lv_obj_add_flag(dial, LV_OBJ_FLAG_CLICKABLE);
    } else {
      lv_obj_clear_flag(dial, LV_OBJ_FLAG_CLICKABLE);
    }
  }
  if (chosen) {
    chosen(key);
  }
}

void DialList::set_colour(lv_color_t colour) {
  lv_obj_set_style_arc_color(dial, colour, LV_PART_INDICATOR);
}

lv_obj_t *DialList::add_line() {
  auto *line = create_row(card);
  lv_obj_set_width(line, LV_PCT(100));
  lv_obj_move_to_index(line, lv_obj_get_index(presets));
  return line;
}

void DialList::show(const std::string &key, int percent) {
  const auto it = items.find(key);
  if (it == items.end() || it->second.percent == percent) {
    return;
  }
  Item &item = it->second;
  item.percent = percent;
  lv_label_set_text(item.value, percent <= 0 ? "Off" : item.control == Control::Switch ? "On" : fmt::format("{}%", percent).c_str());
  lv_obj_set_style_text_opa(item.value, percent > 0 ? LV_OPA_COVER : LV_OPA_60, 0);
  // not from under the finger that is turning it
  if (key == selected && !lv_obj_has_state(dial, LV_STATE_PRESSED)) {
    show_dial(percent);
  }
}

void DialList::show_note(const std::string &key, const std::string &text) {
  const auto it = items.find(key);
  if (it == items.end()) {
    return;
  }
  set_note(it->second.note, text.c_str());
  if (key == selected) {
    set_note(note_label, text.c_str());
  }
}

void DialList::show_dial(int percent) {
  percent = std::max(0, percent);
  lv_arc_set_value(dial, percent);
  set_label_if_changed(value_label, fmt::format("{}%", percent).c_str());
}

void DialList::change(const std::string &key, int percent) {
  if (items.count(key) == 0) {
    return;
  }
  set(key, percent);
  show(key, percent);
  if (key == selected) {
    show_dial(percent);
  }
}

void DialList::change_all(int percent) {
  for (const auto &item : items) {
    if (item.second.control != Control::None) {
      change(item.first, percent);
    }
  }
}
