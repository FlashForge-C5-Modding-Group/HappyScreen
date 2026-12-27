#include "numpad.h"
#include "logger.h"
#include "theme.h"

#include <algorithm>
#include <string>

Numpad::Numpad(lv_obj_t *parent)
  : edit_cont(lv_obj_create(parent))
  , input(lv_textarea_create(edit_cont))
  , kb(lv_keyboard_create(edit_cont))
  , ready_cb([](double v){})
  , range_min(std::numeric_limits<double>::lowest())
  , range_max(std::numeric_limits<double>::max())
  , blink_timer(NULL)
  , highlight_target(NULL)
{
  LOG_TRACE("creating numpad on main_cont");
  // hidden until a readout asks for it; the caller places it with cover_from()
  lv_obj_set_hidden(edit_cont, true);
  lv_obj_set_click_focusable(edit_cont, true);
  lv_obj_set_clickable(edit_cont, true);
  lv_obj_set_floating(edit_cont, true);
  lv_obj_set_scrollable(edit_cont, false);
  lv_obj_move_to_index(edit_cont, 0);
  lv_obj_add_style(edit_cont, &Theme::styles().screen, 0);

  lv_obj_set_flex_align(edit_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_flex_flow(edit_cont, LV_FLEX_FLOW_COLUMN);

  lv_obj_set_size(input, LV_PCT(100), LV_SIZE_CONTENT);
  lv_textarea_set_one_line(input, true);
  // the blink that says a value was clamped
  lv_obj_set_style_border_color(input, Theme::col(Theme::DANGER), LV_STATE_USER_1);
  lv_obj_set_style_text_color(input, Theme::col(Theme::DANGER), LV_STATE_USER_1);

  lv_obj_set_width(kb, LV_PCT(100));
  lv_obj_set_flex_grow(kb, 1);
  show_keys();
  lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
  lv_keyboard_set_textarea(kb, input);

  lv_obj_add_event_cb(input, &Numpad::_handle_input, LV_EVENT_ALL, this);
}

Numpad::~Numpad() {
  if (blink_timer != NULL) {
    lv_timer_delete(blink_timer);
    blink_timer = NULL;
  }
  if (edit_cont != NULL) {
    lv_obj_delete(edit_cont);
    edit_cont = NULL;
  }
}

void Numpad::set_callback(std::function<void(double)> cb, double min, double max) {
  ready_cb = cb;
  range_min = min;
  range_max = max;
}

void Numpad::set_presets(const std::vector<std::pair<std::string, int>> &values) {
  if (presets != nullptr) {
    lv_obj_delete(presets);
    presets = nullptr;
  }
  if (values.empty()) {
    return;
  }
  presets = Theme::create_row(edit_cont);
  lv_obj_move_to_index(presets, 1);  // between the entry and the keys
  lv_obj_set_size(presets, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(presets, LV_FLEX_FLOW_ROW_WRAP);
  // three across at most, whatever is left over sharing the last row
  size_t index = 0;
  for (const auto &value : values) {
    auto *button = Theme::create_text_btn(presets, value.first.c_str(), [](lv_event_t *e) {
      auto *self = static_cast<Numpad *>(lv_event_get_user_data(e));
      const auto value = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      self->ready_cb(static_cast<double>(value));
      self->background();
    }, this);
    lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<intptr_t>(value.second)));
    lv_obj_set_style_pad_hor(button, Theme::gap() / 2, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(button, 0), Theme::scale_font(11), 0);  // all one size
    lv_obj_set_size(button, 0, Theme::scale_r(32));
    lv_obj_set_flex_grow(button, 1);
    if (index > 0 && index % 3 == 0) {
      lv_obj_set_flex_in_new_track(button, true);
    }
    index++;
  }
}

void Numpad::handle_input(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);

  if (code == LV_EVENT_VALUE_CHANGED) {
    show_keys();
  }

  if (code == LV_EVENT_CANCEL) {
    background();
  }
  
  if (code == LV_EVENT_READY) {
    // input validation, e.g. range
    std::string value = std::string(lv_textarea_get_text(input));
    if (value.length() > 0) {
      double v = std::stod(value);
      if (v != 0 && (v < range_min || v > range_max)) {
        // clamp and stay open: the corrected value blinks, a second OK sends it
        lv_textarea_set_text(input, fmt::format("{}", std::clamp(v, range_min, range_max)).c_str());
        if (blink_timer == NULL) {
          lv_obj_add_state(input, LV_STATE_USER_1);
          blink_timer = lv_timer_create(&Numpad::_handle_blink_timer, 150, this);
          lv_timer_set_repeat_count(blink_timer, 3);  // off, on, off
        }
        return;
      }
      ready_cb(v);
    }
    background();
  }
}

