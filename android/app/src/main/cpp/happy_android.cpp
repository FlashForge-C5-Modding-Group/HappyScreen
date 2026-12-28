// Android entry point for happyscreen: stands in for src/main.cpp.
//
// The Java side owns a SurfaceView and forwards its surface and touches here.
// GuppyScreen runs on a thread of its own, started once for the life of the
// process; when Android takes the surface away (the app goes to the
// background) the loop keeps running and simply draws nowhere until a new
// surface arrives.

#include <jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cstdlib>
#include <fstream>
#include <experimental/filesystem>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "android_app.h"
#include "config.h"
#include "first_config.h"
#include "self_update.h"
#include "gpu_screen.h"
#include "smooth_gradient.h"
#include "guppyscreen.h"
#include "linux_panel.h"
#include "logger.h"
#include "theme.h"

// happy_icons.c
extern "C" void happy_icons_init(int hor_res, int ver_res);

namespace fs = std::experimental::filesystem;

static void call_activity(const char *method, const bool *value = nullptr);

namespace {

std::mutex window_lock;          // guards window and surface_w/h
ANativeWindow *window = nullptr;
unsigned window_serial = 0;      // another for every window
int surface_w = 0;
int surface_h = 0;

// The LVGL display is fixed when the first surface arrives. A later surface
// of another size (multi-window, a resize) gets the same buffer geometry and
// the compositor scales it.
int disp_w = 0;
int disp_h = 0;
std::atomic<bool> gpu{false};    // it draws, not the processor
std::vector<uint32_t> frame;     // the whole screen, RGBA_8888; the processor's
std::string files;               // the app's own folder

std::atomic<int32_t> touch_x{0};
std::atomic<int32_t> touch_y{0};
std::atomic<bool> touched{false};
// set on every press, cleared once LVGL has seen one: a tap shorter than
// LVGL's input poll period would otherwise go unnoticed
std::atomic<bool> press_pending{false};

// LVGL redraws, reads touch and steps animations on timers that lv_conf.h
// sets to 30ms (33fps), sized for printer panels. Here they follow the
// display: one display frame each.
std::atomic<int> frame_ms{16};
std::atomic<float> refresh_hz{60.0f};
lv_display_t *lv_display = nullptr;
lv_indev_t *lv_touch = nullptr;

// the activity, to ask it for the printer list from the UI thread
JavaVM *java_vm = nullptr;
std::mutex activity_lock;
jobject activity = nullptr;  // global ref

std::atomic<bool> started{false};
std::atomic<bool> ready{false};

struct Start {
  std::string printer_config;  // the printer's happyscreen.cfg; not there when it has none
  std::string saved;           // what this printer's settings are kept as, without an extension
  std::string host;
  int port;
  std::string thumbnails;
};

// What a restart keeps for the pages that were open. A process keeps its
// environment when it starts itself again; an app is a new one.
constexpr const char *KEPT[] = {"HAPPYSCREEN_SETUP_STEP", "HAPPYSCREEN_SETTINGS"};
std::string kept_path() { return files + "/restart"; }

// Call with the LVGL lock held (or before the UI loop starts).
void apply_frame_period() {
  const uint32_t p = static_cast<uint32_t>(frame_ms.load());
  if (lv_display != nullptr) lv_timer_set_period(lv_display_get_refr_timer(lv_display), p);
  if (lv_touch != nullptr) lv_timer_set_period(lv_indev_get_read_timer(lv_touch), p);
  if (lv_anim_get_timer() != nullptr) lv_timer_set_period(lv_anim_get_timer(), p);
}

// Tells the compositor the rate this window draws at, so a 90/120Hz panel
// is not held at 60. ANativeWindow_setFrameRate is API 30; look it up at run
// time since the app supports older releases.
void hint_frame_rate_locked() {
  using SetFrameRate = int32_t (*)(ANativeWindow *, float, int8_t);
  static SetFrameRate set_frame_rate = reinterpret_cast<SetFrameRate>(
      dlsym(RTLD_DEFAULT, "ANativeWindow_setFrameRate"));
  if (window != nullptr && set_frame_rate != nullptr) {
    set_frame_rate(window, refresh_hz.load(), 0 /* COMPATIBILITY_DEFAULT */);
  }
}

void present_locked() {
  if (window == nullptr || frame.empty()) return;
  // here and not for the GPU, which has its own way to set up a window
  ANativeWindow_setBuffersGeometry(window, disp_w, disp_h, WINDOW_FORMAT_RGBX_8888);
  ANativeWindow_Buffer buffer;
  if (ANativeWindow_lock(window, &buffer, nullptr) != 0) return;
  const int rows = buffer.height < disp_h ? buffer.height : disp_h;
  const int cols = buffer.width < disp_w ? buffer.width : disp_w;
  auto *dst = static_cast<uint32_t *>(buffer.bits);
  const uint32_t *src = frame.data();
  for (int y = 0; y < rows; y++) {
    std::memcpy(dst, src, cols * sizeof(uint32_t));
    dst += buffer.stride;
    src += disp_w;
  }
  ANativeWindow_unlockAndPost(window);
}

void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels) {
  const int x1 = LV_MAX(area->x1, 0);
  const int y1 = LV_MAX(area->y1, 0);
  const int x2 = LV_MIN(area->x2, disp_w - 1);
  const int y2 = LV_MIN(area->y2, disp_h - 1);
  const int area_w = area->x2 - area->x1 + 1;

  // LVGL's 32 bit colour is B,G,R,X in memory; the window wants R,G,B,A.
  for (int y = y1; y <= y2; y++) {
    const auto *src = reinterpret_cast<const lv_color32_t *>(pixels) + (y - area->y1) * area_w + (x1 - area->x1);
    uint32_t *dst = frame.data() + y * disp_w + x1;
    for (int x = x1; x <= x2; x++, src++, dst++) {
      *dst = 0xFF000000u | (uint32_t(src->blue) << 16) |
             (uint32_t(src->green) << 8) | uint32_t(src->red);
    }
  }

  // one post per frame, not per strip
  if (lv_display_flush_is_last(disp)) {
    std::lock_guard<std::mutex> g(window_lock);
    present_locked();
  }
  lv_display_flush_ready(disp);
}

