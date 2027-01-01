#include "engine_2d.h"
#include "screensaver.h"
#include "tabs.h"
#include "guppyscreen.h"
#include "i18n.h"
#include "background.h"
#include "app_name.h"
#include "android_app.h"

#include "config.h"
#include "theme.h"
#include "linux_panel.h"
#include "logger.h"
#include "self_update.h"
#include "state.h"
#if defined(GUPPY_CALIBRATE) || (defined(GUPPY_FBDEV) && !defined(COSMOS))
#include <fstream>
#endif
#ifdef GUPPY_SDL
#include <cstdlib>
#endif
#ifndef GUPPY_SDL
#include <poll.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <experimental/filesystem>
namespace fs = std::experimental::filesystem;

namespace {
constexpr double calibration_version = 2.0;

bool animations_paused = false;
lv_timer_cb_t animation_timer_cb = nullptr;

void handle_animation_timer(lv_timer_t *timer) {
  if (animations_paused) {
    // Adding or removing an animation can resume this timer inside another
    // LVGL timer callback, after the loop has already paused it.
    lv_timer_pause(timer);
    return;
  }
  animation_timer_cb(timer);
}

#if defined(GUPPY_FBDEV) && !defined(COSMOS)
std::string backlight_dir;
std::string backlight_max;

void backlight_init() {
  std::error_code ec;
  for (const auto &e : fs::directory_iterator("/sys/class/backlight", ec)) {
    std::ifstream max(e.path() / "max_brightness");
    if (max >> backlight_max) {
      backlight_dir = e.path();
      return;
    }
  }
}

void backlight_set(const std::string &value) {
  std::ofstream(backlight_dir + "/brightness") << value;
}
#endif
}

GuppyScreen *GuppyScreen::instance = NULL;
lv_style_t GuppyScreen::style_container;
lv_theme_t GuppyScreen::th_new;

lv_obj_t *GuppyScreen::sleep_cover = NULL;
std::unique_ptr<Screensaver> GuppyScreen::screensaver;

KWebSocketClient GuppyScreen::ws(NULL);

std::mutex GuppyScreen::lv_lock;

GuppyScreen::GuppyScreen()
  : spoolman_panel(std::make_unique<SpoolmanPanel>(ws, lv_lock))
  , mmu_panel(std::make_unique<MmuPanel>(ws, lv_lock))
#ifdef MMU_BACKEND_AFC
  , afc_backend(mmu_panel != nullptr ? std::make_unique<AfcBackend>(ws) : nullptr)
#endif
#ifdef MMU_BACKEND_HH
  , hh_backend(mmu_panel != nullptr ? std::make_unique<HhBackend>(ws) : nullptr)
#endif
  , main_panel(ws, lv_lock, spoolman_panel.get(), mmu_panel.get())
  , init_panel(main_panel, lv_lock)
{
#ifdef MMU_BACKEND_AFC
  if (afc_backend != nullptr) {
    mmu_panel->add_backend(afc_backend.get());
  }
#endif
#ifdef MMU_BACKEND_HH
  if (hh_backend != nullptr) {
    mmu_panel->add_backend(hh_backend.get());
  }
#endif
  main_panel.create_panel();
}

GuppyScreen *GuppyScreen::get() {
  if (instance == NULL) {
    instance = new GuppyScreen();
  }

  return instance;
}

