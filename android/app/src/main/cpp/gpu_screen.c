#include "lv_conf.h"
#if LV_USE_DRAW_NANOVG

// LVGL's own loader would put its function pointers, which nothing fills in here,
// in place of Android's GL
#define LV_OPENGLES_PRIVATE_H
#define EGL_NO_X11
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "gpu_screen.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <android/native_window.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "happyscreen", __VA_ARGS__)
#else
#include <stdio.h>
#define LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#endif

#include "smooth_gradient.h"

// LVGL's renderer is compiled here instead of with the rest of it, for two calls
// that have no setting:
//  - text is drawn a label at a time (label() below).
//  - NanoVG smooths edges itself, where LVGL counts on a multisampled screen.
//    That takes four times the memory, and layers would not have it.
//  - gradients are drawn as on the processor (smooth_gradient.h).
// Another thread may also drop a picture, but only this one can talk to the GPU.
#include "lvgl/src/draw/nanovg/lv_draw_nanovg_private.h"
#include "lvgl/src/draw/nanovg/lv_nanovg_image_cache.h"
#include "lvgl/src/draw/nanovg/lv_nanovg_utils.h"
#include "lvgl/src/draw/lv_draw_label_private.h"
#include "lvgl/src/font/lv_font_private.h"
#define NANOVG_GL_STATIC_LINK
#include "lvgl/src/libs/nanovg/nanovg_gl.h"
#undef NANOVG_GL_STATIC_LINK

static void fill(lv_draw_task_t *t, const lv_draw_fill_dsc_t *dsc, const lv_area_t *coords);
static void label(lv_draw_task_t *t, const lv_draw_label_dsc_t *dsc, const lv_area_t *coords);
static void drop_picture(struct _lv_draw_nanovg_unit_t *u, const void *src);

// A full cache of letters or pictures ends the frame in the middle of a task.
// What the rest of that task draws would then wait for a later frame, and end up
// on whichever layer that is for.
static void end_frame(lv_draw_nanovg_unit_t *u) {
  if (u->current_layer != NULL) {
    u->is_started = true;
  }
  lv_nanovg_end_frame(u);
}

#define nvgCreateGLES3(flags) nvgCreateGLES3(NVG_ANTIALIAS)
#define lv_draw_nanovg_fill fill
#define lv_draw_nanovg_label label
#define lv_nanovg_image_cache_drop drop_picture
#define lv_nanovg_end_frame end_frame
#include "lvgl/src/draw/nanovg/lv_draw_nanovg.c"
#undef lv_nanovg_end_frame
#undef lv_nanovg_image_cache_drop
#undef lv_draw_nanovg_label
#undef lv_draw_nanovg_fill

static EGLDisplay display = EGL_NO_DISPLAY;
static EGLConfig config;
static EGLContext context = EGL_NO_CONTEXT;
static EGLSurface nowhere = EGL_NO_SURFACE;  // current while there is no window
static EGLSurface on_window = EGL_NO_SURFACE;
static unsigned window_serial;
static pthread_t gpu_thread;

// Everything is drawn here and stays, so that LVGL only draws what changed: a
// window's own buffers come back with whatever they had some frames ago.
static GLuint scene, scene_colour, scene_stencil;
static int scene_w, scene_h;

// --- pictures dropped by other threads --------------------------------------
// They hold LVGL's lock, as this one does while it draws.

static struct {
  void *src;
  bool file;
} *dropped;
static size_t n_dropped, cap_dropped;
static bool drop_all;

static void drop_picture(struct _lv_draw_nanovg_unit_t *u, const void *src) {
  if (pthread_equal(pthread_self(), gpu_thread)) {
    lv_nanovg_image_cache_drop(u, src);
    return;
  }
  if (n_dropped == cap_dropped) {
    const size_t cap = cap_dropped ? cap_dropped * 2 : 16;
    void *grown = realloc(dropped, cap * sizeof(*dropped));
    if (grown == NULL) {
      drop_all = true;
      return;
    }
    dropped = grown;
    cap_dropped = cap;
  }
  const bool file = src != NULL && lv_image_src_get_type(src) == LV_IMAGE_SRC_FILE;
  void *kept = file ? strdup(src) : (void *)src;
  if (kept == NULL) {  // all of them, or no memory for the name
    drop_all = true;
    return;
  }
  dropped[n_dropped].src = kept;
  dropped[n_dropped++].file = file;
}

