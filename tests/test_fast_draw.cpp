// fast_draw against LVGL's own drawing, pixel by pixel.
//   test_fast_draw --speed   how long each of them takes
#include "fast_draw.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

extern "C" uint32_t custom_tick_get(void) {
  return 0;
}

static constexpr int W = 61;
static constexpr int H = 13;
static std::mt19937 rng(5);

static int number(int from, int to) {
  return std::uniform_int_distribution<int>(from, to)(rng);
}

static lv_color_t pixel() {
  lv_color_t c;
  c.full = 0xFF000000 | (rng() & 0xFFFFFF);
  return c;
}

// none, full, about full, or anything: the cases the drawing tells apart
static lv_opa_t opacity() {
  const int kind = number(0, 5);
  return kind == 0 ? 0 : kind < 3 ? 255 : kind == 3 ? number(250, 255) : number(0, 255);
}

static lv_area_t part(int w, int h) {
  lv_area_t a;
  a.x1 = number(0, w - 1);
  a.x2 = number(a.x1, w - 1);
  a.y1 = number(0, h - 1);
  a.y2 = number(a.y1, h - 1);
  return a;
}

static void compare_blending(lv_disp_t *disp) {
  std::vector<lv_color_t> before(W * H), ours(W * H), theirs(W * H), src(W * H);
  std::vector<lv_opa_t> mask(W * H);
  lv_draw_sw_ctx_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  lv_area_t whole = {0, 0, W - 1, H - 1};
  ctx.base_draw.buf_area = &whole;
  for (int run = 0; run < 20000; run++) {
    for (int i = 0; i < W * H; i++) {
      before[i] = pixel();
      src[i] = pixel();
    }
    // in stretches, as edges and glyphs are
    for (int i = 0; i < W * H;) {
      const lv_opa_t value = opacity();
      for (int n = number(1, 9); n > 0 && i < W * H; n--) {
        mask[i++] = value;
      }
    }
    lv_area_t clip = part(W, H);
    lv_area_t area = part(W, H);
    ctx.base_draw.clip_area = &clip;
    lv_draw_sw_blend_dsc_t dsc;
    memset(&dsc, 0, sizeof(dsc));
    dsc.blend_area = &area;
    dsc.src_buf = number(0, 1) ? src.data() : nullptr;
    dsc.color = pixel();
    dsc.opa = number(0, 1) ? 255 : number(3, 255);
    if (number(0, 2)) {
      dsc.mask_buf = mask.data();
      dsc.mask_area = &area;
      dsc.mask_res = number(0, 5) ? LV_DRAW_MASK_RES_CHANGED : number(0, 1) ? LV_DRAW_MASK_RES_FULL_COVER : LV_DRAW_MASK_RES_TRANSP;
    }
    dsc.blend_mode = number(0, 9) ? LV_BLEND_MODE_NORMAL : LV_BLEND_MODE_ADDITIVE;
    ours = before;
    theirs = before;
    ctx.base_draw.buf = theirs.data();
    lv_draw_sw_blend_basic(&ctx.base_draw, &dsc);
    ctx.base_draw.buf = ours.data();
    fast_draw_blend(&ctx.base_draw, &dsc);
    for (int i = 0; i < W * H; i++) {
      if (ours[i].full != theirs[i].full) {
        printf("run %d pixel %d,%d: %08x not %08x (opa %d mask %d map %d)\n", run, i % W, i / W, ours[i].full,
               theirs[i].full, dsc.opa, dsc.mask_buf != nullptr, dsc.src_buf != nullptr);
        assert(false);
      }
    }
  }
  (void)disp;
}