GuppyScreen *GuppyScreen::init(std::function<void(lv_color_t, lv_color_t)> hal_init) {
  hlog_disable();

  // config
  Config *conf = Config::get_instance();
  auto ll = conf->get<std::string>("/ui/log_level");
  set_log_level(ll);

  auto primary_color = Theme::cfg_col("primary_colour");
  auto secondary_color = Theme::cfg_col("secondary_colour");

  LOG_INFO("{} Version: {}-{}", APP_NAME, GUPPYSCREEN_BRANCH, GUPPYSCREEN_VERSION);

  /*LittlevGL init*/
  lv_init();
#ifndef COSMOS
  Theme::load_language_font(I18n::current());
#endif

  hal_init(primary_color, secondary_color);
#ifndef __ANDROID__
  // Room for a picture as large as the screen. The previews of a page of files
  // take most of that: with less they are read again while the list moves. Where
  // the 2D engine has memory that is free, what fits there.
  size_t pictures = lv_display_get_horizontal_resolution(NULL) * lv_display_get_vertical_resolution(NULL) * 4;
  if (Engine2D::free_of_charge() > 0) {
    pictures = std::min(pictures, Engine2D::free_of_charge());
  }
  lv_image_cache_resize(pictures, true);
#endif

#if defined(GUPPY_FBDEV) && !defined(COSMOS)
  if (conf->get<bool>("/ui/display_sleep_backlight", false)) {
    backlight_init();
    if (!backlight_dir.empty()) {
      backlight_set(backlight_max);
    }
  }
#endif

  lv_style_init(&style_container);
  lv_style_set_border_width(&style_container, 0);
  lv_style_set_radius(&style_container, 0);
  // LVGL's own card style, which every plain container wears, sets its text
  // colour, and that beats what a label would inherit from the page. Say it
  // here so text without a colour of its own follows the theme.
  lv_style_set_text_color(&style_container, Theme::col(Theme::TEXT));


  // Initia1ize the new theme from the current theme
  lv_theme_t *th_act = lv_display_get_theme(NULL);
  th_new = *th_act;

  // Set the parent theme and the style apply callback for the new theme
  lv_theme_set_parent(&th_new, th_act);
  lv_theme_set_apply_cb(&th_new, &GuppyScreen::new_theme_apply_cb);

  // Assign the new theme to the current display
  lv_display_set_theme(NULL, &th_new);

  ws.register_notify_update(State::get_instance());

  // before the panels, which show what is chosen
  Background::set_pause_in_print(conf->get<bool>("/ui/background_pause", true));
  Background::set_style(conf->get<std::string>("/ui/background", "auto"));

  GuppyScreen *gs = GuppyScreen::get();

  gs->main_panel.setup.open();

  screensaver = std::make_unique<Screensaver>();
  // Over all there is, dialogs and prompts too: the touch that wakes the screen
  // must not also press what it cannot see
  sleep_cover = lv_obj_create(lv_layer_sys());
  lv_obj_set_style_radius(sleep_cover, 0, 0);
  lv_obj_set_style_border_width(sleep_cover, 0, 0);

  lv_obj_set_size(sleep_cover, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_bg_opa(sleep_cover, LV_OPA_100, 0);
#ifdef GUPPY_FBDEV
#ifndef COSMOS
  // with the backlight off it only has to catch the waking touch
  if (!backlight_dir.empty()) {
    lv_obj_set_style_opa(sleep_cover, LV_OPA_TRANSP, 0);
  }
#endif
#else
  // nothing blanks the panel here, so the screen saver itself has to be dark
  lv_obj_set_style_bg_color(sleep_cover, lv_color_black(), 0);
#endif
  lv_obj_set_hidden(sleep_cover, true);

#ifdef GUPPY_CALIBRATE
  lv_obj_t *main_screen = lv_display_get_screen_active(NULL);
  std::vector<float> c = GuppyScreen::load_calibration_coeff();
  if (c.empty()) {
    lv_tc_register_coeff_save_cb(&GuppyScreen::save_calibration_coeff);
    lv_obj_t *touch_calibrate_scr = lv_tc_screen_create();
    lv_screen_load(touch_calibrate_scr);
    lv_tc_screen_start(touch_calibrate_scr);
    lv_obj_add_event_cb(touch_calibrate_scr, &GuppyScreen::handle_calibrated, LV_EVENT_READY, main_screen);
    LOG_INFO("running touch calibration");
  } else {
    // load calibration data
    lv_tc_coeff_t coeff = {true, c[0], c[1], c[2], c[3], c[4], c[5]};
    lv_tc_set_coeff(coeff, false);
    LOG_INFO("loaded calibration coefficients");
  }
#endif

  // Plugins and the connection last. Both have a thread that builds things on the
  // screen under lv_lock, but nothing above holds that lock, so any earlier a quick
  // plugin or Moonraker reply races this function's own LVGL calls and corrupts
  // LVGL's event list.
#ifdef HAPPY_PLUGINS
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    gs->main_panel.tend_plugins();
  }
#endif
  const Config::Printer printer = conf->printer(conf->printer_in_use());
  std::string ws_url = fmt::format("ws://{}:{}/websocket", printer.host, printer.port);

  LOG_INFO("connecting to printer at {}", ws_url);
  gs->connect_ws(ws_url);

  return gs;
}

