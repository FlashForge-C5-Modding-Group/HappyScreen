// fast_draw against LVGL's own drawing, pixel by pixel.
//   test_fast_draw --speed   how long each of them takes
#include "fast_draw.h"

#include "lvgl/lvgl_private.h"
#include "lvgl/src/draw/sw/blend/lv_draw_sw_blend_private.h"
#include "lvgl/src/draw/sw/blend/lv_draw_sw_blend_to_rgb888.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

// fast_draw_off.c: LVGL's same functions, without lv_conf.h's hooks
extern "C" {
void plain_blend_color(lv_draw_sw_blend_fill_dsc_t *dsc, uint32_t dest_px_size);
void plain_blend_image(lv_draw_sw_blend_image_dsc_t *dsc, uint32_t dest_px_size);
}

static constexpr int W = 61;
static constexpr int H = 13;
static std::mt19937 rng(5);

static int number(int from, int to) {
  return std::uniform_int_distribution<int>(from, to)(rng);
}

// none, full, about full, or anything: the cases the drawing tells apart
static lv_opa_t opacity() {
  const int kind = number(0, 5);
  return kind == 0 ? 0 : kind < 3 ? 255 : kind == 3 ? number(250, 255) : number(0, 255);
}

static lv_color_t colour() {
  return lv_color_make(number(0, 255), number(0, 255), number(0, 255));
}

struct Case {
  std::vector<uint32_t> before, src;
  std::vector<lv_opa_t> mask;
  int w, h, x, y;
  bool masked, image;
  lv_opa_t opa;
  lv_color_t colour;
  lv_color_format_t format;

  Case(int width, int height) : before(width * height), src(width * height), mask(width * height), w(width), h(height) {}

  void blend(std::vector<uint32_t> &dest, int stride, bool plain) const {
    if (image) {
      lv_draw_sw_blend_image_dsc_t dsc;
      std::memset(&dsc, 0, sizeof(dsc));
      dsc.dest_buf = &dest[y * stride + x];
      dsc.dest_w = w;
      dsc.dest_h = h;
      dsc.dest_stride = stride * 4;
      dsc.mask_buf = masked ? mask.data() : nullptr;
      dsc.mask_stride = stride;
      dsc.src_buf = src.data();
      dsc.src_stride = stride * 4;
      dsc.src_color_format = format;
      dsc.opa = opa;
      dsc.blend_mode = LV_BLEND_MODE_NORMAL;
      (plain ? plain_blend_image : lv_draw_sw_blend_image_to_rgb888)(&dsc, 4);
      return;
    }
    lv_draw_sw_blend_fill_dsc_t dsc;
    std::memset(&dsc, 0, sizeof(dsc));
    dsc.dest_buf = &dest[y * stride + x];
    dsc.dest_w = w;
    dsc.dest_h = h;
    dsc.dest_stride = stride * 4;
    dsc.mask_buf = masked ? mask.data() : nullptr;
    dsc.mask_stride = stride;
    dsc.color = colour;
    dsc.opa = opa;
    (plain ? plain_blend_color : lv_draw_sw_blend_color_to_rgb888)(&dsc, 4);
  }
};

static void compare_blending() {
  for (int run = 0; run < 40000; run++) {
    Case c(W, H);
    for (int i = 0; i < W * H; i++) {
      c.before[i] = rng() | 0xFF000000;
      c.src[i] = (rng() & 0xFFFFFF) | static_cast<uint32_t>(opacity()) << 24;
    }
    // in stretches, as edges and glyphs are
    for (int i = 0; i < W * H;) {
      const lv_opa_t value = opacity();
      for (int n = number(1, 9); n > 0 && i < W * H; n--) {
        c.mask[i++] = value;
      }
    }
    c.x = number(0, W - 1);
    c.y = number(0, H - 1);
    c.w = number(1, W - c.x);
    c.h = number(1, H - c.y);
    c.masked = number(0, 2) != 0;
    c.image = number(0, 1) != 0;
    c.format = number(0, 1) ? LV_COLOR_FORMAT_ARGB8888 : LV_COLOR_FORMAT_XRGB8888;
    c.opa = number(0, 1) ? 255 : number(3, 255);
    c.colour = colour();
    std::vector<uint32_t> ours = c.before, theirs = c.before;
    c.blend(theirs, W, true);
    c.blend(ours, W, false);
    for (int i = 0; i < W * H; i++) {
      if (ours[i] != theirs[i]) {
        std::printf("run %d pixel %d,%d: %08x not %08x (opa %d mask %d image %d format %d)\n", run, i % W, i / W, ours[i],
                    theirs[i], c.opa, c.masked, c.image, c.format);
        assert(false);
      }
    }
  }
}

