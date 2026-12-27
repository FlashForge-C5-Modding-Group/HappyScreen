#ifndef __DRAW_H__
#define __DRAW_H__

#include "lvgl/lvgl.h"

#include <functional>

// Shapes by their points, for what a panel draws itself: LVGL takes them as part
// of the description.
namespace Draw {

void line(lv_layer_t *layer, lv_draw_line_dsc_t look, const lv_point_t &from, const lv_point_t &to);
void arc(lv_layer_t *layer, lv_draw_arc_dsc_t look, const lv_point_t &centre, int radius, int start, int end);
void triangle(lv_layer_t *layer, const lv_draw_rect_dsc_t &look, const lv_point_t &a, const lv_point_t &b,
              const lv_point_t &c);
// four corners in order, nowhere hollow
void quad(lv_layer_t *layer, const lv_draw_rect_dsc_t &look, const lv_point_t (&corner)[4]);

// Nothing is drawn outside of an area for as long as this lives.
class Clip {
 public:
  Clip(lv_layer_t *layer, const lv_area_t &area);
  ~Clip() { layer->_clip_area = before; }
  Clip(const Clip &) = delete;
  Clip &operator=(const Clip &) = delete;
  bool visible() const { return some; }

 private:
  lv_layer_t *layer;
  lv_area_t before;
  bool some;
};

// For a table of one column whose rows are drawn by the panel, in its
// LV_EVENT_DRAW_MAIN_END: each row in sight, and where it is.
void rows(lv_event_t *e, const std::function<void(lv_layer_t *, uint32_t, const lv_area_t &)> &draw);

}  // namespace Draw

#endif  // __DRAW_H__
