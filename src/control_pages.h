#ifndef __CONTROL_PAGES_H__
#define __CONTROL_PAGES_H__

#include "lvgl/lvgl.h"

#include <map>
#include <string>

// The control page's tiles. Its own fill the first page; the plugins' come on
// as many more as they need, swiped sideways. With none of those there is one page
// and no dots.
class ControlPages {
 public:
  explicit ControlPages(lv_obj_t *parent);

  lv_obj_t *first() const { return lv_obj_get_child(pager, 0); }  // the grid of its own tiles
  lv_obj_t *get_container() const { return pager; }
  int across() const;
  // A tile under a name that sorts it, so that it is in its old place when it comes
  // back. The object stays the caller's, who takes it off before deleting it.
  void add(const std::string &id, lv_obj_t *tile);
  void remove(const std::string &id);

 private:
  void lay_out();
  void show_dots();
  lv_obj_t *add_page();

  lv_obj_t *pager;
  lv_obj_t *dots;
  std::map<std::string, lv_obj_t *> tiles;
};

#endif  // __CONTROL_PAGES_H__
