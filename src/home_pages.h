#ifndef __HOME_PAGES_H__
#define __HOME_PAGES_H__

#include "home_layout.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// One thing the user can put on a home page. Its object is built once and
// moved between pages; one that is on no page waits, hidden, on the shelf.
struct HomeWidget {
  const char *id;
  const char *name;
  lv_obj_t *obj;
  int cols;
  int rows;
  const lv_img_dsc_t *icon;
  int min_cols = 1;
  int min_rows = 1;
};

// The home screen's pages, swiped sideways, and the editor for them: hold a
// widget to start, tap its cross to take it off, tap two to swap them, drag its
// corner to resize it, tap a free place to fill it or move the chosen one there.
class HomePages {
 public:
  // an upright screen has an arrangement of its own, kept apart from the wide one
  static const char *default_layout();
  static const char *config_key();    // in [ui]
  static std::string config_path();

  explicit HomePages(lv_obj_t *parent);
  ~HomePages();

  lv_obj_t *get_container() { return pager; }
  lv_obj_t *shelf() { return shelf_; }
  // once, with every widget; a layout that cannot be read gives the default
  void create(std::vector<HomeWidget> widgets, const std::string &layout);
  void load(const std::string &layout);
  // whether the printer has what a widget shows; others leave no gap
  void set_available(const std::string &id, bool available);

  void edit(bool on);
  bool editing() const { return editing_; }
  int page_count() const;
  int current() const { return current_; }
  float position() const;  // the same, and on the way between two of them
  void show(int page);
  void show(const std::string &id);
  bool has(const std::string &id) const { return layout->contains(id); }
  // deletes the page on screen
  void remove_current();

  // holding a widget: true when it has a use for that itself, else it is edited
  std::function<bool(const std::string &id)> held;
  std::function<void()> moved;                           // position
  std::function<void()> page_changed;                    // page, count or editing
  std::function<void(const std::string &layout)> edited;  // leaving the editor with changes

 private:
  void rebuild();
  void build_page(lv_obj_t *page, size_t index);
  void open_picker(size_t page, HomeLayout::Cell cell);
  void close_picker();
  const HomeWidget *widget(const std::string &id) const;
  bool available(const std::string &id) const;
  void drag_corner(lv_obj_t *cover);
  lv_obj_t *place_editor(lv_obj_t *page, int col, int row, int cols, int rows);

  lv_obj_t *pager;
  lv_obj_t *shelf_;
  std::vector<HomeWidget> widgets;
  std::vector<std::string> unavailable;
  std::unique_ptr<HomeLayout> layout;
  std::string layout_before;
  bool editing_ = false;
  int current_ = 0;
  std::string selected;
  HomeLayout::Cell dragged{0, 0};  // the size under the finger on a corner
  lv_obj_t *picker = nullptr;
  size_t picker_page = 0;
  HomeLayout::Cell picker_cell{0, 0};
};

#endif  // __HOME_PAGES_H__