// The key left of 0: backspace, or while there is nothing to delete an X, which
// LVGL's keyboard answers with LV_EVENT_CANCEL.
void Numpad::show_keys() {
  const bool empty = lv_textarea_get_text(input)[0] == '\0';
  if (empty == shows_close) {
    return;
  }
  shows_close = empty;
  static const char *delete_map[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                     LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, NULL};
  static const char *close_map[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                    LV_SYMBOL_CLOSE, "0", LV_SYMBOL_OK, NULL};
  static constexpr auto KEY = LV_BUTTONMATRIX_CTRL_WIDTH_1;
  static const lv_buttonmatrix_ctrl_t delete_ctrl[] = {KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY};
  // no repeat: holding backspace until it is empty must not close the pad too
  static const lv_buttonmatrix_ctrl_t close_ctrl[] = {
    KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY,
    static_cast<lv_buttonmatrix_ctrl_t>(LV_BUTTONMATRIX_CTRL_NO_REPEAT | KEY), KEY, KEY};
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, empty ? close_map : delete_map, empty ? close_ctrl : delete_ctrl);
}

void Numpad::_handle_blink_timer(lv_timer_t *timer) {
  Numpad *numpad = static_cast<Numpad *>(timer->user_data);
  if (lv_obj_has_state(numpad->input, LV_STATE_USER_1)) {
    lv_obj_remove_state(numpad->input, LV_STATE_USER_1);
  } else {
    lv_obj_add_state(numpad->input, LV_STATE_USER_1);
  }
  if (timer->repeat_count == 0) {
    numpad->blink_timer = NULL;  // LVGL deletes a finished timer itself
  }
}

void Numpad::cover_from(int32_t x) {
  lv_obj_t *parent = lv_obj_get_parent(edit_cont);
  lv_obj_set_align(edit_cont, LV_ALIGN_DEFAULT);
  // parent-content coordinates: reach past the parent's own padding on the
  // other three sides so nothing shows around the popout
  const int32_t top = lv_obj_get_style_pad_top(parent, LV_PART_MAIN);
  if (Theme::tall()) {
    // no half to spare at the side: the lower half
    const int32_t height = lv_obj_get_height(parent) / 2;
    lv_obj_set_pos(edit_cont, -lv_obj_get_style_pad_left(parent, LV_PART_MAIN), height - top);
    lv_obj_set_size(edit_cont, lv_obj_get_width(parent), lv_obj_get_height(parent) - height);
    return;
  }
  lv_obj_set_pos(edit_cont, x, -top);
  lv_obj_set_size(edit_cont, lv_obj_get_width(parent) - lv_obj_get_style_pad_left(parent, LV_PART_MAIN) - x,
                  lv_obj_get_height(parent));
}

void Numpad::cover_square_right() {
  lv_obj_t *parent = lv_obj_get_parent(edit_cont);
  const int32_t left = lv_obj_get_style_pad_left(parent, LV_PART_MAIN);
  const int32_t right = lv_obj_get_style_pad_right(parent, LV_PART_MAIN);
  const int32_t top = lv_obj_get_style_pad_top(parent, LV_PART_MAIN);
  const int32_t bottom = lv_obj_get_style_pad_bottom(parent, LV_PART_MAIN);
  const int32_t available_w = lv_obj_get_width(parent) - left - right;
  const int32_t available_h = lv_obj_get_height(parent) - top - bottom;
  const int32_t side = std::max<int32_t>(0, std::min(available_w, available_h));
  lv_obj_set_align(edit_cont, LV_ALIGN_DEFAULT);
  lv_obj_set_pos(edit_cont, left + available_w - side, top + (available_h - side) / 2);
  lv_obj_set_size(edit_cont, side, side);
}

void Numpad::set_highlight_target(lv_obj_t *obj) {
  if (highlight_target != NULL) {
    lv_obj_remove_state(highlight_target, LV_STATE_CHECKED);
  }
  highlight_target = obj;
  if (highlight_target != NULL) {
    lv_obj_add_state(highlight_target, LV_STATE_CHECKED);
  }
}

void Numpad::release_if_target(lv_obj_t *obj) {
  if (highlight_target == obj) {
    highlight_target = NULL;
  }
}

void Numpad::foreground_reset() {
  LOG_TRACE("resetting foreground");
  lv_textarea_set_text(input, "");
  show_keys();
  lv_obj_set_hidden(edit_cont, false);
  lv_obj_move_to_index(edit_cont, -1);
  lv_keyboard_set_textarea(kb, input);
}

void Numpad::background() {
  if (presets != nullptr) {
    lv_obj_delete_async(presets);  // one of them may be what was tapped
    presets = nullptr;
  }
  lv_obj_set_hidden(edit_cont, true);
  lv_obj_move_to_index(edit_cont, 0);
  set_highlight_target(NULL);
  lv_textarea_set_text(input, "");
}
