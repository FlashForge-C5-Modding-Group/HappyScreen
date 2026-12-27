#include "engine_2d.h"

#include "lvgl/lvgl_private.h"

namespace {
constexpr int BY_PROCESSOR = 1;    // the number of LVGL's own draw unit
constexpr int MIN_PIXELS = 1500;   // fewer take the processor less than handing them over
constexpr int LINE = 64;           // bytes of the processor's cache that go together

// Pictures of the strip that is being drawn. The engine gets them at its end, all at
// once. What LVGL draws on top of one waits until then.
struct Waiting {
  lv_draw_task_t *task;
  lv_image_decoder_dsc_t picture;  // open, so that it stays in memory
};
constexpr int MOST = 16;
Waiting waiting[MOST];
c5_2d_job jobs[MOST];
int count = 0;

void finish() {
  const bool drawn = Engine2D::submit(jobs, count) && Engine2D::wait();
  for (int i = 0; i < count; i++) {
    lv_image_decoder_close(&waiting[i].picture);
    if (drawn) {
      waiting[i].task->state = LV_DRAW_TASK_STATE_FINISHED;
    } else {
      waiting[i].task->preferred_draw_unit_id = BY_PROCESSOR;
      waiting[i].task->state = LV_DRAW_TASK_STATE_WAITING;
    }
  }
  count = 0;
}

// false: the processor has to
bool take(lv_layer_t *layer, lv_draw_task_t *task) {
  const auto *look = static_cast<const lv_draw_image_dsc_t *>(task->draw_dsc);
  lv_area_t area;
  if (!lv_area_intersect(&area, &task->area, &task->clip_area) || !lv_area_intersect(&area, &area, &layer->buf_area)) {
    return false;
  }
  Waiting &next = waiting[count];
  if (lv_image_decoder_open(&next.picture, look->src, nullptr) != LV_RESULT_OK) {
    return false;
  }
  const lv_draw_buf_t *from = next.picture.decoded, *to = layer->draw_buf;
  c5_2d_job job{};
  job.op = C5_2D_BLEND;
  job.alpha = look->opa;
  job.x = area.x1 - layer->buf_area.x1;
  job.y = area.y1 - layer->buf_area.y1;
  job.w = lv_area_get_width(&area);
  job.h = lv_area_get_height(&area);
  job.src_x = area.x1 - task->area.x1;
  job.src_y = area.y1 - task->area.y1;
  if (from == nullptr || from->header.cf != LV_COLOR_FORMAT_ARGB8888 || job.src_x + job.w > from->header.w ||
      job.src_y + job.h > from->header.h ||
      !Engine2D::surface(from->data, from->header.w, from->header.h, from->header.stride, C5_2D_ARGB8888, &job.src) ||
      !Engine2D::surface(to->data, lv_area_get_width(&layer->buf_area), lv_area_get_height(&layer->buf_area), to->header.stride,
                         C5_2D_XRGB8888, &job.dst)) {
    lv_image_decoder_close(&next.picture);
    return false;
  }
  next.task = task;
  jobs[count++] = job;
  return true;
}

int32_t dispatch(lv_draw_unit_t *unit, lv_layer_t *layer) {
  if (layer->parent != nullptr) {
    return LV_DRAW_UNIT_IDLE;
  }
  int32_t taken = 0;
  lv_draw_task_t *task = nullptr;
  while (count < MOST && (task = lv_draw_get_next_available_task(layer, task, unit->idx)) != nullptr) {
    if (take(layer, task)) {
      task->state = LV_DRAW_TASK_STATE_IN_PROGRESS;
    } else {
      task->preferred_draw_unit_id = BY_PROCESSOR;
    }
    taken++;
  }
  if (count > 0 && (count == MOST || layer->all_tasks_added)) {
    finish();
    taken++;
  }
  if (taken == 0) {
    return LV_DRAW_UNIT_IDLE;
  }
  lv_draw_dispatch_request();
  return taken;
}

// Whether the engine takes a task, asked as soon as there is one
int32_t evaluate(lv_draw_unit_t *unit, lv_draw_task_t *task) {
  if (task->type != LV_DRAW_TASK_TYPE_IMAGE || !Engine2D::ready()) {
    return 0;
  }
  const auto *look = static_cast<const lv_draw_image_dsc_t *>(task->draw_dsc);
  const lv_layer_t *layer = look->base.layer;
  lv_area_t area;
  c5_2d_surface target;
  if (look->header.cf != LV_COLOR_FORMAT_ARGB8888 || lv_image_src_get_type(look->src) != LV_IMAGE_SRC_FILE ||
      look->rotation != 0 || look->scale_x != LV_SCALE_NONE || look->scale_y != LV_SCALE_NONE || look->skew_x != 0 ||
      look->skew_y != 0 || look->clip_radius != 0 || look->recolor_opa > LV_OPA_MIN || look->tile || look->colorkey != nullptr ||
      look->bitmap_mask_src != nullptr || look->blend_mode != LV_BLEND_MODE_NORMAL || layer->parent != nullptr ||
      layer->draw_buf == nullptr || layer->draw_buf->header.cf != LV_COLOR_FORMAT_XRGB8888 ||
      !lv_area_intersect(&area, &task->area, &task->clip_area) || lv_area_get_size(&area) < MIN_PIXELS ||
      !Engine2D::surface(layer->draw_buf->data, 1, 1, layer->draw_buf->header.stride, C5_2D_XRGB8888, &target)) {
    return 0;
  }
  task->preference_score = 50;
  task->preferred_draw_unit_id = unit->idx;
  // The processor must not write next to it meanwhile, in what its cache holds together
  constexpr int32_t PIXELS = LINE / 4;
  const lv_area_t &all = layer->buf_area;
  if (layer->draw_buf->header.stride % LINE == 0) {
    area.x1 = all.x1 + (area.x1 - all.x1) / PIXELS * PIXELS;
    area.x2 = all.x1 + (area.x2 - all.x1) / PIXELS * PIXELS + PIXELS - 1;
  } else {
    area.x1 = all.x1;
    area.x2 = all.x2;
    area.y1--;
    area.y2++;
  }
  task->_real_area = area;
  return 0;
}

lv_draw_buf_handlers_t *engine_memory() {
  static lv_draw_buf_handlers_t handlers;
  static bool made = false;
  if (!made) {
    made = true;
    handlers = *lv_draw_buf_get_image_handlers();
    handlers.buf_malloc_cb = [](size_t size, lv_color_format_t) -> void * { return Engine2D::allocate(size); };
    handlers.buf_free_cb = [](void *pixels) { Engine2D::release(static_cast<uint8_t *>(pixels)); };
  }
  return &handlers;
}
}  // namespace

lv_draw_buf_t *Engine2D::create_picture(uint32_t w, uint32_t h) {
  lv_draw_buf_t *picture = nullptr;
  if (ready()) {
    picture = lv_draw_buf_create_ex(engine_memory(), w, h, LV_COLOR_FORMAT_ARGB8888, (w * 4 + 15) & ~15u);
  }
  return picture != nullptr ? picture : lv_draw_buf_create(w, h, LV_COLOR_FORMAT_ARGB8888, LV_STRIDE_AUTO);
}

void Engine2D::draw_pictures() {
  lv_draw_unit_t *unit = static_cast<lv_draw_unit_t *>(lv_draw_create_unit(sizeof(lv_draw_unit_t)));
  unit->name = "ENGINE";
  unit->evaluate_cb = evaluate;
  unit->dispatch_cb = dispatch;
}
