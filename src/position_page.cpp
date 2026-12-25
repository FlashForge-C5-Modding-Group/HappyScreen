#include "position_page.h"
#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "mmu_panel.h"
#include "state.h"
#include "theme.h"

#include <fmt/core.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace Theme;

namespace {

constexpr double CLEAR_Z = 10;   // the nozzle is at least this high before X or Y moves
constexpr double EDGE_MM = 10;   // how far the front and rear spots stay from the end
constexpr double GRID_MM = 50;
constexpr double DOCKS_X = 257;  // a Creator 5's docked heads and purge bucket are beyond
constexpr double SMALLEST = 10;  // the least an allowed area may measure
constexpr double NOISE = 0.01;

int nozzle_size() { return scale_r(14); }

}  // namespace

bool Travel::read(Travel *out) {
  const json &printer = State::get_instance()->get_data("/printer_state"_json_pointer);
  const auto numbers = [&printer](const json::json_pointer &where, std::array<double, 3> *to) {
    if (!printer.contains(where)) {
      return false;
    }
    const json &values = printer.at(where);
    if (!values.is_array() || values.size() < 3) {
      return false;
    }
    for (int i = 0; i < 3; i++) {
      if (!values[i].is_number()) {
        return false;
      }
      (*to)[i] = values[i].get<double>();
    }
    return true;
  };
  std::array<double, 3> machine;
  if (!numbers("/gcode_move/gcode_position"_json_pointer, &out->at) ||
      !numbers("/toolhead/position"_json_pointer, &machine) ||
      !numbers("/toolhead/axis_minimum"_json_pointer, &out->low) ||
      !numbers("/toolhead/axis_maximum"_json_pointer, &out->high)) {
    return false;
  }
  const std::string homed = printer["toolhead"].value("homed_axes", "");
  for (int i = 0; i < 3; i++) {
    out->homed[i] = homed.find("xyz"[i]) != std::string::npos;
    // to a tenth, inwards
    const double offset = machine[i] - out->at[i];
    out->low[i] = std::ceil((out->low[i] - offset) * 10 - 1e-6) / 10;
    out->high[i] = std::floor((out->high[i] - offset) * 10 + 1e-6) / 10;
  }
  out->low[2] = std::max(out->low[2], 0.0);  // below that is the bed
  double docks = out->high[0];
  const auto toolchanger = printer.find("creator5_toolchanger");
  if (toolchanger != printer.end() && toolchanger->is_object()) {
    const auto reported = toolchanger->find("prep_approach_x");
    docks = reported != toolchanger->end() && reported->is_number() ? reported->get<double>() : DOCKS_X;
  }
  out->allow(Config::get_instance()->get<std::string>("/ui/move_area", ""), docks);
  return true;
}

void Travel::allow(const std::string &setting, double docks) {
  from = {low[0], low[1]};
  to = {docks > low[0] ? std::min(high[0], docks) : high[0], high[1]};
  double edge[4];
  char rest;
  if (std::sscanf(setting.c_str(), " %lf , %lf , %lf , %lf %c", &edge[0], &edge[1], &edge[2], &edge[3], &rest) != 4 ||
      !(edge[0] < edge[1] && edge[2] < edge[3])) {  // false too for what is no number at all
    return;
  }
  const std::array<double, 2> least = {std::max(low[0], edge[0]), std::max(low[1], edge[2])};
  const std::array<double, 2> most = {std::min(high[0], edge[1]), std::min(high[1], edge[3])};
  if (least[0] < most[0] && least[1] < most[1]) {
    from = least;
    to = most;
  }
}

std::string Travel::text() const {
  return fmt::format("X {:.1f}\nY {:.1f}\nZ {:.1f}", at[0], at[1], at[2]);
}

double Travel::clamp(int axis, double value) const {
  return axis == 2 ? std::max(low[2], std::min(value, high[2])) : std::max(from[axis], std::min(value, to[axis]));
}

