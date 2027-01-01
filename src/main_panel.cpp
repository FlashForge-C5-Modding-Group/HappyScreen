#include "main_panel.h"
#include "self_update.h"
#include "draw.h"
#include "tabs.h"
#include "easter_eggs.h"
#include "message_log.h"
#include "message_sheet.h"
#include "party.h"
#include "preview.h"
#include "background.h"
#include "config.h"
#include "state.h"
#include "lvgl/lvgl.h"
#include "logger.h"
#include "simple_dialog.h"
#include "theme.h"
#include "utils.h"

using namespace Theme;
#include "icons.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>

static const lv_color_t EXTRUDER_TILE = lv_color_hex(0x7D5BA6);
static const lv_color_t FINETUNE_TILE = lv_color_hex(0x2F8F86);
static const lv_color_t MACROS_TILE = lv_color_hex(0x56699A);

static void show_if(lv_obj_t *obj, bool visible) {
  if (visible) {
    lv_obj_set_hidden(obj, false);
  } else {
    lv_obj_set_hidden(obj, true);
  }
}

static constexpr int COMPACT_TAB_BAR_W = 50;

// How much of the screen the navigation takes: the width of the strip at the
// left, or on an upright screen the height of the one along the bottom. Square
// buttons on the normal screen; the compact strip is a little wider than its
// rows so six touch targets still fit in 272px of height.
static int nav_px() {
  return std::max(COMPACT_TAB_BAR_W, std::min(scale_w(50), scale_r(48)));
}

// Stop uses the shared action icon sizing, so the drawn tab icons share its cap.
static int nav_icon_px() { return std::min(action_icon_size(), std::max(40, nav_px() * 2 / 3)); }

// The graph keeps a reading every four seconds, and shows the last of them.
static constexpr uint16_t CHART_POINTS = 2500;
static constexpr uint16_t HOME_SPAN = 128;
static constexpr int CHART_VALUES = 5;  // beside the graph
static constexpr struct {
  const char *text;
  uint16_t points;
} GRAPH_SPANS[] = {{"5 min", 75}, {"15 min", 225}, {"1 h", 900}, {"2.5 h", 2250}};

// where a button of a matrix is on the screen
static lv_area_t button_area(lv_obj_t *matrix, uint32_t index) {
  lv_area_t area = reinterpret_cast<lv_buttonmatrix_t *>(matrix)->button_areas[index];
  lv_area_move(&area, matrix->coords.x1, matrix->coords.y1);
  return area;
}

MainPanel::MainPanel(KWebSocketClient &websocket,
		     std::mutex &lock,
		     SpoolmanPanel *sm,
		     MmuPanel *mmu)
  : NotifyConsumer(lock)
  , ws(websocket)
  , homing_panel(ws, lock)
  , fan_panel(ws, lock)
  , led_panel(ws, lock)    
  , tabview(Tabs::create(lv_screen_active(), tall() ? LV_DIR_BOTTOM : LV_DIR_LEFT, nav_px()))
  , main_tab(Tabs::add(tabview, " "))
  , filament_tab(NULL)
  , print_tab(Tabs::add(tabview, " "))
  , control_tab(Tabs::add(tabview, " "))
  , control_pages(control_tab)
  , move_page(create_screen(NULL))
  , move_back_btn(move_page, Icons::BACK, "Move", [](lv_event_t *e) {
      lv_obj_set_hidden(static_cast<MainPanel *>(lv_event_get_user_data(e))->move_page, true);
    }, this)
  , move_body(create_row(move_page))
  , graph_page(create_screen(NULL))
  , graph_back_btn(graph_page, Icons::BACK, "Temperatures", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->close_graph();
    }, this)
  , graph_body(create_row(graph_page))
  , graph_legend(create_row(graph_body))
  , graph_spans(create_row(graph_body))
  , console_page(create_screen(NULL))
  , console_back_btn(console_page, Icons::BACK, "Console", [](lv_event_t *e) {
      lv_obj_set_hidden(static_cast<MainPanel *>(lv_event_get_user_data(e))->console_page, true);
    }, this)
  , console_body(create_row(console_page))
  , console_panel(ws, lock, console_body)
  , macros_page(create_screen(NULL))
  , macros_back_btn(macros_page, Icons::BACK, "Macros", [](lv_event_t *e) {
      lv_obj_set_hidden(static_cast<MainPanel *>(lv_event_get_user_data(e))->macros_page, true);
    }, this)
  , macros_body(create_row(macros_page))
  , macro_panel(macros_body, [this](const std::string &gcode) { ws.gcode_script(gcode); })
  , history(websocket, lock)
  , dryers([this](const std::string &gcode) { ws.gcode_script(gcode); })
  , setting_tab(Tabs::add(tabview, " "))
  , setting_panel(websocket, lock, setting_tab)
  , main_cont(create_screen(main_tab))  // fills the tab: it is the page
  , print_status_panel(websocket, lock, main_cont)
  , print_panel(ws, lock, print_status_panel, mmu, print_tab)
  , numpad(Numpad(main_cont))
  , extruder_panel(ws, lock)
  , prompt_panel(websocket, lock, main_cont, print_status_panel)
  , spoolman_panel(sm)
  , mmu_panel(mmu)
  , status_bar(create_row(main_cont))
  , state_label(lv_label_create(status_bar))
  , dots(create_row(status_bar))
  , network_label(lv_label_create(status_bar))
  , bell(create_text_btn(status_bar, LV_SYMBOL_BELL, [](lv_event_t *) { open_message_sheet(); }, nullptr))
  , bell_dot(lv_obj_create(bell))
  , delete_page_btn(create_text_btn(status_bar, "Delete page", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->home.remove_current();
    }, this))
  , done_btn(create_text_btn(status_bar, "Done", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->home.edit(false);
    }, this))
  , home(main_cont)
  , temperatures(create_row(home.shelf()))
  , hero(create_row(home.shelf()))
  , nozzle_card(std::make_unique<SensorContainer>(ws, home.shelf(), Icons::EXTRUDER, "Nozzle", heat_colour(), true,
                                                  true, numpad, "extruder", nullptr, nullptr))
  , bed_card(std::make_unique<SensorContainer>(ws, home.shelf(), Icons::BED, "Bed", heat_colour(), true, true,
                                               numpad, "heater_bed", nullptr, nullptr))
  , filament_card(home.shelf(), [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_filament_tab();
    }, this)
  , preheat(ws)
  , temp_cont(lv_obj_create(temperatures))
  , lower_row(create_row(temperatures))
  , heat_actions(create_row(lower_row))
  , temp_chart_box(lv_obj_create(lower_row))
  , temp_chart_view(create_row(temp_chart_box))
  , temp_chart(lv_chart_create(temp_chart_view))
  , temp_preheat_btn(heat_actions, Icons::BED, "Preheat", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_preheat();
    }, this)
  , cooldown_btn(heat_actions, Icons::COOLDOWN_IMG, "Cooldown", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->cool_down();
    }, this)
  , homing_btn(control_pages.first(), Icons::MOVE, "Move", &MainPanel::_handle_homing_cb, this)
  , extrude_btn(control_pages.first(), Icons::EXTRUDE_IMG, "Extruder", &MainPanel::_handle_extrude_cb, this)
  , preheat_btn(control_pages.first(), Icons::BED, "Preheat", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_preheat();
    }, this)
  , action_btn(control_pages.first(), Icons::FAN, "Fans", &MainPanel::_handle_fanpanel_cb, this)
  , finetune_btn(control_pages.first(), Icons::SPEED_UP_IMG, "Fine Tune", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->print_status_panel.get_finetune_panel().foreground();
    }, this)
  , macros_btn(control_pages.first(), Icons::NAV_TOOLS, "Macros", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_macros();
    }, this)
  , console_btn(control_pages.first(), Icons::NAV_CONSOLE, "Console", [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_console();
    }, this)
  , led_btn(control_pages.first(), Icons::LIGHT_IMG, "LED", &MainPanel::_handle_ledpanel_cb, this)
  , emergency_btn(tabview, Icons::EMERGENCY, "Stop", &MainPanel::_handle_emergency_cb, this,
                  "Emergency Stop", "Do you want to emergency stop?",
                  {"Back", "Emergency Stop"})
{
  print_panel.print_started = [this] {
    show_home();
    home.show("print");
  };
  print_status_panel.closed = [this] { update_print_tab(); };
  setting_panel.edit_home = [this] { edit_home(); };
  setting_panel.reset_home = [this] { reset_home(); };
  lv_obj_add_event_cb(led_btn.get_container(), [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->open_led_page();
  }, LV_EVENT_LONG_PRESSED, this);
  home.held = [this](const std::string &id) { return id == "light" && klipper_ready && open_led_page(); };
  setting_panel.edit_sidebar = [this] { open_sidebar_editor(); };
  setting_panel.edit_macros = [this] { macro_editor.open([this] { macro_panel.reload(); }); };
  setting_panel.edit_tile_colours = [this] { tile_colours.open(""); };
  setting_panel.open_history = [this] { history.open(); };
  history.print = [this](const std::string &file) { ask_print_again(file); };
  setting_panel.clock_changed = [this] { update_clock(); };
  emergency_btn.set_prompt_condition([] {
    return Config::get_instance()->get<bool>("/ui/prompt_emergency_stop");
  });
    ws.register_notify_update(this);
    if (mmu_panel != NULL && spoolman_panel != NULL) {
      mmu_panel->open_spoolman = [this]() { spoolman_panel->foreground(); };
      mmu_panel->pick_spool = [this](const std::string &lane, int current, std::function<void(int)> done) {
        spoolman_panel->pick(lane, current, std::move(done));
      };
      spoolman_panel->lanes_of = [this](int id) { return mmu_panel->spool_lanes(id); };
    }
    home.set_available("filament", false);  // until there is an MMU
    if (mmu_panel != NULL) {
      extruder_panel.can_load = [this](int slot) { return mmu_panel->can_load(slot); };
      extruder_panel.can_unload = [this](int slot) { return mmu_panel->can_unload(slot); };
      extruder_panel.load_slot = [this](int slot) { mmu_panel->load(slot); };
      extruder_panel.unload_slot = [this](int slot) { mmu_panel->unload(slot); };
      mmu_panel->slots_changed = [this](const std::vector<MmuSlot> &slots, int loaded,
                                        const std::string &detail) {
        filament_card.update(slots, loaded, detail);
        // bypassed, filament goes straight to the head, as without the unit
        extruder_panel.set_slots(mmu_panel->bypassed() ? std::vector<MmuSlot>() : slots);
        home.set_available("filament", !slots.empty());
      };
    }

    lv_obj_add_event_cb(tabview, &MainPanel::_tabview_event_cb,
                            LV_EVENT_VALUE_CHANGED, this);
    set_klipper_ready(false);
}

MainPanel::~MainPanel() {
  MessageLog::changed = nullptr;
#ifdef HAPPY_PLUGINS
  if (plugins != nullptr) {
    {
      std::lock_guard<std::mutex> lock(lv_lock);
      setting_panel.forget_plugins();
    }
    plugins.reset();  // its tiles are on the home pages
  }
#endif
  if (mmu_panel != NULL) {
    mmu_panel->slots_changed = nullptr;  // its card goes with this panel
  }
  if (clock_timer != nullptr) {
    lv_timer_delete(clock_timer);
  }
  nozzle_card.reset();
  bed_card.reset();
  print_panel.background();
  if (tabview != NULL) {
    if (spoolman_panel != NULL) {
      spoolman_panel->detach();
    }
    lv_obj_delete(tabview);
    tabview = NULL;
  }

  sensors.clear();
}

void MainPanel::subscribe() {
  LOG_TRACE("main panel subscribing");
  print_panel.subscribe();
}

void MainPanel::set_firmware_restart_available(bool available) {
  std::lock_guard<std::mutex> lock(lv_lock);
  setting_panel.set_firmware_restart_available(available);
}

