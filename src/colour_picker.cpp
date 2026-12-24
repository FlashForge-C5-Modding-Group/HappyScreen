#include "colour_picker.h"
#include "mmu_panel.h"  // parse_colour, create_popout
#include "theme.h"
#include "logger.h"

#include <algorithm>

using namespace Theme;

void ColourPicker::open(const std::string &start, std::function<void(const std::string &)> picked) {
  close();
  done = std::move(picked);

  // the wheel needs the full height, so this one box is not content-sized
  lv_obj_t *box = create_popout(&overlay, &ColourPicker::on_event, this);
  lv_obj_set_height(box, tall() ? std::min(popout_max_h(), scale_r(400)) : popout_max_h());
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(box, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(box, 4 * gap(), 0);  // clear air between the wheel and the controls

  // big hue wheel on the left; less fiddly to grab
  wheel = lv_colorwheel_create(box, true);
  lv_obj_set_size(wheel, scale_r(180), scale_r(180));
  // ring thickness keeps the designed 20px-per-180px-wheel proportion at
  // any resolution (the theme's DPI-derived default barely grows)
  lv_obj_set_style_arc_width(wheel, scale_r(20), LV_PART_MAIN);
  lv_obj_add_event_cb(wheel, &ColourPicker::on_event, LV_EVENT_VALUE_CHANGED, this);

  // right side takes the rest: preview, saturation, brightness, save/cancel
  lv_obj_t *right = create_row(box);
  lv_obj_set_size(right, tall() ? LV_PCT(100) : LV_SIZE_CONTENT, tall() ? 0 : LV_PCT(100));
  lv_obj_set_flex_grow(right, 1);
  lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

  preview = lv_obj_create(right);
  lv_obj_set_size(preview, LV_PCT(100), scale_h(40));
  lv_obj_add_style(preview, &styles().swatch, 0);
  lv_obj_clear_flag(preview, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(preview, LV_OBJ_FLAG_CLICKABLE);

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
  lv_obj_clear_flag(btn_spacer, LV_OBJ_FLAG_CLICKABLE);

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
  lv_color32_t s32;
  s32.full = lv_color_to32(seed);
  lv_color_hsv_t hsv = lv_color_rgb_to_hsv(s32.ch.red, s32.ch.green, s32.ch.blue);
  lv_colorwheel_set_hsv(wheel, {hsv.h, 100, 100});
  lv_slider_set_value(saturation, hsv.s, LV_ANIM_OFF);
  lv_slider_set_value(brightness, hsv.v, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(preview, seed, 0);

  show_popout(overlay);
}

lv_color_t ColourPicker::colour() const {
  return lv_color_hsv_to_rgb(lv_colorwheel_get_hsv(wheel).h, (uint8_t)lv_slider_get_value(saturation),
                             (uint8_t)lv_slider_get_value(brightness));
}

void ColourPicker::close() {
  if (overlay != NULL) {
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(overlay);  // one of its own buttons may be closing it
    overlay = NULL;
  }
}

void ColourPicker::on_event(lv_event_t *e) {
  auto *self = static_cast<ColourPicker *>(lv_event_get_user_data(e));
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
    lv_obj_set_style_bg_color(self->preview, self->colour(), 0);
    return;
  }
  // Save, Cancel or a tap beside the box
  const bool save = lv_event_get_current_target(e) == self->save_btn;
  lv_color32_t c;
  c.full = lv_color_to32(self->colour());
  self->close();
  if (save && self->done) {
    self->done(fmt::format("{:02X}{:02X}{:02X}", c.ch.red, c.ch.green, c.ch.blue));
  }
}
