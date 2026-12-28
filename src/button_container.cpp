#include "button_container.h"
#include "simple_dialog.h"
#include "theme.h"

#include <algorithm>

using namespace Theme;

namespace {
  void handle_button_container_dialog_result(lv_obj_t *, uint32_t clicked_btn, void *user_data) {
    ButtonContainer *button_container = static_cast<ButtonContainer *>(user_data);
    button_container->handle_prompt_result(clicked_btn);
  }
}

ButtonContainer::ButtonContainer(lv_obj_t *parent,
				 const void *btn_img,
				 const char *text,
				 lv_event_cb_t cb,
				 void* user_data,
				 const std::string &title,
				 const std::string &prompt,
				 const std::array<std::string, 2> &buttons)
  : btn_cont(lv_obj_create(parent))
  , btn(lv_image_create(btn_cont))
  , label(lv_label_create(btn_cont))
  , title_text(title)
  , prompt_text(prompt)
  , prompt_buttons(buttons)
{
  // no local padding here: a local style outranks the shared card/tile styles
  // use_plain() adds, and would flatten their padding to nothing
  lv_obj_add_style(btn_cont, &styles().row, 0);
  lv_obj_set_size(btn_cont, scale_w(90), LV_SIZE_CONTENT);

  lv_obj_set_scrollable(btn_cont, false);
  lv_image_set_src(btn, btn_img);
  // the recolours are the same two every icon in the UI wears
  style_icon(btn);
  lv_obj_align(btn, LV_ALIGN_TOP_MID, 0, 0);

  if (cb != NULL) {
    lv_obj_add_event_cb(btn_cont, &ButtonContainer::_handle_callback, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(btn_cont, &ButtonContainer::_handle_callback, LV_EVENT_RELEASED, this);
    if (!prompt_text.empty()) {
      lv_obj_add_event_cb(btn_cont, &ButtonContainer::_handle_callback, LV_EVENT_CLICKED, this);
      lv_obj_add_event_cb(btn_cont, &ButtonContainer::_handle_callback, LV_EVENT_LONG_PRESSED, this);
    }
    lv_obj_add_event_cb(btn_cont, cb, LV_EVENT_CLICKED, user_data);
  }

  lv_label_set_text(label, text);
  lv_obj_set_width(label, LV_PCT(100));
  fit_text(label);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(label, col(DISABLED), LV_STATE_DISABLED);

  lv_obj_align_to(label, btn, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);
}

ButtonContainer::~ButtonContainer() {
  if (pressed_transition_timer != nullptr) {
    lv_timer_delete(pressed_transition_timer);
  }
}

lv_obj_t *ButtonContainer::get_container() {
  return btn_cont;
}

// An icon-and-label action on its own raised tile. Under a finger the tile
// darkens and the icon takes the accent colour.
void ButtonContainer::use_plain() {
  lv_obj_add_style(btn_cont, &styles().tile, 0);
  lv_obj_add_style(btn_cont, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_add_style(btn_cont, &styles().tile_disabled, LV_STATE_DISABLED);
  use_bare();
}

void ButtonContainer::use_widget(lv_color_t colour) {
  lv_obj_add_style(btn_cont, &styles().tile, 0);
  lv_obj_add_style(btn_cont, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_add_style(btn_cont, &styles().tile_disabled, LV_STATE_DISABLED);
  lv_obj_set_style_pad_all(btn_cont, gap() + gap() / 2, 0);
  tint(colour);
  lv_obj_set_style_text_font(label, scale_font(14), 0);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(label, LV_ALIGN_TOP_LEFT, 0, 0);
  value = lv_label_create(btn_cont);
  lv_label_set_text(value, "");
  lv_obj_set_style_text_font(value, scale_font(18), 0);
  lv_obj_set_style_text_color(value, col(ON_PRIMARY), 0);
  lv_obj_set_width(value, LV_PCT(56));  // clear of the icon
  fit_text(value);
  lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  fit_img(btn, scale_r(40), scale_r(40));
  lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

void ButtonContainer::set_value(const char *text) {
  set_label_if_changed(value, text);
}

void ButtonContainer::set_values(const std::string &new_names, const std::string &new_percentages) {
  if (names == nullptr) {
    if (new_names.empty()) {
      return;
    }
    names_box = create_row(btn_cont);
    lv_obj_set_clickable(names_box, false);  // taps reach the tile
    names = lv_label_create(names_box);
    percentages = lv_label_create(btn_cont);
    lv_obj_set_style_text_align(percentages, LV_TEXT_ALIGN_RIGHT, 0);
    for (auto *lines : {names, percentages}) {
      lv_label_set_text(lines, "");
      lv_obj_set_style_text_color(lines, col(ON_PRIMARY), 0);
    }
    lv_obj_add_event_cb(btn_cont, [](lv_event_t *e) {
      static_cast<ButtonContainer *>(lv_event_get_user_data(e))->fit_values();
    }, LV_EVENT_SIZE_CHANGED, this);
  }
  set_label_if_changed(percentages, new_percentages.c_str());
  if (new_names != lv_label_get_text(names)) {
    lv_label_set_text(names, new_names.c_str());
    fit_values();
  }
}

// One size for all lines, in which the longest name fits beside "100%". The
// icon moves up beside the tile's name when they do not fit over it.
void ButtonContainer::fit_values() {
  const std::string text = lv_label_get_text(names);
  if (text.empty()) {
    lv_obj_set_hidden(names_box, true);
    lv_obj_set_hidden(percentages, true);
    place_icon(0);
    return;
  }
  std::string full;
  int32_t lines = 1;
  for (const char c : text) {
    if (c == '\n') {
      full += "  100%";
      lines++;
    }
    full += c;
  }
  const int32_t width = lv_obj_get_content_width(btn_cont);
  const lv_font_t *font = fit_font((full + "  100%").c_str(), scale_font(14), width);
  lv_point_t percent;
  lv_text_get_size(&percent, "100%", font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  const int32_t line = lv_font_get_line_height(font);
  const int32_t top = lv_font_get_line_height(scale_font(14)) + gap();  // under the tile's name
  const int32_t under = lv_obj_get_content_height(btn_cont) - top;
  const bool over_icon = lines * (line + gap() / 2) <= under - scale_r(40);
  const int32_t between = over_icon ? gap() / 2 : std::clamp((under - lines * line) / (lines - 1), 0, 2 * gap());
  for (auto *label : {names, percentages}) {
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_line_space(label, between, 0);
  }
  lv_obj_set_size(names_box, std::max<int32_t>(0, width - percent.x - gap()), lines * (line + between));
  lv_obj_align(names_box, LV_ALIGN_TOP_LEFT, 0, top);
  lv_obj_align(percentages, LV_ALIGN_TOP_RIGHT, 0, top);
  lv_obj_set_hidden(names_box, false);
  lv_obj_set_hidden(percentages, false);
  place_icon(over_icon ? 0 : top);
}

// Bottom right, or as high as the tile's name and beside it
void ButtonContainer::place_icon(int32_t beside_name) {
  const bool beside = beside_name > 0;
  const int32_t size = beside ? beside_name : scale_r(40);
  fit_img(btn, size, size);
  lv_obj_align(btn, beside ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_width(label, beside ? std::max<int32_t>(0, lv_obj_get_content_width(btn_cont) - size - gap()) : LV_PCT(100));
}

void ButtonContainer::use_header(const char *title) {
  lv_obj_add_style(btn_cont, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_set_size(btn_cont, LV_PCT(100), scale_r(34));
  lv_obj_set_style_bg_color(btn_cont, col(SURFACE), 0);
  lv_obj_set_style_bg_opa(btn_cont, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(btn_cont, 0, 0);
  lv_obj_set_style_pad_hor(btn_cont, 2 * gap(), 0);
  lv_obj_set_style_pad_column(btn_cont, 2 * gap(), 0);
  lv_obj_set_flex_flow(btn_cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btn_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_align(btn, LV_ALIGN_DEFAULT);
  lv_obj_set_align(label, LV_ALIGN_DEFAULT);
  lv_image_set_src(btn, LV_SYMBOL_LEFT);
  lv_obj_set_style_text_font(btn, scale_font(16), 0);
  lv_label_set_text(label, title);
  lv_obj_set_flex_grow(label, 1);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_style_text_font(label, scale_font(16), 0);
}

void ButtonContainer::use_line() {
  lv_obj_add_style(btn_cont, &styles().tile, 0);
  lv_obj_add_style(btn_cont, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_add_style(btn_cont, &styles().tile_disabled, LV_STATE_DISABLED);
  lv_obj_set_style_pad_hor(btn_cont, 2 * gap(), 0);
  lv_obj_set_style_pad_column(btn_cont, 2 * gap(), 0);
  lv_obj_set_flex_flow(btn_cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btn_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_align(btn, LV_ALIGN_DEFAULT);
  lv_obj_set_align(label, LV_ALIGN_DEFAULT);
  fit_img(btn, scale_r(26), scale_r(26));
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_flex_grow(label, 1);
}

void ButtonContainer::use_bare() {
  // No size is set: a grid cell with LV_GRID_ALIGN_STRETCH sizes the tile, a
  // floating tile keeps its natural size, and fit_icon() adapts the icon.
  stack();
  lv_obj_add_event_cb(btn_cont, [](lv_event_t *e) {
    static_cast<ButtonContainer *>(lv_event_get_user_data(e))->fit_icon();
  }, LV_EVENT_SIZE_CHANGED, this);
}

void ButtonContainer::tint(lv_color_t colour) {
  paint(btn_cont, colour);
  for (const lv_state_t state : {LV_STATE_DEFAULT, LV_STATE_PRESSED}) {
    lv_obj_set_style_image_recolor(btn, col(ON_PRIMARY), state);
  }
  lv_obj_set_style_text_color(label, col(ON_PRIMARY), 0);
}

void ButtonContainer::stack() {
  lv_obj_set_flex_flow(btn_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(btn_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_align(btn, LV_ALIGN_DEFAULT);
  lv_obj_set_align(label, LV_ALIGN_DEFAULT);
}

void ButtonContainer::match_height(lv_obj_t *root, lv_obj_t *other) {
  lv_obj_update_layout(root);
  lv_obj_set_height(btn_cont, lv_obj_get_height(other));
}

void ButtonContainer::float_bottom_right() {
  use_plain();
  lv_obj_set_floating(btn_cont, true);
  // a fixed square, wide enough for a one-word label on one line, so Back and
  // Refresh are the same shape whatever their text and the caller can place
  // one beside the other without measuring; fit_icon sizes the icon to the rest
  lv_obj_set_size(btn_cont, float_w(), float_w());
  lv_obj_set_style_pad_all(btn_cont, gap(), 0);
  lv_obj_align(btn_cont, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

int ButtonContainer::float_w() { return scale_w(76); }

// The theme sets the shared icon size. Available space still bounds the image
// so a small control or a longer label cannot make it clip.
void ButtonContainer::fit_icon() {
  const lv_image_dsc_t *src = static_cast<const lv_image_dsc_t *>(lv_image_get_src(btn));
  if (src == NULL || lv_image_src_get_type(src) != LV_IMAGE_SRC_VARIABLE) {
    return;
  }
  int32_t avail_h = lv_obj_get_content_height(btn_cont);
  if (!lv_obj_is_hidden(label)) {
    avail_h -= lv_obj_get_height(label) + lv_obj_get_style_pad_row(btn_cont, LV_PART_MAIN);
  }
  fit_action_icon(btn, lv_obj_get_content_width(btn_cont), avail_h);
}

lv_obj_t *ButtonContainer::get_button() {
  return btn;
}

void ButtonContainer::disable() {
  if (pressed_transition_timer != nullptr) {
    lv_timer_delete(pressed_transition_timer);
    pressed_transition_timer = nullptr;
  }
  lv_obj_remove_state(btn, LV_STATE_PRESSED);
  lv_obj_add_state(btn, LV_STATE_DISABLED);
  lv_obj_add_state(btn_cont, LV_STATE_DISABLED);
  lv_obj_add_state(label, LV_STATE_DISABLED);
}

void ButtonContainer::enable() {
  lv_obj_remove_state(btn, LV_STATE_DISABLED);
  lv_obj_remove_state(btn_cont, LV_STATE_DISABLED);
  lv_obj_remove_state(label, LV_STATE_DISABLED);
  // the tile is the click target; the icon must stay non-clickable or taps
  // on it land on the image and go nowhere
  lv_obj_set_clickable(btn_cont, true);
}

void ButtonContainer::hide() {
  lv_obj_set_hidden(btn_cont, true);
}

void ButtonContainer::hide_label() {
  lv_obj_set_hidden(label, true);
  lv_obj_set_style_pad_row(btn_cont, 0, 0);
}

void ButtonContainer::show() {
  lv_obj_set_hidden(btn_cont, false);
}

bool ButtonContainer::start_pressed_transition(uint32_t duration_ms) {
  if (pressed_transition_timer != nullptr) {
    return false;
  }

  lv_obj_add_state(btn, LV_STATE_PRESSED);
  lv_obj_set_clickable(btn_cont, false);
  pressed_transition_timer = lv_timer_create(&ButtonContainer::_handle_pressed_transition_timer,
                                             duration_ms, this);
  lv_timer_set_repeat_count(pressed_transition_timer, 1);
  return true;
}

void ButtonContainer::_handle_pressed_transition_timer(lv_timer_t *timer) {
  ButtonContainer *button_container = static_cast<ButtonContainer *>(timer->user_data);
  button_container->pressed_transition_timer = nullptr;
  lv_obj_remove_state(button_container->btn, LV_STATE_PRESSED);
  lv_obj_set_clickable(button_container->btn_cont, true);
}

void ButtonContainer::set_label(const char *text) {
  lv_label_set_text(label, text);
}

void ButtonContainer::set_prompt_condition(std::function<bool()> condition) {
  prompt_condition = std::move(condition);
}

void ButtonContainer::set_image(const void *img) {
  // Setting the same source still redraws the button
  if (lv_image_get_src(btn) == img) {
    return;
  }
  lv_image_set_src(btn, img);
}

void ButtonContainer::handle_callback(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    lv_obj_add_state(btn, LV_STATE_PRESSED);
  } else if (code == LV_EVENT_RELEASED) {
    lv_obj_remove_state(btn, LV_STATE_PRESSED);
  } else if (code == LV_EVENT_CLICKED && !dispatch_confirmed_click) {
    lv_event_stop_processing(e);
    // with prompting turned off a tap does nothing, only a long press fires
    if (!prompt_condition || prompt_condition()) {
      handle_prompt();
    }
  } else if (code == LV_EVENT_LONG_PRESSED && prompt_condition && !prompt_condition()) {
    dispatch_confirmed_click = true;
    lv_obj_send_event(btn_cont, LV_EVENT_CLICKED, NULL);
    dispatch_confirmed_click = false;
  }
}

void ButtonContainer::handle_prompt() {
  prompt_button_map = {prompt_buttons[0].c_str(), prompt_buttons[1].c_str(), ""};

  SimpleDialogOptions options{};
  options.buttons = prompt_button_map.data();
  options.error = true;
  options.highlighted_button_idx = 1;
  options.result_cb = handle_button_container_dialog_result;
  options.user_data = this;
  create_configurable_dialog(lv_screen_active(), title_text.c_str(), prompt_text.c_str(), options);
}

void ButtonContainer::handle_prompt_result(uint32_t clicked_btn) {
  if (clicked_btn == 1) {
    dispatch_confirmed_click = true;
    lv_obj_send_event(btn_cont, LV_EVENT_CLICKED, NULL);
    dispatch_confirmed_click = false;
  }
}