void MainPanel::set_klipper_ready(bool ready) {
  if (!ready) {
    disable_mmu();
    set_spoolman_available(false);
  }
  std::lock_guard<std::mutex> lock(lv_lock);
  klipper_ready = ready;
  console_panel.set_gcode_input_enabled(ready);

  for (ButtonContainer *button : {&action_btn, &finetune_btn, &macros_btn, &led_btn, &emergency_btn}) {
    if (ready) {
      button->enable();
    }
    else {
      button->disable();
    }
  }
  for (const char *id : {"fans", "light", "finetune", "zoffset", "macros"}) {
    enable_home_tile(id, ready);
  }
  update_print_tab();
  update_actions(print_state);
  update_status_bar();
  for (const auto &sensor : sensors) {
    sensor.second->set_enabled(ready);
  }
  nozzle_card->set_enabled(ready);
  bed_card->set_enabled(ready);
  if (ready) {
    lv_obj_remove_state(print_status_panel.get_mini_status(), LV_STATE_DISABLED);
  }
  else {
    lv_obj_add_state(print_status_panel.get_mini_status(), LV_STATE_DISABLED);
    print_status_panel.background();
    extruder_panel.background();
    fan_panel.background();
    led_panel.background();
    print_panel.background();
    lv_obj_set_hidden(move_page, true);
    lv_obj_set_hidden(macros_page, true);
    close_graph();
    preheat.reset();
    numpad.background();
    print_status_panel.get_finetune_panel().background();
  }
}

void MainPanel::open_filament_tab() {
  if (filament_tab != NULL && mmu_available) {
    dryers.show_filament();
    Tabs::select(tabview, lv_obj_get_index(filament_tab));
    lv_obj_send_event(tabview, LV_EVENT_VALUE_CHANGED, NULL);
  }
}

void MainPanel::open_console() {
  lv_obj_set_hidden(console_page, false);
  lv_obj_move_to_index(console_page, -1);
}

void MainPanel::open_macros() {
  lv_obj_set_hidden(macros_page, false);
  lv_obj_move_to_index(macros_page, -1);
}

void MainPanel::update_actions(const std::string &state) {
  print_state = state;
  Background::set_printing(klipper_ready && (state == "printing" || state == "paused"));
  const bool allowed = klipper_ready && print_state != "printing";
  homing_panel.set_allowed(allowed);
  for (ButtonContainer *button : {&homing_btn, &extrude_btn, &preheat_btn, &temp_preheat_btn, &cooldown_btn}) {
    if (allowed) {
      button->enable();
    } else {
      button->disable();
    }
  }
  for (const char *id : {"extruder", "preheat", "cooldown"}) {
    enable_home_tile(id, allowed);
  }
  if (!allowed) {
    preheat.close();
  }
  update_status_bar();
}

void MainPanel::enable_home_tile(const char *id, bool enabled) {
  const auto tile = home_tiles.find(id);
  if (tile == home_tiles.end()) {
    return;  // Klipper's state is known before the tiles are built
  }
  if (enabled) {
    tile->second->enable();
  } else {
    tile->second->disable();
  }
}

// what the bell takes of the status bar's right end
static int bell_room() { return scale_r(36) + gap(); }

void MainPanel::update_warnings(const json &warnings) {
  if (!warnings.is_array()) {
    return;
  }
  std::vector<std::string> texts;
  for (const json &warning : warnings) {
    const json &text = json_at(warning, {"message"});
    if (text.is_string() && !text.get_ref<const std::string &>().empty()) {
      texts.push_back(text.get<std::string>());
    }
  }
  MessageLog::set_warnings(std::move(texts));
}