void GuppyScreen::loop() {
  /*Handle LitlevGL tasks (tickless mode)*/
  std::atomic_bool is_sleeping(false);
  Config *conf = Config::get_instance();
  int32_t display_sleep = conf->get<int32_t>("/ui/display_sleep_sec") * 1000;
  uint32_t inactive_baseline = lv_display_get_inactive_time(NULL);
  uint32_t last_inactive = inactive_baseline;
  uint32_t sleep_checked = lv_tick_get();
  uint32_t saver_after = 0;  // ms, 0 for not now
  bool saver_stays = false;  // and the display does not go off
  bool light_out = false;    // by itself, until a touch
  Screensaver &saver = *screensaver;
  MainPanel &main_panel = instance->main_panel;
  SelfUpdate self_update;
  uint32_t update_checked = lv_tick_get();
#ifdef __GLIBC__
  uint32_t trimmed = lv_tick_get();
#endif

  LOG_DEBUG("Display sleep timeout: {} ms, starting inactivity baseline: {} ms",
           display_sleep,
           inactive_baseline);

  while (1) {
#ifdef __ANDROID__
    while (AndroidApp::hidden()) {
      usleep(100 * 1000);
    }
#endif
    lv_lock.lock();
    // Network callbacks can add animations between loop iterations.
    pause_animations(is_sleeping.load());
    const uint32_t time_till_next = lv_timer_handler();


    // The Settings panel updates Config in place, so do not keep using the
    // startup snapshot after the user changes the timeout.
    // Once a second is soon enough, and spares a config lookup every pass.
    if (lv_tick_elaps(sleep_checked) >= 1000) {
      sleep_checked = lv_tick_get();
      display_sleep = conf->get<int32_t>("/ui/display_sleep_sec") * 1000;
      light_out = main_panel.tend_light(lv_display_get_inactive_time(NULL));
#ifdef GUPPY_FBDEV
      LinuxPanel::spare_processor(main_panel.printing());
#endif
      const int32_t saver_sec = conf->get<int32_t>("/ui/screensaver_sec", -1);
      const bool allowed = !main_panel.printing() || conf->get<bool>("/ui/screensaver_print", true);
      if (!is_sleeping.load()) {  // a print that ends does not light the display up again
        saver_after = saver_sec > 0 && allowed ? saver_sec * 1000 : 0;
        saver_stays = saver_after > 0 && conf->get<bool>("/ui/screensaver_stays", false);
      }
      if (saver.shown() && !is_sleeping.load()) {
        saver.update(main_panel.screensaver_info());
      }
    }
    if (light_out && lv_display_get_inactive_time(NULL) < 1000) {
      light_out = main_panel.tend_light(0);
    }
    if (lv_tick_elaps(update_checked) >= 3000) {
      update_checked = lv_tick_get();
      if (self_update.replaced()) {
        LOG_INFO("{} was updated, starting the new version", APP_NAME);
        self_update.restart();
      }
#ifdef HAPPY_PLUGINS
      main_panel.tend_plugins();
#endif
    }

    if (display_sleep != -1) {
      const uint32_t current_inactive = lv_display_get_inactive_time(NULL);
      if (current_inactive < last_inactive) {
        inactive_baseline = current_inactive;
      }
      last_inactive = current_inactive;

      const uint32_t effective_inactive = current_inactive - inactive_baseline;
      const bool save = Screensaver::testing || (saver_after > 0 && effective_inactive > saver_after);
      if (save != saver.shown()) {
        const std::string style = conf->get<std::string>("/ui/screensaver_style", "none");
        Background::set_screensaver(save ? style.c_str() : nullptr);
        if (save) {
          saver.show(main_panel.screensaver_info());
        } else {
          saver.hide();
        }
      }
      // the screensaver has its time first, and the display's own starts after it
      if (display_sleep > 0 && !saver_stays && effective_inactive > saver_after + display_sleep) {
        if (!is_sleeping.load()) {
          LOG_DEBUG("putting display to sleeping after {} ms effective inactivity", effective_inactive);
#ifdef GUPPY_FBDEV
#ifdef COSMOS
          LinuxPanel::blank();
#else
          if (backlight_dir.empty()) {
            LinuxPanel::blank();
          } else {
            backlight_set("0");
          }
#endif
#endif
          lv_obj_set_hidden(sleep_cover, false);
          // Draw the cover once, then stop drawing and animating until wake
          lv_refr_now(NULL);
          pause_while_asleep(true);
          saver.set_asleep(true);
          ws.set_display_asleep(true);
          is_sleeping = true;
        }
      } else {
        if (is_sleeping.load()) {
          LOG_DEBUG("waking up display");
          Screensaver::testing = false;
#ifdef GUPPY_FBDEV
#ifdef COSMOS
          LinuxPanel::unblank();
#else
          if (backlight_dir.empty()) {
            LinuxPanel::unblank();
          } else {
            backlight_set(backlight_max);
          }
#endif
#endif
          pause_while_asleep(false);
          saver.set_asleep(false);
          lv_obj_set_hidden(sleep_cover, true);
          ws.set_display_asleep(false);
          is_sleeping = false;
        }
      }
    }
    pause_animations(is_sleeping.load());
#ifdef HAPPY_PLUGINS
    main_panel.tell_plugins_screen(is_sleeping.load() ? "sleep" : saver.shown() ? "screensaver" : "awake");
#endif
#ifndef GUPPY_SDL
    const bool resting = is_sleeping.load() || !touch_active();
    if (resting) {
      pause_touch_reads(true);
    }
#endif

    lv_lock.unlock();

#ifdef __GLIBC__
    // what pages and replies leave empty in the middle of the heap
    if (lv_tick_elaps(trimmed) >= 60 * 1000) {
      trimmed = lv_tick_get();
      malloc_trim(0);
    }
#endif

    // Wait until LVGL's next timer is due, capped at one display frame so
    // updates from the network thread are rendered promptly. SDL also needs
    // its event poll serviced every 10 ms. The lock is released while waiting.
    // The loop waits on the touch device itself: a finger coming down or up
    // ends the wait at once. Asleep or with no finger on the screen the touch
    // reads are paused, and it waits up to 100 ms at a time: a new reading can
    // wait that long to be shown.
#ifdef GUPPY_SDL
    const uint32_t awake_wait = 10;
#elif defined(__ANDROID__)
    const uint32_t awake_wait = AndroidApp::frame_ms();
#else
    const uint32_t awake_wait = LV_DEF_REFR_PERIOD;
#endif
    const uint32_t max_wait = is_sleeping.load() ? 100 : awake_wait;
    uint32_t wait_ms = time_till_next;
    if (wait_ms < 1) {
      wait_ms = 1;
    }
    else if (wait_ms > max_wait) {
      wait_ms = max_wait;
    }
#ifndef GUPPY_SDL
    if (LinuxPanel::touch_fd() >= 0) {
      if (resting && time_till_next > wait_ms) {
        wait_ms = time_till_next < 100 ? time_till_next : 100;
      }
      const uint32_t started = custom_tick_get();
      for (uint32_t waited = 0; waited < wait_ms; waited = custom_tick_get() - started) {
        struct pollfd touch = {LinuxPanel::touch_fd(), POLLIN, 0};
        const int ready = poll(&touch, 1, wait_ms - waited);
        if (ready == 0) {
          break;
        }
        if (ready < 0 || !(touch.revents & POLLIN)) {
          usleep((wait_ms - waited) * 1000); // an error or a signal, not a touch: don't spin
          break;
        }
        // down and up at once; a drag has its reads every LV_DEF_REFR_PERIOD
        if (resting || LinuxPanel::touch_changed()) {
          std::lock_guard<std::mutex> lock(lv_lock);
          pause_touch_reads(false);
          break;
        }
      }
      continue;
    }
#endif
    usleep(wait_ms * 1000);
  }
}

