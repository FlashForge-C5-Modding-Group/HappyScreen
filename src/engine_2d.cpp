#include "engine_2d.h"

#include "logger.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr const char *DEVICE = "/dev/c5_2d";

int device = -1;
c5_2d_info info{};
uint32_t last_fence = 0;
bool drawing = false;  // last_fence was not waited for yet
bool scales = false;   // the driver has C5_2D_IOC_SCALE
bool colours_too = false;  // and C5_2D_IOC_PALETTE
c5_2d_palette palette{};   // that it has

struct Buffer {
  uint8_t *pixels;
  size_t size;
  uint32_t id;
  uint32_t offset;
};
// The screen's second picture, with parts of it handed out as buffers
Buffer spare{};
std::vector<Buffer> buffers;

std::vector<Buffer>::iterator find(const uint8_t *pixels) {
  return std::find_if(buffers.begin(), buffers.end(), [pixels](const Buffer &b) { return b.pixels == pixels; });
}

Buffer from_driver(size_t size, uint32_t flags) {
  c5_2d_alloc request{};
  request.size = size;
  request.flags = flags;
  if (ioctl(device, C5_2D_IOC_ALLOC, &request) == -1) {
    return {};
  }
  void *map = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, device, request.buffer * sysconf(_SC_PAGESIZE));
  if (map == MAP_FAILED) {
    return {};
  }
  return {static_cast<uint8_t *>(map), size, request.buffer, 0};
}

// The first gap that is large enough
Buffer part_of_spare(size_t size) {
  uint32_t at = 0;
  for (bool moved = true; moved;) {
    moved = false;
    for (const Buffer &b : buffers) {
      if (b.id == spare.id && at < b.offset + b.size && b.offset < at + size) {
        at = b.offset + b.size;
        moved = true;
      }
    }
  }
  if (at + size > spare.size) {
    return {};
  }
  return {spare.pixels + at, size, spare.id, at};
}

void give_up(const char *what) {
  LOG_ERROR("The 2D engine failed to {}: {}. The processor draws from here on.", what, std::strerror(errno));
  close(device);
  device = -1;
  drawing = false;
}

void open_once() {
  static bool tried = false;
  if (tried) {
    return;
  }
  tried = true;
  device = open(DEVICE, O_RDWR | O_CLOEXEC);
  if (device == -1) {
    LOG_DEBUG("No 2D engine: {}", std::strerror(errno));
    return;
  }
  if (ioctl(device, C5_2D_IOC_INFO, &info) == -1 || info.version != C5_2D_VERSION) {
    LOG_ERROR("{} is of version {}, not {}", DEVICE, info.version, C5_2D_VERSION);
    close(device);
    device = -1;
    return;
  }
  scales = ioctl(device, C5_2D_IOC_SCALE, nullptr) == -1 && errno == EFAULT;
  colours_too = ioctl(device, C5_2D_IOC_PALETTE, nullptr) == -1 && errno == EFAULT;
  if (info.spare_size > 0) {
    spare = from_driver(info.spare_size, C5_2D_SPARE_PICTURE);
  }
  LOG_INFO("The 2D engine draws too, with {} kB of the screen's memory", spare.size / 1024);
}
}

bool Engine2D::ready() {
  open_once();
  return device != -1;
}

uint8_t *Engine2D::allocate(size_t size) {
  if (!ready()) {
    return nullptr;
  }
  // surfaces start at multiples of 64
  Buffer buffer = part_of_spare((size + 63) & ~static_cast<size_t>(63));
  if (buffer.pixels == nullptr) {
    buffer = from_driver(size, 0);
  }
  if (buffer.pixels != nullptr) {
    buffers.push_back(buffer);
  }
  return buffer.pixels;
}

size_t Engine2D::free_of_charge() {
  size_t left = spare.size;
  for (const Buffer &b : buffers) {
    left -= b.id == spare.id ? b.size : 0;
  }
  return left;
}

void Engine2D::release(uint8_t *pixels) {
  const auto buffer = find(pixels);
  if (buffer != buffers.end()) {
    if (buffer->id != spare.id) {
      munmap(buffer->pixels, buffer->size);
    }
    buffers.erase(buffer);
  }
}

bool Engine2D::surface(const uint8_t *pixels, int32_t w, int32_t h, uint32_t stride, uint32_t format, c5_2d_surface *to) {
  const auto buffer = find(pixels);
  if (device == -1 || buffer == buffers.end() || stride % 16 != 0) {
    return false;
  }
  to->buffer = buffer->id;
  to->offset = buffer->offset;
  to->stride = stride;
  to->width = w;
  to->height = h;
  to->format = format;
  return true;
}

uint32_t Engine2D::screen_size() {
  return info.screen_size;
}

bool Engine2D::submit(const c5_2d_job *jobs, size_t count) {
  if (device == -1) {
    return false;
  }
  c5_2d_submit request{};
  request.jobs = reinterpret_cast<uintptr_t>(jobs);
  request.count = count;
  if (ioctl(device, C5_2D_IOC_SUBMIT, &request) == -1) {
    give_up("take a job");
    return false;
  }
  last_fence = request.fence;
  drawing = true;
  return true;
}

static bool enlarge(const c5_2d_surface &from, const lv_draw_buf_t *to, uint32_t flags) {
  c5_2d_scale request{};
  c5_2d_job &job = request.job;
  job.src = from;
  if (!Engine2D::surface(to->data, to->header.w, to->header.h, to->header.stride, C5_2D_XRGB8888, &job.dst)) {
    return false;
  }
  job.op = C5_2D_COPY;
  job.alpha = 255;
  job.w = to->header.w;
  job.h = to->header.h;
  request.src_w = from.width;
  request.src_h = from.height;
  request.flags = flags;
  if (ioctl(device, C5_2D_IOC_SCALE, &request) == -1) {
    if (errno == EIO) {
      give_up("scale a picture");
    } else {
      LOG_ERROR("The 2D engine does not scale {}x{} to {}x{}: {}", from.width, from.height, to->header.w, to->header.h, std::strerror(errno));
    }
    return false;
  }
  last_fence = request.fence;
  drawing = true;
  return true;
}

bool Engine2D::palettes() {
  return ready() && colours_too;
}

bool Engine2D::scale(const lv_draw_buf_t *from, const lv_draw_buf_t *to, bool smooth) {
  c5_2d_surface source;
  return scales && surface(from->data, from->header.w, from->header.h, from->header.stride, C5_2D_XRGB8888, &source) &&
         enlarge(source, to, smooth ? C5_2D_SMOOTH : 0);
}

bool Engine2D::scale(const uint8_t *from, int32_t w, int32_t h, uint32_t stride, const uint32_t *colours, const lv_draw_buf_t *to) {
  c5_2d_surface source;
  if (!palettes() || !surface(from, w, h, stride, C5_2D_INDEX8, &source)) {
    return false;
  }
  c5_2d_palette now;
  std::transform(colours, colours + 256, now.colours, [](uint32_t colour) { return 0xff000000 | colour; });
  if (std::memcmp(&now, &palette, sizeof(now)) != 0) {
    if (ioctl(device, C5_2D_IOC_PALETTE, &now) == -1) {
      give_up("take a palette");
      return false;
    }
    palette = now;
  }
  return enlarge(source, to, 0);
}

bool Engine2D::wait() {
  if (!drawing) {
    return device != -1;
  }
  int result;
  do {
    result = ioctl(device, C5_2D_IOC_WAIT, &last_fence);
  } while (result == -1 && errno == EINTR);
  if (result == -1) {
    give_up("finish");
    return false;
  }
  drawing = false;
  return true;
}
