#ifndef __MAIN_PANEL_H__
#define __MAIN_PANEL_H__

#include "websocket_client.h"
#include "notify_consumer.h"
#include "sensor_container.h"
#include "button_container.h"
#include "prompt_panel.h"
#include "numpad.h"
#include "homing_panel.h"
#include "extruder_panel.h"
#include "fan_panel.h"
#include "led_panel.h"
#include "auto_light.h"
#include "print_panel.h"
#include "console_panel.h"
#include "setting_panel.h"
#include "print_status_panel.h"
#include "spoolman_panel.h"
#include "mmu_panel.h"
#include "filament_card.h"
#include "preheat_popout.h"
#include "control_pages.h"
#include "home_pages.h"
#include "macro_panel.h"
#include "macro_editor.h"
#include "history_page.h"
#include "tile_colours.h"
#include "setup_wizard.h"
#include "dryer_panel.h"
#include "screensaver.h"
#ifdef HAPPY_PLUGINS
#include "plugins.h"
#endif
#include "lvgl/lvgl.h"

#include <ctime>
#include <mutex>
#include <map>
#include <memory>

class MainPanel : public NotifyConsumer {
 public:
  MainPanel(KWebSocketClient &ws,
	    std::mutex &lv_lock,
	    SpoolmanPanel *sm,
	    MmuPanel *mmu);

  ~MainPanel();
  void consume(json &data);
  bool consume_while_asleep() const { return true; }
  void init(json &data);
  void subscribe();
  void set_spoolman_available(bool available);
  void enable_mmu();
  void disable_mmu();
  void set_firmware_restart_available(bool available);
  void set_klipper_ready(bool ready);
  SetupWizard setup;
  void follow_web_language();
  void moonraker_connected();
#ifdef HAPPY_PLUGINS
  // Looks for plugins every few seconds. Until there is one, that is all.
  void tend_plugins();
  PluginUi::Wanted wanted_by_plugins() const { return plugins != nullptr ? plugins->wanted() : PluginUi::Wanted(); }
  std::function<void()> plugins_tended;  // they may want more now
  void plugins_ready();                  // that has come
  // "awake", "screensaver" or "sleep"
  void tell_plugins_screen(const char *state);
#endif
  void append_console_output(const std::string &text);
  // what the printer is called in Fluidd or Mainsail, or on the network
  void follow_printer_name();
  bool printing() const { return print_percent >= 0; }  // or paused
  Screensaver::Info screensaver_info();
  // turns the light off and on as it is set to; whether it is off by that now
  bool tend_light(uint32_t idle_ms);
  void open_console_page() { open_console(); }
  // the sidebar's buttons as [ui] sidebar has them
  void order_tabs();
  void show_home_page() {
    if (!home_active()) {
      show_home();
    }
  }
  MmuPanel *mmu() { return mmu_panel; }
  bool home_active() const;
  void add_tab_change_cb(lv_event_cb_t cb, void *user_data);
  void remove_tab_change_cb(lv_event_cb_t cb, void *user_data);
  
  void create_panel();
  void create_sensors(json &temp_sensors);
  void fit_chart_range();
  void fit_chart_span();
  void draw_chart_values(lv_layer_t *ctx) const;
  void create_fans(json &temp_fans);
  void create_leds(json &leds);
  void handle_homing_cb(lv_event_t *event);
  void handle_extrude_cb(lv_event_t *event);
  void handle_fanpanel_cb(lv_event_t *event);
  void handle_ledpanel_cb(lv_event_t *event);
  void open_filament_tab();
  void handle_emergency_cb(lv_event_t *event);

  static void _handle_homing_cb(lv_event_t *event) {
    MainPanel *panel = (MainPanel*)event->user_data;
    panel->handle_homing_cb(event);
  };

  static void _handle_extrude_cb(lv_event_t *event) {
    MainPanel *panel = (MainPanel*)event->user_data;
    panel->handle_extrude_cb(event);
  };

  static void _handle_fanpanel_cb(lv_event_t *event) {
    MainPanel *panel = (MainPanel*)event->user_data;
    panel->handle_fanpanel_cb(event);
  };