bool Travel::allows(double x, double y) const {
  return x == clamp(0, x) && y == clamp(1, y);
}

bool Travel::outside(int axis) const {
  return homed[axis] && std::fabs(at[axis] - clamp(axis, at[axis])) > NOISE;
}

double Travel::step(int axis, double by) const {
  if (axis == 0 ? !outside(0) && outside(1) : outside(0)) {
    return at[axis];
  }
  const double end = by > 0 ? std::min(at[axis] + by, to[axis]) : std::max(at[axis] + by, from[axis]);
  return (end - at[axis]) * by > NOISE * std::fabs(by) ? end : at[axis];
}

std::string Travel::to_xy(double x, double y) const {
  std::string moves;
  if (at[2] < CLEAR_Z) {
    moves += fmt::format("G1 Z{:g} F600\n", clamp(2, CLEAR_Z));
  }
  for (int axis = 0; axis < 2; axis++) {
    if (outside(axis)) {
      moves += fmt::format("G1 {}{:g} F7800\n", "XY"[axis], clamp(axis, at[axis]));
    }
  }
  return fmt::format("SAVE_GCODE_STATE NAME=_screen_move\nG90\n{}G1 X{:g} Y{:g} F7800\nRESTORE_GCODE_STATE NAME=_screen_move",
                     moves, clamp(0, x), clamp(1, y));
}

PositionPage::~PositionPage() {
  close();
}

