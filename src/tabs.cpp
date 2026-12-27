#include "tabs.h"

#include "theme.h"

#include <string>
#include <vector>

namespace Tabs {

namespace {
struct State {
  lv_obj_t *bar;
  lv_obj_t *pages;
  bool across;  // the buttons beside each other, not below
  uint32_t selected = 0;
  std::vector<std::string> names;
  std::vector<const char *> map;  // of the names, as the matrix wants it
};

struct TabsObj {
  lv_obj_t obj;
  State *state;
};

void destroyed(const lv_obj_class_t *, lv_obj_t *obj) {
  delete reinterpret_cast<TabsObj *>(obj)->state;
}

const lv_obj_class_t *tabs_class() {
  static const lv_obj_class_t made = [] {
    lv_obj_class_t c{};
    c.base_class = &lv_obj_class;
    c.destructor_cb = &destroyed;
    c.name = "tabs";
    c.width_def = LV_PCT(100);
    c.height_def = LV_PCT(100);
    c.instance_size = sizeof(TabsObj);
    return c;
  }();
  return &made;
}

State &state_of(const lv_obj_t *tabs) { return *reinterpret_cast<const TabsObj *>(tabs)->state; }

// the pages are side by side, or below each other, and the bar moves them along
void show_selected(const State &state) {
  lv_obj_update_layout(state.pages);
  if (state.across) {
    lv_obj_scroll_to_x(state.pages, state.selected * lv_obj_get_content_width(state.pages), LV_ANIM_OFF);
  } else {
    lv_obj_scroll_to_y(state.pages, state.selected * lv_obj_get_content_height(state.pages), LV_ANIM_OFF);
  }
}
}  // namespace

lv_obj_t *create(lv_obj_t *parent, lv_dir_t side, int32_t size) {
  lv_obj_t *tabs = lv_obj_class_create_obj(tabs_class(), parent);
  auto *state = new State{};
  reinterpret_cast<TabsObj *>(tabs)->state = state;
  lv_obj_class_init_obj(tabs);
  state->across = (side & LV_DIR_VER) != 0;
  lv_obj_set_scrollable(tabs, false);
  lv_obj_set_flex_flow(tabs, side == LV_DIR_TOP      ? LV_FLEX_FLOW_COLUMN
                             : side == LV_DIR_BOTTOM ? LV_FLEX_FLOW_COLUMN_REVERSE
                             : side == LV_DIR_LEFT   ? LV_FLEX_FLOW_ROW
                                                     : LV_FLEX_FLOW_ROW_REVERSE);
  lv_obj_set_style_pad_all(tabs, 0, 0);
  lv_obj_set_style_pad_gap(tabs, 0, 0);

  state->bar = lv_buttonmatrix_create(tabs);
  lv_buttonmatrix_set_one_checked(state->bar, true);
  lv_obj_set_size(state->bar, state->across ? LV_PCT(100) : size, state->across ? size : LV_PCT(100));
  lv_obj_set_style_radius(state->bar, 0, 0);
  lv_obj_set_event_bubble(state->bar, true);
  lv_obj_add_event_cb(state->bar, [](lv_event_t *e) {
    auto *bar = lv_event_get_target_obj(e);
    const uint32_t index = lv_buttonmatrix_get_selected_button(bar);
    if (index != LV_BUTTONMATRIX_BUTTON_NONE) {
      select(static_cast<lv_obj_t *>(lv_event_get_user_data(e)), index);
    }
  }, LV_EVENT_VALUE_CHANGED, tabs);

  state->pages = lv_obj_create(tabs);
  lv_obj_remove_style_all(state->pages);
  lv_obj_set_size(state->pages, LV_PCT(100), LV_PCT(100));
  lv_obj_set_flex_grow(state->pages, 1);
  lv_obj_set_flex_flow(state->pages, state->across ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scrollbar_mode(state->pages, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_scrollable(state->pages, false);
  lv_obj_add_event_cb(state->pages, [](lv_event_t *e) {
    show_selected(*static_cast<State *>(lv_event_get_user_data(e)));
  }, LV_EVENT_SIZE_CHANGED, state);
  return tabs;
}

bool is(const lv_obj_t *obj) {
  return lv_obj_check_type(obj, tabs_class());
}

lv_obj_t *add(lv_obj_t *tabs, const char *name) {
  State &state = state_of(tabs);
  lv_obj_t *page = lv_obj_create(state.pages);
  lv_obj_remove_style_all(page);
  lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_text_color(page, Theme::col(Theme::TEXT), 0);
  lv_obj_set_click_focusable(page, false);

  state.names.push_back(name);
  state.map.clear();
  for (const std::string &each : state.names) {
    if (!state.map.empty() && !state.across) {
      state.map.push_back("\n");
    }
    state.map.push_back(each.c_str());
  }
  state.map.push_back("");
  (lv_buttonmatrix_set_map)(state.bar, state.map.data());  // in the language it came in
  lv_buttonmatrix_set_button_ctrl(state.bar, state.selected, LV_BUTTONMATRIX_CTRL_CHECKED);
  return page;
}

lv_obj_t *buttons(const lv_obj_t *tabs) {
  return state_of(tabs).bar;
}

lv_obj_t *pages(const lv_obj_t *tabs) {
  return state_of(tabs).pages;
}

void select(lv_obj_t *tabs, uint32_t index) {
  State &state = state_of(tabs);
  if (index >= state.names.size()) {
    return;
  }
  state.selected = index;
  lv_buttonmatrix_set_button_ctrl(state.bar, index, LV_BUTTONMATRIX_CTRL_CHECKED);
  show_selected(state);
}

uint32_t selected(const lv_obj_t *tabs) {
  return state_of(tabs).selected;
}

}  // namespace Tabs