// Called under lv_lock. Asleep, nothing is drawn: the display refresh timer
// and touch reads pause (pause_touch_reads). The animation timer is
// pause_animations's, which the loop calls every pass.
void GuppyScreen::pause_while_asleep(bool pause) {
  lv_display_t *disp = lv_display_get_default();
  if (disp != NULL && disp->refr_timer != NULL) {
    if (pause) {
      lv_timer_pause(disp->refr_timer);
    }
    else {
      lv_timer_resume(disp->refr_timer);
    }
  }
  pause_touch_reads(pause);
  Background::set_asleep(pause);
}

// Called under lv_lock. Pause only the animation timer; input, network-driven
// UI updates and other LVGL timers must keep working while the screen sleeps.
void GuppyScreen::pause_animations(bool pause) {
  lv_timer_t *timer = lv_anim_get_timer();
  if (timer->timer_cb != &handle_animation_timer) {
    animation_timer_cb = timer->timer_cb;
    lv_timer_set_cb(timer, &handle_animation_timer);
  }
  const bool was_paused = animations_paused;
  animations_paused = pause;
  if (pause) {
    lv_timer_pause(timer);
  } else if (was_paused && lv_anim_count_running() > 0) {
    lv_timer_resume(timer);
    lv_timer_ready(timer);
  }
}