static void compare_turning() {
  for (const bool is_270 : {false, true}) {
    for (int run = 0; run < 3000; run++) {
      const int w = number(1, 60), h = number(1, 60);
      const int in_stride = w + number(0, 3), out_stride = h + number(0, 3);
      std::vector<uint32_t> in(in_stride * h), out(out_stride * w), expected(out_stride * w);
      for (auto &p : in) {
        p = rng();
      }
      for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
          expected[is_270 ? x * out_stride + h - 1 - y : (w - 1 - x) * out_stride + y] = in[y * in_stride + x];
        }
      }
      lv_draw_rotate(in.data(), out.data(), w, h, in_stride * 4, out_stride * 4,
                     is_270 ? LV_DISPLAY_ROTATION_270 : LV_DISPLAY_ROTATION_90, LV_COLOR_FORMAT_XRGB8888);
      assert(out == expected);
    }
  }
}

template <typename F>
static double ms(F work) {
  const auto start = std::chrono::steady_clock::now();
  work();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

static void speed() {
  constexpr int SW = 800;
  constexpr int SH = 60;
  constexpr int TIMES = 80;  // ten full screens
  Case c(SW, SH);
  c.x = c.y = 0;
  for (int i = 0; i < SW * SH; i++) {
    c.before[i] = rng() | 0xFF000000;
    c.src[i] = (rng() & 0xFFFFFF) | static_cast<uint32_t>(opacity()) << 24;
    c.mask[i] = opacity();
  }
  c.colour = colour();
  const struct {
    const char *name;
    bool image, masked;
    lv_opa_t opa;
    lv_color_format_t format;
  } kinds[] = {
    {"masked fill (text)", false, true, 255, LV_COLOR_FORMAT_UNKNOWN},
    {"faded text", false, true, 120, LV_COLOR_FORMAT_UNKNOWN},
    {"see-through map", true, false, 120, LV_COLOR_FORMAT_XRGB8888},
    {"masked map", true, true, 255, LV_COLOR_FORMAT_XRGB8888},
    {"picture with alpha", true, false, 255, LV_COLOR_FORMAT_ARGB8888},
  };
  for (const auto &kind : kinds) {
    c.image = kind.image;
    c.masked = kind.masked;
    c.opa = kind.opa;
    c.format = kind.format;
    double spent[2];
    for (const bool plain : {true, false}) {
      std::vector<uint32_t> dest = c.before;
      spent[plain ? 0 : 1] = ms([&] {
        for (int i = 0; i < TIMES; i++) {
          c.blend(dest, SW, plain);
        }
      });
    }
    std::printf("%-20s %8.2f ms %8.2f ms  %.1fx\n", kind.name, spent[0] / 10, spent[1] / 10, spent[0] / spent[1]);
  }
  // as LVGL does it, for a screen turned a quarter
  std::vector<uint32_t> turned(SW * SH);
  const double theirs = ms([&] {
    for (int i = 0; i < TIMES; i++) {
      for (int x = 0; x < SW; x++) {
        for (int y = 0; y < SH; y++) {
          turned[(SW - 1 - x) * SH + y] = c.src[y * SW + x];
        }
      }
    }
  });
  const double ours = ms([&] {
    for (int i = 0; i < TIMES; i++) {
      fast_draw_rotate(c.src.data(), turned.data(), SW, SH, SW * 4, SH * 4, false);
    }
  });
  std::printf("%-20s %8.2f ms %8.2f ms  %.1fx\n", "quarter turn", theirs / 10, ours / 10, theirs / ours);
}

int main(int argc, char **argv) {
  if (argc > 1 && std::strcmp(argv[1], "--speed") == 0) {
    speed();
    return 0;
  }
  compare_blending();
  compare_turning();
  std::puts("fast drawing matches LVGL's");
  return 0;
}
