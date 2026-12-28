#include "linux_panel.h"

// A window or an Android app has neither a framebuffer nor a touch device
#if !defined(GUPPY_SDL) && !defined(__ANDROID__)

#include "engine_2d.h"
#include "logger.h"
#include "lvgl/lvgl_private.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {
constexpr const char *FRAMEBUFFER = "/dev/fb0";

// LVGL's driver keeps its own descriptor to itself
int framebuffer() {
  static const int fd = open(FRAMEBUFFER, O_RDWR | O_CLOEXEC);
  return fd;
}

// A turned picture straight to a 32 bit framebuffer. LVGL's driver turns it into
// a buffer, copies that, and waits for the panel before every frame.
lv_display_flush_cb_t driver_flush;
uint8_t *pixels_on_panel = nullptr;
uint32_t panel_stride = 0;

// The same by the 2D engine, while the processor draws on in the other buffer
constexpr int STRIPS = 2;
constexpr int STRIP_ROWS = LV_LINUX_FBDEV_BUFFER_SIZE;
constexpr int FREE_STRIP_ROWS = 80;  // where they take no memory: fewer turns for each picture
constexpr uint32_t ENGINE_REFR_PERIOD = 16;  // ms: the panel shows 60 frames per second
constexpr uint32_t SPARING_REFR_PERIOD = 33;
uint8_t *strips[STRIPS];
uint32_t screen_offset = 0;  // of the picture in the framebuffer's memory

bool flush_by_engine(lv_display_t *display, const lv_area_t &area, const lv_area_t &turned, const uint8_t *pixels) {
  static constexpr uint32_t TURNS[] = {C5_2D_TURN_0, C5_2D_TURN_270, C5_2D_TURN_180, C5_2D_TURN_90};
  c5_2d_job job{};
  job.op = C5_2D_COPY;
  job.turn = TURNS[lv_display_get_rotation(display)];
  job.alpha = 255;
  const int32_t w = lv_area_get_width(&area);
  if (!Engine2D::surface(pixels, w, lv_area_get_height(&area), w * 4, C5_2D_XRGB8888, &job.src)) {
    return false;
  }
  job.dst.buffer = C5_2D_SCREEN;
  job.dst.offset = screen_offset;
  job.dst.stride = panel_stride;
  job.dst.width = lv_display_get_original_horizontal_resolution(display);
  job.dst.height = lv_display_get_original_vertical_resolution(display);
  job.x = turned.x1;
  job.y = turned.y1;
  job.w = lv_area_get_width(&turned);
  job.h = lv_area_get_height(&turned);
  return Engine2D::submit(&job, 1);
}

void wait_for_engine(lv_display_t *) {
  static bool redrawn = false;
  if (!Engine2D::wait() && !redrawn) {  // what it had is missing on the screen
    redrawn = true;
    lv_async_call([](void *) { lv_obj_invalidate(lv_screen_active()); }, nullptr);
  }
}

void draw_by_engine(lv_display_t *display) {
  // the display is turned only later on
  const int32_t width = std::max(lv_display_get_horizontal_resolution(display), lv_display_get_vertical_resolution(display));
  const uint32_t size = width * (Engine2D::ready() && Engine2D::free_of_charge() > 0 ? FREE_STRIP_ROWS : STRIP_ROWS) * 4;
  if (!Engine2D::ready() || screen_offset % 64 != 0) {
    return;
  }
  for (auto &strip : strips) {
    strip = Engine2D::allocate(size);
    if (strip == nullptr) {
      LOG_ERROR("No memory for the 2D engine");
      return;
    }
  }
  lv_display_set_buffers(display, strips[0], strips[1], size, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_wait_cb(display, wait_for_engine);
  // it takes rows of a multiple of four pixels
  lv_display_add_event_cb(display, [](lv_event_t *e) {
    lv_area_t *area = lv_event_get_invalidated_area(e);
    area->x1 &= ~3;
    area->x2 |= 3;
  }, LV_EVENT_INVALIDATE_AREA, nullptr);
  Engine2D::draw_pictures();
}

void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
  const lv_display_rotation_t rotation = lv_display_get_rotation(display);
  lv_area_t turned = *area;
  lv_display_rotate_area(display, &turned);
  if (flush_by_engine(display, *area, turned, pixels)) {
    return;
  }
  if (rotation == LV_DISPLAY_ROTATION_0) {
    driver_flush(display, area, pixels);
    return;
  }
  const int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
  lv_draw_rotate(pixels, pixels_on_panel + turned.y1 * panel_stride + turned.x1 * 4, w, h, w * 4, panel_stride,
                 rotation, LV_COLOR_FORMAT_XRGB8888);
  lv_display_flush_ready(display);
}