void MainPanel::update_status_bar() {
  const bool editing = home.editing();
  const char *text = "Ready";
  lv_color_t colour = col(SUCCESS);
  if (!klipper_ready) {
    text = "Not connected";
    colour = col(DANGER);
  } else if (print_state == "printing") {
    text = "Printing";
    colour = theme_primary();
  } else if (print_state == "paused") {
    text = "Paused";
    colour = col(WARNING);
  } else if (print_state == "complete") {
    text = "Print complete";
  }
  // its own name first, never a word to translate
  std::string line;
  for (const char c : printer_name) {
    line += c == '#' ? "##" : std::string(1, c);
  }
  line += (line.empty() ? "" : "  " LV_SYMBOL_BULLET "  ") + recolor(colour) + I18n::tr(text) + "#";
  lv_label_set_text(state_label, line.c_str());
  // the editor's buttons take the bar over, at a height a finger can hit
  lv_obj_set_height(status_bar, scale_r(editing ? 34 : 18));
  for (auto *part : {state_label, network_label, bell}) {
    show_if(part, !editing);
  }
  for (auto *button : {delete_page_btn, done_btn}) {
    show_if(button, editing);
  }
  if (tall()) {
    // the state needs more than the half before the middle: beside the clock,
    // but between the editor's buttons
    lv_obj_align(dots, editing ? LV_ALIGN_CENTER : LV_ALIGN_RIGHT_MID, editing ? 0 : -scale_r(48) - bell_room(), 0);
  }

  const int pages = home.page_count();
  while (static_cast<int>(lv_obj_get_child_count(dots)) > pages) {
    lv_obj_delete(lv_obj_get_child(dots, -1));
  }
  while (static_cast<int>(lv_obj_get_child_count(dots)) < pages) {
    // a finger's worth of room round each, which takes one to its page
    auto *room = create_row(dots);
    lv_obj_set_clickable(room, true);
    lv_obj_set_event_bubble(room, true);  // held, it is the bar that is
    lv_obj_set_height(room, LV_PCT(100));
    lv_obj_set_ext_click_area(room, gap());
    lv_obj_add_event_cb(room, [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->home.slide_to(lv_obj_get_index(lv_event_get_current_target_obj(e)));
    }, LV_EVENT_SHORT_CLICKED, this);
    auto *dot = lv_obj_create(room);
    lv_obj_set_clickable(dot, false);
    lv_obj_center(dot);
    lv_obj_add_style(dot, &styles().row, 0);
    lv_obj_set_style_radius(dot, scale_r(2), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  }
  for (int i = 0; i < pages; i++) {
    auto *room = lv_obj_get_child(dots, i);
    lv_obj_set_width(room, std::min(scale_r(24), scale_r(72) / pages));
  }
  place_dots();
  update_dots();
}

// In the middle of a wide screen's bar, or as far left of it as the address and
// the time need.
void MainPanel::place_dots() {
  if (tall()) {
    return;
  }
  lv_obj_update_layout(status_bar);
  const int half = lv_obj_get_content_width(status_bar) / 2;
  const int wide = lv_obj_get_width(dots) / 2;
  const int taken = home.editing() ? 0 : lv_obj_get_width(network_label) + gap() / 2 + bell_room() + gap();
  const int x = std::min(0, half - taken - wide);
  lv_obj_align(dots, LV_ALIGN_CENTER, x, 0);
  lv_obj_set_width(state_label, std::max(1, half + x - wide - gap()));
}

// The nearer a page is, the larger and brighter its dot: they grow and fade
// with the swipe itself.
void MainPanel::update_dots() {
  const float position = home.position();
  for (uint32_t i = 0; i < lv_obj_get_child_count(dots); i++) {
    auto *dot = lv_obj_get_child(lv_obj_get_child(dots, i), 0);
    const float near = std::max(0.0f, 1.0f - std::fabs(position - static_cast<float>(i)));
    const int32_t size = std::lround(scale_r(7) + near * static_cast<float>(scale_r(9) - scale_r(7)));
    const lv_color_t colour = lv_color_mix(col(TEXT), col(RAISED), static_cast<uint8_t>(std::lround(near * 255)));
    if (lv_obj_get_style_width(dot, LV_PART_MAIN) != size) {
      lv_obj_set_size(dot, size, size);
    }
    if (!lv_color_eq(lv_obj_get_style_bg_color(dot, LV_PART_MAIN), colour)) {
      lv_obj_set_style_bg_color(dot, colour, 0);
    }
  }
}

std::string MainPanel::wifi_ip() {
  const std::string interface = KUtils::get_wifi_interface();
  const std::string ip = interface.empty() ? "" : KUtils::interface_ip(interface);
  return ip == "0.0.0.0" ? "" : ip;
}

std::string MainPanel::clock_text() {
  const Config *conf = Config::get_instance();
  // printers run on UTC, so there is no clock until its zone is chosen
  const int offset = KUtils::clock_offset();
  return offset == KUtils::CLOCK_OFF
      ? "" : KUtils::clock_text(std::time(nullptr) + offset * 60, conf->get<bool>("/ui/clock_24h", true));
}

bool MainPanel::tend_light(uint32_t idle_ms) {
  if (!klipper_ready) {
    auto_light = AutoLight();
    return false;
  }
  const int32_t seconds = Config::get_instance()->get<int32_t>("/ui/light_off_sec", -1);
  switch (auto_light.tick({lv_tick_get(), idle_ms, seconds > 0 ? seconds * 1000u : 0, printing(), led_panel.is_on(),
                           led_panel.rests()})) {
    case AutoLight::Do::Off:
      led_panel.rest();
      break;
    case AutoLight::Do::Back:
      led_panel.restore();
      break;
    case AutoLight::Do::On:
      led_panel.toggle();
      break;
    case AutoLight::Do::Nothing:
      return led_panel.rests();
  }
  update_led();
  return led_panel.rests();
}

Screensaver::Info MainPanel::screensaver_info() {
  Screensaver::Info info;
  info.name = printer_name;
  info.time = clock_text();
  if (Config::get_instance()->get<bool>("/ui/show_ip", true)) {
    info.ip = wifi_ip();
  }
  info.percent = print_percent;
  if (printing()) {
    info.print = print_state == "paused" ? I18n::tr("Paused") : print_status_panel.finish_text(true);
  }
  return info;
}

void MainPanel::update_clock() {
  std::tm date{};
  const bool known = local_date(&date);
  Background::set_date(known ? date.tm_year + 1900 : 0, known ? date.tm_mon + 1 : 0, known ? date.tm_mday : 0);
  if (clock_timer != nullptr && !home_active()) {
    return;  // Home brings it up to date
  }
  Config *conf = Config::get_instance();
  std::string text;
  if (!tall() && conf->get<bool>("/ui/show_ip", true)) {
    const std::string ip = wifi_ip();
    if (!ip.empty()) {
      text = fmt::format("{}  " LV_SYMBOL_WIFI, ip);  // also what to type into a browser
    }
  }
  const std::string clock = clock_text();
  if (!clock.empty()) {
    text += (text.empty() ? "" : "   ") + clock;
  }
  if (text != lv_label_get_text(network_label)) {
    (lv_label_set_text)(network_label, text.c_str());
    place_dots();
  }
}

void MainPanel::edit_home() {
  show_home();
  home.edit(true);
}

void MainPanel::reset_home() {
  home.load(HomePages::default_layout());
  Config::get_instance()->set_ui(HomePages::config_key(), HomePages::default_layout());
}

void MainPanel::update_overview() {
  State *s = State::get_instance();
  const auto &active = s->get({"printer_state", "toolhead", "extruder"});
  const std::string name = active.is_string() && !active.get_ref<const std::string &>().empty()
      ? active.template get<std::string>() : "extruder";
  if (name != nozzle) {
    nozzle = name;
    // with several heads, which one: "extruder" is T0, "extruderN" is TN
    const bool several = s->get({"printer_state", "extruder1"}).is_object();
    const std::string tool = name.size() > 8 ? name.substr(8) : "0";
    nozzle_card->set_id(name, several ? fmt::format("{} T{}", I18n::tr("Nozzle"), tool).c_str() : "Nozzle");
  }
  const auto show = [s](SensorContainer &card, const std::string &object) {
    const auto &target = s->get({"printer_state", object, "target"});
    if (target.is_number()) {
      card.update_target(target.template get<int>());
    }
    const auto &value = s->get({"printer_state", object, "temperature"});
    if (value.is_number()) {
      card.update_value(value.template get<int>());
    }
  };
  show(*nozzle_card, nozzle);
  show(*bed_card, "heater_bed");
  preheat.update();
  // the only fan has its speed in large, several are listed
  const std::string fan_speeds = fan_panel.percentages();
  const bool several_fans = fan_speeds.find('\n') != std::string::npos;
  for (ButtonContainer *tile : {&action_btn, home_tiles["fans"].get()}) {
    tile->set_value(several_fans ? "" : fan_speeds.c_str());
    tile->set_values(several_fans ? fan_panel.names() : "", several_fans ? fan_speeds : "");
  }
  const auto &speed = s->get({"printer_state", "gcode_move", "speed_factor"});
  if (speed.is_number()) {
    const std::string percent = fmt::format("{:.0f}%", speed.template get<double>() * 100);
    finetune_btn.set_value(percent.c_str());
    home_tiles["finetune"]->set_value(percent.c_str());
  }
  const auto &z = s->get_data("/printer_state/gcode_move/homing_origin/2"_json_pointer);
  if (z.is_number()) {
    home_tiles["zoffset"]->set_value(fmt::format("{:.3f}", z.template get<double>()).c_str());
  }
}

void MainPanel::update_print_tab() {
  auto *buttons = Tabs::buttons(tabview);
  const auto index = lv_obj_get_index(print_tab);
  const bool busy = klipper_ready && PrintPanel::printer_busy();
  if (klipper_ready) {
    lv_buttonmatrix_clear_button_ctrl(buttons, index, LV_BUTTONMATRIX_CTRL_DISABLED);
  } else {
    lv_buttonmatrix_set_button_ctrl(buttons, index, LV_BUTTONMATRIX_CTRL_DISABLED);
  }
  const json &progress = State::get_instance()->get_data("/printer_state/virtual_sdcard/progress"_json_pointer);
  print_percent = !busy ? -1 : progress.is_number() ? static_cast<int>(progress.template get<double>() * 100) : 0;
  lv_obj_invalidate(buttons);
  if (Tabs::selected(tabview) != index || (klipper_ready && print_status_panel.is_foreground())) {
    return;
  }
  if (busy || !klipper_ready) {
    show_home();  // the files are no use now
  } else {
    print_panel.foreground();
  }
}

void MainPanel::show_home() {
  Tabs::select(tabview, lv_obj_get_index(main_tab));
  lv_obj_send_event(tabview, LV_EVENT_VALUE_CHANGED, NULL);
}

void MainPanel::moonraker_connected() {
#ifndef COSMOS
  setting_panel.moonraker_connected();
#endif
  follow_printer_name();
}

void MainPanel::follow_web_language() {
#ifndef COSMOS
  setting_panel.follow_web_language();
#endif
}

void MainPanel::append_console_output(const std::string &text) {
  std::lock_guard<std::mutex> lock(lv_lock);
  console_panel.append_output(text);
}

bool MainPanel::home_active() const {
  return Tabs::selected(tabview) == lv_obj_get_index(main_tab);
}


void MainPanel::add_tab_change_cb(lv_event_cb_t cb, void *user_data) {
  lv_obj_add_event_cb(tabview, cb, LV_EVENT_VALUE_CHANGED, user_data);
}

void MainPanel::remove_tab_change_cb(lv_event_cb_t cb, void *user_data) {
  lv_obj_remove_event_cb_with_user_data(tabview, cb, user_data);
}

// The graph tops out just above the hottest reading in its history. A multiple
// of 20 keeps the four tick steps whole numbers.
void MainPanel::fit_chart_range() {
  auto now = std::time(nullptr);
  if (now - chart_range_ts < 4) {
    return;
  }
  chart_range_ts = now;

  int32_t highest = 0;
  const uint16_t points = lv_chart_get_point_count(temp_chart);
  lv_chart_series_t *series = lv_chart_get_series_next(temp_chart, NULL);
  for (; series != NULL; series = lv_chart_get_series_next(temp_chart, series)) {
    const int32_t *values = lv_chart_get_series_y_array(temp_chart, series);
    for (uint16_t i = 0; i < points; i++) {
      if (values[i] != LV_CHART_POINT_NONE && values[i] > highest) {
        highest = values[i];
      }
    }
  }

  const int top = (highest / 20 + 1) * 20;
  if (top != chart_top) {
    chart_top = top;
    lv_chart_set_axis_range(temp_chart, LV_CHART_AXIS_PRIMARY_Y, 0, top);
  }
}

void MainPanel::init(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  for (const auto &el : sensors) {
    auto target_value = j[json::json_pointer(fmt::format("/result/status/{}/target", el.first))];
    if (!target_value.is_null()) {
      int target = target_value.template get<int>();
      el.second->update_target(target);
    }

    auto temp_value = j[json::json_pointer(fmt::format("/result/status/{}/temperature", el.first))];
    if (!temp_value.is_null()) {
      int value = temp_value.template get<int>();
      el.second->update_series(value);
      el.second->update_value(value);
    }
  }
  fit_chart_range();
  led_panel.settings_arrived();
  setting_panel.show_switches();
  update_warnings(json_at(j, {"result", "status", "configfile", "warnings"}));
  update_led();
  auto fans = State::get_instance()->get_display_fans();
  print_status_panel.init(fans);
  update_print_tab();
  // a screen that starts during a print gets no change of state to act on
  json &state = State::get_instance()->get_data("/printer_state/print_stats/state"_json_pointer);
  if (state.is_string()) {
    update_actions(state.template get<std::string>());
  }
  load_last_print();
  update_overview();
  if (mmu_panel != NULL) {
    mmu_panel->init_state();
  }
  dryers.found = [this] { attach_dryers(); };
  dryers.detect();
  attach_dryers();
#ifdef HAPPY_PLUGINS
  plugins_ready();
#endif
}

void MainPanel::attach_dryers() {
  if (dryers.available()) {
    ensure_filament_tab();
  }
  update_filament_tab();
  dryers.attach(filament_tab, filament_is_mmu ? mmu_available : spoolman_available);
}

void MainPanel::consume(json &j) {  
  std::lock_guard<std::mutex> lock(lv_lock);
  const json &status = changed_status(j);
  for (const auto &el : sensors) {
    const json &target_value = json_at(status, {el.first, "target"});
    if (!target_value.is_null()) {
      int target = target_value.template get<int>();
      el.second->update_target(target);
    }

    const json &temp_value = json_at(status, {el.first, "temperature"});
    if (!temp_value.is_null()) {
      int value = temp_value.template get<int>();
      el.second->update_series(value);
      el.second->update_value(value);
    }
  }
  fit_chart_range();
  update_graph();
  update_overview();
  dryers.consume(j);
  setting_panel.consume(status);
#ifdef HAPPY_PLUGINS
  if (plugins != nullptr) {
    plugins->consume(status);
  }
#endif
  update_warnings(json_at(status, {"configfile", "warnings"}));

  const json &pstat_state = json_at(status, {"print_stats", "state"});
  if (!pstat_state.is_null()) {
    print_status_panel.note_state(pstat_state.template get<std::string>());
    // not one that was going on when this started, or was only paused
    if (pstat_state == "printing" && !print_state.empty() && print_state != "printing" && print_state != "paused" &&
        Config::get_instance()->get<bool>("/ui/wake_on_print", false)) {
      lv_display_trigger_activity(NULL);  // wakes a sleeping screen
    }
    update_print_tab();
    update_actions(pstat_state.template get<std::string>());
    load_last_print();
  } else if (print_percent >= 0) {
    const json &progress = json_at(status, {"virtual_sdcard", "progress"});
    if (progress.is_number() && static_cast<int>(progress.template get<double>() * 100) != print_percent) {
      print_percent = static_cast<int>(progress.template get<double>() * 100);
      // its own button, not the whole sidebar
      auto *buttons = Tabs::buttons(tabview);
      const lv_area_t area = button_area(buttons, lv_obj_get_index(print_tab));
      lv_obj_invalidate_area(buttons, &area);
    }
  }

  update_led();
}

void MainPanel::update_led() {
  const std::string value = led_panel.value_text();
  if (value == led_value) {
    return;
  }
  led_value = value;
  const bool on = led_panel.is_on();
  for (ButtonContainer *tile : {&led_btn, home_tiles["light"].get()}) {
    tile->set_image(on ? Icons::LIGHT_IMG : Icons::LIGHT_OFF);
    tile->tint(on ? TileColours::of("light", col(WARNING)) : col(RAISED));
    tile->set_value(value.c_str());
  }
}

const lv_image_dsc_t *MainPanel::tab_icon(uint16_t id) const {
  auto is = [id](lv_obj_t *tab) { return tab != NULL && lv_obj_get_index(tab) == id; };
  if (is(main_tab)) {
    return Icons::NAV_HOME;
  }
  if (is(print_tab)) {
    return Icons::PRINT;
  }
  if (is(filament_tab)) {
    return filament_is_mmu || !spoolman_available ? Icons::NAV_SPOOL : Icons::NAV_SPOOLMAN;
  }
  if (is(control_tab)) {
    return Icons::FINE_TUNE_IMG;
  }
  if (is(setting_tab)) {
    return Icons::NAV_TOOLS;
  }
  return NULL;
}

void MainPanel::draw_print_ring(lv_layer_t *ctx, const lv_area_t &slot, bool selected) const {
  const lv_color_t accent = selected ? col(ON_PRIMARY) : print_state == "paused" ? col(WARNING) : theme_primary();
  const lv_point_t middle = {static_cast<int32_t>((slot.x1 + slot.x2) / 2),
                             static_cast<int32_t>((slot.y1 + slot.y2) / 2)};
  const int radius = std::min(lv_area_get_width(&slot), lv_area_get_height(&slot)) / 2 - gap() / 2;
  lv_draw_arc_dsc_t arc;
  lv_draw_arc_dsc_init(&arc);
  arc.width = scale_r(4);
  arc.color = selected ? accent : col(RAISED);
  arc.opa = selected ? LV_OPA_30 : LV_OPA_COVER;
  Draw::arc(ctx, arc, middle, radius, 0, 360);
  if (print_percent > 0) {
    arc.color = accent;
    arc.opa = LV_OPA_COVER;
    // from the top; LVGL's zero is at the right
    const int end = std::min(print_percent, 100) * 360 / 100;
    Draw::arc(ctx, arc, middle, radius, end == 360 ? 0 : 270, end == 360 ? 360 : (270 + end) % 360);
  }
  const lv_font_t *font = scale_font(12);
  const int inside = radius - arc.width - 1;
  const int32_t top = middle.y - lv_font_get_line_height(font) / 2;
  draw_text(ctx, {static_cast<int32_t>(middle.x - inside), top, static_cast<int32_t>(middle.x + inside), slot.y2},
            fmt::format("{}%", print_percent), font, selected ? accent : col(TEXT), LV_TEXT_ALIGN_CENTER);
}

void MainPanel::_draw_tab_icons(lv_event_t *e) {
  auto *self = static_cast<MainPanel *>(lv_event_get_user_data(e));
  auto *buttons = lv_event_get_target_obj(e);
  for (uint32_t i = 0; i < reinterpret_cast<lv_buttonmatrix_t *>(buttons)->btn_cnt; i++) {
    if (!lv_buttonmatrix_has_button_ctrl(buttons, i, LV_BUTTONMATRIX_CTRL_HIDDEN)) {
      self->draw_tab_icon(lv_event_get_layer(e), buttons, i);
    }
  }
}

void MainPanel::draw_tab_icon(lv_layer_t *ctx, lv_obj_t *buttons, uint32_t index) {
  const auto *icon = tab_icon(index);
  if (icon == NULL) {
    return;
  }
  const bool selected = Tabs::selected(tabview) == index;
  const lv_area_t slot = button_area(buttons, index);
  if (print_percent >= 0 && lv_obj_get_index(print_tab) == static_cast<int32_t>(index)) {
    draw_print_ring(ctx, slot, selected);
    return;
  }
  // Ask the decoder so this also works with encoded image sources.
  lv_image_header_t header;
  if (lv_image_decoder_get_info(icon, &header) != LV_RESULT_OK || header.w == 0 || header.h == 0) {
    return;
  }
  const int icon_px = lv_obj_get_content_width(emergency_btn.get_container());
  const int size = std::max<int>(1, std::min<int>({icon_px, lv_area_get_width(&slot) - 2 * gap(),
                                                   lv_area_get_height(&slot)}));
  const int zoom = size * LV_SCALE_NONE / std::max<int>(header.w, header.h);
  const int width = header.w * zoom / LV_SCALE_NONE;
  const int height = header.h * zoom / LV_SCALE_NONE;
  lv_area_t area;
  area.x1 = slot.x1 + (lv_area_get_width(&slot) - width) / 2;
  area.y1 = slot.y1 + (lv_area_get_height(&slot) - height) / 2;
  area.x2 = area.x1 + header.w - 1;
  area.y2 = area.y1 + header.h - 1;

  lv_draw_image_dsc_t image;
  lv_draw_image_dsc_init(&image);
  image.src = icon;
  image.scale_x = image.scale_y = zoom;
  image.pivot = {0, 0};
  image.recolor_opa = LV_OPA_COVER;
  image.recolor = lv_buttonmatrix_has_button_ctrl(buttons, index, LV_BUTTONMATRIX_CTRL_DISABLED) ? col(DISABLED)
                  : selected ? col(ON_PRIMARY) : col(TEXT);
  lv_draw_image(ctx, &image, &area);
}

void MainPanel::_tabview_event_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) {
      return;
    }

    auto *self = static_cast<MainPanel*>(lv_event_get_user_data(e));
    // Navigation button events bubble up with the button matrix as their
    // target. Read the tabview receiving the event, and ignore page controls.
    lv_obj_t *tv = lv_event_get_current_target_obj(e);
    auto *target = lv_event_get_target_obj(e);
    if (target != tv && target != Tabs::buttons(tv)) {
      return;
    }

    const uint16_t idx = Tabs::selected(tv);

    // Button-matrix events also arrive when Home is already selected, so it
    // returns from a home action panel as well as switching from another tab.
    lv_obj_set_hidden(self->console_page, true);
    lv_obj_set_hidden(self->macros_page, true);
    hide_popout(self->sidebar_editor);
    lv_obj_set_hidden(self->move_page, true);
    self->close_graph();
    self->home.edit(false);
    self->preheat.close();
    self->homing_panel.close_position();
    self->extruder_panel.background();
    self->fan_panel.background();
    self->led_panel.background();
    self->print_status_panel.background();
    self->print_status_panel.get_finetune_panel().background();
    self->numpad.background();

    if (idx == lv_obj_get_index(self->main_tab)) {
        self->new_greeting();
        self->update_clock();
    }
    if (idx == lv_obj_get_index(self->print_tab)) {
        self->setting_panel.background();
        if (self->klipper_ready && PrintPanel::printer_busy()) {
            self->print_panel.background();
            self->print_status_panel.foreground();
            return;
        }
        if (!self->klipper_ready) {
            self->update_print_tab();
            return;
        }
        self->print_panel.foreground();
        return;
    }
    self->print_panel.background();
    if (idx != lv_obj_get_index(self->setting_tab)) {
        self->setting_panel.background();
    }
    if (self->filament_tab != NULL && idx == lv_obj_get_index(self->filament_tab) &&
        !self->filament_is_mmu && self->spoolman_available) {
        self->spoolman_panel->foreground();
    } else if (idx == lv_obj_get_index(self->setting_tab)) {
        self->setting_panel.foreground();
    }
}

