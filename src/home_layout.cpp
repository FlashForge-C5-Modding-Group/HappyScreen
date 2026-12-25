#include "home_layout.h"

#include <algorithm>
#include <cstdio>
#include <sstream>

const HomeWidgetSize *HomeLayout::size(const std::string &id) const {
  const auto it = std::find_if(sizes.begin(), sizes.end(), [&](const HomeWidgetSize &s) { return s.id == id; });
  return it == sizes.end() ? nullptr : &*it;
}

const HomeLayout::Item *HomeLayout::item(const std::string &id) const {
  for (const auto &page : pages_) {
    for (const auto &item : page) {
      if (item.id == id) {
        return &item;
      }
    }
  }
  return nullptr;
}

HomeLayout::Item *HomeLayout::find(const std::string &id) {
  return const_cast<Item *>(item(id));
}

bool HomeLayout::contains(const std::string &id) const {
  return item(id) != nullptr;
}

// on the page, not too small, and over nothing but itself
bool HomeLayout::fits(const Page &page, const Item &item) const {
  const auto *s = size(item.id);
  if (s == nullptr || item.col < 0 || item.row < 0 || item.cols < s->min_cols || item.rows < s->min_rows ||
      item.col + item.cols > columns || item.row + item.rows > lines) {
    return false;
  }
  return std::none_of(page.begin(), page.end(), [&](const Item &other) {
    return other.id != item.id && item.col < other.col + other.cols && other.col < item.col + item.cols &&
           item.row < other.row + other.rows && other.row < item.row + item.rows;
  });
}

bool HomeLayout::find_place(const Page &page, Item *item) const {
  for (item->row = 0; item->row < lines; item->row++) {
    for (item->col = 0; item->col < columns; item->col++) {
      if (fits(page, *item)) {
        return true;
      }
    }
  }
  return false;
}

std::vector<HomeLayout::Cell> HomeLayout::free_cells(size_t page) const {
  std::vector<Cell> free;
  for (int row = 0; row < lines; row++) {
    for (int col = 0; col < columns; col++) {
      if (std::none_of(pages_[page].begin(), pages_[page].end(), [&](const Item &item) {
            return col >= item.col && col < item.col + item.cols && row >= item.row && row < item.row + item.rows;
          })) {
        free.push_back({col, row});
      }
    }
  }
  return free;
}

bool HomeLayout::parse(const std::string &text) {
  const auto before = pages_;
  pages_.clear();
  std::istringstream in(text);
  std::string page_text;
  while (std::getline(in, page_text, '|') && pages_.size() < MAX_PAGES) {
    pages_.push_back({});
    std::istringstream words(page_text);
    std::string word;
    while (words >> word) {
      const std::string id = word.substr(0, word.find_first_of(":@"));
      const auto *s = size(id);
      if (s == nullptr || contains(id)) {
        continue;
      }
      Item item = {id, -1, -1, s->cols, s->rows};
      const size_t colon = word.find(':');
      if (colon != std::string::npos) {
        std::sscanf(word.c_str() + colon, ":%dx%d", &item.cols, &item.rows);
      }
      const size_t at = word.find('@');
      if (at != std::string::npos) {
        std::sscanf(word.c_str() + at, "@%d,%d", &item.col, &item.row);
      }
      Page &page = pages_.back();
      if (fits(page, item) || find_place(page, &item)) {
        page.push_back(item);
      } else {
        add(pages_.size() - 1, id);  // its size or place makes no sense
      }
    }
    if (pages_.back().empty()) {
      pages_.pop_back();
    }
  }
  if (pages_.empty()) {
    pages_ = before;
    return false;
  }
  return true;
}

std::string HomeLayout::text() const {
  std::string out;
  for (const auto &page : pages_) {
    if (page.empty()) {
      continue;
    }
    if (!out.empty()) {
      out += " | ";
    }
    for (size_t i = 0; i < page.size(); i++) {
      const Item &item = page[i];
      const auto *s = size(item.id);
      out += (i > 0 ? " " : "") + item.id;
      if (item.cols != s->cols || item.rows != s->rows) {
        out += ":" + std::to_string(item.cols) + "x" + std::to_string(item.rows);
      }
      out += "@" + std::to_string(item.col) + "," + std::to_string(item.row);
    }
  }
  return out;
}

