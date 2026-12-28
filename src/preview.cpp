#include "preview.h"

#include "engine_2d.h"
#include "theme.h"

#include <fmt/format.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

namespace {

// "P:120x90:/a/file.png": the file, to fit in 120 x 90
const char *parse(const char *source, int *w, int *h) {
  int path = 0;
  return std::sscanf(source, "P:%dx%d:%n", w, h, &path) == 2 && path > 0 ? source + path : nullptr;
}

const char *path_of(const void *source) {
  if (source == nullptr || lv_image_src_get_type(source) != LV_IMAGE_SRC_FILE) {
    return nullptr;
  }
  int w, h;
  return parse(static_cast<const char *>(source), &w, &h);
}

// what LVGL has decoded, or may have
std::set<std::string> kept;

void drop(const std::string &source) {
  lv_image_cache_drop(source.c_str());
  lv_image_cache_drop(("A:" + std::string(path_of(source.c_str()))).c_str());  // its own size
}

// as large as there is room, enlarged 2x at most
void fit(int w, int h, lv_image_header_t *header) {
  const int from_w = header->w;
  const int from_h = header->h;
  w = std::min(w, 2 * from_w);
  h = std::min(h, 2 * from_h);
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

// Every pixel is the average of those it covers.
void shrink(const lv_draw_buf_t *from_buf, lv_draw_buf_t *to_buf) {
  const int from_w = from_buf->header.w, from_h = from_buf->header.h;
  const int w = to_buf->header.w, h = to_buf->header.h;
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
          const uint8_t *from = from_buf->data + static_cast<size_t>(sy) * from_buf->header.stride + 4 * sx;
          const uint64_t part = part_y * (std::min(right, (sx + 1) * w) - std::max(left, sx * w)) * from[3];
          alpha += part;
          for (int c = 0; c < 3; c++) {
            sum[c] += part * from[c];
          }
        }
      }
      uint8_t *to = to_buf->data + static_cast<size_t>(y) * to_buf->header.stride + 4 * x;
      for (int c = 0; c < 3; c++) {
        to[c] = alpha == 0 ? 0 : (sum[c] + alpha / 2) / alpha;
      }
      const uint64_t area = static_cast<uint64_t>(from_w) * from_h;
      to[3] = (alpha + area / 2) / area;
    }
  }
}

// Every pixel is a mix of the four it lies between.
void enlarge(const lv_draw_buf_t *from_buf, lv_draw_buf_t *to_buf) {
  const int from_w = from_buf->header.w, from_h = from_buf->header.h;
  const int w = to_buf->header.w, h = to_buf->header.h;
  // where the middle of a pixel lies between those of the original, in 1/256
  auto place = [](int at, int size, int from_size) {
    return std::clamp((2 * at + 1) * from_size * 128 / size - 128, 0, (from_size - 1) * 256);
  };
  for (int y = 0; y < h; y++) {
    const int sy = place(y, h, from_h);
    const uint8_t *above = from_buf->data + static_cast<size_t>(sy >> 8) * from_buf->header.stride;
    const uint8_t *below = (sy >> 8) + 1 < from_h ? above + from_buf->header.stride : above;
    uint8_t *to = to_buf->data + static_cast<size_t>(y) * to_buf->header.stride;
    for (int x = 0; x < w; x++, to += 4) {
      const int sx = place(x, w, from_w);
      const int left = 4 * (sx >> 8), right = (sx >> 8) + 1 < from_w ? left + 4 : left;
      const uint8_t *from[4] = {above + left, above + right, below + left, below + right};
      const uint32_t part_x = sx & 255, part_y = sy & 255;
      const uint32_t part[4] = {(256 - part_x) * (256 - part_y), part_x * (256 - part_y),
                                (256 - part_x) * part_y, part_x * part_y};
      uint32_t alpha = 0;  // up to 255 * 65536
      for (int i = 0; i < 4; i++) {
        alpha += part[i] * from[i][3];
      }
      for (int c = 0; c < 3; c++) {
        uint64_t sum = 0;
        for (int i = 0; i < 4; i++) {
          sum += static_cast<uint64_t>(part[i] * from[i][3]) * from[i][c];
        }
        to[c] = alpha == 0 ? 0 : (sum + alpha / 2) / alpha;
      }
      to[3] = (alpha + 32768) >> 16;
    }
  }
}

lv_result_t info(lv_image_decoder_t *, lv_image_decoder_dsc_t *dsc, lv_image_header_t *header) {
  const char *path = path_of(dsc->src);
  if (path == nullptr || lv_image_decoder_get_info(("A:" + std::string(path)).c_str(), header) != LV_RESULT_OK) {
    return LV_RESULT_INVALID;
  }
  int w, h;
  parse(static_cast<const char *>(dsc->src), &w, &h);
  fit(w, h, header);
  header->stride = header->w * 4;
  return LV_RESULT_OK;
}

