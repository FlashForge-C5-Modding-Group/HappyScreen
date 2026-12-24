#include "snake_game.h"

#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "logger.h"
#include "theme.h"

#include <algorithm>

using namespace Theme;

static lv_color_t any_colour() {
  static constexpr uint32_t COLOURS[] = {0xF44336, 0xFF9800, 0xFFEB3B, 0x4CAF50, 0x00BCD4, 0x2196F3, 0x9C27B0, 0xE91E63};
  return lv_color_hex(COLOURS[lv_rand(0, sizeof(COLOURS) / sizeof(COLOURS[0]) - 1)]);
}

SnakeGame::SnakeGame()
  : page(create_screen(NULL))
  , back_btn(page, Icons::BACK, "", [](lv_event_t *e) {
      static_cast<SnakeGame *>(lv_event_get_user_data(e))->close();
    }, this)
  , body(create_row(page))
  , field(lv_obj_create(body))
  , pad(create_row(body))
  , message(lv_label_create(field))
  , timer(nullptr)
  , cell_px(scale_r(14))
{
  back_btn.use_header("");
  style_subpage(page, body);
  lv_obj_set_flex_flow(body, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  // four arrows in a cross, pressed and not tapped so that a turn is at once
  const int key = scale_r(46);
  lv_obj_set_size(pad, 3 * key, 3 * key);
  lv_obj_clear_flag(pad, LV_OBJ_FLAG_SCROLLABLE);
  const auto arrow = [this, key](const char *symbol, lv_align_t place, lv_event_cb_t cb) {
    auto *button = create_text_btn(pad, symbol, NULL, NULL);
    lv_obj_set_size(button, key, key);
    lv_obj_align(button, place, 0, 0);
    lv_obj_add_event_cb(button, cb, LV_EVENT_PRESSED, this);
  };
  arrow(LV_SYMBOL_UP, LV_ALIGN_TOP_MID, [](lv_event_t *e) { static_cast<SnakeGame *>(lv_event_get_user_data(e))->turn(0, -1); });
  arrow(LV_SYMBOL_DOWN, LV_ALIGN_BOTTOM_MID, [](lv_event_t *e) { static_cast<SnakeGame *>(lv_event_get_user_data(e))->turn(0, 1); });
  arrow(LV_SYMBOL_LEFT, LV_ALIGN_LEFT_MID, [](lv_event_t *e) { static_cast<SnakeGame *>(lv_event_get_user_data(e))->turn(-1, 0); });
  arrow(LV_SYMBOL_RIGHT, LV_ALIGN_RIGHT_MID, [](lv_event_t *e) { static_cast<SnakeGame *>(lv_event_get_user_data(e))->turn(1, 0); });
  lv_obj_update_layout(page);
  const int pad_room = 3 * key + 2 * gap();
  columns = std::max(8, (lv_obj_get_content_width(body) - (tall() ? 0 : pad_room)) / cell_px);
  rows = std::max(8, (lv_obj_get_content_height(body) - (tall() ? pad_room : 0)) / cell_px);
  lv_obj_add_style(field, &styles().row, 0);
  lv_obj_set_style_bg_color(field, col(SURFACE), 0);
  lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(field, radius_sm(), 0);
  lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(field, columns * cell_px, rows * cell_px);
  lv_obj_add_event_cb(field, [](lv_event_t *e) {
    static_cast<SnakeGame *>(lv_event_get_user_data(e))->draw(e);
  }, LV_EVENT_DRAW_MAIN_END, this);
  lv_obj_add_event_cb(field, [](lv_event_t *e) {
    lv_point_t point;
    lv_indev_get_point(lv_indev_get_act(), &point);
    static_cast<SnakeGame *>(lv_event_get_user_data(e))->touch(point);
  }, LV_EVENT_PRESSED, this);
  lv_label_set_text(message, "Tangled! Tap to try again");
  lv_obj_set_style_text_font(message, scale_font(18), 0);
  lv_obj_center(message);
  best = Config::get_instance()->get<int32_t>("/ui/snake_best", 0);
  timer = lv_timer_create([](lv_timer_t *t) {
    auto *self = static_cast<SnakeGame *>(t->user_data);
    // a print's page can come up over it
    if (!lv_obj_has_flag(self->page, LV_OBJ_FLAG_HIDDEN)) {
      self->step();
    }
  }, 180, this);
  restart();
  close();
}

SnakeGame::~SnakeGame() {
  lv_timer_del(timer);
  lv_obj_del(page);
}

void SnakeGame::open() {
  restart();
  lv_timer_resume(timer);
  open_page(page);
}

void SnakeGame::close() {
  lv_timer_pause(timer);
  close_page(page);
}

void SnakeGame::restart() {
  cells.clear();
  colours.clear();
  for (int i = 0; i < START; i++) {
    cells.push_back({columns / 2 - i, rows / 2});
    colours.push_back(theme_primary());
  }
  direction = {1, 0};
  turns.clear();
  ended = false;
  lv_obj_add_flag(message, LV_OBJ_FLAG_HIDDEN);
  place_spool();
  show_score();
  lv_obj_invalidate(field);
}

void SnakeGame::place_spool() {
  do {
    spool = {static_cast<int>(lv_rand(0, columns - 1)), static_cast<int>(lv_rand(0, rows - 1))};
  } while (std::find(cells.begin(), cells.end(), spool) != cells.end());
  spool_colour = any_colour();
  redraw(spool);
}

void SnakeGame::show_score() {
  back_btn.set_label(fmt::format(I18n::tr("Score {}  •  Best {}"), score(), std::max(best, score())).c_str());
  // a little faster with every spool
  lv_timer_set_period(timer, std::max(90, 180 - 4 * score()));
}

void SnakeGame::turn(int dx, int dy) {
  if (turns.size() > 1) {
    return;
  }
  // it cannot turn back on itself, so only the other axis counts
  const Cell from = turns.empty() ? direction : turns.back();
  if (from.x != 0 && dy != 0) {
    turns.push_back({0, dy < 0 ? -1 : 1});
  } else if (from.y != 0 && dx != 0) {
    turns.push_back({dx < 0 ? -1 : 1, 0});
  }
}

void SnakeGame::touch(const lv_point_t &point) {
  if (ended) {
    restart();
    return;
  }
  turns.clear();  // from where it is now
  const lv_area_t head = area_of(cells.front());
  turn(point.x - (head.x1 + head.x2) / 2, point.y - (head.y1 + head.y2) / 2);
}

void SnakeGame::step() {
  if (ended) {
    return;
  }
  if (!turns.empty()) {
    direction = turns.front();
    turns.erase(turns.begin());
  }
  const Cell next = {(cells.front().x + direction.x + columns) % columns, (cells.front().y + direction.y + rows) % rows};
  const bool eats = next == spool;
  const Cell tail = cells.back();
  if (!eats) {
    cells.pop_back();  // first, as it leaves the cell the head may enter
  }
  if (std::find(cells.begin(), cells.end(), next) != cells.end()) {
    if (!eats) {
      cells.push_back(tail);
    }
    ended = true;
    if (score() > best) {
      best = score();
      Config::get_instance()->set_ui("snake_best", std::to_string(best));
    }
    lv_obj_clear_flag(message, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  cells.insert(cells.begin(), next);
  if (eats) {
    colours.push_back(spool_colour);
    place_spool();
    show_score();
  }
  // only what changed: the head, the neck it was, the end, and a cell whose
  // colour is another now
  redraw(tail);
  for (size_t i = 0; i < cells.size(); i++) {
    if (i < 2 || i + 1 == cells.size() || colours[i].full != colours[i - 1].full) {
      redraw(cells[i]);
    }
  }
}

lv_area_t SnakeGame::area_of(const Cell &cell) const {
  const lv_coord_t x = field->coords.x1 + cell.x * cell_px;
  const lv_coord_t y = field->coords.y1 + cell.y * cell_px;
  return {x, y, static_cast<lv_coord_t>(x + cell_px - 1), static_cast<lv_coord_t>(y + cell_px - 1)};
}

void SnakeGame::redraw(const Cell &cell) {
  const lv_area_t area = area_of(cell);
  lv_obj_invalidate_area(field, &area);
}

void SnakeGame::draw(lv_event_t *e) {
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  const auto fill = [&](lv_area_t area, int inset, lv_color_t colour, lv_coord_t radius) {
    lv_area_increase(&area, -inset, -inset);
    if (_lv_area_is_on(&area, ctx->clip_area)) {
      dsc.bg_color = colour;
      dsc.radius = radius;
      lv_draw_rect(ctx, &dsc, &area);
    }
  };
  for (size_t i = cells.size(); i-- > 0;) {
    fill(area_of(cells[i]), 1, colours[i], cell_px / (i == 0 ? 2 : 4));
  }
  // its eyes, side by side across the way it goes
  const lv_area_t head = area_of(cells.front());
  const int eye = std::max(1, cell_px / 10);
  for (const int side : {-1, 1}) {
    const int x = (head.x1 + head.x2) / 2 + direction.x * cell_px / 6 + direction.y * side * cell_px / 5;
    const int y = (head.y1 + head.y2) / 2 + direction.y * cell_px / 6 + direction.x * side * cell_px / 5;
    fill({static_cast<lv_coord_t>(x - eye), static_cast<lv_coord_t>(y - eye), static_cast<lv_coord_t>(x + eye),
          static_cast<lv_coord_t>(y + eye)}, 0, text_on(colours.front()), LV_RADIUS_CIRCLE);
  }
  fill(area_of(spool), 0, spool_colour, LV_RADIUS_CIRCLE);
  fill(area_of(spool), cell_px / 3, col(SURFACE), LV_RADIUS_CIRCLE);
}
