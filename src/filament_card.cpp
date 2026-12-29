#include "filament_card.h"
#include "mmu_panel.h"
#include "mmu_tools.h"
#include "theme.h"

#include <algorithm>

using namespace Theme;

FilamentCard::FilamentCard(lv_obj_t *parent, lv_event_cb_t cb, void *user_data)
  : cont(lv_obj_create(parent))
{
  lv_obj_add_style(cont, &styles().row_card, 0);
  lv_obj_add_style(cont, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_set_scrollable(cont, false);
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_add_event_cb(cont, cb, LV_EVENT_CLICKED, user_data);
  lv_obj_add_event_cb(cont, [](lv_event_t *e) {
    static_cast<FilamentCard *>(lv_event_get_user_data(e))->fit();
  }, LV_EVENT_SIZE_CHANGED, this);

  title = lv_label_create(cont);
  lv_label_set_text(title, "Filament");

  discs = create_row(cont);
  lv_obj_set_clickable(discs, false);  // taps reach the card
  lv_obj_set_size(discs, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(discs, LV_FLEX_FLOW_ROW_WRAP);

  detail_label = lv_label_create(cont);
  lv_label_set_text(detail_label, "");
  lv_obj_add_style(detail_label, &styles().dim_label, 0);
  lv_obj_set_size(detail_label, LV_PCT(100),
                  lv_font_get_line_height(lv_obj_get_style_text_font(detail_label, LV_PART_MAIN)));
  Theme::fit_text(detail_label);
}

void FilamentCard::fit() {
  const int count = lv_obj_get_child_count(discs);
  const int width = lv_obj_get_content_width(cont);
  const int line = lv_font_get_line_height(lv_obj_get_style_text_font(title, LV_PART_MAIN));
  const int height = lv_obj_get_content_height(cont) - line - lv_obj_get_style_height(detail_label, LV_PART_MAIN) - gap();
  if (count == 0 || width <= 0) {
    return;
  }
  int size = scale_r(18), space = gap();
  for (; size > 6; size--) {
    space = std::min(gap(), std::max(2, size / 3));
    const int in_row = std::max(1, (width + space) / (size + space));
    const int rows = (count + in_row - 1) / in_row;
    if (rows * (size + space) - space <= height) {
      break;
    }
  }
  lv_obj_set_style_pad_gap(discs, space, 0);
  for (int i = 0; i < count; i++) {
    lv_obj_set_size(lv_obj_get_child(discs, i), size, size);
  }
}

void FilamentCard::update(const std::vector<MmuSlot> &slots, int loaded, const std::string &detail) {
  set_label_if_changed(detail_label, detail.c_str());

  std::string now;
  for (size_t i = 0; i < slots.size(); i++) {
    now += (int)i == loaded ? '>' : mmu_has_filament(slots[i]) ? '+' : '-';
    now += slots[i].colour;
  }
  if (now == shown) {
    return;
  }
  shown = now;

  lv_obj_clean(discs);
  for (size_t i = 0; i < slots.size(); i++) {
    auto *disc = lv_obj_create(discs);
    lv_obj_add_style(disc, &styles().row, 0);
    lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_clickable(disc, false);
    lv_color_t colour;
    const bool known = parse_colour(slots[i].colour, &colour);
    const bool filled = mmu_has_filament(slots[i]);
    if (filled) {
      lv_obj_set_style_bg_color(disc, known ? colour : col(DISABLED), 0);
      lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
    }
    // an empty slot is only its ring
    lv_obj_set_style_border_color(disc, (int)i == loaded ? theme_primary() : col(BORDER_DIM), 0);
    lv_obj_set_style_border_width(disc, (int)i == loaded ? scale_r(2) : 1, 0);
  }
  fit();
}