void MainPanel::create_panel() {
  lv_obj_t *tv_content = Tabs::pages(tabview);
  lv_obj_set_scrollable(tv_content, false);
  
  lv_obj_t * tab_btns = Tabs::buttons(tabview);
  lv_obj_set_style_bg_color(tab_btns, col(SURFACE), 0);
  lv_obj_set_style_bg_opa(tab_btns, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(tab_btns, 0, 0);
  lv_obj_set_style_pad_all(tab_btns, 0, 0);
  emergency_btn.use_plain();
  emergency_btn.hide_label();
  auto *stop = emergency_btn.get_container();
  lv_obj_set_floating(stop, true);
  emergency_btn.tint(lv_color_mix(col(DANGER), col(BG), LV_OPA_60));
  // The page that is open sits on an accent tile the size of its touch target.
  lv_obj_set_style_radius(tab_btns, radius_md(), LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(tab_btns, LV_OPA_TRANSP, LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(tab_btns, LV_OPA_COVER, LV_STATE_CHECKED | LV_PART_ITEMS);
  paint(tab_btns, theme_primary(), LV_STATE_CHECKED | LV_PART_ITEMS);
  lv_obj_set_style_outline_width(tab_btns, 0, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
  lv_obj_set_style_border_side(tab_btns, LV_BORDER_SIDE_NONE, LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_add_event_cb(tab_btns, &MainPanel::_draw_tab_icons, LV_EVENT_DRAW_MAIN_END, this);

  layout_navigation();

  // The page is the theme's background everywhere: the screen, the tabview and
  // each tab. Left alone they paint LVGL's own dark card grey, which only
  // happened to match the stock background_colour.
  lv_obj_set_style_bg_color(lv_screen_active(), col(BG), 0);
  lv_obj_set_style_bg_color(tabview, col(BG), 0);
  lv_obj_set_style_bg_opa(tabview, LV_OPA_COVER, 0);
  for (lv_obj_t *tab : {main_tab, print_tab, control_tab, setting_tab, filament_tab}) {
    if (tab == NULL) {
      continue;
    }
    lv_obj_add_style(tab, &styles().screen, 0);
    Background::add_page(tab);
    // the tab is only a page behind a panel that pads itself; without this
    // the screen style's gap would double up with the panel's own
    lv_obj_set_style_pad_all(tab, 0, 0);
  }

  update_filament_tab();

  // These panels keep their existing foreground/background lifecycle, but
  // occupy only the page to the right of the shared navigation strip.
  console_back_btn.use_header("Console");
  style_subpage(console_page, console_body);
  lv_obj_set_style_pad_all(console_body, 0, 0);
  macros_back_btn.use_header("Macros");
  style_subpage(macros_page, macros_body);
  lv_obj_set_style_pad_all(macros_body, 0, 0);
  lv_obj_set_hidden(macros_page, true);
  move_back_btn.use_header("Move");
  style_subpage(move_page, move_body);
  graph_back_btn.use_header("Temperatures");
  style_subpage(graph_page, graph_body);
  lv_obj_set_hidden(graph_page, true);
  lv_obj_set_hidden(move_page, true);
  lv_obj_set_hidden(console_page, true);
  for (auto *panel : {extruder_panel.get_container(), fan_panel.get_container(), led_panel.get_container(),
                      print_status_panel.get_container(),
                      print_status_panel.get_finetune_panel().get_container(), console_page, macros_page, move_page,
                      graph_page}) {
    clear_of_navigation(panel, nav_px());
  }
  homing_panel.set_navigation(nav_px());

  create_main(main_tab);
  create_control();
  order_tabs();
  if (setting_panel.reopen()) {
    Tabs::select(tabview, lv_obj_get_index(setting_tab));
    lv_obj_send_event(tabview, LV_EVENT_VALUE_CHANGED, NULL);
  }
}

void MainPanel::layout_navigation() {
  auto *tab_btns = Tabs::buttons(tabview);
  auto *stop = emergency_btn.get_container();
  // Give tabs and Stop the same square target, limited by the room available on
  // compact screens. Distribute any spare room between and around them. Stop has
  // a place of its own after the tabs, or over the one that is its place.
  const bool across = tall();
  const int count = lv_obj_get_child_count(Tabs::pages(tabview)) + (stop_tab == nullptr ? 1 : 0);
  const int available = across ? lv_display_get_horizontal_resolution(NULL) : lv_display_get_vertical_resolution(NULL);
  // the page shows round every tile
  const int inset = std::max(2, gap() / 2);
  const int thick = nav_px() - 2 * inset;
  const int length = std::max(1, std::min(thick, available / count - inset));
  const int icon_px = std::max(1, std::min({nav_icon_px(), thick - 2 * gap(), length - 2 * gap()}));
  const int spare = std::max(0, available - count * length);
  const int between = spare / (count + 1);
  const int remainder = spare - between * (count + 1);
  const int before = between + remainder / 2;
  const int after = between + remainder - remainder / 2;
  const int end = stop_tab == nullptr ? length + between + after : after;
  lv_obj_set_style_pad_gap(tab_btns, between, 0);
  if (across) {
    lv_obj_set_style_pad_left(tab_btns, before, 0);
    lv_obj_set_style_pad_right(tab_btns, end, 0);
    lv_obj_set_style_pad_ver(tab_btns, inset, 0);
  } else {
    lv_obj_set_style_pad_top(tab_btns, before, 0);
    lv_obj_set_style_pad_bottom(tab_btns, end, 0);
    lv_obj_set_style_pad_hor(tab_btns, inset, 0);
  }
  const int wide = across ? length : thick;
  lv_obj_set_style_pad_left(stop, (wide - icon_px) / 2, 0);
  lv_obj_set_style_pad_right(stop, wide - icon_px - (wide - icon_px) / 2, 0);
  lv_obj_set_size(stop, wide, across ? thick : length);
  if (stop_tab == nullptr) {
    if (across) {
      lv_obj_align(stop, LV_ALIGN_BOTTOM_RIGHT, -after, -inset);
    } else {
      lv_obj_align(stop, LV_ALIGN_BOTTOM_LEFT, inset, -after);
    }
    return;
  }
  const int place = before + static_cast<int>(lv_obj_get_index(stop_tab)) * (length + between);
  if (across) {
    lv_obj_align(stop, LV_ALIGN_BOTTOM_LEFT, place, -inset);
  } else {
    lv_obj_align(stop, LV_ALIGN_TOP_LEFT, inset, place);
  }
}

void MainPanel::handle_homing_cb(lv_event_t *event) {
  if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
    LOG_TRACE("clicked homing");
    open_move();
  }
}

void MainPanel::handle_extrude_cb(lv_event_t *event) {
  if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
    LOG_TRACE("clicked extruder");
    extruder_panel.foreground();
  }
}

void MainPanel::handle_fanpanel_cb(lv_event_t *event) {
  if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
    LOG_TRACE("clicked fan panel");
    fan_panel.foreground();
  }
}

// A tap switches the lights; holding opens the page with their brightness.
void MainPanel::handle_ledpanel_cb(lv_event_t *event) {
  if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
    led_panel.toggle();
    update_led();
  }
}

bool MainPanel::open_led_page() {
  if (!led_panel.has_page()) {
    return false;
  }
  lv_indev_wait_release(lv_indev_active());  // or letting go would also switch them
  led_panel.foreground();
  return true;
}

void MainPanel::handle_emergency_cb(lv_event_t *event) {
  if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
    LOG_TRACE("clicked emergency");
    ws.send_jsonrpc("printer.emergency_stop");
  }
}