  static void _handle_ledpanel_cb(lv_event_t *event) {
    MainPanel *panel = (MainPanel*)event->user_data;
    panel->handle_ledpanel_cb(event);
  };

  static void _handle_emergency_cb(lv_event_t *event) {
      MainPanel *panel = (MainPanel*)event->user_data;
      panel->handle_emergency_cb(event);
    };

 private:
  // the button for the files to print, or for the print while there is one
  void update_print_tab();
  void draw_print_ring(lv_layer_t *ctx, const lv_area_t &slot, bool selected) const;
  int print_percent = -1;  // on that button; -1 while nothing prints
  // moving, extruding and preheating are off while a print runs
  void update_actions(const std::string &print_state);
  void create_home_widgets();
  void new_greeting();
  void next_greeting();
  void fit_idle_card();
  // here, where a zone was chosen; false while the clock is not set
  static bool local_date(std::tm *date);
  void poke_greeting();
  void giggle();
  // the last print by its name, to start it again; asks Moonraker for it
  void load_last_print();
  void show_last_print();
  void print_again();
  void ask_print_again(const std::string &file);
  void start_again();
  void create_temperatures();
  void create_control();
  void update_status_bar();
  void update_warnings(const json &warnings);
  void update_dots();
  void update_clock();
  static std::string wifi_ip();     // "" for none
  static std::string clock_text();  // "" for no clock
  void edit_home();
  void reset_home();
  void open_move();
  void place_dots();
  // the home page's graph on a page of its own, with a line per heater to
  // read and hide, and a choice of how far back it shows
  void open_graph();
  void close_graph();
  void update_graph();
  void set_graph_span(uint16_t points);
  void cool_down();
  void open_preheat();
  void enable_home_tile(const char *id, bool enabled);
  // the overview's nozzle and bed, and the control page's live values
  void update_overview();
  void open_console();
  void open_macros();
  void update_led();
  std::string led_value;  // what the light's tiles show
  bool open_led_page();
  void update_filament_tab();
  void ensure_filament_tab();
  void attach_dryers();
  // the sidebar's buttons in the user's order; each is the tab of a page
  std::vector<std::pair<std::string, lv_obj_t *>> tabs() const;
  void open_sidebar_editor();
  void build_sidebar_editor();
  void layout_navigation();
  void show_home();
  void create_main(lv_obj_t *parent);
  static void _tabview_event_cb(lv_event_t *e);
  static void _draw_tab_icons(lv_event_t *e);
  void draw_tab_icon(lv_layer_t *ctx, lv_obj_t *buttons, uint32_t index);
  const lv_image_dsc_t *tab_icon(uint16_t id) const;
  KWebSocketClient &ws;
  HomingPanel homing_panel;
  FanPanel fan_panel;
  LedPanel led_panel;
  AutoLight auto_light;
  lv_obj_t *tabview;
  lv_obj_t *main_tab;
  // Added on first MMU or Spoolman detection, with MMU checked first.
  // The selected service and its slot stay fixed for this app session.
  lv_obj_t *filament_tab;
  bool filament_is_mmu = false;
  bool mmu_available = false;
  bool spoolman_available = false;
  lv_obj_t *print_tab;
  lv_obj_t *control_tab;
  ControlPages control_pages;
  // opened from the control page
  lv_obj_t *move_page;
  ButtonContainer move_back_btn;
  lv_obj_t *move_body;
  // An empty page whose button is hidden and has Stop over it: only there
  // while Stop is not the last button.
  lv_obj_t *stop_tab = nullptr;
  lv_obj_t *sidebar_editor = nullptr;
  lv_obj_t *sidebar_list = nullptr;
  std::string printer_name;
  lv_obj_t *graph_page;
  ButtonContainer graph_back_btn;
  lv_obj_t *graph_body;
  lv_obj_t *graph_legend;
  lv_obj_t *graph_spans;
  std::map<std::string, lv_obj_t *> graph_values;
  lv_obj_t *console_page;
  ButtonContainer console_back_btn;
  lv_obj_t *console_body;
  ConsolePanel console_panel;
  lv_obj_t *macros_page;
  ButtonContainer macros_back_btn;
  lv_obj_t *macros_body;
  MacroPanel macro_panel;
  MacroEditor macro_editor;
  HistoryPage history;
  TileColours tile_colours;
  DryerPanel dryers;
  lv_obj_t *setting_tab;
  SettingPanel setting_panel;
  lv_obj_t *main_cont;
  PrintStatusPanel print_status_panel;
  PrintPanel print_panel;
  Numpad numpad;
  ExtruderPanel extruder_panel;
  PromptPanel prompt_panel;
  SpoolmanPanel *spoolman_panel;
  MmuPanel *mmu_panel;

