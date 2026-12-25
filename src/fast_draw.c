#include "fast_draw.h"

#include <stdint.h>
#include <string.h>

#if LV_COLOR_DEPTH != 32
#error "fast_draw is for 32 bit colour"
#endif

typedef uint8_t u8x16 __attribute__((vector_size(16)));
typedef uint16_t u16x8 __attribute__((vector_size(16)));
typedef uint32_t u32x4 __attribute__((vector_size(16)));

static inline u8x16 load(const void *from) {
  u8x16 v;
  memcpy(&v, from, sizeof(v));
  return v;
}

static inline void store(void *to, u8x16 v) {
  memcpy(to, &v, sizeof(v));
}

static inline u16x8 low_half(u8x16 v) {
  const u8x16 zero = {0};
  return (u16x8)__builtin_shuffle(v, zero, (u8x16){0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23});
}

static inline u16x8 high_half(u8x16 v) {
  const u8x16 zero = {0};
  return (u16x8)__builtin_shuffle(v, zero, (u8x16){8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31});
}

// (fg * a + bg * (255 - a)) / 255, rounded down as lv_color_mix does
static inline u16x8 mix_half(u16x8 fg, u16x8 bg, u16x8 a) {
  const u16x8 v = fg * a + bg * (255 - a);
  return (v + 1 + (v >> 8)) >> 8;
}

static inline u8x16 mix(u8x16 fg, u8x16 bg, u16x8 a_low, u16x8 a_high) {
  const u16x8 low = mix_half(low_half(fg), low_half(bg), a_low);
  const u16x8 high = mix_half(high_half(fg), high_half(bg), a_high);
  const u8x16 packed = __builtin_shuffle((u8x16)low, (u8x16)high,
                                         (u8x16){0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30});
  return packed | (u8x16)(u32x4){0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000};
}

// What a mask makes of an opacity: one of full and more takes it as it is.
struct fade {
  uint16_t opa;  // 256 for the mask alone
  uint16_t full;
};

static inline u16x8 faded(u16x8 mask, struct fade fade) {
  const u16x8 whole = (u16x8)(mask >= fade.full);
  return (((mask * fade.opa) >> 8) & ~whole) | (fade.opa & whole);
}

// four pixels: src over dest by their masks
static inline void masked4(lv_color_t *dest, u8x16 src, const lv_opa_t *mask, struct fade fade) {
  uint32_t mask4;
  memcpy(&mask4, mask, sizeof(mask4));
  if (mask4 == 0) {
    return;
  }
  if (mask4 == 0xFFFFFFFF && fade.opa == 256) {
    store(dest, src);
    return;
  }
  const u8x16 one = (u8x16)(u32x4){mask4, mask4, mask4, mask4};
  const u8x16 each = __builtin_shuffle(one, (u8x16){0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3});
  u16x8 low = low_half(each);
  u16x8 high = high_half(each);
  if (fade.opa != 256) {
    low = faded(low, fade);
    high = faded(high, fade);
  }
  store(dest, mix(src, load(dest), low, high));
}

// A row of w pixels: of src, or of one colour when src is NULL. The last few
// go through a row of four of their own.
static inline void blend_row(lv_color_t *dest, const lv_color_t *src, u8x16 color, const lv_opa_t *mask, int32_t w,
                             struct fade fade, u16x8 opa) {
  int32_t x = 0;
  if (mask != NULL) {
    for (; x <= w - 4; x += 4) {
      masked4(dest + x, src != NULL ? load(src + x) : color, mask + x, fade);
    }
  } else {
    for (; x <= w - 4; x += 4) {
      store(dest + x, mix(src != NULL ? load(src + x) : color, load(dest + x), opa, opa));
    }
  }
  if (x == w) {
    return;
  }
  const size_t left = w - x;
  lv_color_t end[4] = {{.full = 0}};
  lv_color_t from[4] = {{.full = 0}};
  memcpy(end, dest + x, left * sizeof(lv_color_t));
  if (src != NULL) {
    memcpy(from, src + x, left * sizeof(lv_color_t));
    color = load(from);
  }
  if (mask != NULL) {
    lv_opa_t masks[4] = {0};
    memcpy(masks, mask + x, left);
    masked4(end, color, masks, fade);
  } else {
    store(end, mix(color, load(end), opa, opa));
  }
  memcpy(dest + x, end, left * sizeof(lv_color_t));
}

