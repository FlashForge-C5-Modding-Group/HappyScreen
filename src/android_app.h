#ifndef __ANDROID_APP_H__
#define __ANDROID_APP_H__

// What the Android app (android/) does for the screen instead of the printer's
// Linux: android/app/src/main/cpp/happy_android.cpp and happy_fonts.cpp.
#ifdef __ANDROID__
#include "lvgl/lvgl.h"

#include <string>

namespace AndroidApp {

// where the app unpacks languages/
const std::string &files_dir();
// one frame of the phone's display
int frame_ms();
// nobody sees it: another app is in front
bool hidden();
// or the phone turns it off as with any other app
void keep_screen_on(bool on);
// the app's list of printers, over the screen
void show_printers();
// Montserrat of any size, with every letter the phone has a font for
const lv_font_t *text_font(int px);
const lv_font_t *console_font();

}  // namespace AndroidApp
#endif

#endif  // __ANDROID_APP_H__