// an icon's alpha alone, against LVGL drawing it as a picture in white
static void compare_icons(lv_disp_t *disp) {
  std::vector<lv_color_t> before(W * H), ours(W * H), theirs(W * H);
  auto *ctx = static_cast<lv_draw_ctx_t *>(lv_mem_alloc(sizeof(lv_draw_sw_ctx_t)));
  fast_draw_ctx_init(disp->driver, ctx);
  lv_area_t whole = {0, 0, W - 1, H - 1};
  ctx->buf_area = &whole;
  for (int run = 0; run < 20000; run++) {
    const int w = number(1, 40);
    const int h = number(1, 40);
    std::vector<uint8_t> alpha(w * h);
    std::vector<lv_color_t> picture(w * h);
    for (int i = 0; i < w * h; i++) {
      alpha[i] = opacity();
      picture[i].full = static_cast<uint32_t>(alpha[i]) << 24 | 0xFFFFFF;
    }
    lv_img_dsc_t icon{};
    icon.header.cf = LV_IMG_CF_ALPHA_8BIT;
    icon.header.w = w;
    icon.header.h = h;
    icon.data = alpha.data();
    lv_img_dsc_t image = icon;
    image.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
    image.data = reinterpret_cast<const uint8_t *>(picture.data());

    lv_draw_img_dsc_t dsc;
    lv_draw_img_dsc_init(&dsc);
    dsc.zoom = number(0, 3) ? number(40, 600) : LV_IMG_ZOOM_NONE;
    dsc.pivot = {static_cast<lv_coord_t>(number(0, w)), static_cast<lv_coord_t>(number(0, h))};
    dsc.recolor = pixel();
    dsc.recolor_opa = number(0, 2) ? LV_OPA_COVER : number(3, 255);
    const lv_coord_t x = number(-w, W);
    const lv_coord_t y = number(-h, H);
    const lv_area_t at = {x, y, static_cast<lv_coord_t>(x + w - 1), static_cast<lv_coord_t>(y + h - 1)};
    const lv_area_t clip = part(W, H);
    ctx->clip_area = &clip;
    lv_draw_mask_radius_param_t round;
    lv_draw_mask_radius_init(&round, &whole, H / 2, false);
    const int16_t mask = number(0, 1) ? lv_draw_mask_add(&round, nullptr) : LV_MASK_ID_INV;

    for (auto &p : before) {
      p = pixel();
    }
    ours = before;
    theirs = before;
    ctx->buf = theirs.data();
    lv_draw_img(ctx, &dsc, &at, &image);
    lv_img_cache_invalidate_src(&image);
    ctx->buf = ours.data();
    lv_draw_img(ctx, &dsc, &at, &icon);
    if (mask != LV_MASK_ID_INV) {
      lv_draw_mask_remove_id(mask);
    }
    lv_draw_mask_free_param(&round);
    for (int i = 0; i < W * H; i++) {
      if (ours[i].full != theirs[i].full) {
        printf("icon %d pixel %d,%d: %08x not %08x (zoom %d recolour %d)\n", run, i % W, i / W, ours[i].full,
               theirs[i].full, dsc.zoom, dsc.recolor_opa);
        assert(false);
      }
    }
  }
  lv_mem_free(ctx);
}

// a panel of its own, drawn on through LVGL's turning and through ours
static std::vector<lv_color_t> panel;
static int panel_w;
static int panel_h;
static void flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *pixels) {
  assert(area->x1 >= 0 && area->y1 >= 0 && area->x2 < panel_w && area->y2 < panel_h);
  for (int y = area->y1; y <= area->y2; y++) {
    for (int x = area->x1; x <= area->x2; x++) {
      panel[y * panel_w + x] = *pixels++;
    }
  }
  (void)drv;
}

