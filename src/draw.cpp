#include "draw.h"

namespace Draw {

static lv_point_precise_t precise(const lv_point_t &p) {
  return {static_cast<lv_value_precise_t>(p.x), static_cast<lv_value_precise_t>(p.y)};
}

void line(lv_layer_t *layer, lv_draw_line_dsc_t look, const lv_point_t &from, const lv_point_t &to) {
  look.p1 = precise(from);
  look.p2 = precise(to);
  lv_draw_line(layer, &look);
}

void arc(lv_layer_t *layer, lv_draw_arc_dsc_t look, const lv_point_t &centre, int radius, int start, int end) {
  look.center = centre;
  look.radius = radius;
  look.start_angle = start;
  look.end_angle = end;
  lv_draw_arc(layer, &look);
}

void triangle(lv_layer_t *layer, const lv_draw_rect_dsc_t &look, const lv_point_t &a, const lv_point_t &b,
              const lv_point_t &c) {
  lv_draw_triangle_dsc_t dsc;
  lv_draw_triangle_dsc_init(&dsc);
  dsc.color = look.bg_color;
  dsc.opa = look.bg_opa;
  dsc.p[0] = precise(a);
  dsc.p[1] = precise(b);
  dsc.p[2] = precise(c);
  lv_draw_triangle(layer, &dsc);
}

void quad(lv_layer_t *layer, const lv_draw_rect_dsc_t &look, const lv_point_t (&corner)[4]) {
  // Each way of cutting it in two leaves a seam where the soft edges meet, which
  // the other way covers.
  for (int i = 0; i < 4; i++) {
    triangle(layer, look, corner[i], corner[(i + 1) % 4], corner[(i + 2) % 4]);
  }
}

Clip::Clip(lv_layer_t *on, const lv_area_t &area) : layer(on), before(on->_clip_area) {
  lv_area_t inside;
  some = lv_area_intersect(&inside, &before, &area);
  if (some) {
    layer->_clip_area = inside;
  }
}

void rows(lv_event_t *e, const std::function<void(lv_layer_t *, uint32_t, const lv_area_t &)> &draw) {
  lv_obj_t *obj = lv_event_get_target_obj(e);
  const auto *table = reinterpret_cast<const lv_table_t *>(obj);
  if (table->col_cnt == 0) {
    return;
  }
  lv_layer_t *layer = lv_event_get_layer(e);
  const Clip clip(layer, obj->coords);
  if (!clip.visible()) {
    return;
  }
  const int32_t edge = lv_obj_get_style_border_width(obj, LV_PART_MAIN);
  // rows share the line between them, half of it each
  const int32_t line = lv_obj_get_style_border_width(obj, LV_PART_ITEMS);
  const int32_t last = obj->coords.y2 - lv_obj_get_style_pad_bottom(obj, LV_PART_MAIN) - 1;
  lv_area_t area;
  area.x1 = obj->coords.x1 + lv_obj_get_style_pad_left(obj, LV_PART_MAIN) + edge - lv_obj_get_scroll_x(obj);
  area.x2 = area.x1 + table->col_w[0] - 1;
  int32_t y = obj->coords.y1 + lv_obj_get_style_pad_top(obj, LV_PART_MAIN) + edge - lv_obj_get_scroll_y(obj);
  for (uint32_t row = 0; row < table->row_cnt && y <= layer->_clip_area.y2; row++) {
    area.y1 = y;
    y += table->row_h[row];
    area.y2 = y - 1;
    if (area.y2 < last) {
      area.y2 += line / 2 + (line & 1);
    }
    if (lv_area_is_on(&area, &layer->_clip_area)) {
      draw(layer, row, area);
    }
  }
}

}  // namespace Draw