void flush_directly(lv_display_t *display) {
  fb_var_screeninfo var;
  fb_fix_screeninfo fix;
  if (ioctl(framebuffer(), FBIOGET_VSCREENINFO, &var) == -1 || ioctl(framebuffer(), FBIOGET_FSCREENINFO, &fix) == -1 ||
      var.bits_per_pixel != 32 || var.red.offset != 16 || var.blue.offset != 0) {
    return;
  }
  void *map = mmap(nullptr, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, framebuffer(), 0);
  if (map == MAP_FAILED) {
    return;
  }
  panel_stride = fix.line_length;
  screen_offset = var.yoffset * panel_stride + var.xoffset * 4;
  pixels_on_panel = static_cast<uint8_t *>(map) + screen_offset;
  driver_flush = display->flush_cb;
  lv_display_set_flush_cb(display, flush);
  draw_by_engine(display);
}

int touch = -1;

struct Finger {
  lv_point_t at{};  // as the device gives it
  lv_indev_state_t state = LV_INDEV_STATE_RELEASED;
};
Finger finger;
lv_indev_state_t last_state = LV_INDEV_STATE_RELEASED;  // with the changes below
std::deque<Finger> changes;  // each down and up, or a quick tap would go unseen

void take_events() {
  input_event in;
  while (touch != -1 && read(touch, &in, sizeof(in)) == static_cast<ssize_t>(sizeof(in))) {
    if (in.type == EV_REL && in.code == REL_X) {
      finger.at.x += in.value;
    } else if (in.type == EV_REL && in.code == REL_Y) {
      finger.at.y += in.value;
    } else if (in.type == EV_ABS && (in.code == ABS_X || in.code == ABS_MT_POSITION_X)) {
      finger.at.x = in.value;
    } else if (in.type == EV_ABS && (in.code == ABS_Y || in.code == ABS_MT_POSITION_Y)) {
      finger.at.y = in.value;
    } else if (in.type == EV_ABS && in.code == ABS_MT_TRACKING_ID) {
      finger.state = in.value == -1 ? LV_INDEV_STATE_RELEASED : LV_INDEV_STATE_PRESSED;
    } else if (in.type == EV_KEY && (in.code == BTN_MOUSE || in.code == BTN_TOUCH)) {
      finger.state = in.value == 0 ? LV_INDEV_STATE_RELEASED : LV_INDEV_STATE_PRESSED;
    } else if (in.type == EV_SYN && in.code == SYN_REPORT && finger.state != last_state) {
      last_state = finger.state;
      changes.push_back(finger);
    }
  }
}
}

lv_display_t *LinuxPanel::create_display() {
  lv_display_t *display = lv_linux_fbdev_create();
  if (display == nullptr || lv_linux_fbdev_set_file(display, FRAMEBUFFER) != LV_RESULT_OK) {
    return nullptr;
  }
  unblank();  // and to the framebuffer's first picture
  flush_directly(display);
  return display;
}

void LinuxPanel::blank() {
  if (ioctl(framebuffer(), FBIOBLANK, FB_BLANK_NORMAL) == -1) {
    LOG_DEBUG("Failed to blank the display: {}", std::strerror(errno));
  }
}

void LinuxPanel::unblank() {
  if (ioctl(framebuffer(), FBIOBLANK, FB_BLANK_UNBLANK) == -1) {
    LOG_DEBUG("Failed to unblank the display: {}", std::strerror(errno));
  }

  fb_var_screeninfo info;
  if (ioctl(framebuffer(), FBIOGET_VSCREENINFO, &info) == -1) {
    LOG_DEBUG("Failed to read the display's settings: {}", std::strerror(errno));
    return;
  }
  info.yoffset = 0;
  if (ioctl(framebuffer(), FBIOPAN_DISPLAY, &info) == -1) {
    LOG_DEBUG("Failed to pan the display: {}", std::strerror(errno));
  }
}

void LinuxPanel::spare_processor(bool spare) {
  if (strips[STRIPS - 1] == nullptr) {
    return;  // LV_DEF_REFR_PERIOD, which is as slow
  }
  const uint32_t period = spare ? SPARING_REFR_PERIOD : ENGINE_REFR_PERIOD;
  lv_timer_set_period(lv_display_get_refr_timer(lv_display_get_default()), period);
  lv_timer_set_period(lv_anim_get_timer(), period);
  for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
    lv_timer_set_period(lv_indev_get_read_timer(indev), period);
  }
}

lv_indev_t *LinuxPanel::create_touch(const char *device) {
  touch = open(device, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (touch == -1) {
    LOG_ERROR("Failed to open the touch device {}: {}", device, std::strerror(errno));
  }
  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, &read_touch);
  LinuxPanel::spare_processor(false);
  return indev;
}

int LinuxPanel::touch_fd() {
  return touch;
}

bool LinuxPanel::touch_changed() {
  take_events();
  return !changes.empty();
}

void LinuxPanel::read_touch(lv_indev_t *, lv_indev_data_t *data) {
  take_events();
  Finger now{finger.at, last_state};
  if (!changes.empty()) {
    now = changes.front();
    changes.pop_front();
  }
  data->point.x = std::max<int32_t>(now.at.x, 0);
  data->point.y = std::max<int32_t>(now.at.y, 0);
  data->state = now.state;
  data->continue_reading = !changes.empty();
}

#endif
