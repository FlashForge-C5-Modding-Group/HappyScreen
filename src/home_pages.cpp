#include "home_pages.h"
#include "mmu_panel.h"
#include "theme.h"

#include <algorithm>

using namespace Theme;

const char *HomePages::default_layout() {
  return tall() ? "print@0,0 nozzle@0,1 bed@1,1 filament:2x1@0,2 fans@0,3 light@1,3 | temperatures | move"
                : "print:3x1@0,0 nozzle@0,1 bed@1,1 filament@2,1 fans@3,0 light@3,1 | temperatures | move";
}

const char *HomePages::config_key() { return tall() ? "home_pages_tall" : "home_pages"; }
std::string HomePages::config_path() { return std::string("/ui/") + config_key(); }

HomePages::HomePages(lv_obj_t *parent)
  : pager(create_row(parent))
  , shelf_(create_row(parent))
{
  lv_obj_set_hidden(shelf_, true);
  // One page wide and swiped a page at a time. The pages are ordinary boxes,
  // so nothing is drawn for the ones off screen.
  lv_obj_set_width(pager, LV_PCT(100));
  lv_obj_set_flex_grow(pager, 1);
  lv_obj_set_flex_flow(pager, LV_FLEX_FLOW_ROW);
  lv_obj_set_scroll_dir(pager, LV_DIR_HOR);
  lv_obj_set_scroll_snap_x(pager, LV_SCROLL_SNAP_START);
  lv_obj_set_scrollable(pager, true);
  lv_obj_set_scroll_one(pager, true);
  lv_obj_set_scroll_elastic(pager, false);
  lv_obj_set_scrollbar_mode(pager, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_event_cb(pager, [](lv_event_t *e) {
    auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
    const int width = lv_obj_get_width(self->pager);
    const int page = width > 0 ? (lv_obj_get_scroll_x(self->pager) + width / 2) / width : 0;
    if (page != self->current_ && page < self->page_count()) {
      self->current_ = page;
      if (self->page_changed) {
        self->page_changed();
      }
    }
    if (self->moved) {
      self->moved();
    }
  }, LV_EVENT_SCROLL, this);
  // LVGL takes up to 400 ms to slide to a page
  lv_obj_add_event_cb(pager, [](lv_event_t *e) {
    if (auto *slide = static_cast<lv_anim_t *>(lv_event_get_param(e))) {
      slide->duration = std::min<int32_t>(slide->duration, 250);
    }
  }, LV_EVENT_SCROLL_BEGIN, nullptr);
}

HomePages::~HomePages() {
  close_picker();
}

void HomePages::hold_to_edit(lv_obj_t *obj) {
  lv_obj_add_event_cb(obj, [](lv_event_t *e) {
    auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
    const auto *obj = lv_event_get_current_target_obj(e);
    const auto widget = std::find_if(self->widgets.begin(), self->widgets.end(),
                                     [obj](const HomeWidget &w) { return w.obj == obj; });
    if (widget != self->widgets.end() && !self->editing_ && !(self->held && self->held(widget->id))) {
      // or lifting the finger would also press the widget
      lv_indev_wait_release(lv_indev_active());
      self->edit(true);
    }
  }, LV_EVENT_LONG_PRESSED, this);
}

void HomePages::lay_out(const std::string &text) {
  std::vector<HomeWidgetSize> sizes;
  for (const auto &w : widgets) {
    sizes.push_back({w.id, w.cols, w.rows, w.min_cols, w.min_rows});
  }
  layout = std::make_unique<HomeLayout>(std::move(sizes), tall() ? 2 : 4, tall() ? 4 : 2);
  if (!layout->parse(text)) {
    layout->parse(default_layout());
  }
}

void HomePages::create(std::vector<HomeWidget> all, const std::string &text) {
  widgets = std::move(all);
  for (const auto &w : widgets) {
    hold_to_edit(w.obj);
  }
  lay_out(text);
  load(text);
}

void HomePages::load(const std::string &text) {
  if (!layout->parse(text)) {
    layout->parse(default_layout());
  }
  wanted = text;
  layout_before = layout->text();
  current_ = 0;
  rebuild();
}

void HomePages::add(const HomeWidget &widget) {
  widgets.push_back(widget);
  hold_to_edit(widget.obj);
  close_picker();
  lay_out(editing_ ? layout->text() : wanted);
  if (!editing_) {
    layout_before = layout->text();
  }
  rebuild();
}

void HomePages::remove(const std::string &id) {
  const auto it = std::find_if(widgets.begin(), widgets.end(), [&](const HomeWidget &w) { return id == w.id; });
  if (it == widgets.end()) {
    return;
  }
  lv_obj_set_parent(it->obj, shelf_);
  widgets.erase(it);
  close_picker();
  selected.clear();
  lay_out(editing_ ? layout->text() : wanted);
  if (!editing_) {
    layout_before = layout->text();
  }
  rebuild();
}

HomeWidget *HomePages::widget(const std::string &id) {
  const auto it = std::find_if(widgets.begin(), widgets.end(), [&](const HomeWidget &w) { return id == w.id; });
  return it == widgets.end() ? nullptr : &*it;
}

bool HomePages::available(const std::string &id) const {
  return std::find(unavailable.begin(), unavailable.end(), id) == unavailable.end();
}

void HomePages::set_available(const std::string &id, bool now) {
  if (now == available(id)) {
    return;
  }
  if (now) {
    unavailable.erase(std::remove(unavailable.begin(), unavailable.end(), id), unavailable.end());
  } else {
    unavailable.push_back(id);
  }
  if (layout) {
    rebuild();
  }
}

int HomePages::page_count() const {
  const int pages = layout ? static_cast<int>(layout->pages().size()) : 0;
  return pages + (editing_ && pages < HomeLayout::MAX_PAGES ? 1 : 0);  // the one that adds a page
}

int HomePages::page_x(int page) const {
  return page * (lv_obj_get_width(pager) + lv_obj_get_style_pad_column(pager, LV_PART_MAIN));
}

float HomePages::position() const {
  return lv_obj_get_width(pager) > 0 ? static_cast<float>(lv_obj_get_scroll_x(pager)) / page_x(1) : current_;
}

// Scrolling brings current_ up to date.
void HomePages::slide_to(int page) {
  lv_obj_scroll_to_x(pager, page_x(page), LV_ANIM_ON);
}

void HomePages::show(int page) {
  page = std::clamp(page, 0, std::max(0, page_count() - 1));
  lv_obj_update_layout(pager);
  lv_obj_scroll_to_x(pager, page_x(page), LV_ANIM_OFF);
  current_ = page;
  if (page_changed) {
    page_changed();
  }
}

void HomePages::show(const std::string &id) {
  for (size_t i = 0; i < layout->pages().size(); i++) {
    const auto &page = layout->pages()[i];
    if (std::any_of(page.begin(), page.end(), [&](const HomeLayout::Item &item) { return item.id == id; })) {
      show(static_cast<int>(i));
      return;
    }
  }
}

void HomePages::edit(bool on) {
  if (on == editing_) {
    return;
  }
  close_picker();
  editing_ = on;
  selected.clear();
  if (!on) {
    // pages left empty are not kept
    const std::string now = layout->text();
    load(now);
    if (edited) {
      edited(layout_before);
    }
    return;
  }
  rebuild();
}

void HomePages::remove_current() {
  if (layout->remove_page(current_)) {
    selected.clear();
    current_ = std::max(0, current_ - 1);
    rebuild();
  }
}

void HomePages::rebuild() {
  const int page_shown = current_;  // emptying the pager scrolls it back
  lifted.clear();
  lv_obj_set_scrollable(pager, true);
  for (const auto &w : widgets) {
    lv_obj_set_parent(w.obj, shelf_);
  }
  lv_obj_clean(pager);
  const int count = page_count();
  for (int i = 0; i < count; i++) {
    auto *page = create_row(pager);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    static int32_t four[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static int32_t two[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    lv_obj_set_grid_dsc_array(page, layout->cols() == 4 ? four : two, layout->rows() == 4 ? four : two);
    if (i < static_cast<int>(layout->pages().size())) {
      build_page(page, i);
      continue;
    }
    auto *add = create_text_btn(page, LV_SYMBOL_PLUS, [](lv_event_t *e) {
      auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
      if (self->layout->add_page()) {
        // from inside this button's own event
        lv_async_call([](void *p) { static_cast<HomePages *>(p)->rebuild(); }, self);
      }
    }, this);
    lv_obj_set_grid_cell(add, LV_GRID_ALIGN_STRETCH, 0, layout->cols(), LV_GRID_ALIGN_STRETCH, 0, layout->rows());
    auto *text = lv_label_create(add);
    lv_label_set_text(text, "Add a page");
    lv_obj_align(text, LV_ALIGN_CENTER, 0, scale_r(28));
  }
  show(page_shown);
}

lv_obj_t *HomePages::place_editor(lv_obj_t *page, int col, int row, int cols, int rows) {
  auto *cover = lv_obj_create(page);
  lv_obj_add_style(cover, &styles().row, 0);
  lv_obj_set_scrollable(cover, false);
  lv_obj_set_style_radius(cover, radius_md(), 0);
  lv_obj_set_grid_cell(cover, LV_GRID_ALIGN_STRETCH, col, cols, LV_GRID_ALIGN_STRETCH, row, rows);
  return cover;
}

static void place(const HomeWidget &w, const HomeLayout::Item &item) {
  for (auto *part : {w.obj, w.cover}) {
    lv_obj_set_grid_cell(part, LV_GRID_ALIGN_STRETCH, item.col, item.cols, LV_GRID_ALIGN_STRETCH, item.row, item.rows);
  }
}

// The widget and its cover follow the finger a cell at a time, red where it
// cannot stay.
void HomePages::place_dragged(const HomeLayout::Item &item, bool allowed) {
  const auto *w = widget(item.id);
  place(*w, item);
  lv_obj_move_to_index(w->obj, -1);
  lv_obj_move_to_index(w->cover, -1);
  lv_obj_set_style_border_color(w->cover, allowed ? theme_primary() : col(DANGER), 0);
}

HomeLayout::Cell HomePages::cell_at_finger(lv_obj_t *page) const {
  lv_point_t finger;
  lv_indev_get_point(lv_indev_active(), &finger);
  return {std::clamp((finger.x - page->coords.x1) * layout->cols() / lv_obj_get_width(page), 0, layout->cols() - 1),
          std::clamp((finger.y - page->coords.y1) * layout->rows() / lv_obj_get_height(page), 0, layout->rows() - 1)};
}

void HomePages::lift(lv_obj_t *cover) {
  lifted = static_cast<const char *>(lv_obj_get_user_data(cover));
  const auto *item = layout->item(lifted);
  const auto finger = cell_at_finger(lv_obj_get_parent(cover));
  dragged = {item->col, item->row};
  grip = {finger.col - item->col, finger.row - item->row};
  lv_obj_set_scrollable(pager, false);  // the finger moves the widget now, not the page
  lv_obj_set_style_bg_opa(cover, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(cover, scale_r(3), 0);
  place_dragged(*item, true);
}

void HomePages::drag_lifted(lv_obj_t *cover) {
  const auto *item = layout->item(lifted);
  const auto finger = cell_at_finger(lv_obj_get_parent(cover));
  const HomeLayout::Cell wanted = {std::clamp(finger.col - grip.col, 0, layout->cols() - item->cols),
                                   std::clamp(finger.row - grip.row, 0, layout->rows() - item->rows)};
  if (wanted.col == dragged.col && wanted.row == dragged.row) {
    return;
  }
  dragged = wanted;
  HomeLayout trial = *layout;
  const bool allowed = trial.drag(lifted, current_, wanted, {wanted.col + grip.col, wanted.row + grip.row});
  // everything where letting go would put it
  for (const auto &other : trial.pages()[current_]) {
    place(*widget(other.id), other);
  }
  place_dragged(allowed ? *trial.item(lifted) : HomeLayout::Item{lifted, wanted.col, wanted.row, item->cols, item->rows},
                allowed);
}

void HomePages::drop_lifted() {
  layout->drag(lifted, current_, dragged, {dragged.col + grip.col, dragged.row + grip.row});
  lifted.clear();
  selected.clear();
  lv_async_call([](void *p) { static_cast<HomePages *>(p)->rebuild(); }, this);
}

void HomePages::drag_corner(lv_obj_t *cover) {
  lv_point_t finger;
  lv_indev_get_point(lv_indev_active(), &finger);
  const char *id = static_cast<const char *>(lv_obj_get_user_data(cover));
  const auto *size = layout->size(id);
  auto *page = lv_obj_get_parent(cover);
  const int col = lv_obj_get_style_grid_cell_column_pos(cover, LV_PART_MAIN);
  const int row = lv_obj_get_style_grid_cell_row_pos(cover, LV_PART_MAIN);
  const int cell_w = (lv_obj_get_content_width(page) + lv_obj_get_style_pad_column(page, LV_PART_MAIN)) / layout->cols();
  const int cell_h = (lv_obj_get_content_height(page) + lv_obj_get_style_pad_row(page, LV_PART_MAIN)) / layout->rows();
  const HomeLayout::Cell wanted = {
    std::clamp((finger.x - cover->coords.x1 + cell_w / 2) / cell_w, size->min_cols, layout->cols() - col),
    std::clamp((finger.y - cover->coords.y1 + cell_h / 2) / cell_h, size->min_rows, layout->rows() - row)};
  if (wanted.col == dragged.col && wanted.row == dragged.row) {
    return;
  }
  dragged = wanted;
  place_dragged({id, col, row, wanted.col, wanted.row}, layout->can_resize(id, wanted.col, wanted.row));
}

void HomePages::build_page(lv_obj_t *page, size_t index) {
  const HomeLayout::Page &items = layout->pages()[index];
  for (const auto &item : items) {
    if (!editing_ && !available(item.id)) {
      continue;  // this printer cannot show it; its place stays free
    }
    auto *obj = widget(item.id)->obj;
    lv_obj_set_parent(obj, page);
    lv_obj_set_grid_cell(obj, LV_GRID_ALIGN_STRETCH, item.col, item.cols, LV_GRID_ALIGN_STRETCH, item.row, item.rows);
  }
  if (!editing_) {
    return;
  }

  for (const auto &item : items) {
    auto *w = widget(item.id);
    auto *cover = place_editor(page, item.col, item.row, item.cols, item.rows);
    w->cover = cover;
    lv_obj_set_style_bg_color(cover, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(cover, selected == w->id ? LV_OPA_TRANSP : LV_OPA_30, 0);
    lv_obj_set_style_border_width(cover, scale_r(2), 0);
    lv_obj_set_style_border_color(cover, selected == w->id ? theme_primary() : col(DISABLED), 0);
    lv_obj_set_user_data(cover, const_cast<char *>(w->id));
    lv_obj_add_event_cb(cover, [](lv_event_t *e) {
      auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
      const std::string id = static_cast<const char *>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      if (self->selected.empty()) {
        self->selected = id;
      } else {
        if (self->selected != id) {
          self->layout->swap(self->selected, id);
        }
        self->selected.clear();
      }
      lv_async_call([](void *p) { static_cast<HomePages *>(p)->rebuild(); }, self);
    }, LV_EVENT_SHORT_CLICKED, this);
    for (const auto code : {LV_EVENT_LONG_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) {
      lv_obj_add_event_cb(cover, [](lv_event_t *e) {
        auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
        auto *cover = lv_event_get_current_target_obj(e);
        if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
          self->lift(cover);
        } else if (self->lifted.empty()) {
          return;  // a tap, or a swipe to another page
        } else if (lv_event_get_code(e) == LV_EVENT_PRESSING) {
          self->drag_lifted(cover);
        } else {
          self->drop_lifted();
        }
      }, code, this);
    }

    auto *remove = create_text_btn(cover, LV_SYMBOL_CLOSE, [](lv_event_t *e) {
      auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
      auto *cover = lv_obj_get_parent(lv_event_get_current_target_obj(e));
      self->layout->remove(static_cast<const char *>(lv_obj_get_user_data(cover)));
      self->selected.clear();
      lv_async_call([](void *p) { static_cast<HomePages *>(p)->rebuild(); }, self);
    }, this);
    paint(remove, col(DANGER));
    lv_obj_set_size(remove, scale_r(28), scale_r(28));
    lv_obj_set_ext_click_area(remove, gap());
    lv_obj_align(remove, LV_ALIGN_TOP_RIGHT, -gap() / 2, gap() / 2);

    auto *corner = lv_obj_create(cover);
    lv_obj_set_size(corner, scale_r(18), scale_r(18));
    lv_obj_set_style_radius(corner, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(corner, theme_primary(), 0);
    lv_obj_set_style_border_color(corner, col(TEXT), 0);
    lv_obj_set_style_border_width(corner, scale_r(2), 0);
    lv_obj_set_ext_click_area(corner, 2 * gap());
    lv_obj_align(corner, LV_ALIGN_BOTTOM_RIGHT, -gap() / 2, -gap() / 2);
    lv_obj_set_scrollable(corner, false);
    lv_obj_set_scroll_chain(corner, false);  // it drags, not the page
    for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) {
      lv_obj_add_event_cb(corner, [](lv_event_t *e) {
        auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
        auto *cover = lv_obj_get_parent(lv_event_get_target_obj(e));
        const char *id = static_cast<const char *>(lv_obj_get_user_data(cover));
        switch (lv_event_get_code(e)) {
          case LV_EVENT_PRESSED:
            self->dragged = {self->layout->item(id)->cols, self->layout->item(id)->rows};
            break;
          case LV_EVENT_PRESSING:
            self->drag_corner(cover);
            break;
          default:
            self->layout->resize(id, self->dragged.col, self->dragged.row);
            lv_async_call([](void *p) { static_cast<HomePages *>(p)->rebuild(); }, self);
        }
      }, code, this);
    }
  }

  for (const auto &cell : layout->free_cells(index)) {
    auto *place = place_editor(page, cell.col, cell.row, 1, 1);
    // the places the chosen one can go to light up
    const bool takes = !selected.empty() && HomeLayout(*layout).move(selected, index, cell);
    lv_obj_set_style_border_width(place, scale_r(takes ? 2 : 1), 0);
    lv_obj_set_style_border_color(place, takes ? theme_primary() : col(BORDER_DIM), 0);
    auto *plus = lv_label_create(place);
    lv_label_set_text(plus, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(plus, scale_font(18), 0);
    lv_obj_set_style_text_color(plus, takes ? theme_primary() : col(TEXT_DIM), 0);
    lv_obj_center(plus);
    const uintptr_t where = (index * layout->rows() + cell.row) * layout->cols() + cell.col;
    lv_obj_set_user_data(place, reinterpret_cast<void *>(where));
    lv_obj_add_event_cb(place, [](lv_event_t *e) {
      auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
      const auto where = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      const HomeLayout::Cell cell = {static_cast<int>(where % self->layout->cols()),
                                     static_cast<int>(where / self->layout->cols() % self->layout->rows())};
      const size_t page = where / self->layout->cols() / self->layout->rows();
      if (self->selected.empty()) {
        self->open_picker(page, cell);
        return;
      }
      self->layout->move(self->selected, page, cell);
      self->selected.clear();
      lv_async_call([](void *p) { static_cast<HomePages *>(p)->rebuild(); }, self);
    }, LV_EVENT_CLICKED, this);
  }
}

void HomePages::open_picker(size_t page, HomeLayout::Cell cell) {
  close_picker();
  picker_page = page;
  picker_cell = cell;
  const auto close = [](lv_event_t *e) {
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
      static_cast<HomePages *>(lv_event_get_user_data(e))->close_picker();
    }
  };
  auto *box = create_popout(&picker, close, this);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
  auto *title = lv_label_create(box);
  lv_label_set_text(title, "Add a widget");
  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(16), 0);

  const int width = (popout_row_w() - 3 * gap()) / 4;
  int offered = 0;
  for (const auto &w : widgets) {
    if (layout->contains(w.id) || !available(w.id)) {
      continue;
    }
    offered++;
    auto *tile = lv_button_create(box);
    lv_obj_add_style(tile, &styles().card_pressed, LV_STATE_PRESSED);
    lv_obj_set_size(tile, width, scale_r(66));
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(tile, scale_r(4), 0);
    auto *icon = lv_image_create(tile);
    lv_image_set_src(icon, w.icon);
    style_icon(icon);
    fit_img(icon, scale_r(28), scale_r(28));
    auto *name = lv_label_create(tile);
    lv_label_set_text(name, w.name);
    lv_obj_set_width(name, LV_PCT(100));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    fit_text(name);
    if (!layout->can_add(page, w.id)) {
      lv_obj_add_state(tile, LV_STATE_DISABLED);  // too big for what is free
    }
    lv_obj_set_user_data(tile, const_cast<char *>(w.id));
    lv_obj_add_event_cb(tile, [](lv_event_t *e) {
      auto *self = static_cast<HomePages *>(lv_event_get_user_data(e));
      self->layout->add(self->picker_page,
                        static_cast<const char *>(lv_obj_get_user_data(lv_event_get_current_target_obj(e))),
                        self->picker_cell);
      self->close_picker();
      self->rebuild();
    }, LV_EVENT_CLICKED, this);
  }
  if (offered == 0) {
    auto *none = lv_label_create(box);
    lv_label_set_text(none, "Every widget is already on a page");
    lv_obj_add_style(none, &styles().dim_label, 0);
  }
  manage_scroll(box);
  show_popout(picker);
}

void HomePages::close_picker() {
  if (picker != nullptr) {
    lv_obj_delete_async(picker);  // called from its own tiles
    picker = nullptr;
  }
}