static void compare_turning() {
  for (const bool is_270 : {false, true}) {
    for (int run = 0; run < 3000; run++) {
      panel_w = number(20, 60);
      panel_h = number(20, 60);
      panel.assign(panel_w * panel_h, lv_color_t{});
      std::vector<lv_color_t> expected = panel;
      const lv_area_t area = part(panel_h, panel_w);  // on the turned screen
      const int w = lv_area_get_width(&area);
      const int h = lv_area_get_height(&area);
      std::vector<lv_color_t> pixels(w * h);
      for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
          const lv_color_t c = pixels[y * w + x] = pixel();
          const int sx = area.x1 + x;
          const int sy = area.y1 + y;
          expected[is_270 ? sx * panel_w + (panel_w - 1 - sy) : (panel_h - 1 - sx) * panel_w + sy] = c;
        }
      }
      lv_disp_drv_t drv;
      lv_disp_drv_init(&drv);
      drv.hor_res = panel_w;
      drv.ver_res = panel_h;
      drv.sw_rotate = 1;
      drv.rotated = is_270 ? LV_DISP_ROT_270 : LV_DISP_ROT_90;
      drv.flush_cb = flush;
      fast_draw_use_rotation(&drv);
      assert(!drv.sw_rotate);
      drv.flush_cb(&drv, &area, pixels.data());
      assert(memcmp(panel.data(), expected.data(), expected.size() * sizeof(lv_color_t)) == 0);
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
  std::vector<lv_color_t> dest(SW * SH), src(SW * SH), turned(SW * SH);
  std::vector<lv_opa_t> mask(SW * SH);
  for (int i = 0; i < SW * SH; i++) {
    dest[i] = pixel();
    src[i] = pixel();
    mask[i] = opacity();
  }
  lv_draw_sw_ctx_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  lv_area_t whole = {0, 0, SW - 1, SH - 1};
  ctx.base_draw.buf_area = &whole;
  ctx.base_draw.clip_area = &whole;
  ctx.base_draw.buf = dest.data();
  const char *names[] = {"fill", "see-through fill", "masked fill (text)", "see-through map", "masked map"};
  for (int kind = 0; kind < 5; kind++) {
    lv_draw_sw_blend_dsc_t dsc;
    memset(&dsc, 0, sizeof(dsc));
    dsc.blend_area = &whole;
    dsc.color = pixel();
    dsc.src_buf = kind >= 3 ? src.data() : nullptr;
    dsc.opa = kind == 1 || kind == 3 ? 120 : 255;
    if (kind == 2 || kind == 4) {
      dsc.mask_buf = mask.data();
      dsc.mask_area = &whole;
      dsc.mask_res = LV_DRAW_MASK_RES_CHANGED;
    }
    double spent[2];
    int n = 0;
    for (auto blend : {lv_draw_sw_blend_basic, fast_draw_blend}) {
      spent[n++] = ms([&] {
        for (int i = 0; i < TIMES; i++) {
          if (kind == 1 || kind == 3) {
            dest = src;  // or everything ends up one colour, which LVGL remembers
          }
          blend(&ctx.base_draw, &dsc);
        }
      });
    }
    printf("%-20s %8.2f ms %8.2f ms  %.1fx\n", names[kind], spent[0] / 10, spent[1] / 10, spent[0] / spent[1]);
  }
  // as LVGL does it, for a screen turned a quarter
  const double theirs = ms([&] {
    for (int i = 0; i < TIMES; i++) {
      for (int y = 0; y < SH; y++) {
        for (int x = 0; x < SW; x++) {
          turned[(SW - 1 - x) * SH + y] = src[y * SW + x];
        }
      }
    }
  });
  const double ours = ms([&] {
    for (int i = 0; i < TIMES; i++) {
      fast_draw_rotate(src.data(), turned.data(), SW, SH, false);
    }
  });
  printf("%-20s %8.2f ms %8.2f ms  %.1fx\n", "quarter turn", theirs / 10, ours / 10, theirs / ours);
}

int main(int argc, char **argv) {
  lv_init();
  static lv_disp_draw_buf_t buf;
  static lv_color_t pixels[W * H];
  lv_disp_draw_buf_init(&buf, pixels, nullptr, W * H);
  static lv_disp_drv_t drv;
  lv_disp_drv_init(&drv);
  drv.draw_buf = &buf;
  drv.hor_res = W;
  drv.ver_res = H;
  lv_disp_t *disp = lv_disp_drv_register(&drv);
  _lv_refr_set_disp_refreshing(disp);
  if (argc > 1 && strcmp(argv[1], "--speed") == 0) {
    speed();
    return 0;
  }
  compare_blending(disp);
  compare_icons(disp);
  compare_turning();
  return 0;
}
