#include "fast_draw.h"

#include "lvgl/lvgl_private.h"
#include "lvgl/src/draw/sw/blend/lv_draw_sw_blend_private.h"

#include <stdint.h>
#include <string.h>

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

// each of four bytes to all of its pixel
static inline u8x16 spread(uint32_t four) {
  const u8x16 one = (u8x16)(u32x4){four, four, four, four};
  return __builtin_shuffle(one, (u8x16){0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3});
}

// (fg * a + bg * (255 - a)) / 256, as lv_color_24_24_mix does
static inline u16x8 mix_half(u16x8 fg, u16x8 bg, u16x8 a) {
  return (fg * a + bg * (255 - a)) >> 8;
}

// Four pixels of src over dest by an opacity for each byte. As LVGL has it, what
// is nearly opaque is, and the fourth byte of the screen is left alone.
static inline void over(uint8_t *dest, u8x16 src, u8x16 opa) {
  const u8x16 colour = (u8x16)(u32x4){0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF};
  const u8x16 before = load(dest);
  const u16x8 low = mix_half(low_half(src), low_half(before), low_half(opa));
  const u16x8 high = mix_half(high_half(src), high_half(before), high_half(opa));
  const u8x16 mixed = __builtin_shuffle((u8x16)low, (u8x16)high,
                                        (u8x16){0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30});
  const u8x16 full = (u8x16)(opa >= LV_OPA_MAX) & colour;
  const u8x16 some = (u8x16)(opa != 0) & colour & ~full;
  store(dest, (src & full) | (mixed & some) | (before & ~(full | some)));
}

// (a * b) / 256 for every byte, LV_OPA_MIX2
static inline u8x16 both(u8x16 a, u8x16 b) {
  const u16x8 low = (low_half(a) * low_half(b)) >> 8;
  const u16x8 high = (high_half(a) * high_half(b)) >> 8;
  return __builtin_shuffle((u8x16)low, (u8x16)high,
                           (u8x16){0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30});
}

// A row of w pixels: of src, or of one colour when src is NULL. The last few go
// through a row of four of their own.
static inline void blend_row(uint8_t *dest, const uint8_t *src, u8x16 colour, const lv_opa_t *mask, int32_t w,
                             lv_opa_t opa) {
  const u8x16 all = opa - (u8x16){0};
  const bool faded = opa < LV_OPA_MAX;
  for (int32_t x = 0; x < w; x += 4) {
    const int32_t left = LV_MIN(w - x, 4);
    uint32_t mask4 = 0xFFFFFFFF;
    if (mask != NULL) {
      if (left == 4) {
        memcpy(&mask4, mask + x, 4);
      } else {
        mask4 = 0;
        memcpy(&mask4, mask + x, left);
      }
      if (mask4 == 0) {
        continue;
      }
    }
    u8x16 by = all;
    if (mask != NULL) {
      by = faded ? both(spread(mask4), all) : spread(mask4);
    }
    if (left == 4) {
      over(dest + 4 * x, src != NULL ? load(src + 4 * x) : colour, by);
      continue;
    }
    uint32_t end[4] = {0};
    uint32_t from[4] = {0};
    memcpy(end, dest + 4 * x, 4 * left);
    if (src != NULL) {
      memcpy(from, src + 4 * x, 4 * left);
      colour = load(from);
    }
    over((uint8_t *)end, colour, by);
    memcpy(dest + 4 * x, end, 4 * left);
  }
}

int fast_draw_fill(const lv_draw_sw_blend_fill_dsc_t *dsc, uint32_t dest_px_size) {
  // LVGL's own is as quick for a plain opacity over one colour
  if (dest_px_size != 4 || dsc->mask_buf == NULL) {
    return LV_RESULT_INVALID;
  }
  const uint32_t c = lv_color_to_u32(dsc->color);
  uint8_t *dest = dsc->dest_buf;
  const lv_opa_t *mask = dsc->mask_buf;
  for (int32_t y = 0; y < dsc->dest_h; y++) {
    blend_row(dest, NULL, (u8x16)(u32x4){c, c, c, c}, mask, dsc->dest_w, dsc->opa);
    dest += dsc->dest_stride;
    mask += dsc->mask_stride;
  }
  return LV_RESULT_OK;
}