static void drop_now(void) {
  for (size_t i = 0; i < n_dropped; i++) {
    if (!drop_all) {
      lv_nanovg_image_cache_drop(g_unit, dropped[i].src);
    }
    if (dropped[i].file) {
      free(dropped[i].src);
    }
  }
  n_dropped = 0;
  if (drop_all) {
    lv_nanovg_image_cache_drop(g_unit, NULL);
    drop_all = false;
  }
}

// Everything asked for so far is drawn, and the task it happens in goes on: for
// before something goes that may still be needed.
static void draw_now(lv_draw_task_t *t) {
  lv_draw_nanovg_unit_t *u = (lv_draw_nanovg_unit_t *)t->draw_unit;
  const lv_area_t *origin = &t->target_layer->buf_area;
  lv_nanovg_end_frame(u);
  nvgBeginFrame(u->vg, lv_area_get_width(origin), lv_area_get_height(origin), 1.0f);
  u->is_started = true;
  // what LVGL sets before each task
  nvgTranslate(u->vg, -origin->x1, -origin->y1);
  lv_nanovg_set_clip_area(u->vg, &t->clip_area);
}

// --- text ---------------------------------------------------------------------
// LVGL's renderer has a texture for every letter, and a call to the GPU for each
// time one is shown: some hundreds on a page of files. Here all letters are in one
// texture and what has one colour is one call.

#define ATLAS_W 1024
#define ATLAS_H 2048
#define GLYPHS 4096  // room in the table, a power of two; at most half is used

typedef struct {
  const lv_font_t *font;  // NULL: free
  uint32_t index;
  uint16_t w, h, x, y;
} glyph_t;

static struct {
  int image;
  GLuint texture;
  int x, y, row_h;  // where the next goes
  int count;
  glyph_t glyphs[GLYPHS];
} atlas;

static NVGvertex *quads;
static int n_quads, cap_quads;  // vertices, six a letter
static lv_color_t text_color;
static lv_opa_t text_opa;

static GLNVGcontext *gl_of(lv_draw_nanovg_unit_t *u) { return nvgInternalParams(u->vg)->userPtr; }

static void draw_quads(lv_draw_nanovg_unit_t *u) {
  if (n_quads == 0) {
    return;
  }
  GLNVGcontext *gl = gl_of(u);
  NVGpaint paint = nvgImagePattern(u->vg, 0, 0, 1, 1, 0, atlas.image, 1.0f);
  paint.innerColor = paint.outerColor = nvgRGBA(text_color.red, text_color.green, text_color.blue, text_opa);
  NVGscissor all = {{0}, {-1.0f, -1.0f}};  // they are cut to the clip area already
  const NVGcompositeOperationState over = {NVG_ONE, NVG_ONE_MINUS_SRC_ALPHA, NVG_ONE, NVG_ONE_MINUS_SRC_ALPHA};
  nvgInternalParams(u->vg)->renderTriangles(gl, &paint, over, &all, quads, n_quads, 1.0f);
  n_quads = 0;
}

static bool make_atlas(lv_draw_nanovg_unit_t *u) {
  unsigned char *empty = calloc(ATLAS_W, ATLAS_H);
  if (empty == NULL) {
    return false;
  }
  atlas.image = nvgCreateImage(u->vg, ATLAS_W, ATLAS_H, NVG_IMAGE_NEAREST, NVG_TEXTURE_ALPHA, empty);
  free(empty);
  if (atlas.image <= 0) {
    return false;
  }
  atlas.texture = nvglImageHandleGLES3(u->vg, atlas.image);
  return true;
}

