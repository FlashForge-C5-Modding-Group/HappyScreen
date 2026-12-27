#include "colour_picker.h"
#include "mmu_panel.h"  // parse_colour, create_popout
#include "theme.h"
#include "draw.h"
#include "logger.h"

#include <algorithm>
#include <cmath>

using namespace Theme;

void ColourPicker::open(const std::string &start, std::function<void(const std::string &)> picked) {
  close();
  done = std::move(picked);

  // the wheel needs the full height, so this one box is not content-sized
  lv_obj_t *box = create_popout(&overlay, &ColourPicker::on_event, this);
  lv_obj_set_height(box, tall() ? std::min(popout_max_h(), scale_r(400)) : popout_max_h());
  lv_obj_set_scrollable(box, false);
  lv_obj_set_flex_flow(box, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(box, 4 * gap(), 0);  // clear air between the wheel and the controls

  // big hue wheel on the left; less fiddly to grab
  create_wheel(box);

  // right side takes the rest: preview, saturation, brightness, save/cancel
  lv_obj_t *right = create_row(box);
  lv_obj_set_size(right, tall() ? LV_PCT(100) : LV_SIZE_CONTENT, tall() ? 0 : LV_PCT(100));
  lv_obj_set_flex_grow(right, 1);
  lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

  preview = lv_obj_create(right);
  lv_obj_set_size(preview, LV_PCT(100), scale_h(40));
  lv_obj_add_style(preview, &styles().swatch, 0);
  lv_obj_set_scrollable(preview, false);
  lv_obj_set_clickable(preview, false);

  lv_obj_t *sat_lbl = lv_label_create(right);
  lv_label_set_text(sat_lbl, "SATURATION:");
  lv_obj_add_style(sat_lbl, &styles().dim_label, 0);

  saturation = lv_slider_create(right);

  lv_obj_t *val_lbl = lv_label_create(right);
  lv_label_set_text(val_lbl, "BRIGHTNESS:");
  lv_obj_add_style(val_lbl, &styles().dim_label, 0);

  brightness = lv_slider_create(right);

  // A finger-sized knob on a track that stays a track. No local inset here:
  // the theme insets every track by the knob's overhang, which is exactly
  // what keeps the knob inside the column at both ends, so it stops clear of
  // the box's padding instead of hanging over the edge of the screen.
  for (lv_obj_t *s : {saturation, brightness}) {
    lv_obj_set_size(s, LV_PCT(100), slider_h());
    lv_slider_set_range(s, 0, 100);
    lv_slider_set_value(s, 100, LV_ANIM_OFF);
    lv_obj_add_event_cb(s, &ColourPicker::on_event, LV_EVENT_VALUE_CHANGED, this);
  }

  // spacer pushes the buttons to the bottom, away from the sliders
  lv_obj_t *btn_spacer = create_row(right);
  lv_obj_set_width(btn_spacer, LV_PCT(100));
  lv_obj_set_flex_grow(btn_spacer, 1);
  lv_obj_set_clickable(btn_spacer, false);

  lv_obj_t *btn_row = create_row(right);
  lv_obj_set_size(btn_row, LV_PCT(100), scale_r(40));
  lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);

  save_btn = create_text_btn(btn_row, "Save", &ColourPicker::on_event, this);
  lv_obj_set_height(save_btn, LV_PCT(100));
  lv_obj_set_flex_grow(save_btn, 1);
  paint(save_btn, theme_primary(), 0);

  lv_obj_t *cancel = create_text_btn(btn_row, "Cancel", &ColourPicker::on_event, this);
  lv_obj_set_height(cancel, LV_PCT(100));
  lv_obj_set_flex_grow(cancel, 1);

  lv_color_t seed;
  if (!parse_colour(start, &seed)) {
    seed = theme_primary();
  }  // no colour yet: start on the accent
  const lv_color_hsv_t hsv = lv_color_to_hsv(seed);
  hue = hsv.h;
  lv_slider_set_value(saturation, hsv.s, LV_ANIM_OFF);
  lv_slider_set_value(brightness, hsv.v, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(preview, seed, 0);

  show_popout(overlay);
}

// ring thickness, a ninth of the wheel at any resolution
static int ring_px() { return scale_r(20); }

void ColourPicker::create_wheel(lv_obj_t *box) {
  wheel = create_row(box);
  lv_obj_set_size(wheel, scale_r(180), scale_r(180));
  lv_obj_set_clickable(wheel, true);
  for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING}) {
    lv_obj_add_event_cb(wheel, &ColourPicker::on_wheel, code, this);
  }
  lv_obj_add_event_cb(wheel, [](lv_event_t *e) {
    static_cast<ColourPicker *>(lv_event_get_user_data(e))->draw_wheel(lv_event_get_layer(e));
  }, LV_EVENT_DRAW_MAIN_END, this);
}

