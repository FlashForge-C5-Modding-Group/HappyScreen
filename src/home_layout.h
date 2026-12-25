#ifndef __HOME_LAYOUT_H__
#define __HOME_LAYOUT_H__

#include <string>
#include <vector>

// Which widgets are on which home page, where and how large, as the user
// arranged them. Only the arrangement: HomePages draws it.
struct HomeWidgetSize {
  std::string id;
  int cols;
  int rows;
  int min_cols = 1;
  int min_rows = 1;
};

class HomeLayout {
 public:
  static constexpr int MAX_PAGES = 8;

  struct Cell {
    int col;
    int row;
  };
  // Nothing moves an item but the user: the cells it leaves stay empty.
  struct Item {
    std::string id;
    int col;
    int row;
    int cols;
    int rows;
  };
  using Page = std::vector<Item>;

  explicit HomeLayout(std::vector<HomeWidgetSize> sizes, int cols = 4, int rows = 2)
    : columns(cols), lines(rows), sizes(std::move(sizes)) {}

  int cols() const { return columns; }
  int rows() const { return lines; }

  // "print:3x1@0,0 nozzle@3,0 | temperatures": pages of widgets with their size
  // and place. Without a size a widget has its usual one, without a place it
  // takes the first that is free. Widgets that do not exist, repeat or do not
  // fit are left out. false, changing nothing, when no page is left.
  bool parse(const std::string &text);
  std::string text() const;

  std::vector<Cell> free_cells(size_t page) const;
  bool contains(const std::string &id) const;
  const Item *item(const std::string &id) const;
  const HomeWidgetSize *size(const std::string &id) const;  // as it comes

  // Into the first place that is free, or at a cell where it fits there: at its
  // usual size, else as small as it goes. false when there is no room.
  bool add(size_t page, const std::string &id);
  bool add(size_t page, const std::string &id, Cell cell);
  bool can_add(size_t page, const std::string &id) const;
  void remove(const std::string &id);
  // Each takes the other's place, with its size where neither fits otherwise.
  bool swap(const std::string &a, const std::string &b);
  // false, changing nothing, when something is in the way
  bool move(const std::string &id, size_t page, Cell cell);
  // the same for one dragged there: a widget at the cell over, where the finger
  // is, takes its place
  bool drag(const std::string &id, size_t page, Cell cell, Cell over);
  bool resize(const std::string &id, int cols, int rows);
  bool can_resize(const std::string &id, int cols, int rows) const;
  bool add_page();
  bool remove_page(size_t page);  // the last page stays

  const std::vector<Page> &pages() const { return pages_; }

 private:
  int columns;
  int lines;

  Item *find(const std::string &id);
  bool fits(const Page &page, const Item &item) const;
  bool find_place(const Page &page, Item *item) const;

  std::vector<HomeWidgetSize> sizes;
  std::vector<Page> pages_ = {{}};
};

#endif  // __HOME_LAYOUT_H__
