#ifndef __PLATFORM_H__
#define __PLATFORM_H__

// libhv's hplatform.h defines OS_ANDROID as well; keep the two compatible.
#if (defined(ANDROID) || defined(__ANDROID__)) && !defined(OS_ANDROID)
  #define OS_ANDROID
#endif

#ifdef OS_ANDROID
#include <functional>
#include <string>
// What the Android app around this gives it (happy_android.cpp, happy_fonts.cpp
// and happy_icons.c of the app).
struct _lv_font_t;
struct _lv_obj_t;

// Starts the app over in a new process: the settings are read once.
void android_restart_app();
// The screen timeout: true turns the backlight off, false on again.
void android_set_display_sleep(bool sleeping);
// The app is not on the screen: nothing to draw for.
bool android_hidden();
// The app keeps several printers: their list, for Settings, and the name the one
// in use was given.
void android_fill_printers(struct _lv_obj_t *page);
std::string android_printer_name();
int android_printer_count();
// Tapping the name on the home screen: a menu of the printers, under that label.
void android_open_printer_menu(struct _lv_obj_t *label);
// Called, with LVGL's lock held, when a printer was added, edited or removed.
void android_on_printers_changed(std::function<void()> changed);
// Where the app unpacked languages/ and the config.
std::string android_files_dir();
// The text (Montserrat) at exactly px pixels, and the size of a font of these; 0
// for any other.
const struct _lv_font_t *android_text_font(int px);
int android_font_px(const struct _lv_font_t *font);
// The console's fixed width font.
const struct _lv_font_t *android_console_font(int px);
#endif

#endif  // __PLATFORM_H__