bool HomeLayout::add(size_t page, const std::string &id) {
  const auto *s = size(id);
  if (page >= pages_.size() || s == nullptr || contains(id)) {
    return false;
  }
  Item item = {id, 0, 0, s->cols, s->rows};
  if (!find_place(pages_[page], &item)) {
    item.cols = s->min_cols;
    item.rows = s->min_rows;
    if (!find_place(pages_[page], &item)) {
      return false;
    }
  }
  pages_[page].push_back(item);
  return true;
}

bool HomeLayout::add(size_t page, const std::string &id, Cell cell) {
  const auto *s = size(id);
  if (page >= pages_.size() || s == nullptr || contains(id)) {
    return false;
  }
  for (const Item &item : {Item{id, cell.col, cell.row, s->cols, s->rows},
                           Item{id, cell.col, cell.row, s->min_cols, s->min_rows}}) {
    if (fits(pages_[page], item)) {
      pages_[page].push_back(item);
      return true;
    }
  }
  return add(page, id);
}

bool HomeLayout::can_add(size_t page, const std::string &id) const {
  HomeLayout copy = *this;
  return copy.add(page, id);
}

void HomeLayout::remove(const std::string &id) {
  for (auto &page : pages_) {
    page.erase(std::remove_if(page.begin(), page.end(), [&](const Item &item) { return item.id == id; }), page.end());
  }
}

bool HomeLayout::swap(const std::string &a, const std::string &b) {
  Item *first = find(a);
  Item *second = find(b);
  if (first == nullptr || second == nullptr || a == b) {
    return false;
  }
  const auto before = pages_;
  const auto all_fit = [this] {
    return std::all_of(pages_.begin(), pages_.end(), [this](const Page &page) {
      return std::all_of(page.begin(), page.end(), [&](const Item &item) { return fits(page, item); });
    });
  };
  std::swap(first->id, second->id);
  std::swap(first->cols, second->cols);
  std::swap(first->rows, second->rows);
  if (all_fit()) {
    return true;
  }
  std::swap(first->cols, second->cols);
  std::swap(first->rows, second->rows);
  if (all_fit()) {
    return true;
  }
  pages_ = before;
  return false;
}

bool HomeLayout::move(const std::string &id, size_t page, Cell cell) {
  const Item *now = item(id);
  if (now == nullptr || page >= pages_.size()) {
    return false;
  }
  Item moved = *now;
  moved.col = cell.col;
  moved.row = cell.row;
  if (!fits(pages_[page], moved)) {
    return false;
  }
  remove(id);
  pages_[page].push_back(moved);
  return true;
}

bool HomeLayout::drag(const std::string &id, size_t page, Cell cell, Cell over) {
  if (move(id, page, cell)) {
    return true;
  }
  const auto under = std::find_if(pages_[page].begin(), pages_[page].end(), [&](const Item &item) {
    return over.col >= item.col && over.col < item.col + item.cols && over.row >= item.row &&
           over.row < item.row + item.rows;
  });
  return under != pages_[page].end() && swap(id, std::string(under->id));
}

bool HomeLayout::can_resize(const std::string &id, int cols, int rows) const {
  HomeLayout copy = *this;
  return copy.resize(id, cols, rows);
}

bool HomeLayout::resize(const std::string &id, int cols, int rows) {
  for (auto &page : pages_) {
    for (auto &item : page) {
      if (item.id != id) {
        continue;
      }
      Item resized = item;
      resized.cols = cols;
      resized.rows = rows;
      if (!fits(page, resized)) {
        return false;
      }
      item = resized;
      return true;
    }
  }
  return false;
}

bool HomeLayout::add_page() {
  if (pages_.size() >= MAX_PAGES) {
    return false;
  }
  pages_.push_back({});
  return true;
}

bool HomeLayout::remove_page(size_t page) {
  if (pages_.size() < 2 || page >= pages_.size()) {
    return false;
  }
  pages_.erase(pages_.begin() + page);
  return true;
}