static const glyph_t *find_glyph(lv_draw_task_t *t, lv_font_glyph_dsc_t *g) {
  lv_draw_nanovg_unit_t *u = (lv_draw_nanovg_unit_t *)t->draw_unit;
  const uint32_t w = g->box_w, h = g->box_h;
  if (w >= ATLAS_W || h >= ATLAS_H || (atlas.image <= 0 && !make_atlas(u))) {
    return NULL;
  }
  uint32_t at = (uint32_t)(((uintptr_t)g->resolved_font >> 4) * 31 + g->gid.index) * 2654435761u >> 20;
  for (; atlas.glyphs[at].font != NULL; at = (at + 1) % GLYPHS) {
    const glyph_t *known = &atlas.glyphs[at];
    if (known->font == g->resolved_font && known->index == g->gid.index && known->w == w && known->h == h) {
      return known;
    }
  }

  if (atlas.x + (int)w > ATLAS_W) {
    atlas.x = 0;
    atlas.y += atlas.row_h;
    atlas.row_h = 0;
  }
  if (atlas.y + (int)h > ATLAS_H || atlas.count >= GLYPHS / 2) {  // full: begin again
    draw_quads(u);
    draw_now(t);
    memset(atlas.glyphs, 0, sizeof(atlas.glyphs));
    atlas.x = atlas.y = atlas.row_h = atlas.count = 0;
    return find_glyph(t, g);
  }

  lv_draw_buf_t *room = lv_nanovg_reshape_global_image(u, LV_COLOR_FORMAT_A8, w, h);
  const lv_draw_buf_t *drawn = room == NULL ? NULL : lv_font_get_glyph_bitmap_internal(g, room);
  if (drawn == NULL) {
    return NULL;
  }
  GLNVGcontext *gl = gl_of(u);
  glnvg__bindTexture(gl, atlas.texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, drawn->header.stride);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, atlas.x, atlas.y, w, h, GL_RED, GL_UNSIGNED_BYTE, drawn->data);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glnvg__bindTexture(gl, 0);
  lv_font_glyph_release_draw_data_internal(g);

  atlas.glyphs[at] = (glyph_t){g->resolved_font, g->gid.index, w, h, atlas.x, atlas.y};
  atlas.count++;
  atlas.x += w;
  atlas.row_h = LV_MAX(atlas.row_h, (int)h);
  return &atlas.glyphs[at];
}

static void add_glyph(lv_draw_task_t *t, const lv_draw_glyph_dsc_t *dsc) {
  lv_draw_nanovg_unit_t *u = (lv_draw_nanovg_unit_t *)t->draw_unit;
  lv_area_t shown;
  if (!lv_area_intersect(&shown, dsc->letter_coords, &t->clip_area)) {
    return;
  }
  if (!lv_color_eq(dsc->color, text_color) || dsc->opa != text_opa) {
    draw_quads(u);
    text_color = dsc->color;
    text_opa = dsc->opa;
  }
  const glyph_t *glyph = find_glyph(t, dsc->g);
  if (glyph == NULL) {
    return;
  }
  if (n_quads + 6 > cap_quads) {
    NVGvertex *grown = realloc(quads, (cap_quads + 384) * sizeof(NVGvertex));
    if (grown == NULL) {
      return;
    }
    quads = grown;
    cap_quads += 384;
  }
  const lv_area_t *origin = &t->target_layer->buf_area;
  const float x1 = shown.x1 - origin->x1, y1 = shown.y1 - origin->y1;
  const float x2 = shown.x2 + 1 - origin->x1, y2 = shown.y2 + 1 - origin->y1;
  const int left = glyph->x - dsc->letter_coords->x1, top = glyph->y - dsc->letter_coords->y1;
  const float u1 = (float)(shown.x1 + left) / ATLAS_W, v1 = (float)(shown.y1 + top) / ATLAS_H;
  const float u2 = (float)(shown.x2 + 1 + left) / ATLAS_W, v2 = (float)(shown.y2 + 1 + top) / ATLAS_H;
  const NVGvertex quad[6] = {{x1, y1, u1, v1}, {x2, y2, u2, v2}, {x2, y1, u2, v1},
                             {x1, y1, u1, v1}, {x1, y2, u1, v2}, {x2, y2, u2, v2}};
  memcpy(quads + n_quads, quad, sizeof(quad));
  n_quads += 6;
}