static void fill_row(lv_color_t *dest, u8x16 color, int32_t w) {
  for (; w >= 4; w -= 4, dest += 4) {
    store(dest, color);
  }
  memcpy(dest, &color, w * sizeof(lv_color_t));
}

void fast_draw_blend(lv_draw_ctx_t *draw_ctx, const lv_draw_sw_blend_dsc_t *dsc) {
  const lv_disp_drv_t *drv = _lv_refr_get_disp_refreshing()->driver;
  if (dsc->blend_mode != LV_BLEND_MODE_NORMAL || drv->set_px_cb != NULL || drv->screen_transp || !drv->antialiasing) {
    lv_draw_sw_blend_basic(draw_ctx, dsc);
    return;
  }
  if (dsc->mask_buf != NULL && dsc->mask_res == LV_DRAW_MASK_RES_TRANSP) {
    return;
  }
  lv_area_t area;
  if (!_lv_area_intersect(&area, dsc->blend_area, draw_ctx->clip_area)) {
    return;
  }
  const int32_t w = lv_area_get_width(&area);
  const int32_t dest_stride = lv_area_get_width(draw_ctx->buf_area);
  lv_color_t *dest = (lv_color_t *)draw_ctx->buf + dest_stride * (area.y1 - draw_ctx->buf_area->y1) +
                     (area.x1 - draw_ctx->buf_area->x1);
  const int32_t src_stride = lv_area_get_width(dsc->blend_area);
  const lv_color_t *src = dsc->src_buf;
  if (src != NULL) {
    src += src_stride * (area.y1 - dsc->blend_area->y1) + (area.x1 - dsc->blend_area->x1);
  }
  const lv_opa_t *mask = dsc->mask_res == LV_DRAW_MASK_RES_FULL_COVER ? NULL : dsc->mask_buf;
  int32_t mask_stride = 0;
  if (mask != NULL) {
    mask_stride = lv_area_get_width(dsc->mask_area);
    mask += mask_stride * (area.y1 - dsc->mask_area->y1) + (area.x1 - dsc->mask_area->x1);
  }

  const uint32_t c = dsc->color.full;
  const u8x16 color = (u8x16)(u32x4){c, c, c, c};
  // where LVGL stops counting an opacity, not the same for a colour and a map
  const bool opaque = dsc->opa >= LV_OPA_MAX && (mask == NULL || src == NULL || dsc->opa > LV_OPA_MAX);
  const struct fade fade = {opaque ? 256 : dsc->opa, src != NULL ? LV_OPA_MAX : LV_OPA_COVER};
  const u16x8 opa = dsc->opa - (u16x8){0};
  for (lv_coord_t y = area.y1; y <= area.y2; y++) {
    if (mask != NULL || !opaque) {
      blend_row(dest, src, color, mask, w, fade, opa);
    } else if (src != NULL) {
      memcpy(dest, src, w * sizeof(lv_color_t));
    } else {
      fill_row(dest, color, w);
    }
    dest += dest_stride;
    if (src != NULL) {
      src += src_stride;
    }
    if (mask != NULL) {
      mask += mask_stride;
    }
  }
}

// Where a zoomed image looks for a pixel along one axis: the one it is in, which
// neighbour is nearest and how much that counts.
struct sample {
  int32_t at;
  int32_t next;
  int32_t share;
};

static inline struct sample sample_at(int32_t position_256) {
  const int32_t part = position_256 & 0xFF;
  const struct sample s = {position_256 >> 8, part < 0x80 ? -1 : 1, (part < 0x80 ? 0x7F - part : part - 0x80) * 2};
  return s;
}

