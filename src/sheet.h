#ifndef __SHEET_H__
#define __SHEET_H__

#include "lvgl/lvgl.h"

// A list over whatever is open, one at a time. Built when it is opened, gone
// when it is closed. Call with the LVGL lock held.
struct Sheet {
  lv_obj_t *head;  // the title and the close button, with room for one between them
  lv_obj_t *list;
};
Sheet open_sheet(const char *title);
void settle_sheet(const Sheet &sheet);  // once its list is filled
void close_sheet();

#endif  // __SHEET_H__
