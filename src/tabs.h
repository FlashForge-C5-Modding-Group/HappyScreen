#ifndef __TABS_H__
#define __TABS_H__

#include "lvgl/lvgl.h"

// Pages of which one shows, and a bar of buttons to choose it. LVGL's own has a
// button object for every tab; here they are one button matrix, so that a tab can
// be disabled, hidden or drawn on by its page's index. Choosing one with the bar
// sends LV_EVENT_VALUE_CHANGED on from the matrix to the tabs.
namespace Tabs {

// the bar on that side of the pages, and as thick as size
lv_obj_t *create(lv_obj_t *parent, lv_dir_t side, int32_t size);
bool is(const lv_obj_t *obj);
// a page after the others, and its button
lv_obj_t *add(lv_obj_t *tabs, const char *name);
lv_obj_t *buttons(const lv_obj_t *tabs);
// what the pages are in: a page's place in it is its button's
lv_obj_t *pages(const lv_obj_t *tabs);
void select(lv_obj_t *tabs, uint32_t index);
uint32_t selected(const lv_obj_t *tabs);

}  // namespace Tabs

#endif  // __TABS_H__