// Whether to try the GPU. A driver can crash on what others draw: a start with
// it that did not get anywhere is counted, and after three in a row the
// processor draws until the app is updated. Leaving the app is no failure.
std::string gpu_tries_path() { return files + "/gpu_tries"; }
constexpr int GPU_TRIES = 3;
constexpr int GPU_PROVEN = 10;  // pictures

void gpu_works() {
  std::error_code ec;
  fs::remove(gpu_tries_path(), ec);
}

bool may_try_gpu() {
  std::string version;
  int tries = 0;
  std::ifstream(gpu_tries_path()) >> version >> tries;
  if (version != GUPPYSCREEN_VERSION) tries = 0;
  if (tries >= GPU_TRIES) {
    LOG_INFO("the GPU failed before: the processor draws");
    return false;
  }
  std::ofstream(gpu_tries_path()) << GUPPYSCREEN_VERSION << " " << tries + 1;
  return true;
}

void gpu_flush_cb(lv_display_t *disp, const lv_area_t *, uint8_t *) {
  if (lv_display_flush_is_last(disp)) {
    std::lock_guard<std::mutex> g(window_lock);
    const gpu_shown_t shown = gpu_screen_show(window, window_serial);
    static int proven = 0;
    if (shown == GPU_SHOWN && proven < GPU_PROVEN && ++proven == GPU_PROVEN) gpu_works();
    if (shown == GPU_LOST) {
      LOG_ERROR("Android took the GPU away, starting again");
      call_activity("restartFromNative");
    }
  }
  lv_display_flush_ready(disp);
}