// One line of a zoomed icon, as lv_draw_sw_transform works out its alpha.
static void icon_line(const lv_opa_t *icon, int32_t w, int32_t h, int32_t x_256, int32_t y_256, int32_t step,
                      lv_opa_t *out, int32_t count) {
  const struct sample y = sample_at(y_256);
  if (y.at < 0 || y.at >= h) {
    memset(out, 0, count);
    return;
  }
  const lv_opa_t *row = icon + y.at * w;
  const bool y_edge = y.at + y.next < 0 || y.at + y.next >= h;
  for (int32_t i = 0; i < count; i++, x_256 += step) {
    const struct sample x = sample_at(x_256);
    if (x.at < 0 || x.at >= w) {
      out[i] = 0;
      continue;
    }
    const int32_t here = row[x.at];
    if (x.at + x.next < 0 || x.at + x.next >= w) {
      out[i] = (here * (0xFF - x.share)) >> 8;
    } else if (y_edge) {
      out[i] = (here * (0xFF - y.share)) >> 8;
    } else {
      const int32_t beside = (row[x.at + x.next] * x.share + here * (0x100 - x.share)) >> 8;
      const int32_t above = (row[x.at + y.next * w] * y.share + here * (0x100 - y.share)) >> 8;
      out[i] = (above + beside) >> 1;
    }
  }
}

// The icons: only their alpha is kept, a quarter of the size, and LVGL cannot
// zoom that. Anything else is left to LVGL.
static lv_res_t draw_icon(lv_draw_ctx_t *draw_ctx, const lv_draw_img_dsc_t *dsc, const lv_area_t *coords,
                          const void *src) {
  const lv_img_dsc_t *img = src;
  if (lv_img_src_get_type(src) != LV_IMG_SRC_VARIABLE || img->header.cf != LV_IMG_CF_ALPHA_8BIT || dsc->angle != 0) {
    return LV_RES_INV;
  }
  const int32_t w = img->header.w;
  const int32_t h = img->header.h;
  const bool zoomed = dsc->zoom != LV_IMG_ZOOM_NONE;
  lv_area_t area = *coords;
  if (zoomed) {
    _lv_img_buf_get_transformed_area(&area, w, h, 0, dsc->zoom, &dsc->pivot);
    lv_area_move(&area, coords->x1, coords->y1);
  }
  if (!_lv_area_intersect(&area, &area, draw_ctx->clip_area)) {
    return LV_RES_OK;
  }
  const lv_coord_t width = lv_area_get_width(&area);
  lv_opa_t *mask = lv_mem_buf_get(width);
  const bool masked = lv_draw_mask_is_any(&area);
  lv_draw_sw_blend_dsc_t blend = {
    .blend_area = &area,
    .mask_area = &area,
    .mask_buf = mask,
    .mask_res = LV_DRAW_MASK_RES_CHANGED,
    .color = lv_color_mix(dsc->recolor, lv_color_white(), dsc->recolor_opa),
    .opa = dsc->opa,
    .blend_mode = dsc->blend_mode,
  };
  const int32_t step = zoomed ? 256 * 256 / dsc->zoom : 256;
  const int32_t left = zoomed ? (area.x1 - coords->x1 - dsc->pivot.x) * step + dsc->pivot.x * 256 + 0x80 : 0;
  const lv_coord_t bottom = area.y2;
  for (; area.y1 <= bottom; area.y1++) {
    area.y2 = area.y1;
    const int32_t y = area.y1 - coords->y1;
    if (zoomed) {
      icon_line(img->data, w, h, left, (y - dsc->pivot.y) * step + dsc->pivot.y * 256 + 0x80, step, mask, width);
    } else {
      memcpy(mask, img->data + y * w + area.x1 - coords->x1, width);
    }
    if (masked && lv_draw_mask_apply(mask, area.x1, area.y1, width) == LV_DRAW_MASK_RES_TRANSP) {
      continue;
    }
    lv_draw_sw_blend(draw_ctx, &blend);
  }
  lv_mem_buf_release(mask);
  return LV_RES_OK;
}

void fast_draw_ctx_init(lv_disp_drv_t *drv, lv_draw_ctx_t *draw_ctx) {
  lv_draw_sw_init_ctx(drv, draw_ctx);
  ((lv_draw_sw_ctx_t *)draw_ctx)->blend = fast_draw_blend;
  draw_ctx->draw_img = draw_icon;
}

