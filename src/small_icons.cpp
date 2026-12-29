#include "small_icons.h"

#include "lvgl/lvgl_private.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace {
constexpr size_t MOST = 200;  // more than all there are, unless something is zoomed step by step

using Key = std::tuple<const void *, int32_t, int32_t>;
std::map<Key, lv_draw_buf_t *> copies;

// Every pixel is the average of those it covers
lv_draw_buf_t *smaller(const lv_image_dsc_t &icon, int32_t w, int32_t h) {
  lv_draw_buf_t *copy = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
  if (copy == nullptr) {
    return nullptr;
  }
  const int32_t from_w = icon.header.w, from_h = icon.header.h;
  const uint64_t area = static_cast<uint64_t>(from_w) * from_h;
  // in units of 1/w and 1/h of a pixel
  for (int32_t y = 0; y < h; y++) {
    const int32_t top = y * from_h, bottom = top + from_h;
    for (int32_t x = 0; x < w; x++) {
      const int32_t left = x * from_w, right = left + from_w;
      uint64_t sum = 0;
      for (int32_t sy = top / h; sy * h < bottom; sy++) {
        const uint8_t *row = icon.data + static_cast<size_t>(sy) * icon.header.stride;
        const uint64_t part_y = std::min(bottom, (sy + 1) * h) - std::max(top, sy * h);
        for (int32_t sx = left / w; sx * w < right; sx++) {
          sum += part_y * (std::min(right, (sx + 1) * w) - std::max(left, sx * w)) * row[sx];
        }
      }
      copy->data[static_cast<size_t>(y) * copy->header.stride + x] = static_cast<uint8_t>((sum + area / 2) / area);
    }
  }
  return copy;
}

// Asked about each new task. One for an icon that is to be made smaller becomes one for its copy
int32_t evaluate(lv_draw_unit_t *, lv_draw_task_t *task) {
  if (task->type != LV_DRAW_TASK_TYPE_IMAGE) {
    return 0;
  }
  auto *look = static_cast<lv_draw_image_dsc_t *>(task->draw_dsc);
  // Those of the program, which stay as they are
  constexpr uint32_t CHANGES = LV_IMAGE_FLAGS_MODIFIABLE | LV_IMAGE_FLAGS_ALLOCATED;
  if (look->header.cf != LV_COLOR_FORMAT_A8 || lv_image_src_get_type(look->src) != LV_IMAGE_SRC_VARIABLE ||
      (look->header.flags & CHANGES) != 0 || look->scale_x != look->scale_y || look->scale_x >= LV_SCALE_NONE ||
      look->rotation != 0 || look->skew_x != 0 || look->skew_y != 0 || look->tile || look->clip_radius != 0 ||
      look->bitmap_mask_src != nullptr || look->colorkey != nullptr) {
    return 0;
  }
  const int32_t w = look->header.w * look->scale_x / LV_SCALE_NONE, h = look->header.h * look->scale_y / LV_SCALE_NONE;
  if (w < 1 || h < 1) {
    return 0;
  }
  const Key key{look->src, w, h};
  auto found = copies.find(key);
  if (found == copies.end()) {
    lv_draw_buf_t *copy = copies.size() < MOST ? smaller(*static_cast<const lv_image_dsc_t *>(look->src), w, h) : nullptr;
    if (copy == nullptr) {
      return 0;
    }
    found = copies.emplace(key, copy).first;
  }
  // it is scaled about its pivot
  const auto start = [look](int32_t pivot) { return pivot - (pivot * look->scale_x + LV_SCALE_NONE / 2) / LV_SCALE_NONE; };
  const int32_t x = task->area.x1 + start(look->pivot.x), y = task->area.y1 + start(look->pivot.y);
  look->src = found->second;
  look->header = found->second->header;
  look->scale_x = look->scale_y = LV_SCALE_NONE;
  look->pivot = {0, 0};
  task->area = {x, y, x + w - 1, y + h - 1};
  look->image_area = task->area;
  task->_real_area = task->area;
  return 0;
}
}  // namespace

void SmallIcons::keep() {
  auto *unit = static_cast<lv_draw_unit_t *>(lv_draw_create_unit(sizeof(lv_draw_unit_t)));
  unit->name = "ICONS";
  unit->evaluate_cb = evaluate;
  unit->dispatch_cb = [](lv_draw_unit_t *, lv_layer_t *) -> int32_t { return LV_DRAW_UNIT_IDLE; };
  // Between two pictures nobody uses them
  lv_display_add_event_cb(lv_display_get_default(), [](lv_event_t *) {
    if (copies.size() >= MOST) {
      for (const auto &one : copies) {
        lv_draw_buf_destroy(one.second);
      }
      copies.clear();
    }
  }, LV_EVENT_REFR_READY, nullptr);
}