void ColourPicker::draw_wheel(lv_layer_t *layer) const {
  constexpr int STEP = 3;  // degrees of one colour
  const int radius = lv_obj_get_width(wheel) / 2;
  const lv_point_t centre = {wheel->coords.x1 + radius, wheel->coords.y1 + radius};
  lv_draw_arc_dsc_t arc;
  lv_draw_arc_dsc_init(&arc);
  arc.width = ring_px();
  for (int angle = 0; angle < 360; angle += STEP) {
    arc.color = lv_color_hsv_to_rgb(angle, 100, 100);
    Draw::arc(layer, arc, centre, radius, angle, (angle + STEP + 1) % 360);  // over the next one's soft edge
  }
  // the knob, in the colour it is on
  const float at = hue * 3.14159265f / 180, out = radius - ring_px() / 2.0f;
  const int32_t x = centre.x + std::lround(out * std::cos(at)), y = centre.y + std::lround(out * std::sin(at));
  const int32_t reach = ring_px() / 2;
  lv_draw_rect_dsc_t knob;
  lv_draw_rect_dsc_init(&knob);
  knob.radius = LV_RADIUS_CIRCLE;
  knob.bg_color = lv_color_hsv_to_rgb(hue, 100, 100);
  knob.border_color = lv_color_white();
  knob.border_width = scale_r(3);
  const lv_area_t area = {x - reach, y - reach, x + reach, y + reach};
  lv_draw_rect(layer, &knob, &area);
}

void ColourPicker::on_wheel(lv_event_t *e) {
  auto *self = static_cast<ColourPicker *>(lv_event_get_user_data(e));
  lv_point_t finger;
  lv_indev_get_point(lv_indev_active(), &finger);
  const float x = finger.x - (self->wheel->coords.x1 + self->wheel->coords.x2) / 2.0f;
  const float y = finger.y - (self->wheel->coords.y1 + self->wheel->coords.y2) / 2.0f;
  if (std::hypot(x, y) < scale_r(10)) {
    return;  // every hue meets in the middle
  }
  self->hue = (std::lround(std::atan2(y, x) * 180 / 3.14159265f) + 360) % 360;
  lv_obj_invalidate(self->wheel);
  self->show_colour();
}

void ColourPicker::show_colour() {
  lv_obj_set_style_bg_color(preview, colour(), 0);
}

lv_color_t ColourPicker::colour() const {
  return lv_color_hsv_to_rgb(hue, (uint8_t)lv_slider_get_value(saturation),
                             (uint8_t)lv_slider_get_value(brightness));
}

void ColourPicker::close() {
  if (overlay != NULL) {
    lv_obj_set_hidden(overlay, true);
    lv_obj_delete_async(overlay);  // one of its own buttons may be closing it
    overlay = NULL;
  }
}

void ColourPicker::on_event(lv_event_t *e) {
  auto *self = static_cast<ColourPicker *>(lv_event_get_user_data(e));
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
    self->show_colour();
    return;
  }
  // Save, Cancel or a tap beside the box
  const bool save = lv_event_get_current_target_obj(e) == self->save_btn;
  const lv_color_t c = self->colour();
  self->close();
  if (save && self->done) {
    self->done(fmt::format("{:02X}{:02X}{:02X}", c.red, c.green, c.blue));
  }
}