void PositionPage::open(int thick, const Travel &now) {
  close();
  navigation = thick;
  travel = now;
  refused = false;
  page = create_screen(NULL);
  clear_of_navigation(page, navigation);
  header = std::make_unique<ButtonContainer>(page, Icons::BACK, "", [](lv_event_t *e) {
    // the header is what was tapped: let its event finish first
    lv_async_call([](void *p) { static_cast<PositionPage *>(p)->close(); }, lv_event_get_user_data(e));
  }, this);
  header->use_header("Move to position");
  auto *body = create_row(page);
  style_subpage(page, body);
  const bool upright = tall();
  lv_obj_set_flex_flow(body, upright ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_update_layout(page);

  map = lv_obj_create(body);
  lv_obj_add_style(map, &styles().row_card, 0);
  lv_obj_set_style_bg_grad_dir(map, LV_GRAD_DIR_NONE, 0);
  lv_obj_set_style_bg_color(map, col(SURFACE), 0);
  lv_obj_set_style_pad_all(map, 0, 0);
  lv_obj_set_style_border_width(map, 0, 0);
  lv_obj_clear_flag(map, LV_OBJ_FLAG_SCROLLABLE);
  const int size = upright ? lv_obj_get_content_width(body) : lv_obj_get_content_height(body);
  lv_obj_set_size(map, size, size);
  lv_obj_add_event_cb(map, [](lv_event_t *e) {
    static_cast<PositionPage *>(lv_event_get_user_data(e))->draw_bed(e);
  }, LV_EVENT_DRAW_MAIN_END, this);
  lv_obj_add_event_cb(map, [](lv_event_t *e) {
    static_cast<PositionPage *>(lv_event_get_user_data(e))->tapped();
  }, LV_EVENT_CLICKED, this);
  nozzle = lv_obj_create(map);
  lv_obj_set_size(nozzle, nozzle_size(), nozzle_size());
  lv_obj_set_style_radius(nozzle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(nozzle, theme_primary(), 0);
  lv_obj_set_style_bg_opa(nozzle, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(nozzle, scale_r(2), 0);
  lv_obj_set_style_border_color(nozzle, col(TEXT), 0);
  lv_obj_clear_flag(nozzle, LV_OBJ_FLAG_CLICKABLE);

  // beside it, or in two rows under it
  auto *side = create_row(body);
  lv_obj_set_size(side, upright ? LV_PCT(100) : 0, upright ? 0 : LV_PCT(100));
  lv_obj_set_flex_grow(side, 1);
  lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
  auto *top = create_row(side);
  lv_obj_set_size(top, LV_PCT(100), 0);
  lv_obj_set_flex_grow(top, upright ? 1 : 4);
  lv_obj_set_flex_flow(top, upright ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
  auto *card = lv_obj_create(top);
  lv_obj_add_style(card, &styles().row_card, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_ver(card, 0, 0);
  lv_obj_set_size(card, upright ? 0 : LV_PCT(100), upright ? LV_PCT(100) : 0);
  lv_obj_set_flex_grow(card, 1);
  coordinates = lv_label_create(card);
  lv_label_set_text(coordinates, "");
  lv_obj_set_style_text_font(coordinates, scale_font(upright ? 14 : 18), 0);
  lv_obj_set_style_text_line_space(coordinates, upright ? 0 : gap(), 0);
  lv_obj_center(coordinates);
  auto *area = create_text_btn(top, "Move area", [](lv_event_t *e) {
    static_cast<PositionPage *>(lv_event_get_user_data(e))->open_area();
  }, this);
  lv_obj_set_size(area, upright ? LV_PCT(45) : LV_PCT(100), upright ? LV_PCT(100) : touch_h());

  auto *spots = create_row(side);
  lv_obj_set_size(spots, LV_PCT(100), 0);
  lv_obj_set_flex_grow(spots, 1);
  lv_obj_set_flex_flow(spots, LV_FLEX_FLOW_ROW);
  const auto spot = [this, spots](const char *text, lv_event_cb_t cb) {
    auto *button = create_text_btn(spots, text, cb, this);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  };
  static const auto middle = [](lv_event_t *e, double (*y)(const Travel &)) {
    auto *self = static_cast<PositionPage *>(lv_event_get_user_data(e));
    const Travel &t = self->travel;
    self->go((t.from[0] + t.to[0]) / 2, t.clamp(1, y(t)));
  };
  spot("Front", [](lv_event_t *e) { middle(e, [](const Travel &t) { return t.from[1] + EDGE_MM; }); });
  spot("Center", [](lv_event_t *e) { middle(e, [](const Travel &t) { return (t.from[1] + t.to[1]) / 2; }); });
  spot("Rear", [](lv_event_t *e) { middle(e, [](const Travel &t) { return t.to[1] - EDGE_MM; }); });

  lv_obj_update_layout(page);
  update(now);
}

void PositionPage::close() {
  close_area();
  header.reset();
  if (page != nullptr) {
    lv_obj_del(page);
    page = nullptr;
  }
}

void PositionPage::update(const Travel &now) {
  if (page == nullptr) {
    return;
  }
  const bool other_map = now.low != travel.low || now.high != travel.high || now.from != travel.from || now.to != travel.to;
  travel = now;
  if (other_map) {
    lv_obj_invalidate(map);
    show_area();
  }
  set_label_if_changed(coordinates, travel.text().c_str());
  const View v = view();
  const auto along = [this](int axis) {
    return std::max(travel.low[axis], std::min(travel.at[axis], travel.high[axis])) - travel.low[axis];
  };
  lv_obj_set_pos(nozzle, std::lround(v.x + along(0) * v.scale) - nozzle_size() / 2,
                 std::lround(v.y - along(1) * v.scale) - nozzle_size() / 2);
}

PositionPage::View PositionPage::view() const {
  const double width = travel.high[0] - travel.low[0], depth = travel.high[1] - travel.low[1];
  const double size = lv_obj_get_width(map);
  const double scale = (size - 2 * scale_r(12)) / std::max({width, depth, 1.0});
  return {(size - width * scale) / 2, (size + depth * scale) / 2, scale};
}

void PositionPage::draw_bed(lv_event_t *e) {
  auto *ctx = lv_event_get_draw_ctx(e);
  const View v = view();
  const auto x_px = [&](double x) {
    return static_cast<lv_coord_t>(map->coords.x1 + std::lround(v.x + (x - travel.low[0]) * v.scale));
  };
  const auto y_px = [&](double y) {
    return static_cast<lv_coord_t>(map->coords.y1 + std::lround(v.y - (y - travel.low[1]) * v.scale));
  };
  const lv_area_t bed = {x_px(travel.low[0]), y_px(travel.high[1]), x_px(travel.high[0]), y_px(travel.low[1])};
  const lv_area_t allowed = {x_px(travel.from[0]), y_px(travel.to[1]), x_px(travel.to[0]), y_px(travel.from[1])};
  lv_draw_line_dsc_t line;
  lv_draw_line_dsc_init(&line);
  line.color = col(BORDER);
  line.width = 1;
  for (double x = std::ceil(travel.low[0] / GRID_MM + 0.1) * GRID_MM; x < travel.high[0]; x += GRID_MM) {
    const lv_point_t from = {x_px(x), bed.y1}, to = {x_px(x), bed.y2};
    lv_draw_line(ctx, &line, &from, &to);
  }
  for (double y = std::ceil(travel.low[1] / GRID_MM + 0.1) * GRID_MM; y < travel.high[1]; y += GRID_MM) {
    const lv_point_t from = {bed.x1, y_px(y)}, to = {bed.x2, y_px(y)};
    lv_draw_line(ctx, &line, &from, &to);
  }
  lv_draw_rect_dsc_t box;
  lv_draw_rect_dsc_init(&box);
  box.bg_color = col(DANGER);
  box.bg_opa = LV_OPA_40;
  // the no-go part: left, right, then behind and before what is between
  for (const lv_area_t &shade : {lv_area_t{bed.x1, bed.y1, allowed.x1, bed.y2}, lv_area_t{allowed.x2, bed.y1, bed.x2, bed.y2},
                                 lv_area_t{allowed.x1, bed.y1, allowed.x2, allowed.y1},
                                 lv_area_t{allowed.x1, allowed.y2, allowed.x2, bed.y2}}) {
    if (shade.x2 > shade.x1 && shade.y2 > shade.y1) {
      lv_draw_rect(ctx, &box, &shade);
    }
  }
  box.bg_opa = LV_OPA_TRANSP;
  box.border_color = col(BORDER_DIM);
  box.border_width = 2;
  box.radius = radius_sm();
  lv_draw_rect(ctx, &box, &bed);

  const lv_font_t *font = scale_font(12);
  lv_area_t text = {bed.x1, static_cast<lv_coord_t>(bed.y1 + gap()), bed.x2, bed.y2};
  draw_text(ctx, text, refused ? I18n::tr("No-go area") : I18n::tr("Tap to move there"), font,
            refused ? col(WARNING) : col(TEXT_DIM), LV_TEXT_ALIGN_CENTER);
  text.y1 = bed.y2 - gap() - lv_font_get_line_height(font);
  draw_text(ctx, text, I18n::tr("Front"), font, col(TEXT_DIM), LV_TEXT_ALIGN_CENTER);
}

void PositionPage::tapped() {
  lv_point_t point;
  lv_indev_get_point(lv_indev_get_act(), &point);
  const View v = view();
  // beside the bed is its edge
  const double x = std::max(travel.low[0], std::min(std::round(travel.low[0] + (point.x - map->coords.x1 - v.x) / v.scale),
                                                    travel.high[0]));
  const double y = std::max(travel.low[1], std::min(std::round(travel.low[1] + (v.y - (point.y - map->coords.y1)) / v.scale),
                                                    travel.high[1]));
  go(x, y);
}

void PositionPage::go(double x, double y) {
  const bool allowed = travel.allows(x, y);
  if (refused == allowed) {
    refused = !allowed;
    lv_obj_invalidate(map);
  }
  if (allowed) {
    ws.gcode_script(travel.to_xy(x, y));
  }
}

// At the left, or the top, with the keypad beside it. The navigation, and Stop
// with it, stays in reach.
void PositionPage::open_area() {
  auto *box = create_popout(&sheet, [](lv_event_t *e) {
    if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
      lv_async_call([](void *p) { static_cast<PositionPage *>(p)->close_area(); }, lv_event_get_user_data(e));
    }
  }, this);
  clear_of_navigation(sheet, navigation);
  const bool upright = tall();
  lv_obj_set_width(box, upright ? LV_PCT(96) : LV_PCT(48));
  lv_obj_align(box, upright ? LV_ALIGN_TOP_MID : LV_ALIGN_LEFT_MID, upright ? 0 : gap(), upright ? gap() : 0);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  auto *title = lv_label_create(box);
  lv_label_set_text(title, "Moves by hand (mm)");
  lv_obj_set_width(title, LV_PCT(100));
  fit_text(title);
  const auto row = [box] {
    auto *row = create_row(box);
    lv_obj_set_size(row, LV_PCT(100), touch_h());
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
  };
  const auto button = [this](lv_obj_t *row, const char *text, lv_event_cb_t cb) {
    auto *button = create_text_btn(row, text, cb, this);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
    return button;
  };
  for (int axis = 0; axis < 2; axis++) {
    auto *line = row();
    auto *name = lv_label_create(line);
    lv_label_set_text(name, axis == 0 ? "X" : "Y");
    lv_obj_set_width(name, scale_w(14));
    for (int i = 2 * axis; i < 2 * axis + 2; i++) {
      if (i % 2 == 1) {
        lv_label_set_text(lv_label_create(line), "-");
      }
      edges[i] = button(line, "", [](lv_event_t *e) {
        auto *self = static_cast<PositionPage *>(lv_event_get_user_data(e));
        self->ask(std::find(self->edges.begin(), self->edges.end(), lv_event_get_current_target(e)) - self->edges.begin());
      });
      paint(edges[i], theme_primary(), LV_STATE_CHECKED);  // while the keypad is open for it
    }
  }
  auto *line = row();
  button(line, "Reset", [](lv_event_t *e) {
    auto *self = static_cast<PositionPage *>(lv_event_get_user_data(e));
    self->numpad->background();
    Config::get_instance()->set_ui("move_area", "");
    self->area_changed();
  });
  auto *done = button(line, "Done", [](lv_event_t *e) {
    lv_async_call([](void *p) { static_cast<PositionPage *>(p)->close_area(); }, lv_event_get_user_data(e));
  });
  paint(done, theme_primary());
  numpad = std::make_unique<Numpad>(sheet);
  lv_obj_update_layout(sheet);
  numpad->cover_from(lv_obj_get_width(sheet) / 2 + gap());
  show_area();
  show_popout(sheet);
}

void PositionPage::close_area() {
  if (sheet != nullptr) {
    numpad.reset();
    lv_obj_del(sheet);
    sheet = nullptr;
  }
}

void PositionPage::show_area() {
  for (int i = 0; sheet != nullptr && i < 4; i++) {
    set_btn_label(edges[i], fmt::format("{:g}", edge(i)).c_str());
  }
}

void PositionPage::ask(int index) {
  const int axis = index / 2;
  const bool most = index % 2 == 1;
  const double least_value = most ? travel.from[axis] + SMALLEST : travel.low[axis];
  const double most_value = most ? travel.high[axis] : travel.to[axis] - SMALLEST;
  numpad->set_callback([this, index, least_value, most_value](double value) {
    double now[4];
    for (int i = 0; i < 4; i++) {
      now[i] = edge(i);
    }
    // the keypad lets every 0 through
    now[index] = std::max(least_value, std::min(value, most_value));
    Config::get_instance()->set_ui("move_area", fmt::format("{:g},{:g},{:g},{:g}", now[0], now[1], now[2], now[3]));
    area_changed();
  }, least_value, most_value);
  numpad->set_highlight_target(edges[index]);
  numpad->foreground_reset();
}