static void letter(lv_draw_task_t *t, lv_draw_glyph_dsc_t *dsc, lv_draw_fill_dsc_t *fill_dsc, const lv_area_t *fill_area) {
  lv_draw_nanovg_unit_t *u = (lv_draw_nanovg_unit_t *)t->draw_unit;
  if (dsc != NULL) {
    switch (dsc->format) {
      case LV_FONT_GLYPH_FORMAT_A1:
      case LV_FONT_GLYPH_FORMAT_A2:
      case LV_FONT_GLYPH_FORMAT_A3:
      case LV_FONT_GLYPH_FORMAT_A4:
      case LV_FONT_GLYPH_FORMAT_A8:
        if (dsc->rotation == 0) {  // turned ones LVGL does not draw either
          add_glyph(t, dsc);
        }
        break;
      case LV_FONT_GLYPH_FORMAT_IMAGE: {
        draw_quads(u);
        lv_draw_image_dsc_t image;
        lv_draw_image_dsc_init(&image);
        image.opa = dsc->opa;
        image.src = dsc->glyph_data = lv_font_get_glyph_bitmap_internal(dsc->g, dsc->_draw_buf);
        if (image.src != NULL) {
          lv_draw_nanovg_image(t, &image, dsc->letter_coords, -1);
        }
        break;
      }
#if LV_USE_FONT_PLACEHOLDER
      case LV_FONT_GLYPH_FORMAT_NONE:
        if (dsc->bg_coords != NULL) {
          draw_quads(u);
          lv_draw_border_dsc_t box;
          lv_draw_border_dsc_init(&box);
          box.opa = dsc->opa;
          box.color = dsc->color;
          box.width = 1;
          lv_draw_nanovg_border(t, &box, dsc->bg_coords);
        }
        break;
#endif
      default:
        break;
    }
  }
  if (fill_dsc != NULL && fill_area != NULL) {  // underlined or selected
    draw_quads(u);
    lv_draw_nanovg_fill(t, fill_dsc, fill_area);
  }
}

static void label(lv_draw_task_t *t, const lv_draw_label_dsc_t *dsc, const lv_area_t *coords) {
  lv_draw_label_iterate_characters(t, dsc, coords, letter);
  draw_quads((lv_draw_nanovg_unit_t *)t->draw_unit);
}

// --- gradients ----------------------------------------------------------------

#define GRADIENTS 96

typedef struct {
  lv_color_t from, to;
  int32_t h;
  int image;
  uint32_t used;
} gradient_t;
static gradient_t gradients[GRADIENTS];
static uint32_t uses;

// The dots that mix two shades, as a strip that repeats across.
static int gradient_image(lv_draw_task_t *t, lv_color_t from, lv_color_t to, int32_t h) {
  lv_draw_nanovg_unit_t *u = (lv_draw_nanovg_unit_t *)t->draw_unit;
  gradient_t *oldest = &gradients[0];
  for (int i = 0; i < GRADIENTS; i++) {
    gradient_t *g = &gradients[i];
    if (g->image > 0 && g->h == h && lv_color_eq(g->from, from) && lv_color_eq(g->to, to)) {
      g->used = ++uses;
      return g->image;
    }
    if (g->used < oldest->used) {
      oldest = g;
    }
  }
  if (oldest->image > 0) {
    draw_now(t);
    nvgDeleteImage(u->vg, oldest->image);
    oldest->image = 0;
  }
  lv_color32_t *dots = malloc((size_t)h * SMOOTH_GRADIENT_W * sizeof(lv_color32_t));
  if (dots == NULL) {
    return 0;
  }
  for (int32_t y = 0; y < h; y++) {
    smooth_gradient_row(dots + (size_t)y * SMOOTH_GRADIENT_W, SMOOTH_GRADIENT_W, from, to, 0, y, y, h);
  }
  const int image = nvgCreateImage(u->vg, SMOOTH_GRADIENT_W, h, NVG_IMAGE_REPEATX | NVG_IMAGE_NEAREST,
                                   NVG_TEXTURE_BGRA, (const unsigned char *)dots);
  free(dots);
  if (image > 0) {
    *oldest = (gradient_t){from, to, h, image, ++uses};
  }
  return image;
}

