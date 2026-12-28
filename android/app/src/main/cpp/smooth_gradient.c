#include "smooth_gradient.h"

#include "lvgl/lvgl.h"
#include "lvgl/lvgl_private.h"
#include "lvgl/src/draw/lv_draw_private.h"
#include "lvgl/src/draw/sw/blend/lv_draw_sw_blend_private.h"
#include "lvgl/src/draw/sw/lv_draw_sw_mask_private.h"

// one that none of LVGL's draw units has
#define UNIT_ID 200

// how many of 64 dots get the next shade, spread as evenly as they go
static const uint8_t BAYER[8][8] = {
  {0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
  {60, 28, 52, 20, 62, 30, 54, 22}, {3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
  {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};

// in 1/64 of a shade
static int32_t shade(uint8_t from, uint8_t to, int32_t y, int32_t h) {
  return from * 64 + (to - from) * 64 * y / LV_MAX(1, h - 1);
}

void smooth_gradient_row(lv_color32_t *row, int32_t w, lv_color_t from, lv_color_t to, int32_t x, int32_t screen_y,
                         int32_t y, int32_t h) {
  const int32_t r = shade(from.red, to.red, y, h);
  const int32_t g = shade(from.green, to.green, y, h);
  const int32_t b = shade(from.blue, to.blue, y, h);
  for (int32_t i = 0; i < LV_MIN(w, SMOOTH_GRADIENT_W); i++) {
    const int32_t more = BAYER[screen_y & 7][(x + i) & 7];
    row[i] = lv_color32_make((r + more) >> 6, (g + more) >> 6, (b + more) >> 6, 0xff);
  }
  for (int32_t i = SMOOTH_GRADIENT_W; i < w; i++) {
    row[i] = row[i - SMOOTH_GRADIENT_W];
  }
}

static void draw_gradient(lv_draw_task_t *t) {
  const lv_draw_fill_dsc_t *dsc = t->draw_dsc;
  const lv_area_t bg = t->area;
  lv_area_t clipped;
  if (!lv_area_intersect(&clipped, &bg, &t->clip_area)) {
    return;
  }
  const int32_t w = lv_area_get_width(&clipped);
  const int32_t h = lv_area_get_height(&bg);
  const int32_t radius = LV_MIN(dsc->radius, LV_MIN(lv_area_get_width(&bg), h) >> 1);
  lv_color32_t *row = lv_malloc(w * sizeof(lv_color32_t));
  lv_opa_t *mask = NULL;
  lv_draw_sw_mask_radius_param_t corners;
  void *masks[2] = {NULL, NULL};
  if (radius > 0) {
    mask = lv_malloc(w);
    lv_draw_sw_mask_radius_init(&corners, &bg, radius, false);
    masks[0] = &corners;
  }

  lv_area_t line = clipped;
  lv_draw_sw_blend_dsc_t blend = {0};
  blend.blend_area = &line;
  blend.mask_area = &line;
  blend.mask_stride = w;
  blend.src_area = &line;
  blend.src_buf = row;
  blend.src_stride = w * sizeof(lv_color32_t);
  blend.src_color_format = LV_COLOR_FORMAT_XRGB8888;
  const lv_opa_t opa = dsc->opa >= LV_OPA_MAX ? LV_OPA_COVER : dsc->opa;
  const lv_color_t from = dsc->grad.stops[0].color, to = dsc->grad.stops[1].color;
  for (int32_t y = clipped.y1; y <= clipped.y2; y++) {
    line.y1 = line.y2 = y;
    blend.mask_buf = NULL;
    blend.mask_res = LV_DRAW_SW_MASK_RES_FULL_COVER;
    blend.opa = opa;
    if (mask != NULL) {
      lv_memset(mask, opa, w);  // the opacity is in the mask then
      blend.mask_res = lv_draw_sw_mask_apply(masks, mask, clipped.x1, y, w);
      if (blend.mask_res == LV_DRAW_SW_MASK_RES_TRANSP) {
        continue;
      }
      if (blend.mask_res == LV_DRAW_SW_MASK_RES_CHANGED) {
        blend.mask_buf = mask;
        blend.opa = LV_OPA_COVER;
      }
    }
    smooth_gradient_row(row, w, from, to, clipped.x1, y, y - bg.y1, h);
    lv_draw_sw_blend(t, &blend);
  }

  if (mask != NULL) {
    lv_draw_sw_mask_free_param(&corners);
    lv_free(mask);
  }
  lv_free(row);
}

bool smooth_gradient_suits(const lv_draw_fill_dsc_t *dsc) {
  const lv_grad_stop_t *stops = dsc->grad.stops;
  return dsc->grad.dir == LV_GRAD_DIR_VER && dsc->opa > LV_OPA_MIN && dsc->grad.stops_count == 2 &&
         stops[0].frac == 0 && stops[1].frac == 255 && stops[0].opa == LV_OPA_COVER && stops[1].opa == LV_OPA_COVER &&
         !lv_color_eq(stops[0].color, stops[1].color);
}

static int32_t evaluate(lv_draw_unit_t *unit, lv_draw_task_t *t) {
  LV_UNUSED(unit);
  if (t->type != LV_DRAW_TASK_TYPE_FILL || !smooth_gradient_suits(t->draw_dsc)) {
    return 0;
  }
  t->preference_score = 90;  // ahead of LVGL's own, which is 100
  t->preferred_draw_unit_id = UNIT_ID;
  return 0;
}

static int32_t dispatch(lv_draw_unit_t *unit, lv_layer_t *layer) {
  LV_UNUSED(unit);
  lv_draw_task_t *t = lv_draw_get_next_available_task(layer, NULL, UNIT_ID);
  // it gives out what no unit asked for as well
  if (t == NULL || t->preferred_draw_unit_id != UNIT_ID) {
    return LV_DRAW_UNIT_IDLE;
  }
  if (lv_draw_layer_alloc_buf(layer) == NULL) {
    t->state = LV_DRAW_TASK_STATE_FAILED;
    return LV_DRAW_UNIT_IDLE;
  }
  t->state = LV_DRAW_TASK_STATE_IN_PROGRESS;
  t->draw_unit = unit;
  draw_gradient(t);
  t->state = LV_DRAW_TASK_STATE_FINISHED;
  lv_draw_dispatch_request();
  return 1;
}

void smooth_gradient_init(void) {
  lv_draw_unit_t *unit = lv_draw_create_unit(sizeof(lv_draw_unit_t));
  unit->name = "GRADIENT";
  unit->evaluate_cb = evaluate;
  unit->dispatch_cb = dispatch;
}