void touch_read_cb(lv_indev_t *, lv_indev_data_t *data) {
  data->point.x = touch_x.load();
  data->point.y = touch_y.load();
  const bool pending = press_pending.exchange(false);
  data->state = (touched.load() || pending) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void hal_init(lv_color_t primary, lv_color_t secondary) {
  lv_tick_set_cb(&custom_tick_get);

  lv_display_t *disp = lv_display_create(disp_w, disp_h);
  if (!Config::get_instance()->get<bool>("/ui/gpu", true)) {
    gpu_works();  // turned on again, it gets all its tries
  } else {
    gpu = may_try_gpu() && gpu_screen_init(disp_w, disp_h);
  }
  lv_display = disp;
  lv_display_set_dpi(disp, LV_DPI_DEF * LV_MAX(disp_w, disp_h) / 480);  // as main.cpp: scale with the screen
  if (gpu) {
    lv_display_set_flush_cb(disp, gpu_flush_cb);
    gpu_screen_attach(disp);
  } else {
    smooth_gradient_init();
    {
      std::lock_guard<std::mutex> g(window_lock);
      frame.assign(static_cast<size_t>(disp_w) * disp_h, 0xFF000000u);
    }
    lv_display_set_flush_cb(disp, flush_cb);
    // single buffered: flush_cb copies the pixels before returning
    static std::vector<lv_color32_t> buf(static_cast<size_t>(disp_w) * disp_h / 4);
    lv_display_set_buffers(disp, buf.data(), nullptr, buf.size() * sizeof(lv_color32_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
  }
  // before anything asks an icon its size
  happy_icons_init(disp_w, disp_h);

  lv_touch = lv_indev_create();
  lv_indev_set_type(lv_touch, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(lv_touch, touch_read_cb);

  apply_frame_period();

  const bool dark = lv_color_brightness(Theme::col(Theme::BG)) < 128;
  lv_theme_t *th = lv_theme_default_init(disp, primary, secondary, dark, Theme::scale_font(12));
  lv_display_set_theme(disp, th);
}

bool load_config(const Start &s) {
  Config *conf = Config::get_instance();
  if (fs::exists(s.printer_config)) {
    // the printer's own, and over it what was changed in the app
    const std::string changes = s.saved + ".changes.cfg";
    if (!conf->load(s.printer_config)) {
      LOG_ERROR("Failed to load {}", s.printer_config);
      return false;
    }
    if (fs::exists(changes) && !conf->load_override(changes)) {
      LOG_ERROR("Failed to load {}", changes);
    }
    conf->set_override_path(changes);
  } else {
    // without one the setup makes it, for the app only
    const std::string own = s.saved + ".cfg";
    if ((!fs::exists(own) && !FirstConfig::write(own)) || !conf->load(own)) {
      LOG_ERROR("Failed to load {}", own);
      return false;
    }
  }
  // what a printer's file says about the printer itself
  conf->set_session("moonraker", "host", s.host);
  conf->set_session("moonraker", "port", s.port);
  conf->set_session("moonraker", "use", 1);
  conf->set_session("moonraker", "thumbnail_path", s.thumbnails);
  conf->drop_section("commands");
  // a setting of its own here
  conf->set_session("ui", "display_sleep_sec", -1);
  conf->set_session("ui", "screensaver_sec", -1);
  AndroidApp::keep_screen_on(conf->get<bool>("/ui/keep_screen_on", true));
  return true;
}

void ui_thread(Start s) {
  std::ifstream kept(kept_path());
  for (std::string name, value; std::getline(kept, name) && std::getline(kept, value);) {
    setenv(name.c_str(), value.c_str(), 1);
  }
  kept.close();
  std::error_code ec;
  fs::remove(kept_path(), ec);
  if (!load_config(s)) return;
  Config *conf = Config::get_instance();
  std::string language = conf->get<std::string>("/ui/language", "auto");
  if (language == "auto") {
    language = conf->get<std::string>("/ui/web_language", "en");
  }
  if (!I18n::load(I18n::default_dir(), language)) {
    LOG_ERROR("Failed to load language {}, using English", language);
  }
  GuppyScreen::init(hal_init);
  {
    // a refresh rate that arrived while init ran has been stored but not applied
    std::lock_guard<std::mutex> g(GuppyScreen::get()->get_lock());
    ready = true;
    apply_frame_period();
  }
  GuppyScreen::loop();
}

std::string jstr(JNIEnv *env, jstring s) {
  const char *c = env->GetStringUTFChars(s, nullptr);
  std::string out(c);
  env->ReleaseStringUTFChars(s, c);
  return out;
}

}  // namespace

// Calls a void method on the activity from the UI thread, with a boolean or nothing.
static void call_activity(const char *method, const bool *value) {
  if (java_vm == nullptr) return;
  JNIEnv *env = nullptr;
  // the UI thread lives as long as the process, so it stays attached
  if (java_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK &&
      java_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
    return;
  }
  std::lock_guard<std::mutex> g(activity_lock);
  if (activity == nullptr) return;
  jclass cls = env->GetObjectClass(activity);
  jmethodID m = env->GetMethodID(cls, method, value != nullptr ? "(Z)V" : "()V");
  if (m != nullptr && value != nullptr) {
    env->CallVoidMethod(activity, m, static_cast<jboolean>(*value));
  } else if (m != nullptr) {
    env->CallVoidMethod(activity, m);
  }
  if (env->ExceptionCheck()) env->ExceptionClear();
  env->DeleteLocalRef(cls);
}

const std::string &AndroidApp::files_dir() { return files; }
int AndroidApp::frame_ms() { return ::frame_ms.load(); }
void AndroidApp::show_printers() { call_activity("showPrintersFromNative"); }
void AndroidApp::keep_screen_on(bool on) { call_activity("keepScreenOnFromNative", &on); }

bool AndroidApp::hidden() {
  std::lock_guard<std::mutex> g(window_lock);
  return window == nullptr;
}

// Touches come from the activity: there is no device for the loop to wait on.
int LinuxPanel::touch_fd() { return -1; }
bool LinuxPanel::touch_changed() { return false; }

// An app is updated as an APK, and starts again as a new process.
SelfUpdate::SelfUpdate() {}
bool SelfUpdate::replaced() { return false; }
void SelfUpdate::restart() {
  std::ofstream kept(kept_path());
  for (const char *name : KEPT) {
    if (const char *value = std::getenv(name)) {
      kept << name << "\n" << value << "\n";
    }
  }
  kept.close();
  call_activity("restartFromNative");
  while (true) {
    pause();  // until this process is gone
  }
}

LV_FONT_DECLARE(dejavusans_mono_14);
LV_FONT_DECLARE(console_mono_16);
LV_FONT_DECLARE(console_mono_18);
LV_FONT_DECLARE(console_mono_20);
LV_FONT_DECLARE(console_mono_22);
LV_FONT_DECLARE(console_mono_24);
LV_FONT_DECLARE(console_mono_26);
LV_FONT_DECLARE(console_mono_28);

// As Theme::scale_font picks Montserrat: the first size at least the 14px the
// log has at 800x480, scaled, up to the largest there is.
const lv_font_t *AndroidApp::console_font() {
  static const struct { int size; const lv_font_t *font; } fonts[] = {
    {16, &console_mono_16}, {18, &console_mono_18}, {20, &console_mono_20},
    {22, &console_mono_22}, {24, &console_mono_24}, {26, &console_mono_26},
    {28, &console_mono_28},
  };
  const int target = Theme::scale_r(14);
  if (target <= 14) return &dejavusans_mono_14;
  for (const auto &f : fonts) {
    if (f.size >= target) return f.font;
  }
  return fonts[sizeof(fonts) / sizeof(fonts[0]) - 1].font;
}

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *) {
  java_vm = vm;
  return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_io_github_opencreatorcfw_happyscreen_HappyNative_setActivity(JNIEnv *env, jclass, jobject a) {
  std::lock_guard<std::mutex> g(activity_lock);
  if (activity != nullptr) env->DeleteGlobalRef(activity);
  activity = a != nullptr ? env->NewGlobalRef(a) : nullptr;
}

JNIEXPORT jboolean JNICALL
Java_io_github_opencreatorcfw_happyscreen_HappyNative_isStarted(JNIEnv *, jclass) {
  return started.load() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_io_github_opencreatorcfw_happyscreen_HappyNative_surfaceChanged(
    JNIEnv *env, jclass, jobject surface, jint width, jint height,
    jstring files_dir, jstring printer_config, jstring saved, jstring host, jint port, jstring thumbnails) {
  {
    std::lock_guard<std::mutex> g(window_lock);
    if (window != nullptr) ANativeWindow_release(window);
    window = ANativeWindow_fromSurface(env, surface);
    window_serial++;
    surface_w = width;
    surface_h = height;

    if (!started) {
      // native resolution: any scaling by the compositor visibly blurs text
      disp_w = width;
      disp_h = height;
    }
    if (window != nullptr) {
      hint_frame_rate_locked();
      present_locked();  // whatever the processor drew last, until LVGL redraws
    }
  }

  if (!started.exchange(true)) {
    files = jstr(env, files_dir);
    Start s{jstr(env, printer_config), jstr(env, saved), jstr(env, host), port, jstr(env, thumbnails)};
    std::thread(ui_thread, s).detach();
  } else if (ready) {
    std::lock_guard<std::mutex> g(GuppyScreen::get()->get_lock());
    lv_obj_invalidate(lv_screen_active());
  }
}

JNIEXPORT void JNICALL
Java_io_github_opencreatorcfw_happyscreen_HappyNative_setRefreshRate(JNIEnv *, jclass, jfloat hz) {
  if (!(hz >= 1.0f && hz <= 1000.0f)) hz = 60.0f;
  // round down: an occasional extra render is cheaper than skipping vsyncs,
  // and posting a buffer waits for a free one anyway
  const int ms = LV_MAX(1, static_cast<int>(1000.0f / hz));
  refresh_hz = hz;
  frame_ms = ms;
  LOG_INFO("display refresh {:.1f}Hz, LVGL frame period {}ms", hz, ms);
  {
    std::lock_guard<std::mutex> g(window_lock);
    hint_frame_rate_locked();
  }
  if (ready) {
    std::lock_guard<std::mutex> g(GuppyScreen::get()->get_lock());
    apply_frame_period();
  }
}

JNIEXPORT void JNICALL
Java_io_github_opencreatorcfw_happyscreen_HappyNative_surfaceDestroyed(JNIEnv *, jclass) {
  std::lock_guard<std::mutex> g(window_lock);
  if (window != nullptr) {
    ANativeWindow_release(window);
    window = nullptr;
    if (gpu) gpu_works();
  }
}

JNIEXPORT void JNICALL
Java_io_github_opencreatorcfw_happyscreen_HappyNative_touch(JNIEnv *, jclass, jint x, jint y,
                                                        jboolean down) {
  int sw, sh;
  {
    std::lock_guard<std::mutex> g(window_lock);
    sw = surface_w;
    sh = surface_h;
  }
  // map view pixels onto the LVGL display when the two differ in size
  if (sw > 0 && sh > 0 && (sw != disp_w || sh != disp_h)) {
    x = x * disp_w / sw;
    y = y * disp_h / sh;
  }
  touch_x = LV_CLAMP(0, x, disp_w - 1);
  touch_y = LV_CLAMP(0, y, disp_h - 1);
  if (down) press_pending = true;
  touched = down;
}

}  // extern "C"