// A finger on the screen, lately, or a list still moving after one: LVGL works
// all of these out from its touch reads.
bool GuppyScreen::touch_active() {
  if (lv_display_get_inactive_time(NULL) < 500) {
    return true;
  }
  for (lv_indev_t *indev = lv_indev_get_next(NULL); indev != NULL; indev = lv_indev_get_next(indev)) {
    if (lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED || lv_indev_get_scroll_obj(indev) != NULL) {
      return true;
    }
  }
  return false;
}

// LVGL reads the touch panel every LV_DEF_REFR_PERIOD (30 ms), which
// would wake the loop 33 times a second. With no finger on it the loop waits on
// the touch device instead, and resuming reads it at once, so a
// waking touch is seen pressed while the screen saver still catches it.
void GuppyScreen::pause_touch_reads(bool pause) {
#ifndef GUPPY_SDL
  if (LinuxPanel::touch_fd() < 0) {
    return; // nothing to wait on, so keep reading
  }
  for (lv_indev_t *indev = lv_indev_get_next(NULL); indev != NULL; indev = lv_indev_get_next(indev)) {
    lv_timer_t *t = lv_indev_get_read_timer(indev);
    if (t == NULL) {
      continue;
    }
    if (pause) {
      lv_timer_pause(t);
    }
    else {
      lv_timer_resume(t);
      lv_timer_ready(t);
    }
  }
#else
  LV_UNUSED(pause);
#endif
}

std::mutex &GuppyScreen::get_lock() {
  return lv_lock;
}

void GuppyScreen::connect_ws(const std::string &url) {
  init_panel.waiting_for_moonraker();
  ws.connect(url.c_str(),
   [this]() { init_panel.websocket_connected(ws); },
   [this]() { init_panel.klippy_ready(ws); },
   [this]() { init_panel.klippy_disconnected(ws); },
   [this]() { init_panel.klippy_shutdown(ws); },
   [this]() { init_panel.websocket_disconnected(ws); });
}

