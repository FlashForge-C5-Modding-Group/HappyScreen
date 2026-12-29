#include "lvgl/lvgl.h"
#include "theme.h"
#include "small_icons.h"
#ifdef GUPPY_SDL
#include <SDL2/SDL.h>
#include "gpu_window.h"
#include <cstdio>
#else
#include "linux_panel.h"
#ifdef HAPPY_PLUGINS
#include "plugin_fingers.h"
#endif
#endif
#ifdef GUPPY_CALIBRATE
#include "lv_tc.h"
#include "lv_tc_screen.h"
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <cstdlib>
#include <experimental/filesystem>

namespace fs = std::experimental::filesystem;

static void hal_init(lv_color_t p, lv_color_t s);

#include "guppyscreen.h"
#include "logger.h"
#include "hv/hlog.h"
#include "config.h"
#include "first_config.h"

#include <algorithm>

using namespace hv;

#ifdef GUPPY_SDL
static int sdl_window_event_watch(void *userdata, SDL_Event *event) {
    (void) userdata;

    // before LVGL sees it: its own way out leaves the other threads running
    if (event->type == SDL_QUIT ||
        (event->type == SDL_WINDOWEVENT && event->window.event == SDL_WINDOWEVENT_CLOSE)) {
        LOG_INFO("SDL quit requested");
        std::_Exit(0);
    }

    return 0;
}

// The window's size: SDL_RES=480x272 in the environment, or 800x480
static lv_display_t *create_window() {
    int width = 800;
    int height = 480;
    const char *res = std::getenv("SDL_RES");
    if (res != nullptr && (std::sscanf(res, "%dx%d", &width, &height) != 2 || width <= 0 || height <= 0)) {
        width = 800;
        height = 480;
    }
#ifdef GUPPY_GPU
    GpuWindow::before_window();
    lv_display_t *disp = lv_sdl_window_create(width, height);
    GpuWindow::draw_in(disp);
    return disp;
#else
    lv_display_t *disp = lv_sdl_window_create(width, height);
    SmallIcons::keep();
    return disp;
#endif
}
#endif

int main() {
#ifdef GUPPY_FBDEV
    // Klipper, Moonraker and all else that a print needs go first
    setpriority(PRIO_PROCESS, 0, std::max(getpriority(PRIO_PROCESS, 0), 5));
#endif
    const char* config_file_env = std::getenv("CONFIG_FILE");
    fs::path config_path = config_file_env && config_file_env[0] != '\0'
        ? fs::path(config_file_env)
        : fs::canonical("/proc/self/exe").parent_path() / "happyscreen.cfg";

    Config *conf = Config::get_instance();
    if (!fs::exists(config_path)) {
        LOG_INFO("Config file {} not found, writing one", config_path.string());
        if (!FirstConfig::write(config_path.string())) {
            LOG_ERROR("Failed to write {}", config_path.string());
            return 1;
        }
    }
    if (!conf->load(config_path.string())) {
        LOG_ERROR("Failed to load {}", config_path.string());
        return 1;
    }

    const char* config_override_env = std::getenv("CONFIG_OVERRIDE_FILE");
    if (config_override_env && config_override_env[0] != '\0') {
        fs::path config_override_path = fs::path(config_override_env);
        conf->set_override_path(config_override_path.string());
        if (fs::exists(config_override_path)) {
            if (!conf->load_override(config_override_path.string())) {
                LOG_ERROR("Failed to load override config {}", config_override_path.string());
                return 1;
            }
        } else {
            LOG_INFO("Override config file {} not found, continuing without overrides", config_override_path.string());
        }
    }

#ifndef COSMOS
    std::string language = conf->get<std::string>("/ui/language", "auto");
    if (language == "auto") {
        // the web interface's, as it was last time; asked again once connected
        language = conf->get<std::string>("/ui/web_language", "en");
    }
    if (!I18n::load(I18n::default_dir(), language)) {
        LOG_ERROR("Failed to load language {}, using English", language);
    }
#endif

#ifdef __GLIBC__
    // one pool for the few threads there are: each of its own would keep memory
    mallopt(M_ARENA_MAX, 1);
    // Previews, what they are read with and long replies stay out of it and go
    // back when freed: holes they leave in it stay the program's, even after
    // malloc_trim() on the Creator 5. Left to itself glibc takes the first of
    // them as the size to keep.
    mallopt(M_MMAP_THRESHOLD, 16 * 1024);
    mallopt(M_TRIM_THRESHOLD, 64 * 1024);
#endif

    GuppyScreen::init(hal_init);
    GuppyScreen::loop();
    return 0;
}

static void hal_init(lv_color_t primary, lv_color_t secondary) {
#ifdef GUPPY_SDL
    lv_display_t *disp = create_window();
    SDL_AddEventWatch(sdl_window_event_watch, nullptr);
    lv_sdl_mouse_create();
#else
    lv_display_t *disp = LinuxPanel::create_display();
    if (disp == nullptr) {
        LOG_ERROR("There is no framebuffer to draw on");
        std::exit(1);
    }
    SmallIcons::keep();
    // LVGL defaults scale with the screen
    lv_display_set_dpi(disp, LV_DPI_DEF * lv_display_get_horizontal_resolution(disp) / 480);

    const char *rotate_env = std::getenv("DISPLAY_ROTATE");
    std::uint32_t rotate_value;
    if (rotate_env != nullptr && rotate_env[0] != '\0') {
        char *end = nullptr;
        const unsigned long rotate = std::strtoul(rotate_env, &end, 10);
        if (end == rotate_env || *end != '\0' || rotate > 3) {
            LOG_ERROR("Invalid DISPLAY_ROTATE='{}', expected 0-3", rotate_env);
            rotate_value = 0;
        } else {
            rotate_value = static_cast<std::uint32_t>(rotate);
        }
    } else {
        // Fall back to the config file for legacy installations.
        rotate_value = Config::get_instance()->get<std::uint32_t>("/ui/display_rotate");
    }

    if (rotate_value > 0 && rotate_value < 4) {
        lv_display_set_rotation(disp, static_cast<lv_display_rotation_t>(rotate_value));
    }

    const char *device = std::getenv("LVGL_EVDEV_DEV");
    if (device != nullptr && device[0] != '\0') {
        LOG_INFO("Input Device is: {}", device);
    } else { // k1 will continue to use this
        device = LinuxPanel::TOUCH_DEVICE;
    }
    lv_indev_t *touch = LinuxPanel::create_touch(device);
#ifdef HAPPY_PLUGINS
    PluginFingers::all = &LinuxPanel::fingers;
#endif
#ifdef GUPPY_CALIBRATE
    lv_tc_indev_init(touch, &LinuxPanel::read_touch);
#else
    LV_UNUSED(touch);
#endif
#endif
    // the drivers bring clocks of their own
    lv_tick_set_cb(&custom_tick_get);

    // 12 on a 480x272 panel, 20 on 800x480 -- the same sizes the build used to
    // pick with an #ifdef, now read off the display that is actually attached.
    // Dark or light follows the configured page colour, so what LVGL paints on
    // its own (scrollbars, cursors, chart defaults) suits a light theme too.
    const bool dark = lv_color_brightness(Theme::col(Theme::BG)) < 128;
    lv_theme_t * th = lv_theme_default_init(disp, primary, secondary, dark, Theme::scale_font(12));
    lv_display_set_theme(disp, th);
}