int fast_draw_opaque_image(const lv_draw_sw_blend_image_dsc_t *dsc, uint32_t dest_px_size, uint32_t src_px_size) {
  if (dest_px_size != 4 || src_px_size != 4) {
    return LV_RESULT_INVALID;
  }
  uint8_t *dest = dsc->dest_buf;
  const uint8_t *src = dsc->src_buf;
  const lv_opa_t *mask = dsc->mask_buf;
  for (int32_t y = 0; y < dsc->dest_h; y++) {
    blend_row(dest, src, (u8x16){0}, mask, dsc->dest_w, dsc->opa);
    dest += dsc->dest_stride;
    src += dsc->src_stride;
    if (mask != NULL) {
      mask += dsc->mask_stride;
    }
  }
  return LV_RESULT_OK;
}

// a picture's own alpha to every byte of its pixels
static inline u8x16 alpha_of(u8x16 pixels) {
  return __builtin_shuffle(pixels, (u8x16){3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15});
}

int fast_draw_alpha_image(const lv_draw_sw_blend_image_dsc_t *dsc, uint32_t dest_px_size) {
  // a mask and an opacity at once are rare, and rounded another way
  if (dest_px_size != 4 || (dsc->mask_buf != NULL && dsc->opa < LV_OPA_MAX)) {
    return LV_RESULT_INVALID;
  }
  uint8_t *dest = dsc->dest_buf;
  const uint8_t *src = dsc->src_buf;
  const lv_opa_t *mask = dsc->mask_buf;
  const u8x16 all = dsc->opa - (u8x16){0};
  const bool faded = dsc->opa < LV_OPA_MAX;
  for (int32_t y = 0; y < dsc->dest_h; y++) {
    for (int32_t x = 0; x < dsc->dest_w; x += 4) {
      const int32_t left = LV_MIN(dsc->dest_w - x, 4);
      uint32_t end[4] = {0};
      uint32_t from[4] = {0};
      uint32_t mask4 = 0;
      uint8_t *to = dest + 4 * x;
      const uint8_t *in = src + 4 * x;
      if (left < 4) {
        memcpy(end, to, 4 * left);
        to = (uint8_t *)end;
        memcpy(from, in, 4 * left);
        in = (const uint8_t *)from;
      }
      const u8x16 pixels = load(in);
      u8x16 by = alpha_of(pixels);
      if (mask != NULL) {
        if (left == 4) {
          memcpy(&mask4, mask + x, 4);
        } else {
          memcpy(&mask4, mask + x, left);
        }
        by = both(by, spread(mask4));
      } else if (faded) {
        by = both(by, all);
      }
      over(to, pixels, by);
      if (left < 4) {
        memcpy(dest + 4 * x, end, 4 * left);
      }
    }
    dest += dsc->dest_stride;
    src += dsc->src_stride;
    if (mask != NULL) {
      mask += dsc->mask_stride;
    }
  }
  return LV_RESULT_OK;
}

// Turns w by h pixels a quarter, into h by w ones. The strides are in bytes.
int fast_draw_rotate(const uint32_t *in, uint32_t *out, int32_t w, int32_t h, int32_t in_stride, int32_t out_stride,
                     int is_270) {
  in_stride /= 4;
  out_stride /= 4;
  // pixel x, y goes to row first_row + x * row_step, column first_column + y * column_step
  const int32_t row_step = is_270 ? out_stride : -out_stride;
  uint32_t *const first_row = is_270 ? out : out + (w - 1) * out_stride;
  int32_t y = 0;
  for (; y <= h - 4; y += 4) {
    const uint32_t *row[4];
    for (int i = 0; i < 4; i++) {
      row[i] = in + (is_270 ? y + 3 - i : y + i) * in_stride;  // the order they have side by side
    }
    uint32_t *to = first_row + (is_270 ? h - 4 - y : y);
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
    uint32_t *to = first_row + (is_270 ? h - 1 - y : y);
    for (int32_t x = 0; x < w; x++) {
      *to = in[y * in_stride + x];
      to += row_step;
    }
  }
  return LV_RESULT_OK;
}
