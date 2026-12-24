#include "exclude_object_panel.h"

#include "icons.h"
#include "logger.h"
#include "simple_dialog.h"
#include "state.h"
#include "theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

using namespace Theme;

static const double MAX_ZOOM = 8;
static const double OPENING_ZOOM = 3;  // so one small object does not fill the plate
static const double GRID_MM = 20;

static int marker_size() { return scale_r(20); }

static lv_color_t object_colour(bool excluded, bool printing) {
  return excluded ? col(DANGER) : printing ? col(SUCCESS) : theme_primary();
}

// "Small cube" of the slicer's "small_cube.stl_id_0_copy_1", which Klipper has in
// capitals, some with the dot replaced
static std::string model_name(const std::string &name) {
  std::string lower = name;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  size_t end = lower.rfind("_id_");
  if (end == std::string::npos || lower.find("_copy_", end) == std::string::npos) {
    end = lower.size();
  }
  for (const char *extension : {"stl", "3mf", "step", "stp", "obj"}) {
    const size_t length = std::strlen(extension);
    if (end > length + 1 && lower.compare(end - length, length, extension) == 0 &&
        (lower[end - length - 1] == '.' || lower[end - length - 1] == '_')) {
      end -= length + 1;
      break;
    }
  }
  std::string label = name.substr(0, end);
  // only where the capitals are Klipper's
  if (std::none_of(label.begin(), label.end(), [](unsigned char c) { return std::islower(c); })) {
    label = lower.substr(0, end);
    label[0] = std::toupper(static_cast<unsigned char>(label[0]));
  }
  std::replace(label.begin(), label.end(), '_', ' ');
  return label;
}

