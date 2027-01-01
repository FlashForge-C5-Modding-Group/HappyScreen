#include "setting_panel.h"
#include "android_app.h"
#include "easter_eggs.h"
#include "party.h"
#include "accent.h"
#include "background.h"
#include "print_panel.h"
#include "screensaver.h"
#include "app_name.h"
#include "config.h"
#include "logger.h"
#include "subprocess.hpp"
#include "simple_dialog.h"
#include "state.h"
#include "self_update.h"
#include "utils.h"
#include "icons.h"
#include "theme.h"

#include <algorithm>
#include <cstdlib>
#include <vector>

using namespace Theme;

namespace sp = subprocess;

struct deferred_cmd_ctx {
    lv_obj_t * mbox;
    std::string cmd;
    const char * failure_title;
    const char * failure_message;
};

// Long enough for LVGL to render the dialog before the command blocks the UI thread.
static constexpr uint32_t DEFERRED_COMMAND_DELAY_MS = 500;
// The factory reset dialog is deliberately left up longer before we block.
static constexpr uint32_t FACTORY_RESET_DELAY_MS = 5000;

static constexpr int32_t DISPLAY_SLEEP_VALUES[] = {-1, 60, 300, 600, 1800};
static const char *DISPLAY_SLEEP_MAP[] = {"Never", "1 min", "5 min", "10 min", "30 min", ""};

static constexpr struct {
  int32_t seconds;
  const char *text;
} IDLE_TIMES[] = {{-1, "Never"}, {30, "30 s"}, {60, "1 min"}, {120, "2 min"}, {300, "5 min"},
                         {600, "10 min"}, {900, "15 min"}, {1800, "30 min"}, {3600, "1 h"}};