  // Home: a status bar over pages swiped sideways -- overview, temperatures
  // and moving the head
  lv_obj_t *status_bar;
  lv_obj_t *state_label;
  lv_obj_t *dots;
  lv_obj_t *network_label;
  lv_obj_t *bell;      // opens the notifications
  lv_obj_t *bell_dot;  // some of them are new
  lv_obj_t *delete_page_btn;
  lv_obj_t *done_btn;
  lv_timer_t *clock_timer = nullptr;
  HomePages home;
  lv_obj_t *temperatures;
  std::string print_state;

  lv_obj_t *hero;
  lv_obj_t *greeting = nullptr;  // on the card shown while nothing prints
  lv_obj_t *greeting_hint = nullptr;
  lv_obj_t *last_name = nullptr;  // in place of both on a narrow card
  lv_obj_t *idle_buttons = nullptr;
  lv_obj_t *again_btn = nullptr;
  lv_obj_t *forget_btn = nullptr;  // puts it away until the next print
  std::string last_print;  // its file, "" when there is none
  std::string again_file;  // what is asked about
  std::string last_job;    // Moonraker's id for it
  std::string last_preview;  // its picture, "" without one
  lv_obj_t *preview_box = nullptr;
  lv_obj_t *print_icon = nullptr;  // instead of the picture and the cross
  size_t greeting_line = 0;
  int greeting_pokes = 0;
  uint32_t greeting_poked = 0;
  std::unique_ptr<SensorContainer> nozzle_card;
  std::unique_ptr<SensorContainer> bed_card;
  std::string nozzle;  // the extruder nozzle_card follows
  FilamentCard filament_card;
  PreheatPopout preheat;

  lv_obj_t *temp_cont;
  lv_obj_t *lower_row;
  lv_obj_t *heat_actions;
  // The box draws the values beside the lines, in its left padding. The graph is
  // as much wider than its view as it goes further back than what shows.
  lv_obj_t *temp_chart_box;
  lv_obj_t *temp_chart_view;
  lv_obj_t *temp_chart;
  uint16_t chart_span = 0;  // the readings that fill the view
  int chart_top = 300;
  std::time_t chart_range_ts = 0;

  std::map<std::string, std::shared_ptr<SensorContainer>> sensors;
  // rows of heater cards
  std::vector<lv_obj_t *> sensor_rows;
  
  // the tiles that can be put on a home page, by widget id; they do what the
  // control page's do
  std::map<std::string, std::unique_ptr<ButtonContainer>> home_tiles;
  std::vector<HomeWidget> tile_widgets();
  ButtonContainer temp_preheat_btn;
  ButtonContainer cooldown_btn;
  // the control page's tiles
  ButtonContainer *control_tile(const std::string &id);
  void paint_tile(const TileColours::Tile &tile);
  ButtonContainer homing_btn;
  ButtonContainer extrude_btn;
  ButtonContainer preheat_btn;
  ButtonContainer action_btn;
  ButtonContainer finetune_btn;
  ButtonContainer macros_btn;
  ButtonContainer console_btn;
  ButtonContainer led_btn;
  ButtonContainer emergency_btn;
  bool klipper_ready = false;
#ifdef HAPPY_PLUGINS
  std::unique_ptr<Plugins> plugins;
  std::string plugins_screen = "awake";
  bool plugins_looked = false;  // those that come after the first look are new
#endif
};
#endif // __MAIN_PANEL_H__
