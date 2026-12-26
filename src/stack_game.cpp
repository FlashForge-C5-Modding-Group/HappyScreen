#include "stack_game.h"

#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "logger.h"
#include "theme.h"

#include <algorithm>
#include <cstdlib>

using namespace Theme;

// the colours go round, a little further with each layer
static lv_color_t colour_of(int index) {
  return lv_color_hsv_to_rgb((200 + index * 9) % 360, 65, 90);
}

StackGame::StackGame()
  : page(create_screen(NULL))
  , back_btn(page, Icons::BACK, "", [](lv_event_t *e) {
      static_cast<StackGame *>(lv_event_get_user_data(e))->close();
    }, this)
  , field(lv_obj_create(page))
  , message(lv_label_create(field))
  , timer(nullptr)
  , layer_h(scale_r(14))
{
  back_btn.use_header("");
  style_subpage(page, field);
  lv_obj_add_style(field, &styles().row, 0);
  lv_obj_set_style_bg_color(field, col(SURFACE), 0);
  lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(field, radius_sm(), 0);
  lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(field, [](lv_event_t *e) {
    static_cast<StackGame *>(lv_event_get_user_data(e))->draw(e);
  }, LV_EVENT_DRAW_MAIN_END, this);
  lv_obj_add_event_cb(field, [](lv_event_t *e) {
    static_cast<StackGame *>(lv_event_get_user_data(e))->drop();
  }, LV_EVENT_PRESSED, this);
  lv_obj_set_style_text_font(message, scale_font(18), 0);
  lv_obj_align(message, LV_ALIGN_TOP_MID, 0, 2 * gap());
  lv_obj_update_layout(page);
  width = lv_obj_get_width(field);
  height = lv_obj_get_height(field);
  best = Config::get_instance()->get<int32_t>("/ui/stack_best", 0);
  timer = lv_timer_create([](lv_timer_t *t) {
    auto *self = static_cast<StackGame *>(t->user_data);
    // a print's page can come up over it
    if (!lv_obj_has_flag(self->page, LV_OBJ_FLAG_HIDDEN)) {
      self->step();
    }
  }, 30, this);
  restart();
  close();
}

StackGame::~StackGame() {
  lv_timer_del(timer);
  lv_obj_del(page);
}

void StackGame::open() {
  restart();
  lv_timer_resume(timer);
  open_page(page);
}

void StackGame::close() {
  lv_timer_pause(timer);
  close_page(page);
}

void StackGame::restart() {
  const int first = std::min(width / 2, scale_r(150));
  tower = {{(width - first) / 2, first}};
  ended = false;
  lv_label_set_text(message, "Tap to print a layer");
  lv_obj_clear_flag(message, LV_OBJ_FLAG_HIDDEN);
  next_layer();
}

void StackGame::next_layer() {
  // from either side in turn, and a little faster every time
  const bool left = tower.size() % 2 == 1;
  moving = {left ? 0 : width - tower.back().w, tower.back().w};
  speed = scale_r(4) + scale_r(1) * std::min(score(), 40) / 8;
  if (!left) {
    speed = -speed;
  }
  show_score();
  lv_obj_invalidate(field);
}

void StackGame::show_score() {
  back_btn.set_label(fmt::format(I18n::tr("Score {}  •  Best {}"), score(), std::max(best, score())).c_str());
}

void StackGame::step() {
  if (ended) {
    return;
  }
  lv_area_t area = area_of(moving, tower.size());
  moving.x += speed;
  if (moving.x < 0 || moving.x > width - moving.w) {
    moving.x = std::clamp(moving.x, 0, width - moving.w);
    speed = -speed;
  }
  const lv_area_t now = area_of(moving, tower.size());
  _lv_area_join(&area, &area, &now);
  lv_obj_invalidate_area(field, &area);
}

void StackGame::drop() {
  if (ended) {
    restart();
    return;
  }
  const Layer top = tower.back();
  if (std::abs(moving.x - top.x) <= scale_r(3)) {
    moving.x = top.x;  // near enough: nothing is lost
  }
  const int from = std::max(moving.x, top.x);
  const int to = std::min(moving.x + moving.w, top.x + top.w);
  if (to <= from) {
    ended = true;
    if (score() > best) {
      best = score();
      Config::get_instance()->set_ui("stack_best", std::to_string(best));
    }
    lv_label_set_text(message, "Missed! Tap to try again");
    lv_obj_clear_flag(message, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  tower.push_back({from, to - from});
  lv_obj_add_flag(message, LV_OBJ_FLAG_HIDDEN);
  next_layer();
}

// The bed sinks once the tower is two thirds up.
lv_area_t StackGame::area_of(const Layer &layer, int index) const {
  const int above = std::max(0, static_cast<int>(tower.size()) - height * 2 / 3 / layer_h);
  const lv_coord_t x = field->coords.x1 + layer.x;
  const lv_coord_t bottom = field->coords.y2 - (index - above) * layer_h;
  return {x, static_cast<lv_coord_t>(bottom - layer_h + 1), static_cast<lv_coord_t>(x + layer.w - 1), bottom};
}

void StackGame::draw(lv_event_t *e) {
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  const auto fill = [&](const Layer &layer, int index) {
    lv_area_t area = area_of(layer, index);
    area.y1 += std::max(1, layer_h / 10);  // the line between two layers
    if (area.y1 <= field->coords.y2 && _lv_area_is_on(&area, ctx->clip_area)) {
      dsc.bg_color = colour_of(index);
      dsc.radius = std::min(layer_h / 3, layer.w / 2);
      lv_draw_rect(ctx, &dsc, &area);
    }
  };
  for (size_t i = 0; i < tower.size(); i++) {
    fill(tower[i], static_cast<int>(i));
  }
  if (!ended) {
    fill(moving, static_cast<int>(tower.size()));
  }
}
