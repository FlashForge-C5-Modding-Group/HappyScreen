#ifndef __SETTING_PANEL_H__
#define __SETTING_PANEL_H__

#ifdef HAPPY_PLUGINS
#include "plugins_page.h"
#endif
#include "button_container.h"
#include "preheat_popout.h"
#ifndef __ANDROID__
#include "wifi_panel.h"
#endif
#include "websocket_client.h"
#include "i18n.h"
#ifdef COSMOS
#include "update_manager_client.h"
#endif
#include "colour_picker.h"
#include "switches_page.h"
#include "calibration_page.h"
#include "updates_page.h"
#include "printers_page.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

// A card for a setting: its name, a line under it if it needs one, and room for
// its control at the right.
lv_obj_t *create_setting_row(lv_obj_t *page, const char *name, const char *detail);
// The whole line of a setting works its control.
void take_line(lv_obj_t *control);

class SettingPanel {
 public:
  SettingPanel(KWebSocketClient &c, std::mutex &, lv_obj_t *parent);
  ~SettingPanel();

  lv_obj_t *get_container();
  void foreground();
  void background();  // another tab was opened
  // where restart_here() was; false when this is another start
  bool reopen();
#ifndef COSMOS
  void moonraker_connected();
#endif
#ifdef HAPPY_PLUGINS
  void show_plugins(Plugins &plugins);
  void forget_plugins();
#endif
  // Klipper's switches and calibrations are known, and change
  void show_switches();
  void consume(const json &status);
  void set_printer_name(const std::string &name);
  // Firmware restart is a Klipper RPC, so it only works while Moonraker is
  // connected to Klipper.
  void set_firmware_restart_available(bool available);

#ifndef COSMOS
  // Unless a language was picked here, use the one Fluidd or Mainsail is set
  // to, if there is a translation for it.
  void follow_web_language();
#endif

  // set by the owner of the home screen
  std::function<void()> edit_home;
  std::function<void()> reset_home;
  std::function<void()> edit_sidebar;
  std::function<void()> edit_macros;
  std::function<void()> edit_tile_colours;
  std::function<void()> open_history;
  std::function<void()> clock_changed;

  void handle_callback(lv_event_t *event);

  static void _handle_callback(lv_event_t *event) {
    SettingPanel *panel = (SettingPanel*)event->user_data;
    panel->handle_callback(event);
  };

 private:
  // false when it is the same already, or could not be saved
  static bool save_theme(const char *key, const std::string &value);
  // for what is only read at the start, like the palette and the language: the
  // new start opens this page again, scrolled to the same place
  [[noreturn]] void restart_here();
  void ask_reset_home();
  ColourPicker colour_picker;
  // a category in the menu at the left, and what it shows at the right
  struct Section {
    lv_obj_t *button;
    lv_obj_t *page;
  };
  lv_obj_t *add_section(const char *name, const void *icon);
  void select(size_t section);
#ifdef HAPPY_PLUGINS
  void add_plugins_section();
  void add_plugin_catalog();
  std::unique_ptr<PluginsPage> plugins;  // only with a plugin
  lv_obj_t *plugins_cont = nullptr;      // and with OpenCreator's catalog to get one from
#endif
  // the background's warning and pause switch, only while there is one
  void show_background_options();
  void tap_banner();
  void toggle_happy();
  lv_obj_t *background_selector = nullptr;
  lv_obj_t *background_warning = nullptr;
  lv_obj_t *banner_name = nullptr;
  int banner_taps = 0;
  int before_happy = 0;  // the background to go back to
  uint32_t banner_tapped = 0;
  void refresh_section();
  void create_about();
  void refresh_about();
  lv_obj_t *about_name = nullptr;
  static void _setting_changed_cb(lv_event_t *event);
  void setting_changed(lv_event_t *event);
  void refresh_emergency_stop_warning();
#ifndef COSMOS
  void select_current_language();
  void use_web_language(const std::string &locale);
#endif
  void refresh_sleep_timeout_warning();

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  bool owns_cont;
  lv_obj_t *cont;
  lv_obj_t *menu;
  lv_obj_t *pages;
  std::vector<Section> sections;
  size_t selected = 0;
  lv_obj_t *home_cont;
  lv_obj_t *prints_cont;
  lv_obj_t *switches_cont;
  lv_obj_t *calibration_cont;
  lv_obj_t *display_cont;
  lv_obj_t *language_cont;
  lv_obj_t *wifi_cont;
  lv_obj_t *actions_cont;
#ifndef COSMOS
  lv_obj_t *updates_cont;
#endif
  lv_obj_t *about_cont;
  lv_obj_t *emergency_prompt_switch;
  lv_obj_t *emergency_stop_warning;
  lv_obj_t *sleep_timeout_selector;
#ifndef COSMOS
  lv_obj_t *language_selector;
  std::vector<I18n::Language> languages;
#endif
  lv_obj_t *sleep_timeout_warning;
  std::vector<lv_obj_t *> screensaver_rows;  // what there is to choose once it is on
  lv_obj_t *clock_selector;
  std::vector<int> clock_offsets;  // minutes from UTC, in the selector's order
  std::vector<lv_obj_t *> saved_switches;  // each holds its [ui] key
  PreheatEditor preheat_editor;
  PrintersPage printers;
#ifdef COSMOS
  UpdateManagerClient update_manager;
#endif

  SwitchesPage switches;
  CalibrationPage calibration;
#ifndef __ANDROID__  // the phone has its own
  WifiPanel wifi_panel;
#endif
#ifndef COSMOS
  UpdatesPage updates;
#endif

  ButtonContainer restart_klipper_btn;
  ButtonContainer restart_firmware_btn;
  ButtonContainer guppy_restart_btn;
  ButtonContainer support_zip_btn;
  ButtonContainer factory_reset_btn;
#ifdef COSMOS
  ButtonContainer update_btn;
#else
  ButtonContainer shutdown_host_btn;
#endif

  // the About page's figures and lines
  lv_obj_t *about_jobs = nullptr;
  lv_obj_t *about_time = nullptr;
  lv_obj_t *about_filament = nullptr;
  lv_obj_t *about_klipper = nullptr;
  lv_obj_t *about_address = nullptr;
  lv_obj_t *about_memory = nullptr;
  lv_obj_t *about_storage = nullptr;
  lv_obj_t *about_uptime = nullptr;
};

#endif // __SETTING_PANEL_H__