static void fill(lv_draw_task_t *t, const lv_draw_fill_dsc_t *dsc, const lv_area_t *coords) {
  if (!smooth_gradient_suits(dsc)) {
    lv_draw_nanovg_fill(t, dsc, coords);
    return;
  }
  lv_area_t shown;
  if (!lv_area_intersect(&shown, coords, &t->clip_area)) {
    return;
  }
  const int32_t w = lv_area_get_width(coords), h = lv_area_get_height(coords);
  NVGcontext *vg = ((lv_draw_nanovg_unit_t *)t->draw_unit)->vg;
  const int image = gradient_image(t, dsc->grad.stops[0].color, dsc->grad.stops[1].color, h);
  if (image <= 0) {
    lv_draw_fill_dsc_t flat = *dsc;
    flat.color = dsc->grad.stops[0].color;
    flat.grad.dir = LV_GRAD_DIR_NONE;
    lv_draw_nanovg_fill(t, &flat, coords);
    return;
  }
  nvgBeginPath(vg);
  lv_nanovg_path_append_rect(vg, coords->x1, coords->y1, w, h, dsc->radius);
  nvgFillPaint(vg, nvgImagePattern(vg, coords->x1, coords->y1, SMOOTH_GRADIENT_W, h, 0, image,
                                   dsc->opa >= LV_OPA_MAX ? 1.0f : dsc->opa / 255.0f));
  nvgFill(vg);
}

// --- the screen ---------------------------------------------------------------

static bool choose_config(void) {
  const EGLint wanted[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
  EGLConfig all[64];
  EGLint n = 0;
  if (!eglChooseConfig(display, wanted, all, 64, &n)) {
    return false;
  }
  // the plainest: it only gets a finished picture. Best without alpha, the
  // screen is not see-through.
  int best = -1;
  for (int i = 0; i < n; i++) {
    EGLint red = 0, alpha = 0, samples = 0, depth = 0, stencil = 0;
    eglGetConfigAttrib(display, all[i], EGL_RED_SIZE, &red);
    eglGetConfigAttrib(display, all[i], EGL_ALPHA_SIZE, &alpha);
    eglGetConfigAttrib(display, all[i], EGL_SAMPLES, &samples);
    eglGetConfigAttrib(display, all[i], EGL_DEPTH_SIZE, &depth);
    eglGetConfigAttrib(display, all[i], EGL_STENCIL_SIZE, &stencil);
    if (red != 8 || samples != 0) {  // a multisampled one would refuse the picture
      continue;
    }
    const int cost = alpha + depth + stencil;
    if (best < 0 || cost < best) {
      best = cost;
      config = all[i];
    }
  }
  return best >= 0;
}

static bool make_scene(int w, int h) {
  GLint largest = 0;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &largest);
  if (w > largest || h > largest) {
    return false;
  }
  scene_w = w;
  scene_h = h;
  glGenTextures(1, &scene_colour);
  glBindTexture(GL_TEXTURE_2D, scene_colour);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
  glGenRenderbuffers(1, &scene_stencil);
  glBindRenderbuffer(GL_RENDERBUFFER, scene_stencil);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, w, h);
  glGenFramebuffers(1, &scene);
  glBindFramebuffer(GL_FRAMEBUFFER, scene);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scene_colour, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, scene_stencil);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    return false;
  }
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  return glGetError() == GL_NO_ERROR;
}

static bool start(int w, int h) {
  display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL) || !choose_config()) {
    return false;
  }
  const EGLint es3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  const EGLint tiny[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
  context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3);
  nowhere = context == EGL_NO_CONTEXT ? EGL_NO_SURFACE : eglCreatePbufferSurface(display, config, tiny);
  if (nowhere == EGL_NO_SURFACE || !eglMakeCurrent(display, nowhere, nowhere, context) || !make_scene(w, h)) {
    return false;
  }
  // LVGL has no way back once it has begun, so whether the shaders compile here
  // is tried first
  NVGcontext *trial = nvgCreateGLES3(NVG_ANTIALIAS);
  if (trial == NULL) {
    return false;
  }
  nvgDeleteGLES3(trial);
  return true;
}

