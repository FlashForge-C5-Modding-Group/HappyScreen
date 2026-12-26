#include "smooth_gradient.h"

#include "lvgl/src/draw/sw/lv_draw_sw.h"

// how many of 64 dots get the next shade, spread as evenly as they go
static const uint8_t BAYER[8][8] = {
  {0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
  {60, 28, 52, 20, 62, 30, 54, 22}, {3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
  {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};

// in 1/64 of a shade
static int32_t shade(uint8_t from, uint8_t to, int32_t y, int32_t h) {
  return from * 64 + (to - from) * 64 * y / LV_MAX(1, h - 1);
}

static void draw_gradient(lv_draw_ctx_t *ctx, const lv_draw_rect_dsc_t *dsc, const lv_area_t *coords) {
  lv_area_t bg = *coords;
  if (dsc->border_width > 1 && dsc->border_opa >= LV_OPA_MAX && dsc->radius != 0) {
    // as LVGL: under the border, so that it does not show round its corners
    bg.x1 += (dsc->border_side & LV_BORDER_SIDE_LEFT) ? 1 : 0;
    bg.y1 += (dsc->border_side & LV_BORDER_SIDE_TOP) ? 1 : 0;
    bg.x2 -= (dsc->border_side & LV_BORDER_SIDE_RIGHT) ? 1 : 0;
    bg.y2 -= (dsc->border_side & LV_BORDER_SIDE_BOTTOM) ? 1 : 0;
  }
  lv_area_t clipped;
  if (!_lv_area_intersect(&clipped, &bg, ctx->clip_area)) {
    return;
  }
  const lv_coord_t w = lv_area_get_width(&clipped);
  const lv_coord_t h = lv_area_get_height(&bg);
  const int32_t radius = LV_MIN(dsc->radius, LV_MIN(lv_area_get_width(&bg), h) >> 1);
  const bool masked = radius > 0 || lv_draw_mask_is_any(&bg);
  lv_opa_t *mask = masked ? lv_mem_buf_get(w) : NULL;
  lv_color_t *row = lv_mem_buf_get(w * sizeof(lv_color_t));
  lv_draw_mask_radius_param_t corners;
  int16_t corners_id = LV_MASK_ID_INV;
  if (radius > 0) {
    lv_draw_mask_radius_init(&corners, &bg, radius, false);
    corners_id = lv_draw_mask_add(&corners, NULL);
  }

  lv_area_t line = clipped;
  lv_draw_sw_blend_dsc_t blend = {0};
  blend.blend_area = &line;
  blend.mask_area = &line;
  blend.src_buf = row;
  blend.blend_mode = dsc->blend_mode;
  const lv_opa_t opa = dsc->bg_opa >= LV_OPA_MAX ? LV_OPA_COVER : dsc->bg_opa;
  const lv_color_t from = dsc->bg_grad.stops[0].color, to = dsc->bg_grad.stops[1].color;
  for (lv_coord_t y = clipped.y1; y <= clipped.y2; y++) {
    line.y1 = line.y2 = y;
    blend.mask_buf = NULL;
    blend.mask_res = LV_DRAW_MASK_RES_FULL_COVER;
    blend.opa = opa;
    if (masked) {
      lv_memset(mask, opa, w);  // the opacity is in the mask then
      blend.mask_res = lv_draw_mask_apply(mask, clipped.x1, y, w);
      if (blend.mask_res == LV_DRAW_MASK_RES_TRANSP) {
        continue;
      }
      if (blend.mask_res == LV_DRAW_MASK_RES_CHANGED) {
        blend.mask_buf = mask;
        blend.opa = LV_OPA_COVER;
      }
    }
    const int32_t r = shade(from.ch.red, to.ch.red, y - bg.y1, h);
    const int32_t g = shade(from.ch.green, to.ch.green, y - bg.y1, h);
    const int32_t b = shade(from.ch.blue, to.ch.blue, y - bg.y1, h);
    for (lv_coord_t x = 0; x < LV_MIN(w, 8); x++) {
      const int32_t more = BAYER[y & 7][(clipped.x1 + x) & 7];
      row[x] = lv_color_make((r + more) >> 6, (g + more) >> 6, (b + more) >> 6);
    }
    for (lv_coord_t x = 8; x < w; x++) {
      row[x] = row[x - 8];
    }
    lv_draw_sw_blend(ctx, &blend);
  }

  if (corners_id != LV_MASK_ID_INV) {
    lv_draw_mask_remove_id(corners_id);
    lv_draw_mask_free_param(&corners);
  }
  lv_mem_buf_release(row);
  if (mask) {
    lv_mem_buf_release(mask);
  }
}

static void draw_rect(lv_draw_ctx_t *ctx, const lv_draw_rect_dsc_t *dsc, const lv_area_t *coords) {
  if (dsc->bg_grad.dir != LV_GRAD_DIR_VER || dsc->bg_opa <= LV_OPA_MIN || dsc->bg_grad.stops_count != 2 ||
      dsc->bg_grad.stops[0].frac != 0 || dsc->bg_grad.stops[1].frac != 255 ||
      dsc->bg_grad.stops[0].color.full == dsc->bg_grad.stops[1].color.full) {
    lv_draw_sw_rect(ctx, dsc, coords);
    return;
  }
  // below it the shadow, above it the rest
  lv_draw_rect_dsc_t part = *dsc;
  part.bg_opa = part.bg_img_opa = part.border_opa = part.outline_opa = LV_OPA_TRANSP;
  lv_draw_sw_rect(ctx, &part, coords);
  draw_gradient(ctx, dsc, coords);
  part = *dsc;
  part.bg_opa = part.shadow_opa = LV_OPA_TRANSP;
  lv_draw_sw_rect(ctx, &part, coords);
}

void smooth_gradient_ctx_init(lv_disp_drv_t *drv, lv_draw_ctx_t *ctx) {
  lv_draw_sw_init_ctx(drv, ctx);
  ctx->draw_rect = draw_rect;
}
