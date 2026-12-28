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
  const lv_image_dsc_t *icon;
  int min_cols = 1;
  int min_rows = 1;
  lv_obj_t *cover = nullptr;  // over it in the editor
};

// The home screen's pages, swiped sideways, and the editor for them: hold a
// widget to start, tap its cross to take it off, hold and drag it to another
// place, tap two to swap them, drag its corner to resize it, tap a free place to
// fill it or move the chosen one there.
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
  // One that comes later takes the place the layout has for it, and one that goes
  // leaves it. Its texts and object are the caller's, for as long as it is here.
  void add(const HomeWidget &widget);
  void remove(const std::string &id);
  // whether the printer has what a widget shows; others leave no gap
  void set_available(const std::string &id, bool available);

  void edit(bool on);
  bool editing() const { return editing_; }
  int page_count() const;
  int current() const { return current_; }
  float position() const;  // the same, and on the way between two of them
  void show(int page);
  void slide_to(int page);  // the same in a short slide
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
  void hold_to_edit(lv_obj_t *obj);
  void lay_out(const std::string &text);
  void build_page(lv_obj_t *page, size_t index);
  void open_picker(size_t page, HomeLayout::Cell cell);
  void close_picker();
  HomeWidget *widget(const std::string &id);
  bool available(const std::string &id) const;
  void drag_corner(lv_obj_t *cover);
  void lift(lv_obj_t *cover);
  void drag_lifted(lv_obj_t *cover);
  void drop_lifted();
  int page_x(int page) const;  // how far the pager is scrolled there
  HomeLayout::Cell cell_at_finger(lv_obj_t *page) const;
  void place_dragged(const HomeLayout::Item &item, bool allowed);
  lv_obj_t *place_editor(lv_obj_t *page, int col, int row, int cols, int rows);

  lv_obj_t *pager;
  lv_obj_t *shelf_;
  std::vector<HomeWidget> widgets;
  std::vector<std::string> unavailable;
  std::unique_ptr<HomeLayout> layout;
  std::string layout_before;
  std::string wanted;  // as it is saved, with what is not here now
  bool editing_ = false;
  int current_ = 0;
  std::string selected;
  HomeLayout::Cell dragged{0, 0};  // the size under the finger on a corner, or where the lifted one is held
  std::string lifted;              // held and dragged to another place
  HomeLayout::Cell grip{0, 0};     // the cell of it that is held
  lv_obj_t *picker = nullptr;
  size_t picker_page = 0;
  HomeLayout::Cell picker_cell{0, 0};
};

#endif  // __HOME_PAGES_H__