bool gpu_screen_init(int w, int h) {
  gpu_thread = pthread_self();
  if (!start(w, h)) {
    LOG("no GPU drawing (EGL %#x): the processor draws", eglGetError());
    if (display != EGL_NO_DISPLAY) {
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (nowhere != EGL_NO_SURFACE) {
        eglDestroySurface(display, nowhere);
      }
      if (context != EGL_NO_CONTEXT) {
        eglDestroyContext(display, context);
      }
    }
    return false;
  }
  defaultFBO = (GLint)scene;  // where LVGL draws what is not on a layer
  lv_draw_nanovg_init();
  LOG("the GPU draws: %s, %s", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
  return true;
}

static void render_start(lv_event_t *e) {
  LV_UNUSED(e);
  drop_now();
  glBindFramebuffer(GL_FRAMEBUFFER, scene);
  // NanoVG counts on an empty one and leaves it empty. Cleared here, it does not
  // have to be kept from one frame to the next.
  glDisable(GL_SCISSOR_TEST);
  glStencilMask(0xff);
  glClear(GL_STENCIL_BUFFER_BIT);
}

void gpu_screen_attach(lv_display_t *disp) {
  // LVGL insists on a buffer. Nothing is ever written to it, so it takes no memory.
  static lv_draw_buf_t buf;
  const uint32_t size = (uint32_t)scene_w * scene_h * 4;
  void *room = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  lv_draw_buf_init(&buf, scene_w, scene_h, lv_display_get_color_format(disp), LV_STRIDE_AUTO, room, size);
  buf.handlers = lv_draw_nanovg_get_draw_buf_handlers();
  lv_display_set_draw_buffers(disp, &buf, NULL);
  lv_display_set_render_mode(disp, LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_add_event_cb(disp, render_start, LV_EVENT_RENDER_START, NULL);
}

static void leave_window(void) {
  eglMakeCurrent(display, nowhere, nowhere, context);
  if (on_window != EGL_NO_SURFACE) {
    eglDestroySurface(display, on_window);
    on_window = EGL_NO_SURFACE;
  }
}

gpu_shown_t gpu_screen_show(EGLNativeWindowType window, unsigned serial) {
  if (!window || serial != window_serial) {
    leave_window();
    window_serial = serial;
  }
  if (!window) {
    return GPU_NO_WINDOW;
  }
  if (on_window == EGL_NO_SURFACE) {
#ifdef __ANDROID__
    EGLint format = 0;
    eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &format);
    ANativeWindow_setBuffersGeometry(window, scene_w, scene_h, format);
#endif
    on_window = eglCreateWindowSurface(display, config, window, NULL);
    if (on_window == EGL_NO_SURFACE || !eglMakeCurrent(display, on_window, on_window, context)) {
      LOG("no surface on the window: %#x", eglGetError());
      leave_window();
      return GPU_NO_WINDOW;
    }
  }
  const GLenum not_kept = GL_STENCIL_ATTACHMENT;
  glBindFramebuffer(GL_FRAMEBUFFER, scene);
  glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &not_kept);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBlitFramebuffer(0, 0, scene_w, scene_h, 0, 0, scene_w, scene_h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  const bool swapped = eglSwapBuffers(display, on_window);
  const EGLint error = swapped ? EGL_SUCCESS : eglGetError();
  glBindFramebuffer(GL_FRAMEBUFFER, scene);
  if (error == EGL_CONTEXT_LOST) {
    return GPU_LOST;
  }
  if (!swapped) {
    LOG("the window did not take the picture: %#x", error);
    leave_window();
    return GPU_NO_WINDOW;
  }
  return GPU_SHOWN;
}

#endif  // LV_USE_DRAW_NANOVG