void GuppyScreen::new_theme_apply_cb(lv_theme_t *th, lv_obj_t *obj) {
  // LVGL's theme gives its page look no font, so text would be the size of the
  // build's default font instead of the screen's.
  if (lv_obj_get_parent(obj) == NULL || lv_obj_check_type(obj, &lv_keyboard_class) || Tabs::is(obj)) {
    lv_obj_set_style_text_font(obj, th->font_normal, LV_PART_MAIN);
  }

  if (lv_obj_check_type(obj, &lv_obj_class)) {
    lv_obj_add_style(obj, &style_container, 0);
  }

  // Widget looks by class: a panel never styles a keyboard, entry or table
  // itself, so one edit to Theme reaches all of them. Panels may still add a
  // style on top for a genuinely different role (the console log is a panel).
  // Screens are skipped: the first one is created before there is an active
  // screen to read the primary colour from, and styles() would hang on it.
  if (lv_obj_get_parent(obj) == NULL) {
    return;
  }
  Theme::Styles &s = Theme::styles();
  // every text button is the stock grey button; LVGL's own theme, this one's
  // parent, darkens it under a finger and greys it out when disabled
  if (lv_obj_check_type(obj, &lv_button_class)) {
    lv_obj_add_style(obj, &s.btn, LV_PART_MAIN);
  }
  // lists are swiped, so only a dropdown's list draws a scrollbar: closed up, it
  // gives no other hint of how many options it holds
  if (!lv_obj_check_type(obj, &lv_label_class) && !lv_obj_check_type(obj, &lv_image_class)) {
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
  }
  // button matrices (selectors, dialog button rows) and keyboards share the
  // key look; the one difference is what CHECKED means
  if (lv_obj_check_type(obj, &lv_buttonmatrix_class) || lv_obj_check_type(obj, &lv_keyboard_class)) {
    lv_obj_add_style(obj, &s.key_body, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.key, LV_PART_ITEMS);
    lv_obj_add_style(obj, &s.key_pressed, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_add_style(obj, &s.key_disabled, LV_PART_ITEMS | LV_STATE_DISABLED);
    // a matrix's checked key is the chosen value: accent. A keyboard's checked
    // keys are its control keys: plain.
    if (lv_obj_check_type(obj, &lv_keyboard_class)) {
      lv_obj_add_style(obj, &s.key_ctrl, LV_PART_ITEMS | LV_STATE_CHECKED);
    } else {
      lv_obj_add_style(obj, &s.key_checked, LV_PART_ITEMS | LV_STATE_CHECKED);
    }
  }
  if (lv_obj_check_type(obj, &lv_textarea_class)) {
    lv_obj_add_style(obj, &s.input, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.input_placeholder, LV_PART_TEXTAREA_PLACEHOLDER);
  }
  // a dropdown is an entry that opens a list: the closed box and the list share
  // the entry's look; its rows take the surface, and the chosen one the accent
  if (lv_obj_check_type(obj, &lv_dropdown_class)) {
    lv_obj_add_style(obj, &s.input, LV_PART_MAIN);
  }
  if (lv_obj_check_type(obj, &lv_dropdownlist_class)) {
    lv_obj_add_style(obj, &s.input, LV_PART_MAIN);
    // to the edge of the screen, not the theme's 180 pixels: one line on a phone
    lv_obj_set_style_max_height(obj, LV_COORD_MAX, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.option, LV_PART_SELECTED);
    lv_obj_add_style(obj, &s.key_checked, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_add_style(obj, &s.key_pressed, LV_PART_SELECTED | LV_STATE_PRESSED);
    lv_obj_add_style(obj, &s.list_scrollbar, LV_PART_SCROLLBAR);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_scroll_dir(obj, LV_DIR_VER);
  }
  if (lv_obj_check_type(obj, &lv_table_class)) {
    lv_obj_add_style(obj, &s.table, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.table_cell, LV_PART_ITEMS);
  }
  // sliders, bars, switches, arcs, spinners: groove in the raised grey, the
  // filled part in the accent, knobs in the text colour
  if (lv_obj_check_type(obj, &lv_arc_class) || lv_obj_check_type(obj, &lv_spinner_class)) {
    lv_obj_add_style(obj, &s.arc_track, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.arc_fill, LV_PART_INDICATOR);
  } else if (lv_obj_check_type(obj, &lv_switch_class)) {
    // a switch is a grey channel that shows the accent only once it is on, with
    // a knob in the icon colour
    lv_obj_add_style(obj, &s.track, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.switch_knob, LV_PART_KNOB);
    lv_obj_add_style(obj, &s.track, LV_PART_INDICATOR);
    lv_obj_add_style(obj, &s.fill, LV_PART_INDICATOR | LV_STATE_CHECKED);
  } else if (lv_obj_check_type(obj, &lv_slider_class) || lv_obj_check_type(obj, &lv_bar_class)) {
    lv_obj_add_style(obj, &s.groove, LV_PART_MAIN);
    lv_obj_add_style(obj, &s.fill, LV_PART_INDICATOR);
    lv_obj_add_style(obj, &s.knob, LV_PART_KNOB);
    if (lv_obj_check_type(obj, &lv_slider_class)) {
      lv_obj_add_style(obj, &s.slider, LV_PART_MAIN);
    }
  }
}

#ifdef GUPPY_CALIBRATE
void GuppyScreen::handle_calibrated(lv_event_t *event) {
  LOG_INFO("finished calibration");
  lv_obj_t *main_screen = (lv_obj_t *)event->user_data;
  lv_screen_load(main_screen);
}

std::vector<float> GuppyScreen::load_calibration_coeff() {
  std::string config_path = fs::canonical("/proc/self/exe").parent_path() / "calibration.json";
  std::ifstream f(config_path);
  if (!f.is_open()) {
    return {};
  }

  json j;
  f >> j;
  if (!j.is_object()) {
    LOG_INFO("discarding calibration data: legacy or invalid format");
    return {};
  }

  if (!j.contains("version") || !j["version"].is_number() ||
      j["version"].get<double>() != calibration_version) {
    LOG_INFO("discarding calibration data: missing or unsupported version (expected {})", calibration_version);
    return {};
  }

  if (!j.contains("display_rotate") || !j["display_rotate"].is_number_unsigned()) {
    LOG_INFO("discarding calibration data: missing display_rotate");
    return {};
  }

  Config *conf = Config::get_instance();
  auto current_rotate = conf->get<std::uint32_t>("/ui/display_rotate");

  auto saved_rotate = j["display_rotate"].get<std::uint32_t>();
  if (saved_rotate != current_rotate) {
    LOG_INFO("discarding calibration data: display_rotate changed from {} to {}", saved_rotate, current_rotate);
    return {};
  }

  if (!j.contains("calibrations") || !j["calibrations"].is_array()) {
    LOG_INFO("discarding calibration data: missing calibrations");
    return {};
  }

  const auto& calibration_values = j["calibrations"];
  if (calibration_values.size() != 6) {
    LOG_INFO("discarding calibration data: expected 6 calibration coefficients, got {}", calibration_values.size());
    return {};
  }

  std::vector<float> coeffs;
  coeffs.reserve(calibration_values.size());
  for (const auto& v : calibration_values) {
    coeffs.push_back(v.get<float>());
  }
  return coeffs;
}

void GuppyScreen::save_calibration_coeff(lv_tc_coeff_t coeff) {
  auto config_path = fs::canonical("/proc/self/exe").parent_path() / "calibration.json";
  Config *conf = Config::get_instance();
  json j = {
    {"version", calibration_version},
    {"display_rotate", conf->get<std::uint32_t>("/ui/display_rotate")},
    {"calibrations", {coeff.a, coeff.b, coeff.c, coeff.d, coeff.e, coeff.f}},
  };
  std::ofstream f(config_path, std::ios::trunc);
  f << j.dump(2);
}
#endif

// LVGL's clock, see hal_init
uint32_t custom_tick_get(void) {
  static uint64_t start_ms = 0;
  if (start_ms == 0) {
    struct timespec ts_start;
    clock_gettime(CLOCK_MONOTONIC, &ts_start);
    start_ms = static_cast<uint64_t>(ts_start.tv_sec) * 1000ULL +
               static_cast<uint64_t>(ts_start.tv_nsec) / 1000000ULL;
  }

  struct timespec ts_now;
  clock_gettime(CLOCK_MONOTONIC, &ts_now);
  const uint64_t now_ms = static_cast<uint64_t>(ts_now.tv_sec) * 1000ULL +
                          static_cast<uint64_t>(ts_now.tv_nsec) / 1000000ULL;

  return static_cast<uint32_t>(now_ms - start_ms);
}