void fast_draw_rotate(const lv_color_t *in, lv_color_t *out, int32_t w, int32_t h, bool is_270) {
  // pixel x, y goes to row first_row + x * row_step, column first_column + y * column_step
  const int32_t row_step = is_270 ? h : -h;
  lv_color_t *const first_row = is_270 ? out : out + (w - 1) * h;
  int32_t y = 0;
  for (; y <= h - 4; y += 4) {
    const lv_color_t *row[4];
    for (int i = 0; i < 4; i++) {
      row[i] = in + (is_270 ? y + 3 - i : y + i) * w;  // the order they have side by side
    }
    lv_color_t *to = first_row + (is_270 ? h - 4 - y : y);
    int32_t x = 0;
    for (; x <= w - 4; x += 4) {
      const u32x4 a = (u32x4)load(row[0] + x);
      const u32x4 b = (u32x4)load(row[1] + x);
      const u32x4 c = (u32x4)load(row[2] + x);
      const u32x4 d = (u32x4)load(row[3] + x);
      const u32x4 ab_low = __builtin_shuffle(a, b, (u32x4){0, 4, 1, 5});
      const u32x4 ab_high = __builtin_shuffle(a, b, (u32x4){2, 6, 3, 7});
      const u32x4 cd_low = __builtin_shuffle(c, d, (u32x4){0, 4, 1, 5});
      const u32x4 cd_high = __builtin_shuffle(c, d, (u32x4){2, 6, 3, 7});
      store(to, (u8x16)__builtin_shuffle(ab_low, cd_low, (u32x4){0, 1, 4, 5}));
      store(to + row_step, (u8x16)__builtin_shuffle(ab_low, cd_low, (u32x4){2, 3, 6, 7}));
      store(to + 2 * row_step, (u8x16)__builtin_shuffle(ab_high, cd_high, (u32x4){0, 1, 4, 5}));
      store(to + 3 * row_step, (u8x16)__builtin_shuffle(ab_high, cd_high, (u32x4){2, 3, 6, 7}));
      to += 4 * row_step;
    }
    for (; x < w; x++) {
      for (int i = 0; i < 4; i++) {
        to[i] = row[i][x];
      }
      to += row_step;
    }
  }
  for (; y < h; y++) {
    lv_color_t *to = first_row + (is_270 ? h - 1 - y : y);
    for (int32_t x = 0; x < w; x++) {
      *to = in[y * w + x];
      to += row_step;
    }
  }
}

// rows turned at once: 16 of them are a cache line or two of every line of the
// panel, and the buffer for them stays in the second level cache
#define ROTATE_ROWS 16

static lv_color_t *rotated;
static void (*panel_flush)(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *pixels);

static void rotate_and_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *pixels) {
  const bool is_270 = drv->rotated == LV_DISP_ROT_270;
  const int32_t w = lv_area_get_width(area);
  for (int32_t y = area->y1; y <= area->y2; y += ROTATE_ROWS) {
    const int32_t h = LV_MIN(ROTATE_ROWS, area->y2 - y + 1);
    fast_draw_rotate(pixels, rotated, w, h, is_270);
    pixels += w * h;
    // hor_res and ver_res are the panel's own, before it is turned
    lv_area_t to;
    to.x1 = is_270 ? drv->hor_res - y - h : y;
    to.x2 = to.x1 + h - 1;
    to.y1 = is_270 ? area->x1 : drv->ver_res - 1 - area->x2;
    to.y2 = to.y1 + w - 1;
    panel_flush(drv, &to, rotated);
  }
}

void fast_draw_use_rotation(lv_disp_drv_t *drv) {
  if (drv->rotated != LV_DISP_ROT_90 && drv->rotated != LV_DISP_ROT_270) {
    return;
  }
  rotated = lv_mem_alloc(ROTATE_ROWS * drv->ver_res * sizeof(lv_color_t));
  if (rotated == NULL) {
    return;  // LVGL still does it
  }
  drv->sw_rotate = 0;
  panel_flush = drv->flush_cb;
  drv->flush_cb = rotate_and_flush;
}