static int display_sleep_index(int32_t seconds) {
  for (size_t i = 0; i < sizeof(DISPLAY_SLEEP_VALUES) / sizeof(DISPLAY_SLEEP_VALUES[0]); ++i) {
    if (DISPLAY_SLEEP_VALUES[i] == seconds) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

#ifndef __ANDROID__
static WifiPanelOptions embedded_wifi_options(lv_obj_t *parent) {
  WifiPanelOptions opts;
  opts.parent = parent;
  opts.flush = true;
  return opts;
}
#endif
static int call_command(const std::string &cmd) {
    try {
        return sp::call(cmd);
    } catch (const std::exception &e) {
        LOG_ERROR("Failed to execute command '{}': {}", cmd, e.what());
        return -1;
    }
}

static void run_deferred_command_cb(lv_timer_t * t) {
    deferred_cmd_ctx * ctx = (deferred_cmd_ctx *)t->user_data;

    int ret = call_command(ctx->cmd);

    if (ret != 0) {
        simple_dialog_close(ctx->mbox);
        create_simple_dialog(lv_screen_active(),
                             ctx->failure_title,
                             ctx->failure_message,
                             true,
                             true);
    }

    delete ctx;
    lv_timer_delete(t);
}

// Commands such as update and factory reset block for a long
// time and then reboot the printer. Calling them straight from the click
// handler freezes the UI thread before LVGL gets a chance to draw, so the press
// appears to do nothing at all until the machine reboots. Put the dialog up
// first and defer the command to a one shot timer so the screen is rendered
// before we block on it.
static void run_command_deferred(lv_obj_t * mbox,
                                 const std::string &cmd,
                                 const char * failure_title,
                                 const char * failure_message,
                                 uint32_t delay_ms) {
    deferred_cmd_ctx * ctx = new deferred_cmd_ctx{ mbox, cmd, failure_title, failure_message };
    lv_timer_t * timer = lv_timer_create(run_deferred_command_cb, delay_ms, ctx);
    lv_timer_set_repeat_count(timer, 1);
}

static void layout_tiles(lv_obj_t *cont, const std::vector<ButtonContainer *> &tiles) {
  static const size_t cols = 2;
  static int32_t grid_col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  // four rows share the page, so fewer are not stretched
  static int32_t grid_row_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                      LV_GRID_TEMPLATE_LAST};
  lv_obj_set_grid_dsc_array(cont, grid_col_dsc, grid_row_dsc);

  for (size_t i = 0; i < tiles.size(); i++) {
    tiles[i]->use_line();
    auto *tile = tiles[i]->get_container();
    // one size for all of them, which the longest name still fits
    Theme::set_fit_font(lv_obj_get_child(tile, 1), Theme::scale_font(9));
    lv_obj_set_style_pad_hor(tile, Theme::gap(), 0);
    lv_obj_set_style_pad_column(tile, Theme::gap(), 0);
    lv_obj_set_grid_cell(tile, LV_GRID_ALIGN_STRETCH, i % cols, 1, LV_GRID_ALIGN_STRETCH, i / cols, 1);
  }
}

// The whole line of a setting works its control, not only the few pixels of it.
// So a finger is sooner on one by accident: swiping over it is no tap, and
// neither is the tap that closes a list.
void take_line(lv_obj_t *control) {
  lv_obj_set_ext_click_area(control, lv_display_get_horizontal_resolution(NULL));
  lv_obj_set_gesture_bubble(control, false);
  lv_obj_add_event_cb(control, [](lv_event_t *e) {
    lv_indev_wait_release(lv_indev_active());
    lv_obj_remove_state(lv_event_get_target_obj(e), LV_STATE_PRESSED);
  }, LV_EVENT_GESTURE, nullptr);
  if (!lv_obj_check_type(control, &lv_dropdown_class)) {
    return;
  }
  static lv_obj_t *cover = nullptr;  // only one list is open at a time
  lv_obj_add_event_cb(control, [](lv_event_t *e) {
    cover = Theme::create_row(lv_screen_active());
    lv_obj_set_size(cover, LV_PCT(100), LV_PCT(100));
    lv_obj_move_to_index(lv_dropdown_get_list(lv_event_get_target_obj(e)), -1);
  }, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(control, [](lv_event_t *) {
    if (cover != nullptr) {  // sent for a closed list too
      lv_indev_wait_release(lv_indev_active());  // or the finger is on what is under it next
      lv_obj_delete_async(cover);
      cover = nullptr;
    }
  }, LV_EVENT_CANCEL, nullptr);
}

lv_obj_t *create_setting_row(lv_obj_t *page, const char *name, const char *detail) {
  lv_obj_t *row = lv_obj_create(page);
  lv_obj_add_style(row, &Theme::styles().row_card, 0);
  lv_obj_set_scrollable(row, false);
  lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(row, Theme::touch_h(), 0);
  lv_obj_set_style_pad_hor(row, 2 * Theme::gap(), 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t *text = Theme::create_row(row);
  lv_obj_set_clickable(text, false);
  lv_obj_set_size(text, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(text, 1);
  lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(text, 0, 0);
  lv_obj_t *label = lv_label_create(text);
  lv_label_set_text(label, name);
  lv_obj_set_width(label, LV_PCT(100));
  if (detail != nullptr) {
    lv_obj_t *line = lv_label_create(text);
    lv_label_set_text(line, detail);
    lv_obj_set_width(line, LV_PCT(100));
    lv_obj_add_style(line, &Theme::styles().dim_label, 0);
  }
  // a line as high as the card at least, for a short setting to be in its middle
  lv_obj_t *middle = Theme::create_row(row);
  lv_obj_set_clickable(middle, false);
  lv_obj_set_size(middle, 0, Theme::touch_h() - lv_obj_get_style_pad_top(row, LV_PART_MAIN) - lv_obj_get_style_pad_bottom(row, LV_PART_MAIN)
                             - 2 * lv_obj_get_style_border_width(row, LV_PART_MAIN));
  return row;
}

static std::string format_hours(double secs) {
  const long minutes = secs > 0 ? static_cast<long>(secs / 60) : 0;
  return minutes < 60 ? fmt::format("{}m", minutes) : fmt::format("{}h", minutes / 60);
}

// The colours that can be chosen under Display, a row of swatches each. The row
// has its entry as user data.
struct ColourSetting {
  const char *key;
  const char *name;
  const char *detail;
  const char *const *presets;
  size_t count;
};
static constexpr ColourSetting COLOURS[] = {
  {"primary_colour", "Colour", nullptr, Accent::PRESETS, std::size(Accent::PRESETS)},
  {"secondary_colour", "Second colour", "Some prompt buttons, and the gear on macros with settings",
   Accent::SECOND_PRESETS, std::size(Accent::SECOND_PRESETS)}};

static const ColourSetting &colour_setting_of(lv_obj_t *swatch) {
  return *static_cast<const ColourSetting *>(lv_obj_get_user_data(lv_obj_get_parent(swatch)));
}

SettingPanel::SettingPanel(KWebSocketClient &c, std::mutex &l, lv_obj_t *parent)
  : ws(c)
  , lv_lock(l)
  , owns_cont(parent == nullptr)
  , cont(Theme::create_screen(parent))  // fills the tab: it is the page
  , menu(Theme::create_row(cont))
  , pages(Theme::create_row(cont))
  , home_cont(add_section("Home", Icons::NAV_HOME))
  , prints_cont(add_section("Prints", Icons::PRINT))
  , switches_cont(add_section("Switches", Icons::NAV_SWITCHES))
  , calibration_cont(add_section("Calibration", Icons::FINE_TUNE_IMG))
  , display_cont(add_section("Display", Icons::GUI_IMG))
  , language_cont(add_section("Language", Icons::CLOCK_IMG))
#ifdef __ANDROID__
  , wifi_cont(add_section("Printers", LV_SYMBOL_WIFI))
#else
  , wifi_cont(add_section("Network", LV_SYMBOL_WIFI))
#endif
  , actions_cont(add_section("Tools", Icons::NAV_TOOLS))
#ifndef COSMOS
  , updates_cont(add_section("Updates", LV_SYMBOL_DOWNLOAD))
#endif
  , about_cont(add_section("About", Icons::INFO_IMG))
  , emergency_prompt_switch(nullptr)
  , emergency_stop_warning(nullptr)
  , sleep_timeout_selector(nullptr)
#ifndef COSMOS
  , language_selector(nullptr)
#endif
  , sleep_timeout_warning(nullptr)
#ifdef COSMOS
  , update_manager(c, l)
#endif
  , switches(c, l, switches_cont)
  , calibration(c, l, calibration_cont)
#ifndef __ANDROID__
  , wifi_panel(l, embedded_wifi_options(wifi_cont))
#endif
#ifndef COSMOS
  , updates(c, l, updates_cont)
#endif
  , restart_klipper_btn(actions_cont, Icons::RESTART_IMG, "Restart Klipper", &SettingPanel::_handle_callback, this,
        "Restart Klipper", "Do you want to restart klipper?", {"Back", "Restart Klipper"})
  , restart_firmware_btn(actions_cont, Icons::FIRMWARE_IMG, "Firmware Restart", &SettingPanel::_handle_callback, this,
        "Firmware Restart", "Do you want to perform a firmware restart?", {"Back", "Firmware Restart"})
  , guppy_restart_btn(actions_cont, Icons::GUI_IMG, "Restart GUI", &SettingPanel::_handle_callback, this)
  // The app has no use for the printer-side tools: it cannot zip the
  // printer's logs, and a phone has no stock firmware to switch a printer to
  , support_zip_btn(actions_cont, Icons::SUPPORT_ZIP_IMG, "Support ZIP", &SettingPanel::_handle_callback, this)
  , factory_reset_btn(actions_cont, Icons::FACTORY_RESET_IMG, FACTORY_RESET_BUTTON_TEXT, &SettingPanel::_handle_callback, this,
		  FACTORY_RESET_BUTTON_TITLE, FACTORY_RESET_BUTTON_PROMPT, {"Back", "Factory Reset"})
#ifdef COSMOS
  // no prompt of its own: the update manager client checks for an update
  // first and asks only when there is one to install
  , update_btn(actions_cont, Icons::UPDATE_IMG, UPDATE_BUTTON_TEXT, &SettingPanel::_handle_callback, this)
#else
  , shutdown_host_btn(actions_cont, Icons::SHUTDOWN_IMG, "Shutdown Host", &SettingPanel::_handle_callback, this,
          "Shutdown host?", "Do you want to shutdown the host?", {"Back", "Shutdown Host"})
#endif
{
  // Restart Klipper asks Moonraker to restart the service, so it stays useful
  // while Klipper is down. Firmware restart, on the other hand, is a Klipper
  // RPC and starts disabled until that connection is confirmed.
  restart_firmware_btn.disable();
  // categories at the left like a tablet's, one page of settings at the right
  lv_obj_set_style_pad_all(cont, 0, 0);
  lv_obj_set_style_pad_column(cont, 0, 0);
  lv_obj_set_flex_flow(cont, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_row(cont, 0, 0);
  if (tall()) {
    lv_obj_set_size(menu, LV_PCT(100), LV_SIZE_CONTENT);  // four across, over the page
    lv_obj_set_style_pad_column(menu, scale_r(3), 0);
  } else {
    lv_obj_set_size(menu, scale_w(118), LV_PCT(100));
  }
  lv_obj_set_style_pad_all(menu, gap(), 0);
  lv_obj_set_style_pad_row(menu, scale_r(3), 0);
  lv_obj_set_flex_flow(menu, tall() ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
  lv_obj_set_size(pages, tall() ? LV_PCT(100) : 0, tall() ? 0 : LV_PCT(100));
  lv_obj_set_flex_grow(pages, 1);
  show_switches();
  select(0);
  create_about();
  EasterEggs::toggle_happy = [this] { toggle_happy(); };

  Config *conf = Config::get_instance();
  for (lv_obj_t *page : {home_cont, prints_cont, display_cont, language_cont}) {
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    manage_scroll(page);
  }
  lv_obj_set_style_pad_all(wifi_cont, 0, 0);
  if (!tall()) {
    lv_obj_set_style_pad_left(wifi_cont, gap(), 0);  // in line with the other pages
  }

  // a card per setting: its name, a line under it if it needs one, and the
  // control at the right
  const auto add_setting = [](lv_obj_t *page, const char *name, const char *detail = nullptr) {
    return create_setting_row(page, name, detail);
  };
  // the same with the controls on a line of their own, for several of them
  const auto add_choices = [&add_setting](lv_obj_t *page, const char *name, const char *detail = nullptr) {
    lv_obj_t *card = add_setting(page, name, detail);
    lv_obj_delete(lv_obj_get_child(card, 1));  // in a column it would be a gap
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, Theme::gap(), 0);
    lv_obj_set_flex_grow(lv_obj_get_child(card, 0), 0);
    lv_obj_set_width(lv_obj_get_child(card, 0), LV_PCT(100));
    lv_obj_t *line = Theme::create_row(card);
    lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return line;
  };
  const auto add_button = [this](lv_obj_t *row, const char *text, lv_event_cb_t cb) {
    lv_obj_t *button = Theme::create_text_btn(row, text, cb, this);
    lv_obj_set_size(button, Theme::scale_w(90), Theme::scale_r(34));
    take_line(button);
    return button;
  };

  add_button(add_setting(home_cont, "Edit home screen", "Add, move and remove pages and widgets. Holding a widget does the same."),
             "Edit", [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->edit_home();
  });
  add_button(add_setting(home_cont, "Sidebar order"), "Edit", [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->edit_sidebar();
  });
  add_button(add_setting(home_cont, "Macro buttons", "Choose which macros have a button"), "Edit", [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->edit_macros();
  });
  add_button(add_setting(home_cont, "Restore the original home screen"), "Restore", [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->ask_reset_home();
  });
  // which printer this is a screen of, over the networks
  lv_obj_set_flex_flow(wifi_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(wifi_cont, 0, 0);
#ifndef __ANDROID__
  lv_obj_set_flex_grow(lv_obj_get_child(wifi_cont, 0), 1);
#endif
  lv_obj_t *printer_row = create_row(wifi_cont);
  lv_obj_move_to_index(printer_row, 0);
  lv_obj_set_size(printer_row, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_top(printer_row, gap(), 0);
  lv_obj_set_style_pad_right(printer_row, gap(), 0);
  lv_obj_set_style_pad_left(printer_row, tall() ? gap() : 0, 0);
  const std::string shown = PrintersPage::text(conf->printer(conf->printer_in_use()));
  add_button(add_setting(printer_row, "Printer", shown == "127.0.0.1" || shown == "localhost" ? "This printer" : shown.c_str()),
             "Change", [](lv_event_t *e) {
#ifdef __ANDROID__
    LV_UNUSED(e);
    AndroidApp::show_printers();
#else
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->printers.open();
#endif
  });
  add_button(add_setting(prints_cont, "Print history", "Every print, how it went, and printing it again"), "Open",
             [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->open_history();
  });
  add_button(add_setting(prints_cont, "Preheat temperatures"), "Edit", [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->preheat_editor.open();
  });

  lv_obj_t *mode_row = add_choices(display_cont, "Theme", "Restarts the screen");
  const std::string mode = conf->get<std::string>("/theme/mode", "dark");
  static const std::pair<const char *, const char *> MODES[] = {
    {"dark", "Dark mode"}, {"light", "Light mode"}};
  for (const auto &m : MODES) {
    lv_obj_t *button = Theme::create_text_btn(mode_row, m.second, [](lv_event_t *e) {
      if (save_theme("mode", MODES[lv_obj_get_index(lv_event_get_target_obj(e))].first)) {
        static_cast<SettingPanel *>(lv_event_get_user_data(e))->restart_here();
      }
    }, this);
    lv_obj_set_size(button, 0, Theme::scale_r(38));
    lv_obj_set_flex_grow(button, 1);
    lv_obj_set_style_pad_hor(button, Theme::gap() / 2, 0);
    if (mode == m.first) {
      paint(button, Theme::theme_primary());
    }
  }

  for (const ColourSetting &setting : COLOURS) {
    lv_obj_t *colour_row = add_choices(display_cont, setting.name, setting.detail);
    lv_obj_set_user_data(colour_row, const_cast<ColourSetting *>(&setting));
    const std::string now = Theme::cfg_hex(setting.key);
    // the chosen one is ticked and has a line round it
    const auto add_swatch = [this, colour_row](const char *symbol, bool chosen, lv_event_cb_t cb) {
      lv_obj_t *swatch = lv_button_create(colour_row);
      lv_obj_set_size(swatch, 0, Theme::scale_r(34));
      lv_obj_set_flex_grow(swatch, 1);
      lv_obj_set_style_border_color(swatch, Theme::col(Theme::TEXT), 0);
      lv_obj_set_style_border_width(swatch, chosen ? Theme::scale_r(2) : 0, 0);
      lv_obj_center(lv_label_create(swatch));
      (lv_label_set_text)(lv_obj_get_child(swatch, 0), chosen ? LV_SYMBOL_OK : symbol);
      lv_obj_add_event_cb(swatch, cb, LV_EVENT_CLICKED, this);
      return swatch;
    };
    const auto paint_swatch = [](lv_obj_t *swatch, const std::string &hex) {
      const lv_color_t colour = lv_color_hex(std::strtoul(hex.c_str(), nullptr, 16));
      lv_obj_add_style(swatch, &Theme::styles().swatch, 0);
      lv_obj_set_style_bg_color(swatch, colour, 0);
      lv_obj_set_style_text_color(swatch, lv_color_brightness(colour) > 170 ? lv_color_black() : lv_color_white(), 0);
    };
    bool preset = false;
    for (size_t i = 0; i < setting.count; i++) {
      const bool chosen = now == setting.presets[i];
      preset = preset || chosen;
      paint_swatch(add_swatch("", chosen, [](lv_event_t *e) {
        lv_obj_t *swatch = lv_event_get_target_obj(e);
        const ColourSetting &mine = colour_setting_of(swatch);
        if (!save_theme(mine.key, mine.presets[lv_obj_get_index(swatch)])) {
          return;
        }
        // the tick is there before the screen starts again
        lv_obj_t *row = lv_obj_get_parent(swatch);
        for (uint32_t k = 0; k < lv_obj_get_child_count(row); k++) {
          lv_obj_t *other = lv_obj_get_child(row, k);
          lv_obj_set_style_border_width(other, other == swatch ? Theme::scale_r(2) : 0, 0);
          (lv_label_set_text)(lv_obj_get_child(other, 0), other == swatch ? LV_SYMBOL_OK : "");
        }
        lv_refr_now(NULL);
        static_cast<SettingPanel *>(lv_event_get_user_data(e))->restart_here();
      }), setting.presets[i]);
    }
    lv_obj_t *custom = add_swatch(LV_SYMBOL_PLUS, !preset, [](lv_event_t *e) {
      auto *self = static_cast<SettingPanel *>(lv_event_get_user_data(e));
      const char *key = colour_setting_of(lv_event_get_target_obj(e)).key;
      const std::string shown = Theme::cfg_hex(key);
      self->colour_picker.open(shown.size() > 2 ? shown.substr(2) : "", [self, key](const std::string &hex) {
        if (save_theme(key, fmt::format("0x{:06X}", Accent::readable(std::strtoul(hex.c_str(), nullptr, 16))))) {
          self->restart_here();
        }
      });
    });
    if (!preset) {
      paint_swatch(custom, now);
    }
  }
  add_button(add_setting(display_cont, "Tile colours", "Of Move, Extruder and the others. Holding a tile does the same."),
             "Edit", [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->edit_tile_colours();
  });

  // half hours cover every zone but Nepal, Eucla and the Chathams, which are 45
  clock_selector = lv_dropdown_create(add_setting(language_cont, "Clock", "Your time zone, for the time on the home screen"));
  lv_obj_set_width(clock_selector, Theme::scale_w(110));
  std::string zones = std::string(I18n::tr("Auto")) + "\n" + I18n::tr("Off");
  clock_offsets = {KUtils::CLOCK_AUTO, KUtils::CLOCK_OFF};
  const int saved_offset = conf->get<int32_t>("/ui/clock_utc_offset_min", KUtils::CLOCK_AUTO);
  int zone = saved_offset == KUtils::CLOCK_OFF ? 1 : 0;
  for (int minutes = -12 * 60; minutes <= 14 * 60; minutes += 15) {
    const bool quarter = minutes % 30 != 0;
    if (quarter && minutes != 345 && minutes != 525 && minutes != 765) {
      continue;
    }
    if (minutes == saved_offset) {
      zone = static_cast<int>(clock_offsets.size());
    }
    clock_offsets.push_back(minutes);
    zones += fmt::format("\nUTC{}{}:{:02}", minutes < 0 ? "-" : "+", std::abs(minutes) / 60, std::abs(minutes) % 60);
  }
  lv_dropdown_set_options(clock_selector, zones.c_str());
  lv_dropdown_set_selected(clock_selector, zone);
  take_line(clock_selector);
  lv_obj_add_event_cb(clock_selector, &SettingPanel::_setting_changed_cb, LV_EVENT_VALUE_CHANGED, this);

  const auto add_switch = [&](lv_obj_t *page, const char *name, const char *key, bool usual = true,
                              const char *about = nullptr) {
    lv_obj_t *control = lv_switch_create(add_setting(page, name, about));
    lv_obj_set_size(control, scale_r(44), scale_r(24));
    take_line(control);
    if (conf->get<bool>(std::string("/ui/") + key, usual)) {
      lv_obj_add_state(control, LV_STATE_CHECKED);
    }
    lv_obj_set_user_data(control, const_cast<char *>(key));
    lv_obj_add_event_cb(control, &SettingPanel::_setting_changed_cb, LV_EVENT_VALUE_CHANGED, this);
    saved_switches.push_back(control);
    return control;
  };
  lv_obj_t *gradients = add_switch(display_cont, "Gradients", "gradients", true,
                                   "Lighter at the top, darker at the bottom. Off is flat.");
  lv_obj_add_event_cb(gradients, [](lv_event_t *e) {
    // saved by now; everything is painted when it is made
    if (Config::get_instance()->get<bool>("/ui/gradients", true) != Theme::gradients()) {
      static_cast<SettingPanel *>(lv_event_get_user_data(e))->restart_here();
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  add_switch(language_cont, "24-hour clock", "clock_24h");
  add_switch(language_cont, "Show the time in the console", "console_times", true,
             "In UTC when there is no time zone");
  if (!tall()) {  // there is no room for it
    add_switch(home_cont, "Show the IP address on the home screen", "show_ip");
  }
  add_switch(prints_cont, "Show a summary when a print finishes", "show_print_complete");
  add_switch(prints_cont, "Wake the screen when a print starts", "wake_on_print", false);

  lv_obj_t *emergency_row = add_setting(prints_cont, "Confirm emergency stop");
  emergency_prompt_switch = lv_switch_create(emergency_row);
  lv_obj_set_size(emergency_prompt_switch, scale_r(44), scale_r(24));
  take_line(emergency_prompt_switch);
  if (conf->get<bool>("/ui/prompt_emergency_stop")) {
    lv_obj_add_state(emergency_prompt_switch, LV_STATE_CHECKED);
  }
  lv_obj_add_event_cb(emergency_prompt_switch, &SettingPanel::_setting_changed_cb,
                      LV_EVENT_VALUE_CHANGED, this);

  // Keep the warning with the label it qualifies.
  emergency_stop_warning = lv_label_create(lv_obj_get_child(emergency_row, 0));
  lv_label_set_text(emergency_stop_warning,
                    "Long press of E-stop will be required to activate!");
  lv_obj_set_width(emergency_stop_warning, LV_PCT(100));
  lv_label_set_long_mode(emergency_stop_warning, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_color(emergency_stop_warning, Theme::col(Theme::DANGER), 0);
  refresh_emergency_stop_warning();

  lv_obj_t *background_row = add_setting(display_cont, "Animated background");
  background_selector = lv_dropdown_create(background_row);
  lv_obj_set_width(background_selector, Theme::scale_w(110));
  take_line(background_selector);
  std::string backgrounds;
  for (int i = 0; i < Background::OFFERED; i++) {
    backgrounds += (i == 0 ? "" : "\n") + std::string(I18n::tr(Background::STYLES[i].text));
  }
  lv_dropdown_set_options(background_selector, backgrounds.c_str());
  lv_obj_add_event_cb(background_selector, [](lv_event_t *e) {
    const char *name = Background::STYLES[lv_dropdown_get_selected(lv_event_get_target_obj(e))].name;
    Background::set_style(name);
    Config::get_instance()->set_ui("background", name);
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->show_background_options();
  }, LV_EVENT_VALUE_CHANGED, this);
  background_warning = lv_label_create(lv_obj_get_child(background_row, 0));
  lv_label_set_text(background_warning, "Warning: This may increase CPU usage.");
  lv_obj_set_width(background_warning, LV_PCT(100));
  lv_label_set_long_mode(background_warning, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_color(background_warning, Theme::col(Theme::WARNING), 0);
  lv_obj_t *background_pause = add_switch(display_cont, "Pause animation while printing", "background_pause");
  lv_obj_add_event_cb(background_pause, [](lv_event_t *e) {
    Background::set_pause_in_print(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
  }, LV_EVENT_VALUE_CHANGED, nullptr);
  show_background_options();

  // a name over a row of times to choose from
  const auto add_times = [&](const char *name, const char **times) {
    lv_obj_t *row = add_setting(display_cont, name);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(row, Theme::gap(), 0);
    lv_obj_t *label = lv_obj_get_child(row, 0);
    lv_obj_set_flex_grow(label, 0);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_t *selector = lv_buttonmatrix_create(row);
    lv_obj_set_size(selector, LV_PCT(100), Theme::touch_h());
    lv_obj_add_style(selector, &Theme::styles().key_tray, 0);
    lv_buttonmatrix_set_map(selector, times);
    lv_buttonmatrix_set_button_ctrl_all(selector, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(selector, true);
    return selector;
  };
  sleep_timeout_selector = add_times("Screen timeout", DISPLAY_SLEEP_MAP);
  lv_obj_t *sleep_row = lv_obj_get_parent(sleep_timeout_selector);
  const int sleep_idx = display_sleep_index(conf->get<int32_t>("/ui/display_sleep_sec"));
  if (sleep_idx >= 0) {
    lv_buttonmatrix_set_button_ctrl(sleep_timeout_selector, sleep_idx, LV_BUTTONMATRIX_CTRL_CHECKED);
  }
  lv_obj_add_event_cb(sleep_timeout_selector, &SettingPanel::_setting_changed_cb,
                      LV_EVENT_VALUE_CHANGED, this);

  sleep_timeout_warning = lv_label_create(sleep_row);
  lv_label_set_text(sleep_timeout_warning,
                    "Warning: Leaving the screen on continuously may cause "
                    "long-term screen damage. Choose a timeout to help protect it.");
  lv_obj_set_width(sleep_timeout_warning, LV_PCT(100));
  lv_label_set_long_mode(sleep_timeout_warning, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_color(sleep_timeout_warning, Theme::col(Theme::WARNING), 0);

  // when it comes on, and once it does, what it is like
  const auto add_time_list = [&](lv_obj_t *page, const char *name, const char *key, const char *detail = nullptr) {
    lv_obj_t *list = lv_dropdown_create(add_setting(page, name, detail));
    lv_obj_set_width(list, Theme::scale_w(110));
    take_line(list);
    std::string times;
    for (const auto &time : IDLE_TIMES) {
      times += (times.empty() ? "" : "\n") + std::string(I18n::tr(time.text));
    }
    lv_dropdown_set_options(list, times.c_str());
    const int32_t saved = conf->get<int32_t>(std::string("/ui/") + key, -1);
    for (size_t i = 0; i < std::size(IDLE_TIMES); i++) {
      if (IDLE_TIMES[i].seconds == saved) {
        lv_dropdown_set_selected(list, i);
      }
    }
    lv_obj_set_user_data(list, const_cast<char *>(key));
    lv_obj_add_event_cb(list, [](lv_event_t *e) {
      lv_obj_t *changed = lv_event_get_target_obj(e);
      Config::get_instance()->set_ui(static_cast<const char *>(lv_obj_get_user_data(changed)),
                                     std::to_string(IDLE_TIMES[lv_dropdown_get_selected(changed)].seconds));
      static_cast<SettingPanel *>(lv_event_get_user_data(e))->refresh_sleep_timeout_warning();
    }, LV_EVENT_VALUE_CHANGED, this);
  };
  add_time_list(prints_cont, "Turn the light off after a print", "light_off_sec", "A touch or a new print turns it back on");
  add_time_list(display_cont, "Screensaver", "screensaver_sec");

  lv_obj_t *style_row = add_setting(display_cont, "Screensaver style");
  lv_obj_t *saver_styles = lv_dropdown_create(style_row);
  lv_obj_set_width(saver_styles, Theme::scale_w(110));
  take_line(saver_styles);
  lv_dropdown_set_options(saver_styles, backgrounds.c_str());
  const std::string saver_style = conf->get<std::string>("/ui/screensaver_style", "none");
  for (int i = 0; i < Background::OFFERED; i++) {
    if (saver_style == Background::STYLES[i].name) {
      lv_dropdown_set_selected(saver_styles, i);
    }
  }
  lv_obj_add_event_cb(saver_styles, [](lv_event_t *e) {
    Config::get_instance()->set_ui("screensaver_style",
                                   Background::STYLES[lv_dropdown_get_selected(lv_event_get_target_obj(e))].name);
  }, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_t *saver_stays = add_switch(display_cont, "Keep the screensaver on", "screensaver_stays", false,
                                     "The screen no longer turns off by itself");
  lv_obj_t *saver_print = add_switch(display_cont, "Screensaver during a print", "screensaver_print");
  lv_obj_t *test_row = add_setting(display_cont, "Test the screensaver");
  add_button(test_row, "Test", [](lv_event_t *) { Screensaver::testing = true; });
  screensaver_rows = {style_row, test_row, lv_obj_get_parent(saver_stays), lv_obj_get_parent(saver_print)};
#ifdef __ANDROID__  // the phone turns its screen off
  lv_obj_t *keep_on = add_switch(display_cont, "Keep the screen on", "keep_screen_on", true,
                                 "While HappyScreen is open");
  lv_obj_add_event_cb(keep_on, [](lv_event_t *e) {
    AndroidApp::keep_screen_on(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
  }, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_t *gpu = add_switch(display_cont, "Draw with the GPU", "gpu", true,
                             "Scrolls more smoothly, but takes more memory");
  lv_obj_add_event_cb(gpu, [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->restart_here();  // saved by now
  }, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_set_hidden(sleep_row, true);
  lv_obj_set_hidden(lv_obj_get_child(display_cont, lv_obj_get_index(style_row) - 1), true);
#endif
  refresh_sleep_timeout_warning();

#ifndef COSMOS
  language_selector = lv_dropdown_create(add_setting(language_cont, "Language", "Auto follows Fluidd or Mainsail"));
  lv_obj_set_width(language_selector, Theme::scale_w(110));
  take_line(language_selector);
  languages = I18n::available();
  languages.insert(languages.begin(), {"auto", "Auto"});  // the web interface's
  std::string language_options;
  for (size_t i = 0; i < languages.size(); i++) {
    if (i > 0) {
      language_options += "\n";
    }
    language_options += languages[i].name;
  }
  lv_dropdown_set_options(language_selector, language_options.c_str());
  select_current_language();
  lv_obj_add_event_cb(language_selector, &SettingPanel::_setting_changed_cb,
                      LV_EVENT_VALUE_CHANGED, this);
#endif

  // Optional tiles only appear with a command behind them; the grid is built
  // from what is left, two across, so a hidden tile never leaves a hole.
  auto has_cmd = [conf](const char *key) { return conf->get<std::string>(key) != ""; };
  std::vector<ButtonContainer *> action_tiles = {
      &restart_klipper_btn, &restart_firmware_btn, &guppy_restart_btn};
  struct Optional { ButtonContainer *tile; const char *cmd; };
  for (const Optional &o : {Optional{&support_zip_btn, "/commands/support_zip_cmd"}}) {
    if (has_cmd(o.cmd)) {
      action_tiles.push_back(o.tile);
    } else {
      o.tile->hide();
    }
  }
  for (const Optional &o : {Optional{&factory_reset_btn, "/commands/factory_reset_cmd"}
                            }) {
    if (has_cmd(o.cmd)) {
      action_tiles.push_back(o.tile);
    } else {
      o.tile->hide();
    }
  }
#ifdef COSMOS
  action_tiles.push_back(&update_btn);
#else
  action_tiles.push_back(&shutdown_host_btn);
#endif

  layout_tiles(actions_cont, action_tiles);
  // what each one touches: Klipper, the board, this screen, files, and the
  // ones that are hard to undo
  restart_klipper_btn.tint(lv_color_hex(0x4E9A47));
  restart_firmware_btn.tint(lv_color_hex(0x2F8F86));
  guppy_restart_btn.tint(Theme::theme_primary());
  support_zip_btn.tint(lv_color_hex(0x56699A));
  factory_reset_btn.tint(lv_color_mix(Theme::col(Theme::DANGER), Theme::col(Theme::BG), LV_OPA_60));
}

SettingPanel::~SettingPanel() {
  EasterEggs::toggle_happy = nullptr;
  if (owns_cont && cont != NULL) {
    lv_obj_delete(cont);
    cont = NULL;
  }
}

lv_obj_t *SettingPanel::get_container() {
  return cont;
}

lv_obj_t *SettingPanel::add_section(const char *name, const void *icon) {
  auto *button = lv_button_create(menu);
  if (tall()) {
    // four across, the icon over the name
    lv_obj_set_size(button, (lv_display_get_horizontal_resolution(NULL) - 2 * gap() - 3 * scale_r(3)) / 4, scale_r(42));
  } else {
    lv_obj_set_width(button, LV_PCT(100));
    lv_obj_set_style_max_height(button, scale_r(40), 0);
    lv_obj_set_flex_grow(button, 1);
  }
  lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
  lv_obj_add_style(button, &styles().key, LV_STATE_PRESSED);
  lv_obj_add_style(button, &styles().key_pressed, LV_STATE_CHECKED);
  lv_obj_add_style(button, &styles().key_pressed, LV_STATE_CHECKED | LV_STATE_PRESSED);
  lv_obj_set_style_pad_hor(button, tall() ? gap() / 2 : gap(), 0);
  lv_obj_set_style_pad_column(button, gap(), 0);
  lv_obj_set_style_pad_row(button, scale_r(1), 0);
  lv_obj_set_style_pad_ver(button, 0, 0);
  lv_obj_set_flex_flow(button, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(button, tall() ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *image = lv_image_create(button);
  lv_image_set_src(image, icon);
  if (lv_image_src_get_type(icon) == LV_IMAGE_SRC_VARIABLE) {
    style_icon(image);
    fit_img(image, scale_r(tall() ? 18 : 20), scale_r(tall() ? 18 : 20));
  } else if (!tall()) {
    // as wide as the pictures, so that the names start in one line
    lv_obj_set_width(image, scale_r(19));
    lv_obj_set_style_text_align(image, LV_TEXT_ALIGN_CENTER, 0);
  }
  auto *label = lv_label_create(button);
  lv_label_set_text(label, name);
  if (tall()) {
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, scale_font(9), 0);
  } else {
    lv_obj_set_flex_grow(label, 1);
  }
  lv_obj_set_height(label, lv_font_get_line_height(lv_obj_get_style_text_font(label, LV_PART_MAIN)));
  Theme::fit_text(label);
  lv_obj_add_event_cb(button, [](lv_event_t *e) {
    auto *self = static_cast<SettingPanel *>(lv_event_get_user_data(e));
    for (size_t i = 0; i < self->sections.size(); i++) {
      if (self->sections[i].button == lv_event_get_current_target_obj(e)) {
        self->select(i);
        self->refresh_section();
      }
    }
  }, LV_EVENT_CLICKED, this);

  auto *page = create_screen(pages);
  lv_obj_set_hidden(page, true);
  sections.push_back({button, page});
  return page;
}

#ifdef HAPPY_PLUGINS
// OpenCreator's oc-plugin has put its macros into Klipper
static bool has_plugin_catalog() {
  const json &settings = State::get_instance()->get_data("/printer_state/configfile/settings"_json_pointer);
  return settings.is_object() && settings.contains("gcode_macro oc_plugin_market");
}
#endif

void SettingPanel::show_switches() {
#ifdef HAPPY_PLUGINS
  if (plugins == nullptr && (plugins_cont != nullptr || has_plugin_catalog())) {
    add_plugins_section();
    for (const auto &section : sections) {
      if (section.page == plugins_cont) {
        lv_obj_set_hidden(section.button, !has_plugin_catalog());
      }
    }
    if (sections[selected].page == plugins_cont && lv_obj_is_visible(plugins_cont)) {
      refresh_section();
    }
  }
#endif
  for (size_t i = 0; i < sections.size(); i++) {
    lv_obj_t *section = sections[i].page;
    if (section != switches_cont && section != calibration_cont) {
      continue;
    }
    if (section == switches_cont ? !SwitchesPage::names().empty() : CalibrationPage::any()) {
      lv_obj_set_hidden(sections[i].button, false);
    } else {
      lv_obj_set_hidden(sections[i].button, true);
    }
    if (selected == i && lv_obj_is_visible(section)) {
      refresh_section();  // Klipper may have come back with others
    }
  }
}

void SettingPanel::consume(const json &status) {
  switches.consume(status);
}

#ifdef HAPPY_PLUGINS
void SettingPanel::add_plugins_section() {
  if (plugins_cont != nullptr) {
    return;
  }
  plugins_cont = add_section("HappyPlugins", Icons::NAV_SWITCHES);
  lv_obj_set_flex_flow(plugins_cont, LV_FLEX_FLOW_COLUMN);
  Theme::manage_scroll(plugins_cont);
  // before the last, About
  if (selected == sections.size() - 2) {
    selected++;
  }
  std::swap(sections[sections.size() - 1], sections[sections.size() - 2]);
  lv_obj_move_to_index(sections[sections.size() - 2].button, static_cast<int32_t>(sections.size()) - 2);
}

// The dialogs with OpenCreator's plugins, also those of Klipper and Moonraker,
// are Klipper's: installing and removing go through them.
void SettingPanel::add_plugin_catalog() {
  if (!has_plugin_catalog()) {
    return;
  }
  auto *row = create_setting_row(plugins_cont, "Get plugins", "From OpenCreator's catalog");
  const auto add = [this, row](const char *text, lv_event_cb_t cb) {
    lv_obj_set_size(Theme::create_text_btn(row, text, cb, this), Theme::scale_w(84), Theme::scale_r(34));
  };
  add("Installed", [](lv_event_t *e) { static_cast<SettingPanel *>(lv_event_get_user_data(e))->ws.gcode_script("OC_PLUGINS"); });
  add("Browse", [](lv_event_t *e) { static_cast<SettingPanel *>(lv_event_get_user_data(e))->ws.gcode_script("OC_PLUGIN_MARKET"); });
}

void SettingPanel::show_plugins(Plugins &all) {
  add_plugins_section();
  for (const auto &section : sections) {
    if (section.page == plugins_cont) {
      lv_obj_set_hidden(section.button, false);
    }
  }
  plugins = std::make_unique<PluginsPage>(all, plugins_cont, [this] { add_plugin_catalog(); });
  if (sections[selected].page == plugins_cont && lv_obj_is_visible(plugins_cont)) {
    refresh_section();  // the first one came while this was looked at
  }
}

void SettingPanel::forget_plugins() {
  plugins.reset();
}
#endif

void SettingPanel::select(size_t section) {
  selected = section;
  for (size_t i = 0; i < sections.size(); i++) {
    if (i == section) {
      lv_obj_add_state(sections[i].button, LV_STATE_CHECKED);
      lv_obj_set_hidden(sections[i].page, false);
    } else {
      lv_obj_remove_state(sections[i].button, LV_STATE_CHECKED);
      lv_obj_set_hidden(sections[i].page, true);
    }
  }
}

void SettingPanel::foreground() {
  refresh_section();
}

void SettingPanel::background() {
#ifdef HAPPY_PLUGINS
  if (plugins != nullptr) {
    plugins->show(false);
  }
#endif
  switches.close();
  calibration.close();
#ifndef COSMOS
  updates.close();
#endif
}

#ifndef COSMOS
void SettingPanel::moonraker_connected() {
  updates.reconnected();
}
#endif

void SettingPanel::set_printer_name(const std::string &name) {
  (lv_label_set_text)(about_name, name.c_str());
}

void SettingPanel::refresh_section() {
  if (sections[selected].page == wifi_cont) {
#ifndef __ANDROID__
    wifi_panel.foreground();
#endif
  }
  if (sections[selected].page == about_cont) {
    refresh_about();
  }
#ifdef HAPPY_PLUGINS
  if (plugins != nullptr) {
    plugins->show(sections[selected].page == plugins_cont);
  } else if (sections[selected].page == plugins_cont) {
    lv_obj_clean(plugins_cont);
    add_plugin_catalog();
    Theme::refresh_scroll(plugins_cont);
  }
#endif
  if (sections[selected].page == switches_cont) {
    switches.open();
  } else {
    switches.close();
  }
  if (sections[selected].page == calibration_cont) {
    calibration.open();
  } else {
    calibration.close();
  }
#ifndef COSMOS
  if (sections[selected].page == updates_cont) {
    updates.open();
  } else {
    updates.close();
  }
#endif
}

void SettingPanel::show_background_options() {
  // the secret one is not in the list
  const bool happy = Background::style() == Background::OFFERED;
  lv_dropdown_set_text(background_selector, happy ? ":)" : NULL);
  if (!happy) {
    lv_dropdown_set_selected(background_selector, Background::style());
  }
  // the switch's row is the one after the warning's
  lv_obj_t *card = lv_obj_get_parent(background_selector);
  for (lv_obj_t *obj : {background_warning, lv_obj_get_child(lv_obj_get_parent(card), lv_obj_get_index(card) + 1)}) {
    if (Background::enabled()) {
      lv_obj_set_hidden(obj, false);
    } else {
      lv_obj_set_hidden(obj, true);
    }
  }
}

// Seven quick taps, and it is as happy as its name. Seven more, and it is not.
void SettingPanel::tap_banner() {
  banner_taps = lv_tick_elaps(banner_tapped) < 1000 ? banner_taps + 1 : 1;
  banner_tapped = lv_tick_get();
  if (banner_taps < 7) {
    return;
  }
  banner_taps = 0;
  toggle_happy();
  EasterEggs::find("happy");
}

void SettingPanel::toggle_happy() {
  const bool happy = Background::style() != Background::OFFERED;
  if (happy) {
    before_happy = Background::style();
  }
  const char *style = Background::STYLES[happy ? Background::OFFERED : before_happy].name;
  Background::set_style(style);
  Config::get_instance()->set_ui("background", style);
  (lv_label_set_text)(banner_name, (std::string(APP_NAME) + (happy ? "  :)" : "")).c_str());
  show_background_options();
}

// What this is, what the printer has done, and what it runs on.
void SettingPanel::create_about() {
  lv_obj_set_flex_flow(about_cont, LV_FLEX_FLOW_COLUMN);

  auto *hero = lv_obj_create(about_cont);
  lv_obj_add_style(hero, &styles().row_card, 0);
  lv_obj_set_scrollable(hero, false);
  lv_obj_set_size(hero, LV_PCT(100), scale_r(68));
  lv_obj_set_style_pad_hor(hero, 2 * gap(), 0);
  paint(hero, theme_primary());
  auto *name = lv_label_create(hero);
  (lv_label_set_text)(name, APP_NAME);
  banner_name = name;
  lv_obj_add_event_cb(hero, [](lv_event_t *e) {
    static_cast<SettingPanel *>(lv_event_get_user_data(e))->tap_banner();
  }, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(hero, [](lv_event_t *e) {
    LV_UNUSED(e);
    EasterEggs::start("snake");
  }, LV_EVENT_LONG_PRESSED, nullptr);
  lv_obj_set_style_text_font(name, scale_font(18), 0);
  lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);
  auto *version = lv_label_create(hero);
  // a build is named after its commit, of which the start is enough
  lv_label_set_text(version, fmt::format("{}  {}", GUPPYSCREEN_BRANCH,
                                         std::string(GUPPYSCREEN_VERSION).substr(0, 9)).c_str());
  lv_obj_align(version, LV_ALIGN_TOP_LEFT, 0, scale_r(20));
  auto *credit = lv_label_create(hero);
  lv_label_set_text(credit, fmt::format(I18n::tr("Based on {}"), APP_BASED_ON).c_str());
  lv_obj_align(credit, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  auto *totals = create_row(about_cont);
  lv_obj_set_size(totals, LV_PCT(100), scale_r(54));
  lv_obj_set_flex_flow(totals, LV_FLEX_FLOW_ROW);
  const auto total = [totals](const char *text) {
    auto *card = lv_obj_create(totals);
    lv_obj_add_style(card, &styles().tile, 0);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_size(card, 0, LV_PCT(100));
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_pad_all(card, gap(), 0);
    auto *title = lv_label_create(card);
    lv_label_set_text(title, text);
    lv_obj_add_style(title, &styles().dim_label, 0);
    lv_obj_set_width(title, LV_PCT(100));
    fit_text(title);
    auto *value = lv_label_create(card);
    lv_label_set_text(value, "-");
    lv_obj_set_style_text_font(value, scale_font(18), 0);
    lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    return value;
  };
  about_jobs = total("Prints");
  lv_obj_add_event_cb(lv_obj_get_parent(about_jobs), [](lv_event_t *e) {
    LV_UNUSED(e);
    EasterEggs::start("stack");
  }, LV_EVENT_LONG_PRESSED, nullptr);
  about_time = total("Print time");
  about_filament = total("Filament used");
  lv_obj_add_event_cb(lv_obj_get_parent(about_time), [](lv_event_t *e) {
    LV_UNUSED(e);
    EasterEggs::start("eyes");
  }, LV_EVENT_LONG_PRESSED, nullptr);
  lv_obj_add_event_cb(lv_obj_get_parent(about_filament), [](lv_event_t *e) {
    LV_UNUSED(e);
    lv_indev_wait_release(lv_indev_active());  // or this finger would wipe it
    EasterEggs::start("spaghetti");
  }, LV_EVENT_LONG_PRESSED, nullptr);

  auto *list = lv_obj_create(about_cont);
  lv_obj_add_style(list, &styles().row_card, 0);
  lv_obj_set_scrollable(list, false);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_hor(list, 2 * gap(), 0);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(list, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  const auto line = [list](const char *text) {
    auto *row = create_row(list);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    auto *title = lv_label_create(row);
    lv_label_set_text(title, text);
    lv_obj_add_style(title, &styles().dim_label, 0);
    lv_obj_set_flex_grow(title, 1);
    auto *value = lv_label_create(row);
    lv_label_set_text(value, "-");
    return value;
  };
  about_name = line("Printer name");
  about_klipper = line("Klipper version");
  about_address = line("IP address");
  about_memory = line("Free memory");
  about_storage = line("Free storage");
  about_uptime = line("Running for");
}

// Each reply arrives later on the websocket thread and fills its own part of
// the page; whatever does not answer stays "-".
void SettingPanel::refresh_about() {
  const std::string interface = KUtils::get_wifi_interface();
  const std::string ip = interface.empty() ? "" : KUtils::interface_ip(interface);
  set_label_if_changed(about_address, ip.empty() ? "-" : ip.c_str());
  const auto number = [](json &d, const char *path) {
    const auto v = d.value(json::json_pointer(path), json());
    return v.is_number() ? v.get<double>() : -1.0;
  };
  ws.send_jsonrpc("server.history.totals", [this, number](json &d) {
    const double jobs = number(d, "/result/job_totals/total_jobs");
    const double time = number(d, "/result/job_totals/total_print_time");
    const double filament = number(d, "/result/job_totals/total_filament_used");
    std::lock_guard<std::mutex> lock(lv_lock);
    if (jobs >= 0) {
      set_label_if_changed(about_jobs, fmt::format("{:.0f}", jobs).c_str());
    }
    if (time >= 0) {
      set_label_if_changed(about_time, format_hours(time).c_str());
    }
    if (filament >= 0) {
      const double metres = filament / 1000;
      set_label_if_changed(about_filament, (metres < 1000 ? fmt::format("{:.0f} m", metres)
                                                         : fmt::format("{:.1f} km", metres / 1000)).c_str());
    }
  });
  ws.send_jsonrpc("printer.info", [this](json &d) {
    const auto version = d.value("/result/software_version"_json_pointer, json());
    std::lock_guard<std::mutex> lock(lv_lock);
    if (version.is_string()) {
      set_label_if_changed(about_klipper, version.get<std::string>().c_str());
    }
  });
  ws.send_jsonrpc("machine.proc_stats", [this, number](json &d) {
    const double free_kb = number(d, "/result/system_memory/available");
    const double total_kb = number(d, "/result/system_memory/total");
    const double uptime = number(d, "/result/system_uptime");
    std::lock_guard<std::mutex> lock(lv_lock);
    if (free_kb >= 0 && total_kb > 0) {
      set_label_if_changed(about_memory, fmt::format("{:.0f} / {:.0f} MB", free_kb / 1024, total_kb / 1024).c_str());
    }
    if (uptime >= 0) {
      const long hours = static_cast<long>(uptime / 3600);
      set_label_if_changed(about_uptime, (hours < 24 ? format_hours(uptime)
                                                    : fmt::format("{}d {}h", hours / 24, hours % 24)).c_str());
    }
  });
  ws.send_jsonrpc("server.files.get_directory", {{"path", "gcodes"}, {"extended", false}}, [this, number](json &d) {
    const double free_bytes = number(d, "/result/disk_usage/free");
    const double total_bytes = number(d, "/result/disk_usage/total");
    std::lock_guard<std::mutex> lock(lv_lock);
    if (free_bytes >= 0 && total_bytes > 0) {
      set_label_if_changed(about_storage, fmt::format("{:.1f} / {:.1f} GB", free_bytes / 1e9, total_bytes / 1e9).c_str());
    }
  });
}

bool SettingPanel::save_theme(const char *key, const std::string &value) {
  Config *conf = Config::get_instance();
  if (conf->get<std::string>(std::string("/theme/") + key) == value) {
    return false;
  }
  if (!conf->set_theme(key, value)) {
    create_simple_dialog(lv_screen_active(), "Unable to Save Setting", "The config file could not be updated.", true, true);
    return false;
  }
  return true;
}

static constexpr const char *REOPEN = "HAPPYSCREEN_SETTINGS";  // the restart keeps the environment

void SettingPanel::restart_here() {
  setenv(REOPEN, fmt::format("{} {}", selected, lv_obj_get_scroll_y(sections[selected].page)).c_str(), 1);
  SelfUpdate().restart();
}

bool SettingPanel::reopen() {
  const char *place = std::getenv(REOPEN);
  if (place == nullptr) {
    return false;
  }
  char *scroll;
  const size_t section = std::strtoul(place, &scroll, 10);
  // an update may have come with this start, and with other pages
  select(std::min(section, sections.size() - 1));
  lv_obj_update_layout(cont);
  lv_obj_scroll_to_y(sections[selected].page, std::atoi(scroll), LV_ANIM_OFF);
  unsetenv(REOPEN);
  return true;
}

void SettingPanel::ask_reset_home() {
  static const char *buttons[] = {"Back", "Restore", ""};
  SimpleDialogOptions options{};
  options.buttons = buttons;
  options.error = true;
  options.highlighted_button_idx = 1;
  options.result_cb = [](lv_obj_t *, uint32_t clicked, void *panel) {
    if (clicked == 1) {
      static_cast<SettingPanel *>(panel)->reset_home();
      static_cast<SettingPanel *>(panel)->edit_home();
    }
  };
  options.user_data = this;
  create_configurable_dialog(lv_screen_active(), "Restore the original home screen",
                             "Your own pages and widgets will be replaced.", options);
}

void SettingPanel::set_firmware_restart_available(bool available) {
  if (available) {
    restart_firmware_btn.enable();
  }
  else {
    restart_firmware_btn.disable();
  }
}

void SettingPanel::_setting_changed_cb(lv_event_t *event) {
  static_cast<SettingPanel *>(lv_event_get_user_data(event))->setting_changed(event);
}

void SettingPanel::setting_changed(lv_event_t *event) {
  Config *conf = Config::get_instance();
  lv_obj_t *target = lv_event_get_target_obj(event);
  bool saved = false;

  if (target == emergency_prompt_switch) {
    const bool enabled = lv_obj_has_state(emergency_prompt_switch, LV_STATE_CHECKED);
    saved = conf->set_prompt_emergency_stop(enabled);
    if (!saved) {
      if (conf->get<bool>("/ui/prompt_emergency_stop")) {
        lv_obj_add_state(emergency_prompt_switch, LV_STATE_CHECKED);
      }
      else {
        lv_obj_remove_state(emergency_prompt_switch, LV_STATE_CHECKED);
      }
    }
  } else if (target == sleep_timeout_selector) {
    const uint32_t selected = lv_buttonmatrix_get_selected_button(sleep_timeout_selector);
    if (selected < sizeof(DISPLAY_SLEEP_VALUES) / sizeof(DISPLAY_SLEEP_VALUES[0])) {
      saved = conf->set_display_sleep_sec(DISPLAY_SLEEP_VALUES[selected]);
    }
    if (!saved) {
      lv_buttonmatrix_clear_button_ctrl_all(sleep_timeout_selector, LV_BUTTONMATRIX_CTRL_CHECKED);
      const int old_idx = display_sleep_index(conf->get<int32_t>("/ui/display_sleep_sec"));
      if (old_idx >= 0) {
        lv_buttonmatrix_set_button_ctrl(sleep_timeout_selector, old_idx, LV_BUTTONMATRIX_CTRL_CHECKED);
      }
    }
  } else if (target == clock_selector) {
    const int offset = clock_offsets[lv_dropdown_get_selected(clock_selector)];
    saved = conf->set_ui("clock_utc_offset_min", std::to_string(offset));
    clock_changed();
  } else if (std::find(saved_switches.begin(), saved_switches.end(), target) != saved_switches.end()) {
    saved = conf->set_ui(static_cast<const char *>(lv_obj_get_user_data(target)),
                         lv_obj_has_state(target, LV_STATE_CHECKED) ? "true" : "false");
    clock_changed();
#ifndef COSMOS
  } else if (target == language_selector) {
    const std::string code = languages[lv_dropdown_get_selected(language_selector)].code;
    saved = conf->set_language(code);
    if (!saved) {
      select_current_language();
    } else if ((code == "auto" ? conf->get<std::string>("/ui/web_language", "en") : code) != I18n::current()) {
      restart_here();  // text on screen is not translated again
    } else {
      follow_web_language();
    }
#endif
  }

  if (!saved) {
    create_simple_dialog(lv_screen_active(), "Unable to Save Setting",
                         "The config file could not be updated.", true, true);
  }

  if (target == emergency_prompt_switch) {
    refresh_emergency_stop_warning();
  }
  refresh_sleep_timeout_warning();
}

void SettingPanel::refresh_sleep_timeout_warning() {
  const Config *conf = Config::get_instance();
  const auto show = [](lv_obj_t *obj, bool visible) {
    if (visible) {
      lv_obj_set_hidden(obj, false);
    } else {
      lv_obj_set_hidden(obj, true);
    }
  };
  const int32_t sleep = conf->get<int32_t>("/ui/display_sleep_sec");
  const int32_t saver = conf->get<int32_t>("/ui/screensaver_sec", -1);
  for (auto *row : screensaver_rows) {
    show(row, saver > 0);
  }
  show(sleep_timeout_warning, sleep == -1 && saver <= 0);  // nothing stays in one place on the screensaver
}

#ifndef COSMOS
void SettingPanel::follow_web_language() {
  if (Config::get_instance()->get<std::string>("/ui/language", "auto") != "auto") {
    return;
  }
  // neither stores anything until its language is changed from the browser's
  ws.send_jsonrpc("server.database.get_item", {{"namespace", "fluidd"}, {"key", "uiSettings"}}, [this](json &d) {
    const auto fluidd = d.value("/result/value/general/locale"_json_pointer, json());
    if (fluidd.is_string() && !I18n::from_web(fluidd.get<std::string>()).empty()) {
      use_web_language(fluidd.get<std::string>());
      return;
    }
    ws.send_jsonrpc("server.database.get_item", {{"namespace", "mainsail"}, {"key", "general"}}, [this](json &m) {
      const auto mainsail = m.value("/result/value/language"_json_pointer, json());
      if (mainsail.is_string()) {
        use_web_language(mainsail.get<std::string>());
      }
    });
  });
}

void SettingPanel::use_web_language(const std::string &locale) {
  const std::string code = I18n::from_web(locale);
  std::lock_guard<std::mutex> lock(lv_lock);
  Config *conf = Config::get_instance();
  if (code == I18n::current() || conf->get<std::string>("/ui/language", "auto") != "auto" ||
      std::none_of(languages.begin(), languages.end(), [&](const I18n::Language &l) { return l.code == code; })) {
    return;
  }
  // saved already and still not in it: it does not load, and a restart would
  // only come back here
  if (conf->get<std::string>("/ui/web_language") != code && conf->set_ui("web_language", code)) {
    SelfUpdate().restart();
  }
}

void SettingPanel::select_current_language() {
  const std::string chosen = Config::get_instance()->get<std::string>("/ui/language", "auto");
  for (size_t i = 0; i < languages.size(); i++) {
    if (languages[i].code == (chosen == "auto" ? chosen : I18n::current())) {
      lv_dropdown_set_selected(language_selector, i);
    }
  }
}
#endif

void SettingPanel::refresh_emergency_stop_warning() {
  if (lv_obj_has_state(emergency_prompt_switch, LV_STATE_CHECKED)) {
    lv_obj_set_hidden(emergency_stop_warning, true);
  } else {
    lv_obj_set_hidden(emergency_stop_warning, false);
  }
}

void SettingPanel::handle_callback(lv_event_t *event) {
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
      lv_obj_t *btn = lv_event_get_current_target_obj(event);
    if (btn == restart_klipper_btn.get_container()) {
      // Moonraker restarts the klipper service it manages (moonraker.asvc),
      // whatever runs it on this host: systemd, or the init scripts behind
      // the K1's supervisorctl
      auto failed = []() {
        create_simple_dialog(lv_screen_active(), "Restart Klipper Failed", "Failed to restart Klipper!", true, true);
      };
      const int sent = ws.send_jsonrpc("machine.services.restart", {{"service", "klipper"}},
                                       [this, failed](json &r) {
        if (!r.contains("error")) {
          return;
        }
        LOG_ERROR("Failed to restart Klipper: {}", r["error"].dump());
        std::lock_guard<std::mutex> lock(lv_lock);
        failed();
      });
      if (sent < 0) {
        failed();
      }  // no connection to Moonraker
    } else if (btn == restart_firmware_btn.get_container()) {
      ws.send_jsonrpc("printer.firmware_restart");
    } else if (btn == guppy_restart_btn.get_container()) {
#ifdef __ANDROID__
      restart_here();
#endif
      Config *conf = Config::get_instance();
      auto restart_command = conf->get<std::string>("/commands/gui_restart_cmd");
      auto ret = call_command(restart_command);
      if (ret != 0) {
        create_simple_dialog(lv_screen_active(), "Restart GUI Failed", "Failed to restart GUI!", true, true);
      }
#ifdef COSMOS
    } else if (btn == update_btn.get_container()) {
      // Moonraker runs the update and reports its progress to every UI.
      update_manager.start();
#else
    } else if (btn == shutdown_host_btn.get_container()) {
      // Moonraker powers the host off (its [machine] shutdown_action): systemd,
      // or the K1's systemctl wrapper around /sbin/poweroff. The notice can be
      // closed: a screen that is not on the host outlives it.
      create_simple_dialog(lv_screen_active(), "Shutdown Host Initiated", "Shutdown of host has been initiated", true, false);
      auto failed = []() {
        create_simple_dialog(lv_screen_active(), "Shutdown Host Failed", "Failed to shutdown host!", true, true);
      };
      const int sent = ws.send_jsonrpc("machine.shutdown", json::object(), [this, failed](json &r) {
        if (!r.contains("error")) {
          return;
        }
        LOG_ERROR("Failed to shutdown host: {}", r["error"].dump());
        std::lock_guard<std::mutex> lock(lv_lock);
        failed();
      });
      if (sent < 0) {
        failed();
      }  // no connection to Moonraker
#endif
    } else if (btn == support_zip_btn.get_container()) {
      Config *conf = Config::get_instance();
      auto support_zip_cmd = conf->get<std::string>("/commands/support_zip_cmd");
      if (support_zip_cmd != "") {
        lv_obj_add_state(support_zip_btn.get_button(), LV_STATE_PRESSED);
        lv_refr_now(NULL);
        auto ret = call_command(support_zip_cmd);
        lv_obj_remove_state(support_zip_btn.get_button(), LV_STATE_PRESSED);
        if (ret == 0) {
          create_simple_dialog(lv_screen_active(), "Support ZIP Success", "The support.zip can be found in the config directory!", true, false);
        } else {
          create_simple_dialog(lv_screen_active(), "Support ZIP Failed", "Failed to generate a support zip!", true, true);
        }
      }
    } else if (btn == factory_reset_btn.get_container()) {
      lv_obj_t *mbox  = create_simple_dialog(lv_screen_active(), FACTORY_RESET_BUTTON_TITLE " Initiated", FACTORY_RESET_BUTTON_SUCCESS, false, false);

      Config *conf = Config::get_instance();
      auto cmd = conf->get<std::string>("/commands/factory_reset_cmd");
      run_command_deferred(mbox, cmd,
                           FACTORY_RESET_BUTTON_TITLE " Failed", FACTORY_RESET_BUTTON_FAILURE,
                           FACTORY_RESET_DELAY_MS);
    }
  }
}