ExcludeObjectPanel::ExcludeObjectPanel(KWebSocketClient &websocket_client, std::mutex &l)
  : NotifyConsumer(l)
  , ws(websocket_client)
  , panel_cont(create_screen(NULL))
  , back_btn(panel_cont, Icons::BACK, "Objects", &ExcludeObjectPanel::on_back, this)
  , body(create_row(panel_cont))
  , plate(lv_obj_create(body))
  , zoom_out_btn(create_text_btn(plate, LV_SYMBOL_MINUS, &ExcludeObjectPanel::on_zoom, this))
  , zoom_in_btn(create_text_btn(plate, LV_SYMBOL_PLUS, &ExcludeObjectPanel::on_zoom, this))
  , side(create_row(body))
  , list(lv_table_create(side))
  , exclude_btn(create_text_btn(side, "Exclude", &ExcludeObjectPanel::on_exclude, this))
  , empty_label(lv_label_create(body))
{
  close_page(panel_cont);
  back_btn.use_header("Objects");
  style_subpage(panel_cont, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  // as tall as the page, and square like the bed
  const int size = lv_disp_get_physical_ver_res(NULL) - scale_r(34) - 2 * gap();
  lv_obj_add_style(plate, &styles().row_card, 0);
  lv_obj_set_style_bg_grad_dir(plate, LV_GRAD_DIR_NONE, 0);
  lv_obj_set_style_bg_color(plate, col(SURFACE), 0);
  lv_obj_set_size(plate, size, size);
  lv_obj_clear_flag(plate, LV_OBJ_FLAG_SCROLLABLE);
  for (const lv_event_code_t code : {LV_EVENT_DRAW_MAIN_END, LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED,
                                     LV_EVENT_LONG_PRESSED}) {
    lv_obj_add_event_cb(plate, &ExcludeObjectPanel::on_plate, code, this);
  }
  const int button = scale_r(32);
  lv_obj_set_size(zoom_in_btn, button, button);
  lv_obj_set_size(zoom_out_btn, button, button);
  lv_obj_align(zoom_in_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_align(zoom_out_btn, LV_ALIGN_BOTTOM_RIGHT, -button - gap(), 0);

  lv_obj_set_size(side, 0, LV_PCT(100));
  lv_obj_set_flex_grow(side, 1);
  lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_height(list, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_table_set_col_cnt(list, 1);
  const lv_font_t *font = lv_obj_get_style_text_font(list, LV_PART_ITEMS);
  lv_obj_set_style_pad_ver(list, (scale_r(35) - lv_font_get_line_height(font)) / 2, LV_PART_ITEMS);
  manage_scroll(list);
  for (const lv_event_code_t code : {LV_EVENT_VALUE_CHANGED, LV_EVENT_DRAW_PART_BEGIN, LV_EVENT_DRAW_PART_END}) {
    lv_obj_add_event_cb(list, &ExcludeObjectPanel::on_list, code, this);
  }
  lv_obj_add_event_cb(list, [](lv_event_t *e) {
    lv_table_set_col_width(lv_event_get_target(e), 0, lv_obj_get_content_width(lv_event_get_target(e)));
  }, LV_EVENT_SIZE_CHANGED, nullptr);
  lv_obj_set_size(exclude_btn, LV_PCT(100), scale_r(46));
  lv_obj_set_style_text_font(lv_obj_get_child(exclude_btn, 0), scale_font(14), 0);

  lv_label_set_text(empty_label, "No excludable objects.\n\nThe gcode must be sliced\nwith object labels.");
  lv_obj_set_style_text_align(empty_label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(empty_label, scale_font(14), 0);

  ws.register_notify_update(this);
}

ExcludeObjectPanel::~ExcludeObjectPanel() {
  ws.unregister_notify_update(this);
  lv_obj_del(panel_cont);
}

void ExcludeObjectPanel::foreground() {
  is_foreground = true;
  selected_name.clear();
  load_bed_bounds();
  load_objects();
  fit_view();
  lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
  open_page(panel_cont);
}

// caller holds lv_lock
void ExcludeObjectPanel::close() {
  is_foreground = false;
  close_page(panel_cont);
}

void ExcludeObjectPanel::consume(json &j) {
  const auto state = j["/params/0/print_stats/state"_json_pointer];
  const bool over = state.is_string() && state != "printing" && state != "paused";
  if (!is_foreground || (!over && j["/params/0/exclude_object"_json_pointer].is_null())) {
    return;
  }
  std::lock_guard<std::mutex> lock(lv_lock);
  if (!over) {
    load_objects();
    return;
  }
  if (confirm_mbox != nullptr) {
    simple_dialog_close(confirm_mbox);
    confirm_mbox = nullptr;
  }
  close();
}

void ExcludeObjectPanel::load_bed_bounds() {
  const auto limit = [](const char *axis) {
    const json &value = State::get_instance()->get_data(
        json::json_pointer(fmt::format("/printer_state/configfile/settings/{}/position_max", axis)));
    return value.is_number() ? value.template get<double>() : 0.0;
  };
  const double x = limit("stepper_x");
  const double y = limit("stepper_y");
  bed_high = x > 1 && y > 1 ? Point{x, y} : Point{220, 220};
}

void ExcludeObjectPanel::load_objects() {
  State *s = State::get_instance();
  const json defined = s->get_data("/printer_state/exclude_object/objects"_json_pointer);
  const json excluded = s->get_data("/printer_state/exclude_object/excluded_objects"_json_pointer);
  const json current = s->get_data("/printer_state/exclude_object/current_object"_json_pointer);

  objects.clear();
  for (const json &item : defined.is_array() ? defined : json::array()) {
    if (!item.contains("name") || !item["name"].is_string()) {
      continue;
    }
    Object object;
    object.name = item["name"].template get<std::string>();
    object.label = model_name(object.name);
    object.excluded = excluded.is_array() && std::find(excluded.begin(), excluded.end(), object.name) != excluded.end();
    object.printing = !object.excluded && current == object.name;
    if (item.contains("polygon") && item["polygon"].is_array()) {
      for (const json &p : item["polygon"]) {
        if (p.is_array() && p.size() >= 2) {
          object.outline.push_back({p[0].template get<double>(), p[1].template get<double>()});
        }
      }
    }
    if (object.outline.size() < 3 && item.contains("center") && item["center"].is_array() && item["center"].size() >= 2) {
      const double x = item["center"][0].template get<double>();
      const double y = item["center"][1].template get<double>();
      object.outline = {{x - 5, y - 5}, {x + 5, y - 5}, {x + 5, y + 5}, {x - 5, y + 5}};
    }
    if (object.outline.size() < 3) {
      continue;
    }
    object.low = object.high = object.outline[0];
    for (const Point &p : object.outline) {
      object.low = {std::min(object.low.x, p.x), std::min(object.low.y, p.y)};
      object.high = {std::max(object.high.x, p.x), std::max(object.high.y, p.y)};
    }
    objects.push_back(std::move(object));
  }

  const auto show = [](lv_obj_t *obj, bool shown) {
    if (shown) {
      lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
  };
  show(plate, !objects.empty());
  show(side, !objects.empty());
  show(empty_label, objects.empty());
  if (!objects.empty()) {
    set_drawn_rows(list, objects.size());
    lv_obj_update_layout(list);
    refresh_scroll(list);
  }
  update_buttons();
}

// the objects, with room round them
void ExcludeObjectPanel::fit_view() {
  zoom = 1;
  view = {(bed_low.x + bed_high.x) / 2, (bed_low.y + bed_high.y) / 2};
  if (!objects.empty()) {
    Point low = objects[0].low, high = objects[0].high;
    for (const Object &o : objects) {
      low = {std::min(low.x, o.low.x), std::min(low.y, o.low.y)};
      high = {std::max(high.x, o.high.x), std::max(high.y, o.high.y)};
    }
    const double bed = std::max(bed_high.x - bed_low.x, bed_high.y - bed_low.y);
    const double needed = 1.35 * std::max({high.x - low.x, high.y - low.y, 1.0});
    if (needed < bed) {
      zoom = std::min(bed / needed, OPENING_ZOOM);
      view = {(low.x + high.x) / 2, (low.y + high.y) / 2};
    }
  }
  update_buttons();
}

// keep the middle on the bed, so a drag can never lose it off screen
void ExcludeObjectPanel::clamp_view() {
  view = {std::clamp(view.x, bed_low.x, bed_high.x), std::clamp(view.y, bed_low.y, bed_high.y)};
}

void ExcludeObjectPanel::set_zoom(double z) {
  zoom = std::clamp(z, 1.0, MAX_ZOOM);
  if (zoom == 1) {
    view = {(bed_low.x + bed_high.x) / 2, (bed_low.y + bed_high.y) / 2};
  }
  update_buttons();
}

// what the selection and the zoom allow, and the drawings they change
void ExcludeObjectPanel::update_buttons() {
  const auto enable = [](lv_obj_t *button, bool enabled) {
    if (enabled) {
      lv_obj_clear_state(button, LV_STATE_DISABLED);
    } else {
      lv_obj_add_state(button, LV_STATE_DISABLED);
    }
  };
  enable(zoom_out_btn, zoom > 1);
  enable(zoom_in_btn, zoom < MAX_ZOOM);
  const Object *object = selected();
  set_action_btn(exclude_btn, object != nullptr && !object->excluded, col(DANGER));
  lv_obj_invalidate(plate);
  lv_obj_invalidate(list);
}

const ExcludeObjectPanel::Object *ExcludeObjectPanel::selected() const {
  const auto found = std::find_if(objects.begin(), objects.end(),
                                  [this](const Object &o) { return o.name == selected_name; });
  return found == objects.end() ? nullptr : &*found;
}

void ExcludeObjectPanel::select(const std::string &name) {
  selected_name = name;
  update_buttons();
}

// at zoom 1 the whole bed fits
double ExcludeObjectPanel::px_per_mm() const {
  return (lv_obj_get_width(plate) - 4 * gap()) / std::max(bed_high.x - bed_low.x, bed_high.y - bed_low.y) * zoom;
}

lv_point_t ExcludeObjectPanel::to_px(const Point &p) const {
  const double scale = px_per_mm();
  const lv_area_t &area = plate->coords;
  return {(lv_coord_t)std::lround((area.x1 + area.x2) / 2.0 + (p.x - view.x) * scale),
          (lv_coord_t)std::lround((area.y1 + area.y2) / 2.0 - (p.y - view.y) * scale)};
}

// The x where each row of the polygon starts and stops being inside it.
static void crossings(const std::vector<lv_point_t> &outline, lv_coord_t y, std::vector<lv_coord_t> *out) {
  out->clear();
  for (size_t i = 0, j = outline.size() - 1; i < outline.size(); j = i++) {
    const lv_point_t &a = outline[i], &b = outline[j];
    if ((a.y > y) != (b.y > y)) {
      out->push_back(a.x + (lv_coord_t)((int32_t)(y - a.y) * (b.x - a.x) / (b.y - a.y)));
    }
  }
  std::sort(out->begin(), out->end());
}

// LVGL's own polygons have to be convex; an L or a ring is not.
static void fill_polygon(lv_draw_ctx_t *ctx, const std::vector<lv_point_t> &outline, lv_color_t colour, lv_opa_t opa) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.bg_color = colour;
  dsc.bg_opa = opa;
  const auto by_y = [](const lv_point_t &a, const lv_point_t &b) { return a.y < b.y; };
  const auto ends = std::minmax_element(outline.begin(), outline.end(), by_y);
  std::vector<lv_coord_t> row;
  for (lv_coord_t y = std::max(ends.first->y, ctx->clip_area->y1); y <= std::min(ends.second->y, ctx->clip_area->y2); y++) {
    crossings(outline, y, &row);
    for (size_t i = 0; i + 1 < row.size(); i += 2) {
      const lv_area_t span = {row[i], y, row[i + 1], y};
      lv_draw_rect(ctx, &dsc, &span);
    }
  }
}

void ExcludeObjectPanel::draw_plate(lv_event_t *e) {
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  // off the card's rounded corners
  lv_area_t inside = plate->coords;
  lv_area_increase(&inside, -radius_md() / 3, -radius_md() / 3);
  lv_area_t clip;
  if (!_lv_area_intersect(&clip, ctx->clip_area, &inside)) {
    return;
  }
  const lv_area_t *before = ctx->clip_area;
  ctx->clip_area = &clip;

  lv_draw_line_dsc_t line;
  lv_draw_line_dsc_init(&line);
  line.color = col(BORDER);
  line.width = 1;
  const auto draw = [&](const Point &a, const Point &b) {
    const lv_point_t from = to_px(a), to = to_px(b);
    lv_draw_line(ctx, &line, &from, &to);
  };
  for (double x = bed_low.x + GRID_MM; x < bed_high.x; x += GRID_MM) {
    draw({x, bed_low.y}, {x, bed_high.y});
  }
  for (double y = bed_low.y + GRID_MM; y < bed_high.y; y += GRID_MM) {
    draw({bed_low.x, y}, {bed_high.x, y});
  }
  const lv_point_t top_left = to_px({bed_low.x, bed_high.y}), bottom_right = to_px({bed_high.x, bed_low.y});
  lv_draw_rect_dsc_t box;
  lv_draw_rect_dsc_init(&box);
  box.bg_opa = LV_OPA_TRANSP;
  box.border_color = col(BORDER_DIM);
  box.border_width = 2;
  box.radius = radius_sm();
  const lv_area_t bed = {top_left.x, top_left.y, bottom_right.x, bottom_right.y};
  lv_draw_rect(ctx, &box, &bed);

  std::vector<lv_point_t> outline;
  for (const Object &object : objects) {
    const lv_color_t colour = object_colour(object.excluded, object.printing);
    const bool chosen = object.name == selected_name;
    outline.clear();
    for (const Point &p : object.outline) {
      outline.push_back(to_px(p));
    }
    fill_polygon(ctx, outline, colour, object.excluded ? LV_OPA_10 : chosen ? LV_OPA_70 : LV_OPA_40);
    line.color = chosen ? col(TEXT) : colour;
    line.width = chosen ? scale_r(2) : scale_r(1);
    line.opa = object.excluded && !chosen ? LV_OPA_60 : LV_OPA_COVER;
    line.round_start = line.round_end = 1;
    for (size_t i = 0; i < outline.size(); i++) {
      lv_draw_line(ctx, &line, &outline[i], &outline[(i + 1) % outline.size()]);
    }
  }
  // the numbers over all of them
  const int size = marker_size();
  const lv_font_t *font = scale_font(12);
  for (size_t i = 0; i < objects.size(); i++) {
    const Object &object = objects[i];
    const lv_point_t middle = to_px({(object.low.x + object.high.x) / 2, (object.low.y + object.high.y) / 2});
    const lv_coord_t x = middle.x - size / 2, y = middle.y - size / 2;
    const double across = std::min(object.high.x - object.low.x, object.high.y - object.low.y) * px_per_mm();
    if (object.name == selected_name && across < size + scale_r(8)) {
      // a small object is all number: its outline would not show
      box.border_color = col(TEXT);
      box.border_width = scale_r(2);
      box.radius = LV_RADIUS_CIRCLE;
      lv_area_t ring = {x, y, (lv_coord_t)(x + size - 1), (lv_coord_t)(y + size - 1)};
      lv_area_increase(&ring, scale_r(3), scale_r(3));
      lv_draw_rect(ctx, &box, &ring);
    }
    draw_marker(ctx, x, y, size, std::to_string(i + 1), font, object_colour(object.excluded, object.printing),
                object.excluded);
  }
  ctx->clip_area = before;
}

void ExcludeObjectPanel::draw_row(lv_event_t *e) {
  lv_obj_draw_part_dsc_t *part = lv_event_get_draw_part_dsc(e);
  if (part->part != LV_PART_ITEMS || part->id >= objects.size()) {
    return;
  }
  const Object &object = objects[part->id];
  if (lv_event_get_code(e) == LV_EVENT_DRAW_PART_BEGIN) {
    if (object.name == selected_name) {
      part->rect_dsc->bg_color = lv_color_mix(theme_primary(), col(SURFACE), LV_OPA_40);
    }
    return;
  }
  const lv_area_t &row = *part->draw_area;
  const lv_coord_t middle = (row.y1 + row.y2) / 2;
  const int size = marker_size();
  const lv_color_t colour = object_colour(object.excluded, object.printing);
  draw_marker(part->draw_ctx, row.x1 + gap(), middle - size / 2, size, std::to_string(part->id + 1), scale_font(12),
              colour, object.excluded);

  const lv_font_t *big = scale_font(14);
  const lv_font_t *small = scale_font(10);
  const char *note = object.excluded ? "Excluded" : object.printing ? "Printing now" : nullptr;
  const int height = lv_font_get_line_height(big) + (note == nullptr ? 0 : lv_font_get_line_height(small));
  lv_area_t line = {(lv_coord_t)(row.x1 + 2 * gap() + size), (lv_coord_t)(middle - height / 2),
                    (lv_coord_t)(row.x2 - gap()), row.y2};
  draw_text(part->draw_ctx, line, object.label, big, col(object.excluded ? TEXT_DIM : TEXT));
  if (note != nullptr) {
    line.y1 += lv_font_get_line_height(big);
    draw_text(part->draw_ctx, line, I18n::tr(note), small, object.name == selected_name ? col(TEXT) : colour);
  }
}

// the smallest under the finger; its number counts too, as a ring has nothing
// in its middle
const ExcludeObjectPanel::Object *ExcludeObjectPanel::hit_test(const lv_point_t &point) const {
  const Object *hit = nullptr;
  double smallest = 0;
  std::vector<lv_point_t> outline;
  std::vector<lv_coord_t> row;
  for (const Object &object : objects) {
    outline.clear();
    for (const Point &p : object.outline) {
      outline.push_back(to_px(p));
    }
    crossings(outline, point.y, &row);
    const bool in_outline = std::count_if(row.begin(), row.end(), [&](lv_coord_t x) { return x <= point.x; }) % 2 == 1;
    const lv_point_t middle = to_px({(object.low.x + object.high.x) / 2, (object.low.y + object.high.y) / 2});
    const int reach = marker_size() * 3 / 4;
    const bool on_number = std::abs(point.x - middle.x) <= reach && std::abs(point.y - middle.y) <= reach;
    const double area = (object.high.x - object.low.x) * (object.high.y - object.low.y);
    if ((in_outline || on_number) && (hit == nullptr || area < smallest)) {
      hit = &object;
      smallest = area;
    }
  }
  return hit;
}

void ExcludeObjectPanel::touch(lv_event_t *e) {
  lv_indev_t *indev = lv_indev_get_act();
  if (indev == NULL || confirm_mbox != nullptr) {
    return;
  }
  lv_point_t point;
  lv_indev_get_point(indev, &point);
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    dragged = false;
    held = false;
    press_point = point;
    press_view = view;
  } else if (code == LV_EVENT_PRESSING) {
    const int dx = point.x - press_point.x;
    const int dy = point.y - press_point.y;
    dragged = dragged || (zoom > 1 && (std::abs(dx) > scale_r(8) || std::abs(dy) > scale_r(8)));
    if (dragged) {
      view = {press_view.x - dx / px_per_mm(), press_view.y + dy / px_per_mm()};
      clamp_view();
      lv_obj_invalidate(plate);
    }
  } else if (!dragged && !held) {
    // a tap, or a hold, whose release is not a tap as well
    held = code == LV_EVENT_LONG_PRESSED;
    const Object *hit = hit_test(press_point);
    select(hit == nullptr ? "" : hit->name);
    if (hit != nullptr) {
      const int index = hit - objects.data();
      const int row_h = lv_obj_get_self_height(list) / std::max<int>(1, objects.size());
      lv_obj_scroll_to_y(list, std::max(0, index * row_h - (lv_obj_get_height(list) - row_h) / 2), LV_ANIM_OFF);
      if (held && !hit->excluded) {
        confirm_exclude();
      }
    }
  }
}

void ExcludeObjectPanel::confirm_exclude() {
  const Object *object = selected();
  if (object == nullptr || object->excluded) {
    return;
  }
  pending_name = object->name;
  const int number = object - objects.data() + 1;
  const std::string text = fmt::format(I18n::tr(object->printing ? "Stop printing object {}?\nThis cannot be undone."
                                                                 : "Exclude object {}?\nThis cannot be undone."), number);
  static const char *buttons[] = {"Cancel", "Exclude", ""};
  SimpleDialogOptions options{};
  options.buttons = buttons;
  options.error = true;
  options.highlighted_button_idx = 1;
  options.user_data = this;
  options.result_cb = [](lv_obj_t *, uint32_t button, void *user_data) {
    auto *self = static_cast<ExcludeObjectPanel *>(user_data);
    self->confirm_mbox = nullptr;
    if (button == 1) {
      LOG_INFO("excluding object {}", self->pending_name);
      self->ws.gcode_script(fmt::format("EXCLUDE_OBJECT NAME={}", self->pending_name));
    }
  };
  confirm_mbox = create_configurable_dialog(lv_scr_act(), "Exclude Object", text.c_str(), options);
}

void ExcludeObjectPanel::on_back(lv_event_t *e) {
  static_cast<ExcludeObjectPanel *>(lv_event_get_user_data(e))->close();
}

void ExcludeObjectPanel::on_plate(lv_event_t *e) {
  auto *self = static_cast<ExcludeObjectPanel *>(lv_event_get_user_data(e));
  if (lv_event_get_code(e) == LV_EVENT_DRAW_MAIN_END) {
    self->draw_plate(e);
  } else {
    self->touch(e);
  }
}

void ExcludeObjectPanel::on_list(lv_event_t *e) {
  auto *self = static_cast<ExcludeObjectPanel *>(lv_event_get_user_data(e));
  if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) {
    self->draw_row(e);
    return;
  }
  uint16_t row;
  uint16_t column;
  lv_table_get_selected_cell(self->list, &row, &column);
  if (row >= self->objects.size()) {  // also LV_TABLE_CELL_NONE
    return;
  }
  const Object &object = self->objects[row];
  if (self->zoom > 1) {
    self->view = {(object.low.x + object.high.x) / 2, (object.low.y + object.high.y) / 2};
  }
  self->select(object.name);
}

void ExcludeObjectPanel::on_zoom(lv_event_t *e) {
  auto *self = static_cast<ExcludeObjectPanel *>(lv_event_get_user_data(e));
  const bool in = lv_event_get_current_target(e) == self->zoom_in_btn;
  const Object *object = self->selected();
  if (in && object != nullptr) {
    self->view = {(object->low.x + object->high.x) / 2, (object->low.y + object->high.y) / 2};
  }
  self->set_zoom(in ? self->zoom * 1.6 : self->zoom / 1.6);
}

void ExcludeObjectPanel::on_exclude(lv_event_t *e) {
  static_cast<ExcludeObjectPanel *>(lv_event_get_user_data(e))->confirm_exclude();
}