void MainPanel::create_main(lv_obj_t * parent) {
  lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_flow(main_cont, LV_FLEX_FLOW_COLUMN);

  // the printer's state | which page | its address and the time
  lv_obj_set_width(status_bar, LV_PCT(100));
  lv_obj_set_clickable(status_bar, true);
  lv_obj_add_event_cb(status_bar, [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->home.edit(true);
  }, LV_EVENT_LONG_PRESSED, this);
  paint(done_btn, theme_primary());
  paint(delete_page_btn, col(DANGER));
  for (auto *button : {done_btn, delete_page_btn}) {
    lv_obj_set_size(button, scale_w(96), LV_PCT(100));
  }
  lv_obj_align(delete_page_btn, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_align(done_btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_style_text_font(state_label, scale_font(14), 0);
  lv_obj_set_width(state_label, tall() ? LV_PCT(42) : LV_PCT(41));  // up to the page dots
  lv_label_set_recolor(state_label, true);
  fit_text(state_label);
  lv_obj_align(state_label, LV_ALIGN_LEFT_MID, gap() / 2, 0);
  lv_obj_set_style_text_color(network_label, col(TEXT_DIM), 0);
  lv_label_set_text(network_label, "");
  lv_obj_align(network_label, LV_ALIGN_RIGHT_MID, -gap() / 2 - bell_room(), 0);
  lv_obj_set_size(bell, scale_r(36), LV_PCT(100));
  lv_obj_set_style_text_font(bell, scale_font(16), 0);
  lv_obj_align(bell, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_ext_click_area(bell, gap());
  lv_obj_add_event_cb(bell, [](lv_event_t *) {
    if (EasterEggs::start("bell")) {
      lv_indev_wait_release(lv_indev_active());  // that was no tap
    }
  }, LV_EVENT_LONG_PRESSED, nullptr);
  lv_obj_set_clickable(bell_dot, false);
  lv_obj_set_ignore_layout(bell_dot, true);
  lv_obj_add_style(bell_dot, &styles().row, 0);
  lv_obj_set_style_radius(bell_dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(bell_dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(bell_dot, lv_color_hex(0xFF6A13), 0);
  lv_obj_set_size(bell_dot, scale_r(8), scale_r(8));
  lv_obj_align(bell_dot, LV_ALIGN_CENTER, scale_r(11), -scale_r(3));
  MessageLog::changed = [this] { lv_obj_set_hidden(bell_dot, !MessageLog::unread()); };
  MessageLog::changed();
  update_clock();
  clock_timer = lv_timer_create([](lv_timer_t *t) {
    static_cast<MainPanel *>(t->user_data)->update_clock();
  }, 5000, this);
  lv_obj_set_size(dots, LV_SIZE_CONTENT, LV_PCT(100));
  lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(dots, 0, 0);
  lv_obj_set_event_bubble(dots, true);
  for (auto *part : {status_bar, dots}) {
    lv_obj_set_ext_click_area(part, gap());  // or the dots' own would end at theirs
  }
  lv_obj_align(dots, LV_ALIGN_CENTER, 0, 0);

  lv_obj_set_parent(homing_panel.get_container(), home.shelf());
  home.page_changed = [this] { update_status_bar(); };
  home.moved = [this] { update_dots(); };
  home.edited = [this](const std::string &layout) {
    if (layout != Config::get_instance()->get<std::string>(HomePages::config_path())) {
      Config::get_instance()->set_ui(HomePages::config_key(), layout);
    }
  };

  create_home_widgets();
  create_temperatures();
  const int page_w = tall() ? 2 : 4, page_h = tall() ? 4 : 2;
  std::vector<HomeWidget> widgets = {
    {"print", "Print status", hero, tall() ? 2 : 4, 1, Icons::PRINT, 2, 1},
    {"nozzle", "Nozzle", nozzle_card->get_sensor(), 1, 1, Icons::EXTRUDER},
    {"bed", "Bed", bed_card->get_sensor(), 1, 1, Icons::BED},
    {"filament", "Filament", filament_card.get_container(), 1, 1, Icons::NAV_SPOOL},
    {"temperatures", "Temperatures", temperatures, page_w, page_h, Icons::HEATER, page_w == 2 ? 2 : 3, page_w == 2 ? 3 : 2},
    {"move", "Move", homing_panel.get_container(), page_w, page_h, Icons::MOVE, page_w == 2 ? 2 : 3, page_w == 2 ? 3 : 2}};
  for (const auto &tile : tile_widgets()) {
    widgets.push_back(tile);
  }
  home.create(std::move(widgets), Config::get_instance()->get<std::string>(HomePages::config_path(), HomePages::default_layout()));

  set_klipper_ready(klipper_ready);  // now that there are tiles to switch

  // Keep the keypad wide enough for its three columns of keys.
  lv_obj_update_layout(main_cont);
  numpad.cover_from(lv_obj_get_content_width(main_cont) / 2);
}

#ifdef HAPPY_PLUGINS
void MainPanel::tend_plugins() {
  if (plugins == nullptr) {
    static const std::string folder = Plugins::default_folder();
    if (!Plugins::any(folder)) {
      Plugins::forget_all();
      plugins_looked = true;
      return;
    }
    plugins = std::make_unique<Plugins>(ws, lv_lock, PluginHome{home.shelf(), [this](const HomeWidget &widget) { home.add(widget); },
                                                                [this](const std::string &id) { home.remove(id); },
                                                                [this](const std::string &id, lv_obj_t *tile) { control_pages.add(id, tile); },
                                                                [this](const std::string &id) { control_pages.remove(id); }}, folder);
    SelfUpdate::before_restart = &Plugins::end_all;
    plugins->set_screen(plugins_screen);
    setting_panel.show_plugins(*plugins);
  }
  plugins->tell_new = plugins_looked;
  plugins_looked = true;
  plugins->tend();
  if (plugins_tended) {
    plugins_tended();
  }
}

void MainPanel::tell_plugins_screen(const char *state) {
  if (plugins_screen == state) {
    return;
  }
  plugins_screen = state;
  if (plugins != nullptr) {
    plugins->set_screen(plugins_screen);
  }
}

void MainPanel::plugins_ready() {
  if (plugins != nullptr) {
    plugins->klipper_ready();
  }
}
#endif

// The control page's tiles again, for the home pages.
std::vector<HomeWidget> MainPanel::tile_widgets() {
  struct Tile {
    const char *id;
    const char *name;
    const lv_image_dsc_t *icon;
    lv_color_t colour;
    lv_event_cb_t cb;
  };
  const Tile tiles[] = {
    {"preheat", "Preheat", Icons::BED, heat_colour(), [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_preheat();
    }},
    {"cooldown", "Cooldown", Icons::COOLDOWN_IMG, lv_color_hex(0x3A7CA5), [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->cool_down();
    }},
    {"extruder", "Extruder", Icons::EXTRUDE_IMG, EXTRUDER_TILE, &MainPanel::_handle_extrude_cb},
    {"fans", "Fans", Icons::FAN, theme_primary(), &MainPanel::_handle_fanpanel_cb},
    {"light", "LED", Icons::LIGHT_IMG, col(WARNING), &MainPanel::_handle_ledpanel_cb},
    {"finetune", "Fine Tune", Icons::SPEED_UP_IMG, FINETUNE_TILE, [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->print_status_panel.get_finetune_panel().foreground();
    }},
    {"zoffset", "Z offset", Icons::HOME_Z, FINETUNE_TILE, [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->print_status_panel.get_finetune_panel().foreground();
    }},
    {"macros", "Macros", Icons::NAV_TOOLS, MACROS_TILE, [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_macros();
    }},
    {"console", "Console", Icons::NAV_CONSOLE, col(RAISED), [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->open_console();
    }}};
  std::vector<HomeWidget> widgets;
  for (const auto &t : tiles) {
    auto &tile = home_tiles[t.id];
    tile = std::make_unique<ButtonContainer>(home.shelf(), t.icon, t.name, t.cb, this);
    tile->use_widget(TileColours::of(t.id, t.colour));
    widgets.push_back({t.id, t.name, tile->get_container(), 1, 1, t.icon});
  }
  return widgets;
}

void MainPanel::open_preheat() {
  preheat.open(nav_px());
}

void MainPanel::cool_down() {
  ws.gcode_script(Config::get_instance()->get<std::string>("/default_macros/cooldown"));
}

// The move pad's home page, or the pad on a page of its own when the user has
// taken it off the home screen.
void MainPanel::open_move() {
  if (home.has("move")) {
    show_home();
    home.show("move");
    return;
  }
  auto *pad = homing_panel.get_container();
  lv_obj_set_parent(pad, move_body);
  leave_grid(pad);
  lv_obj_set_size(pad, LV_PCT(100), LV_PCT(100));
  lv_obj_set_hidden(move_page, false);
  lv_obj_move_to_index(move_page, -1);
}

// A printer that has not reached a time server yet is in 1970, on New Year's Day.
bool MainPanel::local_date(std::tm *date) {
  const int offset = KUtils::clock_offset();
  const std::time_t local = std::time(nullptr) + (offset == KUtils::CLOCK_OFF ? 0 : offset * 60);
  return gmtime_r(&local, date) != nullptr && date->tm_year >= 2024 - 1900;
}

// Another line each time Home is opened.
void MainPanel::new_greeting() {
  std::tm date{};
  const bool known = local_date(&date);
  const char *holiday = known ? KUtils::holiday_greeting(date.tm_year + 1900, date.tm_mon + 1, date.tm_mday) : nullptr;
  if (holiday != nullptr) {
    lv_label_set_text(greeting, holiday);
  } else if (known && date.tm_hour < 5 &&
             KUtils::clock_offset() != KUtils::CLOCK_OFF && date.tm_min % 2 == 0) {
    lv_label_set_text(greeting, "Still up? Me too.");
  } else {
    next_greeting();
  }
}

// It has more to say when tapped, and in the end has had enough.
void MainPanel::poke_greeting() {
  greeting_pokes = lv_tick_elaps(greeting_poked) < 1000 ? greeting_pokes + 1 : 1;
  greeting_poked = lv_tick_get();
  std::tm date{};
  if (greeting_pokes % 10 == 0) {
    lv_label_set_text(greeting, "Hey, that tickles!");
    giggle();
  } else if (greeting_pokes == 3 && local_date(&date) &&
             KUtils::holiday_greeting(date.tm_year + 1900, date.tm_mon + 1, date.tm_mday) != nullptr) {
    EasterEggs::start("confetti");
    new_greeting();
  } else {
    next_greeting();
  }
}

// The whole page shakes, less and less.
void MainPanel::giggle() {
  lv_anim_t shake;
  lv_anim_init(&shake);
  lv_anim_set_var(&shake, home.get_container());
  lv_anim_set_values(&shake, 0, 1000);
  lv_anim_set_duration(&shake, 1000);
  lv_anim_set_exec_cb(&shake, [](void *obj, int32_t v) {
    const float left = (1000 - v) / 1000.0f;
    lv_obj_set_style_translate_x(static_cast<lv_obj_t *>(obj),
                                 static_cast<int32_t>(scale_r(8) * left * std::sin(v * 0.05f)), 0);
  });
  lv_anim_start(&shake);
}

// In two lines, at the space nearest its middle, when even the smallest font is too
// wide for one.
static void break_text(lv_obj_t *label, int32_t width) {
  std::string text = lv_label_get_text(label);
  std::replace(text.begin(), text.end(), '\n', ' ');
  lv_point_t size;
  lv_text_get_size(&size, text.c_str(), fit_font(text.c_str(), lv_obj_get_style_text_font(label, LV_PART_MAIN), width),
                   0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  if (size.x > width) {
    const size_t middle = text.size() / 2, before = text.rfind(' ', middle), after = text.find(' ', middle);
    const size_t at = before == std::string::npos ? after
                    : after == std::string::npos || middle - before < after - middle ? before : after;
    if (at != std::string::npos) {
      text[at] = '\n';
    }
  }
  if (text != lv_label_get_text(label)) {
    (lv_label_set_text)(label, text.c_str());  // translated already
  }
}

// The buttons are beside the picture. Where that leaves too little room for their
// texts they are below it, and only the file's name is beside it.
void MainPanel::fit_idle_card() {
  auto *words = lv_obj_get_parent(greeting), *card = lv_obj_get_parent(words);
  const int across = lv_obj_get_content_width(card), space = lv_obj_get_style_pad_column(card, LV_PART_MAIN);
  if (across <= 0) {
    return;  // not laid out yet
  }
  const bool picture = !lv_obj_is_hidden(preview_box);
  const bool below = !tall() && picture && across * 68 / 100 - space < scale_w(160);
  const int share = below ? 25 : 32;
  const int beside = picture ? across - across * share / 100 - space : across;
  const int height = lv_obj_get_content_height(card) - (below ? touch_h() + space : 0);
  lv_obj_set_size(preview_box, LV_PCT(share), height);
  lv_obj_set_height(words, height);
  lv_obj_set_width(idle_buttons, below ? across : beside);
  const int both = lv_obj_is_hidden(again_btn) ? 1 : 2;
  const int each = std::min(scale_w(150), ((below ? across : beside) -
                            (both - 1) * lv_obj_get_style_pad_column(idle_buttons, LV_PART_MAIN)) / both);
  for (int i = 0; i < both; i++) {
    break_text(lv_obj_get_child(lv_obj_get_child(idle_buttons, i), 0), each - gap());
  }
  if (tall()) {
    return;  // the hint is under the button at the right there
  }
  show_if(greeting, !below);
  show_if(greeting_hint, !below);
  show_if(last_name, below);
  const int corner = last_print.empty() ? scale_r(42) + gap() : scale_r(30);
  const int clear = std::min(beside * 85 / 100, beside - corner - gap());
  for (auto *label : {greeting, greeting_hint, last_name}) {
    lv_obj_set_width(label, clear);
  }
  const int line = lv_font_get_line_height(lv_obj_get_style_text_font(last_name, LV_PART_MAIN));
  lv_obj_set_height(last_name, std::max(1, height / line) * line);  // whole lines
}

void MainPanel::next_greeting() {
  static constexpr const char *LINES[] = {
    "Ready to print", "Ready for your command!", "What are we making today?", "Let's make something!",
    "Time for another Benchy?", "Bored. Print something!", "Your next idea goes here"};
  constexpr size_t count = sizeof(LINES) / sizeof(LINES[0]);
  // the millisecond of a tap is random enough; never the one just shown
  greeting_line = (greeting_line + 1 + (lv_tick_get() + std::time(nullptr)) % (count - 1)) % count;
  lv_label_set_text(greeting, LINES[greeting_line]);
}

static std::string print_name(const std::string &path) {
  const std::string name = path.substr(path.find_last_of('/') + 1);
  return name.substr(0, name.rfind(".gcode"));
}

void MainPanel::load_last_print() {
  if (PrintPanel::printer_busy()) {
    return;  // its card is not shown, and the next last print is this one
  }
  ws.send_jsonrpc("server.history.list", {{"limit", 1}, {"order", "desc"}}, [this](json &d) {
    const json job = d.value("/result/jobs/0"_json_pointer, json::object());
    const bool there = job.value("exists", false);
    json metadata = {{"result", job.value("metadata", json::object())}};
    // not under the lock: from another printer it has to be fetched
    const std::string preview = there ? KUtils::get_thumbnail(job.value("filename", ""), metadata, scale_w(120)).first : "";
    std::lock_guard<std::mutex> lock(lv_lock);
    // in words: the config would take an id of digits for a number
    last_job = "job " + job.value("job_id", "");
    const bool cleared = last_job == Config::get_instance()->get<std::string>("/ui/cleared_print", "");
    last_print = there && !cleared ? job.value("filename", "") : "";
    last_preview = last_print.empty() ? "" : preview;
    show_last_print();
  });
}

void MainPanel::show_last_print() {
  lv_obj_remove_state(again_btn, LV_STATE_DISABLED);
  show_if(again_btn, !last_print.empty());
  show_if(forget_btn, !last_print.empty());
  show_if(print_icon, last_print.empty());
  auto *preview = lv_obj_get_child(preview_box, 0);
  const std::string picture = last_print.empty() ? "" : last_preview;
  Preview::forget(Preview::path(preview));  // sliced again under the same name, or no longer needed
  lv_image_set_src(preview, nullptr);
  show_if(preview_box, !picture.empty());
  if (!picture.empty()) {
    lv_obj_update_layout(preview_box);
    Preview::show(preview, picture, lv_obj_get_width(preview_box), lv_obj_get_height(preview_box));
  }
  if (last_print.empty()) {
    lv_label_set_text(greeting_hint, "Pick a file from the printer");
  } else {
    lv_label_set_text(greeting_hint, fmt::format(I18n::tr("Last print: {}"), print_name(last_print)).c_str());
  }
  (lv_label_set_text)(last_name, print_name(last_print).c_str());
  fit_idle_card();
}

// Never at once: the tool map asks first, or a question where there is none.
void MainPanel::print_again() {
  lv_obj_add_state(again_btn, LV_STATE_DISABLED);  // until there is an answer
  ask_print_again(last_print);
}

void MainPanel::ask_print_again(const std::string &file) {
  again_file = file;
  ws.send_jsonrpc("server.files.metadata", {{"filename", file}}, [this, file](json &d) {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (d.contains("error")) {
      if (file == last_print) {
        last_print.clear();
      }
      show_last_print();
      create_simple_dialog(lv_layer_top(), "Print again", "This file is no longer on the printer", true, true);
      return;
    }
    show_last_print();
    const std::string name = print_name(file);
    if (mmu_panel != NULL && mmu_panel->open_tool_map(d, name, [this] { start_again(); })) {
      return;
    }
    static const char *buttons[] = {"Cancel", "Print", ""};
    SimpleDialogOptions options;
    options.buttons = buttons;
    options.user_data = this;
    options.result_cb = [](lv_obj_t *, uint32_t button, void *self) {
      if (button == 1) {
        static_cast<MainPanel *>(self)->start_again();
      }
    };
    create_configurable_dialog(lv_layer_top(), "Print again",
                               fmt::format("{}\n\n{}", name, I18n::tr("Is the bed clear?")).c_str(), options);
  });
}

void MainPanel::start_again() {
  if (klipper_ready && !PrintPanel::printer_busy()) {
    history.close();
    ws.send_jsonrpc("printer.print.start", {{"filename", again_file}});
  }
}

void MainPanel::create_home_widgets() {
  lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_ROW);

  // the print, or the way to start one
  lv_obj_set_parent(print_status_panel.get_mini_status(), hero);
  auto *card = lv_obj_create(hero);
  lv_obj_add_style(card, &styles().row_card, 0);
  lv_obj_set_size(card, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_pad_all(card, 2 * gap(), 0);
  lv_obj_set_style_pad_column(card, 2 * gap(), 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
  lv_obj_set_scrollable(card, false);
  preview_box = create_preview_box(card);
  auto *ready = create_row(card);
  lv_obj_set_size(ready, 0, LV_PCT(100));
  lv_obj_set_flex_grow(ready, 1);
  lv_obj_set_layout(ready, 0);  // its parts have places of their own
  greeting = lv_label_create(ready);
  lv_obj_set_width(greeting, LV_PCT(85));
  lv_obj_set_style_text_font(greeting, scale_font(18), 0);
  fit_text(greeting);
  lv_obj_align(greeting, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_clickable(greeting, true);
  lv_obj_add_event_cb(greeting, [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->poke_greeting();
  }, LV_EVENT_CLICKED, this);
  new_greeting();
  greeting_hint = lv_label_create(ready);
  lv_obj_set_width(greeting_hint, LV_PCT(85));
  fit_text(greeting_hint);
  lv_obj_add_style(greeting_hint, &styles().dim_label, 0);
  lv_obj_align(greeting_hint, LV_ALIGN_TOP_LEFT, 0, scale_r(26));
  if (tall()) {
    // the card is lower there, on some screens too low for it
    lv_obj_set_width(greeting_hint, LV_PCT(100));  // under the button at the right
    lv_obj_add_event_cb(ready, [](lv_event_t *e) {
      auto *hint = static_cast<lv_obj_t *>(lv_event_get_user_data(e));
      const int room = lv_obj_get_content_height(lv_event_get_target_obj(e)) - touch_h();
      show_if(hint, room >= scale_r(26) + lv_font_get_line_height(scale_font(14)));
    }, LV_EVENT_SIZE_CHANGED, greeting_hint);
  }
  last_name = lv_label_create(ready);
  lv_label_set_long_mode(last_name, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_hidden(last_name, true);
  auto *buttons = idle_buttons = create_row(card);
  lv_obj_set_ignore_layout(buttons, true);
  lv_obj_set_height(buttons, touch_h());
  lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
  lv_obj_align(buttons, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  auto *start = create_text_btn(buttons, "Choose a file", [](lv_event_t *e) {
    auto *self = static_cast<MainPanel *>(lv_event_get_user_data(e));
    Tabs::select(self->tabview, lv_obj_get_index(self->print_tab));
    lv_obj_send_event(self->tabview, LV_EVENT_VALUE_CHANGED, NULL);
  }, this);
  paint(start, theme_primary());
  again_btn = create_text_btn(buttons, "Print again", [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->print_again();
  }, this);
  for (auto *button : {start, again_btn}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
    lv_obj_set_style_max_width(button, scale_w(150), 0);
    lv_obj_set_style_text_align(button, LV_TEXT_ALIGN_CENTER, 0);
  }
  forget_btn = create_text_btn(ready, LV_SYMBOL_CLOSE, [](lv_event_t *e) {
    auto *self = static_cast<MainPanel *>(lv_event_get_user_data(e));
    Config::get_instance()->set_ui("cleared_print", self->last_job);
    self->last_print.clear();
    self->show_last_print();
  }, this);
  // tall: the buttons are right below it
  lv_obj_set_size(forget_btn, scale_r(tall() ? 24 : 30), scale_r(tall() ? 24 : 30));
  lv_obj_set_ext_click_area(forget_btn, tall() ? gap() / 3 : 2 * gap());
  lv_obj_align(forget_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
  auto *picture = print_icon = lv_image_create(ready);
  lv_image_set_src(picture, Icons::PRINT);
  lv_obj_set_style_image_recolor_opa(picture, LV_OPA_COVER, 0);
  lv_obj_set_style_image_recolor(picture, col(RAISED), 0);
  fit_img(picture, scale_r(tall() ? 24 : 42), scale_r(tall() ? 24 : 42));
  lv_obj_align(picture, LV_ALIGN_TOP_RIGHT, -gap(), 0);  // clear of the buttons
  for (auto *box : {card, ready}) {  // resized on the home screen, or the picture went or came
    lv_obj_add_event_cb(box, [](lv_event_t *e) {
      static_cast<MainPanel *>(lv_event_get_user_data(e))->fit_idle_card();
    }, LV_EVENT_SIZE_CHANGED, this);
  }
  print_status_panel.set_idle_card(card);
  show_last_print();

  for (auto *card : {nozzle_card.get(), bed_card.get()}) {
    card->card(true);
    lv_obj_set_style_pad_all(card->get_sensor(), 2 * gap(), 0);
    // tall: the name at the top like the filament card's, the reading below
    lv_obj_set_flex_align(card->get_sensor(), LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
  }
  lv_obj_set_style_pad_all(filament_card.get_container(), 2 * gap(), 0);
}

void MainPanel::create_control() {
  lv_obj_set_style_pad_all(control_tab, gap(), 0);
  lv_obj_set_scrollable(control_tab, false);
  const int across = control_pages.across();
  // the light is last: a printer without one leaves no hole
  tile_colours.tiles = {
    {"move", "Move", Icons::MOVE, lv_color_hex(0x4E9A47)},
    {"extruder", "Extruder", Icons::EXTRUDE_IMG, EXTRUDER_TILE},
    {"preheat", "Preheat", Icons::BED, heat_colour()},
    {"fans", "Fans", Icons::FAN, theme_primary()},
    {"finetune", "Fine Tune", Icons::SPEED_UP_IMG, FINETUNE_TILE},
    {"macros", "Macros", Icons::NAV_TOOLS, MACROS_TILE},
    {"console", "Console", Icons::NAV_CONSOLE, col(RAISED)},
    {"light", "LED", Icons::LIGHT_IMG, col(WARNING)}};  // while it is on
  tile_colours.changed = [this](const TileColours::Tile &tile) { paint_tile(tile); };
  int i = 0;
  for (const auto &tile : tile_colours.tiles) {
    ButtonContainer *button = control_tile(tile.id);
    button->use_widget(TileColours::of(tile.id, tile.usual));
    lv_obj_set_grid_cell(button->get_container(), LV_GRID_ALIGN_STRETCH, i % across, 1,
                         LV_GRID_ALIGN_STRETCH, i / across, 1);
    i++;
    if (button == &led_btn) {
      continue;  // that opens its page
    }
    lv_obj_add_event_cb(button->get_container(), [](lv_event_t *e) {
      auto *self = static_cast<MainPanel *>(lv_event_get_user_data(e));
      lv_indev_wait_release(lv_indev_active());  // or letting go would also open it
      for (const auto &tile : self->tile_colours.tiles) {
        if (self->control_tile(tile.id)->get_container() == lv_event_get_current_target_obj(e)) {
          self->tile_colours.open(tile.id);
          break;
        }
      }
    }, LV_EVENT_LONG_PRESSED, this);
  }
}

ButtonContainer *MainPanel::control_tile(const std::string &id) {
  const std::pair<const char *, ButtonContainer *> buttons[] = {
    {"move", &homing_btn}, {"extruder", &extrude_btn}, {"preheat", &preheat_btn}, {"fans", &action_btn},
    {"finetune", &finetune_btn}, {"macros", &macros_btn}, {"console", &console_btn}, {"light", &led_btn}};
  for (const auto &button : buttons) {
    if (id == button.first) {
      return button.second;
    }
  }
  return nullptr;
}

// here and on the home pages
void MainPanel::paint_tile(const TileColours::Tile &tile) {
  if (std::string(tile.id) == "light") {
    led_value.clear();  // it has its colour only while it is on
    update_led();
    return;
  }
  const lv_color_t colour = TileColours::of(tile.id, tile.usual);
  control_tile(tile.id)->tint(colour);
  const auto at_home = home_tiles.find(tile.id);
  if (at_home != home_tiles.end()) {
    at_home->second->tint(colour);
  }
}

void MainPanel::create_temperatures() {
  lv_obj_set_flex_flow(temperatures, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scrollable(temp_cont, false);
  lv_obj_add_style(temp_cont, &styles().row, 0);

  lv_obj_set_flex_flow(temp_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(temp_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  // the page's height is shared between the heaters and the row below them
  for (auto *part : {temp_cont, lower_row}) {
    lv_obj_set_size(part, LV_PCT(100), 0);
    lv_obj_set_flex_grow(part, 1);
  }

  lv_obj_set_flex_flow(lower_row, LV_FLEX_FLOW_ROW);
  lv_obj_set_size(heat_actions, scale_w(84), LV_PCT(100));
  lv_obj_set_flex_flow(heat_actions, LV_FLEX_FLOW_COLUMN);
  lv_obj_move_to_index(heat_actions, -1);  // right of the graph
  for (ButtonContainer *b : {&temp_preheat_btn, &cooldown_btn}) {
    b->use_plain();
    lv_obj_set_size(b->get_container(), LV_PCT(100), 0);
    lv_obj_set_flex_grow(b->get_container(), 1);
  }

  // The box carries the panel look and a left gutter with the values; the view
  // and the graph in it are transparent.
  lv_obj_add_style(temp_chart_box, &styles().panel, 0);
  lv_obj_set_scrollable(temp_chart_box, false);
  lv_obj_set_size(temp_chart_box, 0, LV_PCT(100));
  lv_obj_set_flex_grow(temp_chart_box, 1);
  // room for the values, see draw_chart_values
  const int32_t tick_gutter = scale_w(30);
  lv_obj_set_style_pad_left(temp_chart_box, tick_gutter, 0);
  lv_obj_set_style_pad_right(temp_chart_box, gap(), 0);
  // the values centre on the top and bottom lines, so leave half a line of
  // room above and below the plot for them
  lv_obj_set_style_pad_ver(temp_chart_box, gap() + scale_font(12)->line_height / 2, 0);

  lv_obj_set_size(temp_chart_view, LV_PCT(100), LV_PCT(100));
  // the history scrolls under a finger, but a bar over the trace only clutters
  lv_obj_set_scrollable(temp_chart_view, true);
  lv_obj_set_scroll_dir(temp_chart_view, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(temp_chart_view, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_style(temp_chart, &styles().row, 0);
  lv_obj_set_height(temp_chart, LV_PCT(100));
  // lv_chart skips the top and bottom guides when it thinks it has a border
  // there (it checks the side, not the width), so the 0 line went undrawn
  lv_obj_set_style_border_side(temp_chart, LV_BORDER_SIDE_NONE, 0);
  lv_obj_set_style_size(temp_chart, 0, 0, LV_PART_INDICATOR);
  // hairline guides in the raised grey (the stock border grey, but a theme
  // that hides its borders keeps its graph lines); a 2px trace on top
  lv_obj_set_style_line_width(temp_chart, 1, LV_PART_MAIN);
  lv_obj_set_style_line_color(temp_chart, col(RAISED), LV_PART_MAIN);
  lv_obj_set_style_line_width(temp_chart, 2, LV_PART_ITEMS);

  lv_chart_set_axis_range(temp_chart, LV_CHART_AXIS_PRIMARY_Y, 0, chart_top);
  // one guide per value
  lv_chart_set_div_line_count(temp_chart, CHART_VALUES, 0);
  lv_obj_add_event_cb(temp_chart_box, [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->draw_chart_values(lv_event_get_layer(e));
  }, LV_EVENT_DRAW_MAIN_END, this);
  lv_chart_set_point_count(temp_chart, CHART_POINTS);
  chart_span = HOME_SPAN;
  // the newest at the right, which there is only once it has a size
  lv_obj_add_event_cb(temp_chart_view, [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->fit_chart_span();
  }, LV_EVENT_SIZE_CHANGED, this);
  lv_obj_add_event_cb(temp_chart, [](lv_event_t *e) {
    static_cast<MainPanel *>(lv_event_get_user_data(e))->open_graph();
  }, LV_EVENT_CLICKED, this);

  // the graph's own page: the chart joins it when it is opened
  static int32_t cols[] = {LV_GRID_FR(1), LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  static int32_t rows[] = {LV_GRID_FR(1), LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  static int32_t tall_rows[] = {LV_GRID_FR(3), LV_GRID_CONTENT, LV_GRID_FR(2), LV_GRID_TEMPLATE_LAST};
  lv_obj_set_grid_dsc_array(graph_body, cols, tall() ? tall_rows : rows);
  if (tall()) {
    lv_obj_set_flex_flow(graph_legend, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_grid_cell(graph_legend, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 2, 1);
  } else {
    lv_obj_set_width(graph_legend, scale_w(134));
    lv_obj_set_flex_flow(graph_legend, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_grid_cell(graph_legend, LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_STRETCH, 0, 2);
  }
  manage_scroll(graph_legend);
  lv_obj_set_height(graph_spans, scale_r(34));
  lv_obj_set_flex_flow(graph_spans, LV_FLEX_FLOW_ROW);
  lv_obj_set_grid_cell(graph_spans, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_START, 1, 1);
  for (const auto &span : GRAPH_SPANS) {
    auto *button = create_text_btn(graph_spans, span.text, [](lv_event_t *e) {
      const auto points = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      static_cast<MainPanel *>(lv_event_get_user_data(e))->set_graph_span(static_cast<uint16_t>(points));
    }, this);
    lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<uintptr_t>(span.points)));
    paint(button, theme_primary(), LV_STATE_CHECKED);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }
}

void MainPanel::open_graph() {
  if (!lv_obj_is_hidden(graph_page)) {
    return;  // tapped on its own page
  }
  lv_obj_set_parent(temp_chart_box, graph_body);
  lv_obj_set_grid_cell(temp_chart_box, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
  lv_obj_clean(graph_legend);
  graph_values.clear();
  for (const auto &entry : sensors) {
    lv_chart_series_t *series = entry.second->get_series();
    auto *item = lv_button_create(graph_legend);
    if (tall()) {
      lv_obj_set_size(item, LV_PCT(48), scale_r(38));
    } else {
      // together as tall as the graph, or scrolled when there are too many
      lv_obj_set_size(item, LV_PCT(100), 0);
      lv_obj_set_flex_grow(item, 1);
      lv_obj_set_style_min_height(item, scale_r(28), 0);
      lv_obj_set_style_max_height(item, scale_r(48), 0);
    }
    lv_obj_set_style_pad_hor(item, gap() + gap() / 2, 0);
    lv_obj_set_style_pad_column(item, gap(), 0);
    lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_border_width(item, scale_r(3), 0);
    lv_obj_set_style_border_side(item, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(item, series->color, 0);
    lv_obj_set_style_pad_ver(item, 0, 0);
    paint(item, col(RAISED), LV_STATE_CHECKED);
    lv_obj_set_style_opa(item, LV_OPA_40, LV_STATE_CHECKED);  // its line is hidden
    lv_obj_set_checkable(item, true);
    auto *name = lv_label_create(item);
    lv_label_set_text(name, entry.second->get_name());
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 1);
    lv_obj_add_style(name, &styles().dim_label, 0);  // a long one takes two lines, all are one size
    // the reading, and what it is heating to under it
    auto *numbers = create_row(item);
    lv_obj_set_clickable(numbers, false);
    lv_obj_set_size(numbers, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(numbers, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(numbers, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_row(numbers, 0, 0);
    auto *value = lv_label_create(numbers);
    lv_label_set_text(value, "");
    lv_obj_set_style_text_font(value, scale_font(14), 0);
    auto *target = lv_label_create(numbers);
    lv_label_set_text(target, "");
    lv_obj_add_style(target, &styles().dim_label, 0);
    lv_obj_set_style_text_font(target, scale_font(11), 0);
    graph_values[entry.first] = value;
    lv_obj_set_user_data(item, series);
    lv_obj_add_event_cb(item, [](lv_event_t *e) {
      auto *item = lv_event_get_current_target_obj(e);
      lv_chart_hide_series(static_cast<MainPanel *>(lv_event_get_user_data(e))->temp_chart,
                           static_cast<lv_chart_series_t *>(lv_obj_get_user_data(item)),
                           lv_obj_has_state(item, LV_STATE_CHECKED));
    }, LV_EVENT_VALUE_CHANGED, this);
  }
  lv_obj_set_hidden(graph_page, false);
  lv_obj_move_to_index(graph_page, -1);
  refresh_scroll(graph_legend);
  update_graph();
  set_graph_span(GRAPH_SPANS[1].points);
}

void MainPanel::close_graph() {
  if (lv_obj_is_hidden(graph_page)) {
    return;
  }
  for (const auto &entry : sensors) {
    lv_chart_hide_series(temp_chart, entry.second->get_series(), false);
  }
  lv_obj_set_hidden(graph_page, true);
  lv_obj_set_parent(temp_chart_box, lower_row);
  lv_obj_move_to_index(temp_chart_box, 0);
  leave_grid(temp_chart_box);
  lv_obj_set_size(temp_chart_box, 0, LV_PCT(100));
  lv_obj_set_flex_grow(temp_chart_box, 1);
  set_graph_span(HOME_SPAN);
}

void MainPanel::update_graph() {
  if (lv_obj_is_hidden(graph_page)) {
    return;
  }
  for (const auto &entry : graph_values) {
    const auto &sensor = sensors.at(entry.first);
    set_label_if_changed(entry.second, fmt::format("{}°", sensor->get_value()).c_str());
    auto *target = lv_obj_get_child(lv_obj_get_parent(entry.second), 1);
    const bool heating = sensor->get_target() > 0;
    if (heating) {
      set_label_if_changed(target, fmt::format("/ {}°", sensor->get_target()).c_str());
    }
    if (heating == lv_obj_is_hidden(target)) {
      show_if(target, heating);  // showing it again would draw it again
    }
  }
}

void MainPanel::set_graph_span(uint16_t points) {
  for (uint32_t i = 0; i < lv_obj_get_child_count(graph_spans); i++) {
    auto *button = lv_obj_get_child(graph_spans, i);
    if (reinterpret_cast<uintptr_t>(lv_obj_get_user_data(button)) == points) {
      lv_obj_add_state(button, LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(button, LV_STATE_CHECKED);
    }
  }
  chart_span = points;
  fit_chart_span();
}

void MainPanel::fit_chart_span() {
  lv_obj_set_width(temp_chart, lv_obj_get_content_width(temp_chart_view) * CHART_POINTS / chart_span);
  lv_obj_update_layout(temp_chart_view);
  lv_obj_scroll_to_x(temp_chart_view, LV_COORD_MAX, LV_ANIM_OFF);  // the newest at the right
}

void MainPanel::draw_chart_values(lv_layer_t *ctx) const {
  const lv_font_t *font = scale_font(12);
  const lv_area_t &plot = temp_chart_view->coords;
  const int32_t line = lv_font_get_line_height(font);
  for (int i = 0; i < CHART_VALUES; i++) {
    const int32_t top = plot.y1 + (lv_area_get_height(&plot) - 1) * i / (CHART_VALUES - 1) - line / 2;
    draw_text(ctx, {temp_chart_box->coords.x1, top, plot.x1 - scale_r(3), top + line - 1},
              std::to_string(chart_top * (CHART_VALUES - 1 - i) / (CHART_VALUES - 1)), font, col(TEXT_DIM), LV_TEXT_ALIGN_RIGHT);
  }
}

void MainPanel::create_sensors(json &temp_sensors) {
  std::lock_guard<std::mutex> lock(lv_lock);
  close_graph();  // its legend names the old ones
  sensors.clear();  // before their rows, which hold the sensors' widgets
  for (auto *row : sensor_rows) {
    lv_obj_delete(row);
  }
  sensor_rows.clear();
  // Three cards a row, or two rows of two. Two rows fit the page; more are
  // reached by scrolling.
  const size_t columns = temp_sensors.size() == 4 ? 2 : std::clamp<size_t>(temp_sensors.size(), 1, 3);
  const bool many_sensors = temp_sensors.size() > 2 * columns;
  if (many_sensors) {
    lv_obj_set_scrollable(temp_cont, true);
    lv_obj_set_scroll_dir(temp_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(temp_cont, LV_SCROLLBAR_MODE_AUTO);
  } else {
    lv_obj_set_scrollable(temp_cont, false);
  }
  const auto add_cell = [&](lv_obj_t *row) {
    auto *cell = lv_obj_create(row);
    lv_obj_add_style(cell, &styles().row, 0);
    lv_obj_set_scrollable(cell, false);
    lv_obj_set_clickable(cell, false);
    lv_obj_set_size(cell, 0, LV_PCT(100));
    lv_obj_set_flex_grow(cell, 1);
  };
  size_t index = 0;
  for (auto &sensor : temp_sensors.items()) {
    std::string key = sensor.key();
    bool controllable = sensor.value()["controllable"].template get<bool>();

    lv_color_t color_code = lv_palette_main(LV_PALETTE_ORANGE);
    if (!sensor.value()["color"].is_number()) {
      std::string color = sensor.value()["color"].template get<std::string>();
      if (color == "red") {
	      color_code = lv_palette_main(LV_PALETTE_RED);
      } else if (color == "purple") {
	      color_code = lv_palette_main(LV_PALETTE_PURPLE);
      } else if (color == "blue") {
	      color_code = lv_palette_main(LV_PALETTE_BLUE);
      }
    } else {
      color_code = lv_palette_main((lv_palette_t)sensor.value()["color"].template get<int>());
    }

    std::string display_name = sensor.value()["display_name"].template get<std::string>();

    const void* sensor_img = Icons::HEATER;
    if (key.rfind("extruder", 0) == 0) {
      sensor_img = Icons::EXTRUDER;
    } else if (key == "heater_bed") {
      sensor_img = Icons::BED;
    }

    lv_chart_series_t *temp_series =
      lv_chart_add_series(temp_chart, color_code, LV_CHART_AXIS_PRIMARY_Y);

    if (index % columns == 0) {
      auto *row = create_row(temp_cont);
      lv_obj_set_width(row, LV_PCT(100));
      lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
      if (many_sensors) {
        lv_obj_set_height(row, scale_r(48));
      } else {
        lv_obj_set_height(row, 0);
        lv_obj_set_flex_grow(row, 1);
      }
      sensor_rows.push_back(row);
    }
    auto sc = std::make_shared<SensorContainer>(ws, sensor_rows.back(), sensor_img,
			   display_name.c_str(), color_code, controllable, false, numpad, key,
        		   temp_chart, temp_series);
    sc->set_enabled(klipper_ready);
    lv_obj_set_size(sc->get_sensor(), 0, LV_PCT(100));
    lv_obj_set_flex_grow(sc->get_sensor(), 1);
    sc->card();
    sensors.insert({key, sc});
    ++index;
  }
  // The last row's cards keep the width of those above them.
  for (; index % columns != 0; ++index) {
    add_cell(sensor_rows.back());
  }

  lv_obj_scroll_to_y(temp_cont, 0, LV_ANIM_OFF);
  lv_obj_update_layout(temp_cont);
}

void MainPanel::create_fans(json &fans) {
  fan_panel.create_fans(fans);
}

void MainPanel::create_leds(json &leds) {
  std::lock_guard<std::mutex> lock(lv_lock);
  // runs again on every klipper reconnect, so a hidden button has to come back.
  // Leave the LED cell empty when absent, below Fans on the right.
  const bool has_leds = leds.is_array() && !leds.empty();
  if (has_leds) {
    led_btn.show();
  } else {
    led_btn.hide();
  }
  home.set_available("light", has_leds);
  led_panel.init(leds);
  update_led();
}

void MainPanel::set_spoolman_available(bool available) {
  if (spoolman_panel == NULL) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    spoolman_available = available;
    if (mmu_panel != NULL) {
      mmu_panel->set_spoolman_available(available);
    }
    if (available && !mmu_available && (filament_tab == NULL || !filament_is_mmu)) {
      ensure_filament_tab();
      spoolman_panel->attach(filament_tab);
      attach_dryers();
    }
    if (!available) {
      spoolman_panel->background();
      if (!filament_is_mmu && filament_tab != NULL &&
          Tabs::selected(tabview) == lv_obj_get_index(filament_tab)) {
        show_home();
      }
    }
    update_filament_tab();
  }
  if (available) {
    spoolman_panel->init();
  }
}

void MainPanel::ensure_filament_tab() {
  if (filament_tab != NULL) {
    return;
  }
  // Preserve the selected page while inserting the detected panel after Home.
  // All labels are placeholders; navigation icons follow the page indices.
  auto *pages = Tabs::pages(tabview);
  auto *active = lv_obj_get_child(pages, Tabs::selected(tabview));
  filament_tab = Tabs::add(tabview, " ");
  order_tabs();
  lv_obj_add_style(filament_tab, &styles().screen, 0);
  Background::add_page(filament_tab);
  lv_obj_set_style_pad_all(filament_tab, 0, 0);
  layout_navigation();
  Tabs::select(tabview, lv_obj_get_index(active));
  update_print_tab();
}

std::vector<std::pair<std::string, lv_obj_t *>> MainPanel::tabs() const {
  std::vector<std::pair<std::string, lv_obj_t *>> usual = {
    {"home", main_tab}, {"filament", filament_tab}, {"print", print_tab}, {"control", control_tab},
    {"settings", setting_tab}, {"stop", stop_tab}};
  std::vector<std::pair<std::string, lv_obj_t *>> ordered;
  std::istringstream names(Config::get_instance()->get<std::string>("/ui/sidebar", ""));
  std::string name;
  while (names >> name) {
    const auto it = std::find_if(usual.begin(), usual.end(), [&](const auto &tab) { return tab.first == name; });
    if (it != usual.end()) {
      ordered.push_back(*it);
      usual.erase(it);
    }
  }
  ordered.insert(ordered.end(), usual.begin(), usual.end());  // a name left out of the setting still has its button
  return ordered;
}

// Icons, pages and buttons all go by the page's index, so moving the page moves
// its button.
void MainPanel::order_tabs() {
  auto *pages = Tabs::pages(tabview);
  auto *active = lv_obj_get_child(pages, Tabs::selected(tabview));
  int index = 0;
  if (stop_tab == nullptr && tabs().back().first != "stop") {
    stop_tab = Tabs::add(tabview, " ");
  }
  for (const auto &tab : tabs()) {
    if (tab.second != NULL) {
      lv_obj_move_to_index(tab.second, index++);
    }
  }
  auto *buttons = Tabs::buttons(tabview);
  lv_buttonmatrix_clear_button_ctrl_all(buttons, static_cast<lv_buttonmatrix_ctrl_t>(LV_BUTTONMATRIX_CTRL_DISABLED | LV_BUTTONMATRIX_CTRL_HIDDEN));
  if (stop_tab != nullptr) {
    lv_buttonmatrix_set_button_ctrl(buttons, lv_obj_get_index(stop_tab), LV_BUTTONMATRIX_CTRL_HIDDEN);
  }
  Tabs::select(tabview, lv_obj_get_index(active));
  update_print_tab();
  update_filament_tab();
  layout_navigation();
  lv_obj_invalidate(buttons);
}

void MainPanel::open_sidebar_editor() {
  if (sidebar_editor == nullptr) {
    sidebar_list = create_popout(&sidebar_editor, [](lv_event_t *e) {
      if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
        hide_popout(static_cast<MainPanel *>(lv_event_get_user_data(e))->sidebar_editor);
      }
    }, this);
    lv_obj_set_flex_flow(sidebar_list, LV_FLEX_FLOW_COLUMN);
  }
  build_sidebar_editor();
  show_popout(sidebar_editor);
}

// A line per button with arrows that move it up and down.
void MainPanel::build_sidebar_editor() {
  lv_obj_clean(sidebar_list);
  const std::map<std::string, std::pair<const char *, const lv_image_dsc_t *>> shown = {
    {"home", {"Home", Icons::NAV_HOME}},
    {"filament", {"Filament", filament_is_mmu ? Icons::NAV_SPOOL : Icons::NAV_SPOOLMAN}},
    {"print", {"Print", Icons::PRINT}},
    {"control", {"Control", Icons::FINE_TUNE_IMG}},
    {"settings", {"Settings", Icons::NAV_TOOLS}},
    {"stop", {"Stop", Icons::EMERGENCY}}};
  const auto order = tabs();
  for (size_t i = 0; i < order.size(); i++) {
    if (order[i].second == NULL && order[i].first != "stop") {
      continue;
    }
    auto *row = create_row(sidebar_list);
    lv_obj_set_size(row, LV_PCT(100), scale_r(31));  // six and Done without scrolling
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 2 * gap(), 0);
    const auto &look = shown.at(order[i].first);
    auto *icon = lv_image_create(row);
    lv_image_set_src(icon, look.second);
    style_icon(icon);
    fit_img(icon, scale_r(26), scale_r(26));
    auto *name = lv_label_create(row);
    lv_label_set_text(name, look.first);
    lv_obj_set_flex_grow(name, 1);
    for (const int step : {-1, 1}) {
      auto *arrow = create_text_btn(row, step < 0 ? LV_SYMBOL_UP : LV_SYMBOL_DOWN, [](lv_event_t *e) {
        auto *self = static_cast<MainPanel *>(lv_event_get_user_data(e));
        const auto code = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
        const size_t from = code / 2;
        const int step = code % 2 ? 1 : -1;
        auto order = self->tabs();
        size_t to = from + step;
        // over the button of a page this printer does not have
        while (to < order.size() && order[to].second == NULL && order[to].first != "stop") {
          to += step;
        }
        if (to >= order.size()) {
          return;
        }
        std::swap(order[from], order[to]);
        std::string text;
        for (const auto &tab : order) {
          text += (text.empty() ? "" : " ") + tab.first;
        }
        Config::get_instance()->set_ui("sidebar", text);
        self->order_tabs();
        // from inside this button's own event
        lv_async_call([](void *p) { static_cast<MainPanel *>(p)->build_sidebar_editor(); }, self);
      }, this);
      lv_obj_set_user_data(arrow, reinterpret_cast<void *>(static_cast<intptr_t>(i * 2 + (step > 0))));
      lv_obj_set_size(arrow, scale_r(50), LV_PCT(100));
    }
  }
  auto *close = create_text_btn(sidebar_list, "Done", [](lv_event_t *e) {
    hide_popout(static_cast<MainPanel *>(lv_event_get_user_data(e))->sidebar_editor);
  }, this);
  paint(close, theme_primary());
  lv_obj_set_size(close, LV_PCT(100), scale_r(32));
}

void MainPanel::follow_printer_name() {
  // the first of these that has one; each reply starts the next question
  ws.send_jsonrpc("server.database.get_item", {{"namespace", "fluidd"}, {"key", "uiSettings.general.instanceName"}},
                  [this](json &d) {
    const auto use = [this](const json &name) {
      if (!name.is_string() || name.get_ref<const std::string &>().empty()) {
        return false;
      }
      std::lock_guard<std::mutex> lock(lv_lock);
      printer_name = name.get<std::string>();
      setting_panel.set_printer_name(printer_name);
      update_status_bar();
      return true;
    };
    if (use(d.value("/result/value"_json_pointer, json()))) {
      return;
    }
    ws.send_jsonrpc("server.database.get_item", {{"namespace", "mainsail"}, {"key", "general.printername"}},
                    [use](json &d) {
      if (!use(d.value("/result/value"_json_pointer, json()))) {
        use(State::get_instance()->get_data("/printer_info/hostname"_json_pointer));
      }
    });
  });
}

void MainPanel::update_filament_tab() {
  if (filament_tab == NULL) {
    return;
  }
  auto *buttons = Tabs::buttons(tabview);
  const auto index = lv_obj_get_index(filament_tab);
  if ((filament_is_mmu ? mmu_available : spoolman_available) || dryers.available()) {
    lv_buttonmatrix_clear_button_ctrl(buttons, index, LV_BUTTONMATRIX_CTRL_DISABLED);
  } else {
    lv_buttonmatrix_set_button_ctrl(buttons, index, LV_BUTTONMATRIX_CTRL_DISABLED);
  }
  lv_obj_invalidate(buttons);
}

void MainPanel::enable_mmu() {
  if (mmu_panel == NULL) {
    return;
  }

  LOG_DEBUG("enabling mmu panel");
  std::lock_guard<std::mutex> lock(lv_lock);
  // The first detected service owns this nav slot until the app restarts.
  if (filament_tab != NULL && !filament_is_mmu) {
    return;
  }
  ensure_filament_tab();
  filament_is_mmu = true;
  if (spoolman_panel != NULL) {
    spoolman_panel->detach();
  }
  mmu_panel->create(filament_tab);
  mmu_available = true;
  update_filament_tab();
}

// Klipper is offline or has no supported backend. Clear the previous session
// and disable its navigation slot without removing it.
void MainPanel::disable_mmu() {
  if (filament_tab == NULL || mmu_panel == NULL) {
    return;
  }

  LOG_DEBUG("disabling mmu panel");
  std::lock_guard<std::mutex> lock(lv_lock);
  const bool was_available = mmu_available;
  mmu_panel->clear();
  mmu_available = false;
  if (spoolman_panel != NULL) {
    spoolman_panel->background();
  }
  if (was_available && Tabs::selected(tabview) == lv_obj_get_index(filament_tab)) {
    show_home();
  }
  update_filament_tab();
}
