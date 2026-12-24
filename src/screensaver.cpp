#include "screensaver.h"
#include "background.h"
#include "theme.h"

#include <fmt/core.h>

#include <algorithm>

using namespace Theme;

static constexpr uint32_t STEP_MS = 40;
static constexpr int PARTY_STEPS = 100;
static constexpr uint32_t COLOURS[] = {0xFFFFFF, 0x4FC3F7, 0xFFD54F, 0x81C784, 0xF06292, 0xBA68C8, 0xFF8A65, 0x4DD0E1};

bool Screensaver::testing = false;

static void say(lv_obj_t *label, const std::string &text) {
  if (text.empty()) {
    lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_clear_flag(label, LV_OBJ_FLAG_HIDDEN);
  if (text != lv_label_get_text(label)) {
    (lv_label_set_text)(label, text.c_str());  // names, numbers, and what is translated already
  }
}

Screensaver::Screensaver() : cover(lv_obj_create(lv_layer_sys())), box(create_row(cover)) {
  lv_obj_set_size(cover, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_radius(cover, 0, 0);
  lv_obj_set_style_border_width(cover, 0, 0);
  lv_obj_set_style_pad_all(cover, 0, 0);
  lv_obj_set_style_bg_color(cover, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, 0);
  lv_obj_clear_flag(cover, LV_OBJ_FLAG_SCROLLABLE);
  Background::add_page(cover);
  lv_obj_add_flag(cover, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(cover, [](lv_event_t *) { testing = false; }, LV_EVENT_PRESSED, nullptr);

  lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  // on black whatever the theme
  const auto line = [](lv_obj_t *parent, const lv_font_t *font, uint32_t colour) {
    auto *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(colour), 0);
    return label;
  };
  name = line(box, scale_font(18), 0xC8CCD0);
  auto *clock = create_row(box);
  lv_obj_clear_flag(clock, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(clock, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(clock, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(clock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  time = line(clock, figure_font(), 0xFFFFFF);
  half = line(clock, scale_font(16), 0xC8CCD0);
  ip = line(box, scale_font(14), 0x80868C);

  percent = line(box, figure_font(), 0xFFFFFF);
  lv_obj_set_style_pad_top(percent, 2 * gap(), 0);
  bar = lv_bar_create(box);
  lv_obj_set_size(bar, scale_r(180), scale_r(5));
  style_progress(bar);
  lv_obj_set_style_bg_color(bar, lv_color_hex(0x30343A), 0);
  print = line(box, scale_font(16), 0xC8CCD0);
  timer = lv_timer_create([](lv_timer_t *t) {
    static_cast<Screensaver *>(t->user_data)->move();
  }, STEP_MS, this);
  lv_timer_pause(timer);
}

Screensaver::~Screensaver() {
  lv_timer_del(timer);
}

bool Screensaver::shown() const {
  return !lv_obj_has_flag(cover, LV_OBJ_FLAG_HIDDEN);
}

void Screensaver::show(const Info &info) {
  lv_obj_clear_flag(cover, LV_OBJ_FLAG_HIDDEN);
  update(info);
  lv_obj_update_layout(cover);
  lv_obj_set_pos(box, lv_rand(0, std::max(1, lv_obj_get_width(cover) - lv_obj_get_width(box))),
                 lv_rand(0, std::max(1, lv_obj_get_height(cover) - lv_obj_get_height(box))));
  lv_timer_resume(timer);
}

void Screensaver::hide() {
  lv_obj_add_flag(cover, LV_OBJ_FLAG_HIDDEN);
  lv_timer_pause(timer);
}

void Screensaver::set_asleep(bool asleep) {
  if (asleep || !shown()) {
    lv_timer_pause(timer);
  } else {
    lv_timer_resume(timer);
  }
}

void Screensaver::update(const Info &info) {
  say(name, info.name);
  const size_t space = info.time.find(' ');
  say(time, info.time.substr(0, space));
  say(half, space == std::string::npos ? "" : info.time.substr(space + 1));
  say(ip, info.ip);
  say(percent, info.percent < 0 ? "" : fmt::format("{}%", info.percent));
  if (info.percent < 0) {
    lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(bar, info.percent, LV_ANIM_OFF);
  }
  say(print, info.percent < 0 ? "" : info.print);
}

void Screensaver::next_colour() {
  colour = (colour + 1) % (sizeof(COLOURS) / sizeof(COLOURS[0]));
  for (auto *label : {time, percent}) {
    lv_obj_set_style_text_color(label, lv_color_hex(COLOURS[colour]), 0);
  }
  lv_obj_set_style_bg_color(bar, lv_color_hex(COLOURS[colour]), LV_PART_INDICATOR);
  lv_obj_set_style_bg_grad_dir(bar, LV_GRAD_DIR_NONE, LV_PART_INDICATOR);
}

void Screensaver::move() {
  // in its own box what it says can change size from one minute to the next
  const int right = std::max(0, lv_obj_get_width(cover) - lv_obj_get_width(box));
  const int bottom = std::max(0, lv_obj_get_height(cover) - lv_obj_get_height(box));
  const int step = std::max(1, scale_r(1));
  int x = lv_obj_get_x(box) + dx * step;
  int y = lv_obj_get_y(box) + dy * step;
  const bool side = x <= 0 || x >= right;
  const bool end = y <= 0 || y >= bottom;
  if (side) {
    dx = x <= 0 ? 1 : -1;
    x = std::clamp(x, 0, right);
  }
  if (end) {
    dy = y <= 0 ? 1 : -1;
    y = std::clamp(y, 0, bottom);
  }
  lv_obj_set_pos(box, x, y);
  if (side && end) {
    party = PARTY_STEPS;  // what everybody waits for
  }
  if (side || end || (party > 0 && party-- % 4 == 0)) {
    next_colour();
  }
}
