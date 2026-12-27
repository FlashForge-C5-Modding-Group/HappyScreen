#ifndef __I18N_HOOKS_H__
#define __I18N_HOOKS_H__

// Force-included into every C++ file by the Makefile, so text reaches LVGL in
// the active language without each call site asking. lvgl.h has to come first:
// these macros would otherwise rewrite its declarations. To set text that must
// stay as it is, call the function in parentheses: (lv_label_set_text)(obj, text)
#include "lvgl/lvgl.h"
#include "i18n.h"

// Labels that shrink to fit (Theme::fit_text) hear about new text this way;
// LVGL has no event for it.
inline void set_label_text(lv_obj_t *label, const char *text) {
  lv_label_set_text(label, I18n::tr(text));
  lv_obj_send_event(label, LV_EVENT_REFRESH, nullptr);
}
#define lv_label_set_text(obj, text) set_label_text((obj), (text))

#ifndef COSMOS
#define lv_label_set_text_fmt(obj, format, ...) \
  lv_label_set_text_fmt((obj), I18n::tr(format), ##__VA_ARGS__)
#define lv_table_set_cell_value(obj, row, col, text) \
  lv_table_set_cell_value((obj), (row), (col), I18n::tr(text))
#define lv_textarea_set_placeholder_text(obj, text) \
  lv_textarea_set_placeholder_text((obj), I18n::tr(text))
#define lv_buttonmatrix_set_map(obj, btn_map) \
  lv_buttonmatrix_set_map((obj), I18n::map(btn_map))
#endif

#endif  // __I18N_HOOKS_H__
