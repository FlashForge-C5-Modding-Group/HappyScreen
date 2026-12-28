#include "sheet.h"
#include "mmu_panel.h"  // create_popout
#include "theme.h"

using namespace Theme;

static lv_obj_t *overlay = nullptr;

void close_sheet() {
  if (overlay != nullptr) {
    lv_obj_delete_async(overlay);
    overlay = nullptr;
  }
}

Sheet open_sheet(const char *title) {
  close_sheet();
  auto *box = create_popout(&overlay, [](lv_event_t *e) {
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
      close_sheet();
    }
  }, nullptr);
  lv_obj_set_parent(overlay, lv_layer_top());  // above the banner that may have opened it
  lv_obj_set_style_text_font(overlay, scale_font(14), 0);
  lv_obj_set_scrollable(box, false);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);

  auto *head = create_row(box);
  lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *name = lv_label_create(head);
  lv_label_set_text(name, title);
  lv_obj_set_flex_grow(name, 1);
  lv_obj_set_style_text_font(name, scale_font(18), 0);
  auto *close = create_text_btn(head, LV_SYMBOL_CLOSE, [](lv_event_t *) { close_sheet(); }, nullptr);
  lv_obj_set_size(close, scale_r(44), scale_r(34));

  auto *list = create_row(box);
  lv_obj_set_size(list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  return {head, list};
}

void settle_sheet(const Sheet &sheet) {
  auto *box = lv_obj_get_parent(sheet.list);
  lv_obj_update_layout(box);
  if (lv_obj_get_height(box) >= popout_max_h()) {
    lv_obj_set_height(box, popout_max_h());
    lv_obj_set_flex_grow(sheet.list, 1);
  }
  manage_scroll(sheet.list);
}