lv_result_t open(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc) {
  lv_image_decoder_dsc_t file;
  lv_image_decoder_args_t args{};
  args.no_cache = true;
  args.stride_align = false;
  if (lv_image_decoder_open(&file, ("A:" + std::string(path_of(dsc->src))).c_str(), &args) != LV_RESULT_OK) {
    return LV_RESULT_INVALID;
  }
  lv_draw_buf_t *picture = nullptr;
  if (file.decoded != nullptr && file.decoded->header.cf == LV_COLOR_FORMAT_ARGB8888) {
    picture = Engine2D::create_picture(dsc->header.w, dsc->header.h);
    if (picture != nullptr) {
      if (dsc->header.w > file.decoded->header.w || dsc->header.h > file.decoded->header.h) {
        enlarge(file.decoded, picture);
      } else {
        shrink(file.decoded, picture);
      }
    }
  }
  lv_image_decoder_close(&file);
  if (picture == nullptr) {
    return LV_RESULT_INVALID;
  }
  // a GPU's copy is told apart by where this is in memory, which another may get
  // once it has made room
  static uint16_t serial = 0;
  picture->header.reserved_2 = ++serial;
  dsc->decoded = picture;
  if (dsc->args.no_cache || !lv_image_cache_is_enabled()) {
    return LV_RESULT_OK;
  }
  lv_image_cache_data_t key{};
  key.src_type = dsc->src_type;
  key.src = dsc->src;
  key.slot.size = picture->data_size;
  dsc->cache_entry = lv_image_decoder_add_to_cache(decoder, &key, picture, nullptr);
  if (dsc->cache_entry == nullptr) {
    lv_draw_buf_destroy(picture);
    dsc->decoded = nullptr;
    return LV_RESULT_INVALID;
  }
  return LV_RESULT_OK;
}

void close(lv_image_decoder_t *, lv_image_decoder_dsc_t *dsc) {
  if (dsc->args.no_cache || !lv_image_cache_is_enabled()) {
    lv_draw_buf_destroy(const_cast<lv_draw_buf_t *>(dsc->decoded));
  }
}

// LVGL opens a file before it asks who can decode it, so "P:" has to be a drive.
void add_drive() {
  static lv_fs_drv_t drive;
  lv_fs_drv_init(&drive);
  drive.letter = 'P';
  drive.open_cb = [](lv_fs_drv_t *, const char *path, lv_fs_mode_t) -> void * {
    const char *file = std::strchr(path, ':');  // after the size
    return file == nullptr ? nullptr : std::fopen(file + 1, "rb");
  };
  drive.close_cb = [](lv_fs_drv_t *, void *file) {
    std::fclose(static_cast<std::FILE *>(file));
    return LV_FS_RES_OK;
  };
  drive.read_cb = [](lv_fs_drv_t *, void *file, void *to, uint32_t size, uint32_t *got) {
    *got = std::fread(to, 1, size, static_cast<std::FILE *>(file));
    return LV_FS_RES_OK;
  };
  drive.seek_cb = [](lv_fs_drv_t *, void *file, uint32_t to, lv_fs_whence_t from) {
    const int whence = from == LV_FS_SEEK_SET ? SEEK_SET : from == LV_FS_SEEK_CUR ? SEEK_CUR : SEEK_END;
    return std::fseek(static_cast<std::FILE *>(file), to, whence) == 0 ? LV_FS_RES_OK : LV_FS_RES_UNKNOWN;
  };
  drive.tell_cb = [](lv_fs_drv_t *, void *file, uint32_t *at) {
    *at = std::ftell(static_cast<std::FILE *>(file));
    return LV_FS_RES_OK;
  };
  lv_fs_drv_register(&drive);
}

void add_decoder() {
  static bool added = false;
  if (!added) {
    added = true;
    add_drive();
    lv_image_decoder_t *decoder = lv_image_decoder_create();
    lv_image_decoder_set_info_cb(decoder, info);
    lv_image_decoder_set_open_cb(decoder, open);
    lv_image_decoder_set_close_cb(decoder, close);
  }
}

}  // namespace

void Preview::show(lv_obj_t *img, const std::string &path, int w, int h) {
  if (w <= Theme::FIT_MARGIN || h <= Theme::FIT_MARGIN) {
    return;  // not laid out yet
  }
  add_decoder();
  const std::string source = fmt::format("P:{}x{}:{}", w - Theme::FIT_MARGIN, h - Theme::FIT_MARGIN, path);
  const bool shown = path_of(lv_image_get_src(img)) != nullptr;
  const std::string old = shown ? static_cast<const char *>(lv_image_get_src(img)) : "";
  if (old != source) {
    lv_image_set_src(img, source.c_str());
    if (shown) {
      drop(old);
      kept.erase(old);
    }
    kept.insert(source);
  }
  Theme::fit_img(img, w, h);
}

std::string Preview::path(lv_obj_t *img) {
  const char *path = path_of(lv_image_get_src(img));
  return path != nullptr ? path : "";
}

void Preview::forget(const std::string &path) {
  for (auto source = kept.begin(); source != kept.end();) {
    if (path == path_of(source->c_str())) {
      drop(*source);
      source = kept.erase(source);
    } else {
      ++source;
    }
  }
}
