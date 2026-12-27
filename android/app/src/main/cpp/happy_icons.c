/*
 * Resolution-independent icons for the Android build.
 *
 * The desktop and printer builds compile assets/material (64px) or
 * assets/material_46 bitmaps; a phone or tablet screen wants them two to
 * five times that, and zooming a 64px bitmap up only blurs it. Here every
 * icon is instead its SVG (assets/material_svg, embedded by
 * embed_assets.cmake) behind an LV_COLOR_FORMAT_RAW_ALPHA descriptor of the
 * same name whose data is a happy_icon_src_t, and this decoder hands LVGL
 * each one drawn once, with nanosvg, at the size the screen needs: the 64px
 * the 800x480 layout was drawn for, scaled as the rest of the UI scales
 * (Theme::scale_r). Code that fits icons to their space only ever shrinks
 * them, so they stay sharp.
 *
 * The icons are masks coloured by style, as the C arrays are, so only the
 * drawing's alpha is kept.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl/lvgl.h"
#include "lvgl/lvgl_private.h"
#include <android/log.h>

#define NANOSVG_IMPLEMENTATION
#include "third_party/nanosvg/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "third_party/nanosvg/nanosvgrast.h"

// the size the 64px assets were drawn for on an 800x480 screen, per scale_r
// unit (scale_r: px * min(w / 480, h / 272); 800x480 gives 5/3)
#define BASE_PX_PER_R (64.0 * 3 / 5)
// never below the small screen's 46px set
#define MIN_PX 46
#define MAX_PX 1024

static int icon_px = 64;
static int nav_px = 40;

typedef struct {
  const void *src;
  lv_draw_buf_t *picture;
} entry_t;
static entry_t *entries;
static int n_entries, cap_entries;

// what an icon descriptor's data points at (embed_assets.cmake)
typedef struct {
  const char *svg;  // NUL-terminated
  size_t size;      // without the NUL
  int nav;          // a nav bar icon: drawn at nav_px
} happy_icon_src_t;

static int px_of(const lv_image_dsc_t *dsc) {
  return ((const happy_icon_src_t *)dsc->data)->nav ? nav_px : icon_px;
}

static lv_draw_buf_t *render(const lv_image_dsc_t *dsc) {
  const happy_icon_src_t *src = (const happy_icon_src_t *)dsc->data;
  // nsvgParse writes into its input
  char *text = malloc(src->size + 1);
  if (!text) return NULL;
  memcpy(text, src->svg, src->size + 1);
  NSVGimage *image = nsvgParse(text, "px", 96);
  free(text);
  if (!image) return NULL;

  const int n = px_of(dsc);
  lv_draw_buf_t *out = NULL;
  uint8_t *rgba = calloc((size_t)n * n, 4);
  NSVGrasterizer *rast = nsvgCreateRasterizer();
  if (rgba && rast && image->width > 0 && image->height > 0) {
    // fit the drawing's box into n x n, centred, as rsvg-convert -w -h does
    const float side = image->width > image->height ? image->width : image->height;
    const float scale = n / side;
    const float tx = (n - image->width * scale) / 2, ty = (n - image->height * scale) / 2;
    nsvgRasterize(rast, image, tx, ty, scale, rgba, n, n, n * 4);
    out = lv_draw_buf_create(n, n, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    for (int y = 0; out && y < n; y++) {
      uint8_t *row = out->data + (size_t)y * out->header.stride;
      for (int x = 0; x < n; x++) {
        row[x] = rgba[((size_t)y * n + x) * 4 + 3];
      }
    }
  }
  free(rgba);
  nsvgDeleteRasterizer(rast);
  nsvgDelete(image);
  return out;
}

static int is_ours(const void *src) {
  return lv_image_src_get_type(src) == LV_IMAGE_SRC_VARIABLE &&
         ((const lv_image_dsc_t *)src)->header.cf == LV_COLOR_FORMAT_RAW_ALPHA &&
         ((const lv_image_dsc_t *)src)->data_size == sizeof(happy_icon_src_t);
}

static lv_result_t icon_info(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc, lv_image_header_t *header) {
  LV_UNUSED(decoder);
  if (!is_ours(dsc->src)) return LV_RESULT_INVALID;
  header->cf = LV_COLOR_FORMAT_A8;
  header->w = px_of(dsc->src);
  header->h = px_of(dsc->src);
  header->stride = lv_draw_buf_width_to_stride(header->w, LV_COLOR_FORMAT_A8);
  return LV_RESULT_OK;
}

/* Drawn on first use and kept, outside LVGL's image cache. */
static lv_result_t icon_open(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc) {
  LV_UNUSED(decoder);
  if (!is_ours(dsc->src)) return LV_RESULT_INVALID;
  for (int i = 0; i < n_entries; i++) {
    if (entries[i].src == dsc->src) {
      dsc->decoded = entries[i].picture;
      return LV_RESULT_OK;
    }
  }
  lv_draw_buf_t *picture = render((const lv_image_dsc_t *)dsc->src);
  if (!picture) return LV_RESULT_INVALID;
  if (n_entries == cap_entries) {
    int cap = cap_entries ? cap_entries * 2 : 64;
    entry_t *grown = realloc(entries, sizeof(entry_t) * cap);
    if (!grown) {
      lv_draw_buf_destroy(picture);
      return LV_RESULT_INVALID;
    }
    entries = grown;
    cap_entries = cap;
  }
  entries[n_entries].src = dsc->src;
  entries[n_entries].picture = picture;
  n_entries++;
  dsc->decoded = picture;
  return LV_RESULT_OK;
}

void happy_icons_init(int hor_res, int ver_res) {
  // upright it is the same design on its side (Theme::scale_r)
  const double r = fmin(fmax(hor_res, ver_res) / 480.0, fmin(hor_res, ver_res) / 272.0);
  int px = (int)lround(BASE_PX_PER_R * r);
  icon_px = px < MIN_PX ? MIN_PX : px > MAX_PX ? MAX_PX : px;
  nav_px = icon_px;
  lv_image_decoder_t *d = lv_image_decoder_create();
  lv_image_decoder_set_info_cb(d, icon_info);
  lv_image_decoder_set_open_cb(d, icon_open);
  __android_log_print(ANDROID_LOG_INFO, "happyscreen", "icons at %dpx", icon_px);
}
