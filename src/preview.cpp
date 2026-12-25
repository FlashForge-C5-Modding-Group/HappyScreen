#include "preview.h"

#include "lvgl/src/misc/lv_gc.h"
#include "theme.h"

#include <fmt/core.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {

// "P120x90:/a/file.png": the file, to fit in 120 x 90
const char *parse(const char *source, int *w, int *h) {
  int path = 0;
  return std::sscanf(source, "P%dx%d:%n", w, h, &path) == 2 && path > 0 ? source + path : nullptr;
}

const char *path_of(const void *source) {
  if (source == nullptr || lv_img_src_get_type(source) != LV_IMG_SRC_FILE) {
    return nullptr;
  }
  int w, h;
  return parse(static_cast<const char *>(source), &w, &h);
}

void shrink_to_fit(int w, int h, lv_img_header_t *header) {
  const int from_w = header->w;
  const int from_h = header->h;
  if (from_w <= w && from_h <= h) {
    return;
  }
  // the side that decides is exactly as long as there is room, so that nothing
  // is left to zoom when it is drawn
  if (from_w * h > from_h * w) {
    header->w = w;
    header->h = std::max(1, from_h * w / from_w);
  } else {
    header->w = std::max(1, from_w * h / from_h);
    header->h = h;
  }
}

// Every pixel is the average of those it covers. In place: what is written is
// never ahead of what is still to be read.
void shrink(uint8_t *pixels, int from_w, int from_h, int w, int h) {
  // in units of 1/w and 1/h of a pixel
  for (int y = 0; y < h; y++) {
    const int top = y * from_h, bottom = top + from_h;
    for (int x = 0; x < w; x++) {
      const int left = x * from_w, right = left + from_w;
      uint64_t sum[3] = {0, 0, 0};
      uint64_t alpha = 0;
      for (int sy = top / h; sy * h < bottom; sy++) {
        const uint64_t part_y = std::min(bottom, (sy + 1) * h) - std::max(top, sy * h);
        for (int sx = left / w; sx * w < right; sx++) {
          const uint8_t *from = pixels + 4 * (static_cast<size_t>(sy) * from_w + sx);
          const uint64_t part = part_y * (std::min(right, (sx + 1) * w) - std::max(left, sx * w)) * from[3];
          alpha += part;
          for (int c = 0; c < 3; c++) {
            sum[c] += part * from[c];
          }
        }
      }
      uint8_t *to = pixels + 4 * (static_cast<size_t>(y) * w + x);
      for (int c = 0; c < 3; c++) {
        to[c] = alpha == 0 ? 0 : (sum[c] + alpha / 2) / alpha;
      }
      const uint64_t area = static_cast<uint64_t>(from_w) * from_h;
      to[3] = (alpha + area / 2) / area;
    }
  }
}

lv_res_t info(lv_img_decoder_t *, const void *source, lv_img_header_t *header) {
  const char *path = path_of(source);
  if (path == nullptr || lv_img_decoder_get_info(("A:" + std::string(path)).c_str(), header) != LV_RES_OK) {
    return LV_RES_INV;
  }
  int w, h;
  parse(static_cast<const char *>(source), &w, &h);
  shrink_to_fit(w, h, header);
  return LV_RES_OK;
}

lv_res_t open(lv_img_decoder_t *, lv_img_decoder_dsc_t *dsc) {
  lv_img_decoder_dsc_t file;
  if (lv_img_decoder_open(&file, ("A:" + std::string(path_of(dsc->src))).c_str(), dsc->color, dsc->frame_id) != LV_RES_OK) {
    return LV_RES_INV;
  }
  auto *pixels = const_cast<uint8_t *>(file.img_data);
  file.img_data = nullptr;  // ours now
  const int w = dsc->header.w, h = dsc->header.h;
  if (pixels != nullptr && (w < file.header.w || h < file.header.h)) {
    shrink(pixels, file.header.w, file.header.h, w, h);
    if (void *smaller = lv_mem_realloc(pixels, static_cast<size_t>(w) * h * 4)) {
      pixels = static_cast<uint8_t *>(smaller);
    }
  }
  lv_img_decoder_close(&file);
  dsc->img_data = pixels;
  return pixels != nullptr ? LV_RES_OK : LV_RES_INV;
}

void close(lv_img_decoder_t *, lv_img_decoder_dsc_t *dsc) {
  lv_mem_free(const_cast<uint8_t *>(dsc->img_data));
  dsc->img_data = nullptr;
}

void add_decoder() {
  static bool added = false;
  if (!added) {
    added = true;
    lv_img_decoder_t *decoder = lv_img_decoder_create();
    lv_img_decoder_set_info_cb(decoder, info);
    lv_img_decoder_set_open_cb(decoder, open);
    lv_img_decoder_set_close_cb(decoder, close);
  }
}

}  // namespace

void Preview::show(lv_obj_t *img, const std::string &path, int w, int h) {
  static_assert(LV_COLOR_DEPTH == 32, "shrink() takes 4 bytes a pixel");
  if (w <= Theme::FIT_MARGIN || h <= Theme::FIT_MARGIN) {
    return;  // not laid out yet
  }
  add_decoder();
  const std::string source = fmt::format("P{}x{}:{}", w - Theme::FIT_MARGIN, h - Theme::FIT_MARGIN, path);
  const bool shown = path_of(lv_img_get_src(img)) != nullptr;
  const std::string old = shown ? static_cast<const char *>(lv_img_get_src(img)) : "";
  if (old != source) {
    lv_img_set_src(img, source.c_str());
    if (shown) {
      lv_img_cache_invalidate_src(old.c_str());
    }
  }
  Theme::fit_img(img, w, h, 2 * LV_IMG_ZOOM_NONE);
}

std::string Preview::path(lv_obj_t *img) {
  const char *path = path_of(lv_img_get_src(img));
  return path != nullptr ? path : "";
}

void Preview::forget(const std::string &path) {
  _lv_img_cache_entry_t *cache = LV_GC_ROOT(_lv_img_cache_array);
  for (int i = 0; i < LV_IMG_CACHE_DEF_SIZE; i++) {
    const char *cached = path_of(cache[i].dec_dsc.src);
    if (cached != nullptr && path == cached) {
      lv_img_cache_invalidate_src(std::string(static_cast<const char *>(cache[i].dec_dsc.src)).c_str());
    }
  }
}
