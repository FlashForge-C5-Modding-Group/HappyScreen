#include "control_pages.h"

#include "theme.h"

#include <algorithm>

using namespace Theme;

static constexpr int ON_A_PAGE = 8;

ControlPages::ControlPages(lv_obj_t *parent)
  : pager(create_row(parent))
  , dots(create_row(parent))
{
  lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(parent, gap() / 2, 0);
  lv_obj_set_width(pager, LV_PCT(100));
  lv_obj_set_flex_grow(pager, 1);
  lv_obj_set_flex_flow(pager, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(pager, gap(), 0);
  lv_obj_set_scroll_dir(pager, LV_DIR_HOR);
  lv_obj_set_scroll_snap_x(pager, LV_SCROLL_SNAP_START);
  lv_obj_set_scroll_one(pager, true);
  lv_obj_set_scroll_elastic(pager, false);
  lv_obj_set_scrollbar_mode(pager, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_event_cb(pager, [](lv_event_t *e) {
    static_cast<ControlPages *>(lv_event_get_user_data(e))->show_dots();
  }, LV_EVENT_SCROLL, this);
  // LVGL takes up to 400 ms to slide to a page
  lv_obj_add_event_cb(pager, [](lv_event_t *e) {
    if (auto *slide = static_cast<lv_anim_t *>(lv_event_get_param(e))) {
      slide->duration = std::min<int32_t>(slide->duration, 250);
    }
  }, LV_EVENT_SCROLL_BEGIN, nullptr);

  lv_obj_set_size(dots, LV_PCT(100), scale_r(6));
  lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(dots, gap(), 0);
  add_page();
  lay_out();
}

int ControlPages::across() const { return tall() ? 2 : 4; }

lv_obj_t *ControlPages::add_page() {
  static int32_t four[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static int32_t two[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  auto *page = create_row(pager);
  lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
  lv_obj_set_grid_dsc_array(page, tall() ? two : four, tall() ? four : two);

  auto *dot = lv_obj_create(dots);
  lv_obj_set_size(dot, scale_r(6), scale_r(6));
  lv_obj_set_style_radius(dot, scale_r(2), 0);
  lv_obj_set_style_border_width(dot, 0, 0);
  return page;
}

void ControlPages::add(const std::string &id, lv_obj_t *tile) {
  tiles[id] = tile;
  lay_out();
}

void ControlPages::remove(const std::string &id) {
  const auto it = tiles.find(id);
  if (it == tiles.end()) {
    return;
  }
  // out of its page, which may go before its owner deletes it
  lv_obj_set_hidden(it->second, true);
  lv_obj_set_parent(it->second, lv_obj_get_parent(pager));
  tiles.erase(it);
  lay_out();
}

void ControlPages::lay_out() {
  const uint32_t pages = 1 + (tiles.size() + ON_A_PAGE - 1) / ON_A_PAGE;
  while (lv_obj_get_child_count(pager) < pages) {
    add_page();
  }
  int i = 0;
  for (const auto &tile : tiles) {
    lv_obj_set_parent(tile.second, lv_obj_get_child(pager, 1 + i / ON_A_PAGE));
    lv_obj_set_grid_cell(tile.second, LV_GRID_ALIGN_STRETCH, i % ON_A_PAGE % across(), 1,
                         LV_GRID_ALIGN_STRETCH, i % ON_A_PAGE / across(), 1);
    i++;
  }
  while (lv_obj_get_child_count(pager) > pages) {
    lv_obj_delete(lv_obj_get_child(pager, -1));
    lv_obj_delete(lv_obj_get_child(dots, -1));
  }
  lv_obj_set_scrollable(pager, pages > 1);
  lv_obj_set_hidden(dots, pages == 1);
  lv_obj_update_layout(pager);
  // not beyond the last one, when the page on the screen is gone
  const int32_t beyond = lv_obj_get_scroll_x(pager) - static_cast<int32_t>(pages - 1) * (lv_obj_get_content_width(pager) + gap());
  if (beyond > 0) {
    lv_obj_scroll_by(pager, beyond, 0, LV_ANIM_OFF);
  }
  show_dots();
}

void ControlPages::show_dots() {
  const int32_t step = lv_obj_get_content_width(pager) + gap();
  const int32_t now = (lv_obj_get_scroll_x(pager) + step / 2) / step;
  for (uint32_t i = 0; i < lv_obj_get_child_count(dots); i++) {
    auto *dot = lv_obj_get_child(dots, i);
    const lv_color_t colour = static_cast<int32_t>(i) == now ? col(TEXT) : col(RAISED);
    if (!lv_color_eq(lv_obj_get_style_bg_color(dot, LV_PART_MAIN), colour)) {
      lv_obj_set_style_bg_color(dot, colour, 0);
    }
  }
}
