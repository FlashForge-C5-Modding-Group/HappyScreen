#include "init_panel.h"
#include "error_help.h"
#include "first_config.h"
#include "utils.h"
#include "state.h"
#include "config.h"
#include "macro_panel.h"
#include "message_log.h"
#include "mmu_panel.h"
#include "notification_banner.h"
#include "logger.h"
#include "theme.h"

using namespace Theme;

#include <algorithm>
#include <cctype>
#include <cstring>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <set>
#include <cstdio>

// Klipper's settings are mostly the text of every macro: some 200 KB on a
// Creator 5, for the handful of values the panels read. Keep those, the names of
// the macros there could be a button for, and the text of those that have one
// (their parameters are in it).
static void drop_unused_settings(json &reply) {
  const auto ptr = "/result/status/configfile/settings"_json_pointer;
  if (!reply.contains(ptr) || !reply[ptr].is_object()) {
    return;
  }
  std::set<std::string> macros;
  std::vector<std::string> buttons;
  for (const auto &macro : Config::get_instance()->get_objects("/macro")) {
    buttons.push_back(macro.value("id", std::string()));
  }
  for (const MacroButton &button : macro_buttons()) {
    buttons.push_back(button.gcode);
  }
  for (std::string &name : buttons) {
    name.erase(std::min(name.find(' '), name.size()));
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
    macros.insert("gcode_macro " + name);
  }
  static constexpr const char *READ[] = {"extruder", "heater_", "temperature_fan ", "stepper_x", "stepper_y",
                                         "screws_tilt_adjust", "output_pin ", "led ", "neopixel ", "dotstar ", "pca9"};
  // that these are there is all there is to know
  static constexpr const char *NAMES[] = {"bed_mesh", "quad_gantry_level", "resonance_tester", "z_tilt", "z_tilt_ng"};
  json kept = json::object();
  for (auto &section : reply[ptr].items()) {
    const std::string &name = section.key();
    const bool read = name == "afc" || name == "idle_timeout" || std::any_of(std::begin(READ), std::end(READ),
                                  [&](const char *prefix) { return name.rfind(prefix, 0) == 0; });
    if (read) {
      kept[name] = std::move(section.value());
    } else if (macros.count(name) != 0 && section.value().contains("gcode")) {
      kept[name]["gcode"] = std::move(section.value()["gcode"]);
    } else if (std::find(std::begin(NAMES), std::end(NAMES), name) != std::end(NAMES)) {
      kept[name] = json::object();
    } else if (name.rfind("gcode_macro ", 0) == 0 && name.compare(12, 1, "_") != 0
               && !section.value().contains("rename_existing")) {
      kept[name] = json::object();
    }
  }
  reply[ptr] = std::move(kept);
}

static constexpr const char *CONNECTING = "Connecting to the printer";
static constexpr const char *CONNECTING_DETAIL = "This takes a moment after switching it on.";
static constexpr const char *STARTING = "The printer is starting";
static constexpr const char *STARTING_DETAIL = "Waiting for Klipper...";

// What to subscribe to of an object, null for all of it. Klipper's clocks, the
// machine's position and heater power are new with every update, so of the objects that have those only what a panel reads is asked for.
static json fields_of(const std::string &object) {
  static const struct {
    const char *prefix;  // the whole name, unless it ends in a space
    std::vector<const char *> fields;
  } READ[] = {
    {"configfile", {"settings", "warnings"}},  // its raw config is the settings again
    {"toolhead", {"extruder", "homed_axes", "position", "axis_minimum", "axis_maximum"}},
    {"gcode_move", {"speed_factor", "extrude_factor", "homing_origin", "gcode_position"}},
    {"motion_report", {"live_velocity", "live_extruder_velocity"}},
    {"virtual_sdcard", {"progress"}},
    {"idle_timeout", {"idle_timeout"}},
    {"heater_bed", {"temperature", "target"}},
    {"heater_generic ", {"temperature", "target"}},
    {"temperature_sensor ", {"temperature"}},
    {"temperature_fan ", {"temperature", "target", "speed"}},
    {"fan", {"speed", "rpm"}},
    {"fan_generic ", {"speed", "rpm"}},
    {"heater_fan ", {"speed", "rpm"}},
    {"controller_fan ", {"speed", "rpm"}}};
  for (const auto &known : READ) {
    const size_t length = std::strlen(known.prefix);
    if (known.prefix[length - 1] == ' ' ? object.compare(0, length, known.prefix) == 0 : object == known.prefix) {
      return known.fields;
    }
  }
  // "extruder", "extruder1", but not "extruder_stepper x"
  if (object.rfind("extruder", 0) == 0 && object.find_first_not_of("0123456789", 8) == std::string::npos) {
    return {"temperature", "target", "pressure_advance"};
  }
  return nullptr;
}

#ifdef HAPPY_PLUGINS
bool InitPanel::add_wanted(json &objects) const {
  const json &there = State::get_instance()->get({"printer_objs", "objects"});
  bool more = false;
  for (const auto &object : main_panel.wanted_by_plugins()) {
    if (!there.is_array() || std::find(there.begin(), there.end(), object.first) == there.end()) {
      continue;  // Klipper refuses all of it for one that it does not have
    }
    json &fields = objects.contains(object.first) ? objects[object.first] : (objects[object.first] = json::array());
    for (const auto &field : object.second) {
      if (fields.is_array() && std::find(fields.begin(), fields.end(), field) == fields.end()) {
        fields.push_back(field);
        more = true;
      }
    }
  }
  return more;
}

// A plugin came later, or was not ready in time. Another subscription takes the
// place of the last one.
void InitPanel::ask_more() {
  if (connection == nullptr || lifecycle != Lifecycle::Ready || !subscribed.is_object()) {
    return;
  }
  json objects = subscribed;
  if (!add_wanted(objects)) {
    return;
  }
  subscribed = objects;
  const uint64_t generation = lifecycle_generation;
  connection->send_jsonrpc("printer.objects.subscribe", {{"objects", objects}}, [this, generation](json &data) {
    if (!initialization_current(generation)) {
      return;
    }
    drop_unused_settings(data);
    State::get_instance()->set_data("printer_state", data, "/result/status");
    std::lock_guard<std::mutex> lock(lv_lock);
    main_panel.plugins_ready();
  });
}
#endif

InitPanel::InitPanel(MainPanel &mp, std::mutex& l)
  : cont(lv_obj_create(lv_screen_active()))
  , title(lv_label_create(cont))
  , label(lv_label_create(cont))
  , reason(lv_label_create(cont))
  , buttons(create_row(cont))
  , main_panel(mp)
  , lv_lock(l)
{
#ifdef HAPPY_PLUGINS
  main_panel.plugins_tended = [this] { ask_more(); };
#endif
  // a centred card: what it waits for while Klipper starts; why, in Klipper's
  // words and in plain ones, and the buttons for it when it does not
  lv_obj_add_style(cont, &styles().panel, 0);
  lv_obj_set_size(cont, std::min<int>(scale_w(350), lv_display_get_horizontal_resolution(NULL) - 4 * gap()), LV_SIZE_CONTENT);
  lv_obj_set_style_max_height(cont, lv_display_get_vertical_resolution(NULL) - 4 * gap(), 0);
  lv_obj_set_style_pad_all(cont, 2 * gap(), 0);
  lv_obj_set_style_pad_row(cont, gap() + gap() / 2, 0);
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_align(cont, LV_ALIGN_CENTER, tall() ? 0 : scale_w(24), tall() ? -scale_r(24) : 0);  // clear of the navigation
  manage_scroll(cont);

  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  fit_text(title);
  lv_obj_set_width(label, LV_PCT(100));
  lv_obj_set_width(reason, LV_PCT(100));
  lv_obj_set_style_text_font(reason, scale_font(12), 0);
  lv_obj_set_style_text_color(reason, col(TEXT_DIM), 0);
  lv_obj_set_size(buttons, LV_PCT(100), scale_r(42));
  lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
  // resets the control boards too, so also brings back one that shut down
  firmware_btn = create_text_btn(buttons, "Restart firmware", [](lv_event_t *e) {
    static_cast<InitPanel *>(lv_event_get_user_data(e))->restart_klipper(false);
  }, this);
  klipper_btn = create_text_btn(buttons, "Restart Klipper", [](lv_event_t *e) {
    static_cast<InitPanel *>(lv_event_get_user_data(e))->restart_klipper(true);
  }, this);
  // the console has all of the message, and what came before it
  auto *details = create_text_btn(buttons, "Details", [](lv_event_t *e) {
    static_cast<InitPanel *>(lv_event_get_user_data(e))->main_panel.open_console_page();
  }, this);
  paint(firmware_btn, col(SUCCESS));
  for (auto *button : {firmware_btn, klipper_btn, details}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, button == details ? 2 : 3);
  }
  set_message(CONNECTING, CONNECTING_DETAIL);

  // Moonraker does not always say when a start fails, so ask while it waits.
  poll_timer = lv_timer_create([](lv_timer_t *timer) {
    static_cast<InitPanel *>(timer->user_data)->ask_klippy_state();
  }, 2000, this);

  main_panel.add_tab_change_cb(&InitPanel::_tabview_event_cb, this);
  main_panel.setup.closed = [this] { update_visibility(); };
  update_visibility();
}

InitPanel::~InitPanel() {
  main_panel.remove_tab_change_cb(&InitPanel::_tabview_event_cb, this);
  lv_timer_delete(poll_timer);
  if (cont != NULL) {
    lv_obj_delete(cont);
    cont = NULL;
  }
}

void InitPanel::websocket_connected(KWebSocketClient &ws) {
  LOG_DEBUG("init panel websocket connected");
  begin_waiting(STARTING, STARTING_DETAIL, false);
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    connection = &ws;
  }
  main_panel.moonraker_connected();
  start_initialization(ws);
}

void InitPanel::klippy_ready(KWebSocketClient &ws) {
  LOG_DEBUG("init panel klippy ready");
  main_panel.set_firmware_restart_available(true);
  start_initialization(ws);
}

void InitPanel::start_initialization(KWebSocketClient &ws) {
  uint64_t generation;
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (lifecycle != Lifecycle::WaitingForKlipper) {
      LOG_DEBUG("ignoring Klipper startup event while {}",
                lifecycle == Lifecycle::Initializing ? "initializing" : "ready");
      return;
    }
    lifecycle = Lifecycle::Initializing;
    generation = ++lifecycle_generation;
  }

  State *state = State::get_instance();
  state->reset();

  // Moonraker can accept object-list requests while Klipper is still booting.
  // Do not let that partial state build panels (or select an MMU backend): the
  // ready notification will start a fresh attempt when Klipper is usable.
  ws.send_jsonrpc("printer.info", [this, &ws, generation](json& info) {
    if (!initialization_active(generation)) {
      return;
    }
    State::get_instance()->set_data("printer_info", info, "/result");
    const std::string klippy_state = info.value("/result/state"_json_pointer, std::string());
    const bool klipper_connected = !klippy_state.empty() && klippy_state != "disconnected";
    main_panel.set_firmware_restart_available(klipper_connected);
    if (klippy_state != "ready") {
      LOG_DEBUG("Klipper is not ready (state: {})", klippy_state.empty() ? "unknown" : klippy_state);
      begin_waiting(STARTING, STARTING_DETAIL, klipper_connected);
      show_klippy_state(info);
      wait_for_klipper(generation);
      return;
    }

    ws.send_jsonrpc("printer.objects.list", [this, &ws, generation](json& d) {
      if (!initialization_active(generation)) {
        return;
      }
    State *state = State::get_instance();
	  state->set_data("printer_objs", d, "/result");

	  ws.send_jsonrpc("server.files.roots",
			[this, generation](json& j) {
          if (initialization_active(generation)) {
            State::get_instance()->set_data("roots", j, "/result");
          }
        });

    this->main_panel.subscribe();
    this->main_panel.follow_web_language();

    if (FirstConfig::pending()) {
      const auto found = d.value("/result/objects"_json_pointer, std::vector<std::string>());
      std::lock_guard<std::mutex> lock(lv_lock);
      main_panel.setup.found(found);
    }
    auto display_sensors = state->get_display_sensors();
    this->main_panel.create_sensors(display_sensors);

    auto display_fans = state->get_display_fans();
    this->main_panel.create_fans(display_fans);

    auto display_leds = state->get_display_leds();
    this->main_panel.create_leds(display_leds);

    // Everything except what nothing here reads: MCU and host stats change on
    // every update
    const auto objects_ptr = "/result/objects"_json_pointer;
    if (d.contains(objects_ptr) && !d[objects_ptr].is_null()) {
      auto objs = d[objects_ptr];
      json sub_objs;
      const char *skip_prefixes[] = {"gcode_macro ", "mcu ", "tmc"};
      const char *skip_names[] = {"mcu", "system_stats", "gcode", "stepper_enable", "bed_mesh", "c5_board_fans"};
      for (auto &obj : objs) {
        std::string obj_name = obj.template get<std::string>();
        bool skip = false;
        for (const char *p : skip_prefixes) {
          skip = skip || obj_name.rfind(p, 0) == 0;
        }
        for (const char *n : skip_names) {
          skip = skip || obj_name == n;
        }
        if (skip) {
          continue;
        }
        sub_objs[obj_name] = fields_of(obj_name);
      }

      // runs again on every klipper reconnect, so the tab has to follow the
      // backend back down as well as up
      MmuPanel *mmu = this->main_panel.mmu();
      if (mmu != NULL && mmu->select_backend() != NULL) {
        this->main_panel.enable_mmu();
      } else {
        this->main_panel.disable_mmu();
      }

      // MMU takes its nav slot immediately. Spoolman gets a main-nav slot only
      // without an MMU; with one, this enables its existing panel shortcut.
      ws.send_jsonrpc("server.info", [this, generation](json &j) {
        // This reply can arrive after the printer subscription completes,
        // but must never enable navigation from an earlier startup.
        if (!initialization_current(generation)) {
          return;
        }
        if (get_log_level() <= LogLevel::DEBUG) {
          LOG_DEBUG("server_info {}", j.dump());
        }
        State::get_instance()->set_data("server_info", j, "/result");

        const auto components_ptr = "/result/components"_json_pointer;
        const bool available = j.contains(components_ptr) && j[components_ptr].is_array() &&
            std::find(j[components_ptr].begin(), j[components_ptr].end(), "spoolman") != j[components_ptr].end();
        this->main_panel.set_spoolman_available(available);
      });

#ifdef HAPPY_PLUGINS
      {
        std::lock_guard<std::mutex> lock(lv_lock);
        add_wanted(sub_objs);
        subscribed = sub_objs;
      }
#endif
      json subs = {{ "objects", sub_objs }};
      if (get_log_level() <= LogLevel::DEBUG) {
        LOG_DEBUG("subscribing to {}", subs.dump());
      }
      ws.send_jsonrpc("printer.objects.subscribe", subs, [this, generation](json &data) {
        if (!initialization_active(generation)) {
          return;
        }
        drop_unused_settings(data);
        State::get_instance()->set_data("printer_state", data, "/result/status");
        this->main_panel.init(data);
        LOG_DEBUG("done init");
#ifdef __GLIBC__
        // the settings came as megabytes of json, now holes in the heap
        data = nullptr;
        malloc_trim(0);
#endif
        initialization_complete(generation);
      });
    } else {
      LOG_DEBUG("printer.objects.list returned no objects");
      wait_for_klipper(generation);
    }
    });
  });
}

bool InitPanel::initialization_active(uint64_t generation) {
  std::lock_guard<std::mutex> lock(lv_lock);
  return lifecycle == Lifecycle::Initializing && lifecycle_generation == generation;
}

bool InitPanel::initialization_current(uint64_t generation) {
  std::lock_guard<std::mutex> lock(lv_lock);
  return lifecycle != Lifecycle::WaitingForKlipper && lifecycle_generation == generation;
}

void InitPanel::wait_for_klipper(uint64_t generation) {
  std::lock_guard<std::mutex> lock(lv_lock);
  if (lifecycle == Lifecycle::Initializing && lifecycle_generation == generation) {
    lifecycle = Lifecycle::WaitingForKlipper;
  }
}

bool InitPanel::show_klippy_state(json &printer_info) {
  const std::string state = printer_info.value("/result/state"_json_pointer, std::string());
  std::string message = printer_info.value("/result/state_message"_json_pointer, std::string());
  if (state == "ready") {
    return true;
  }
  std::string shown;
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (!waiting || lifecycle == Lifecycle::Ready) {
      return false;  // an answer from before it came up
    }
    // no answer at all, or none about Klipper: its process is not running
    const bool down = state.empty() || state == "disconnected";
    if (!down) {
      service_down = false;
    } else if (!service_down) {
      service_down = true;
      down_since = lv_tick_get();
    }
    const bool settling = restarted_at != 0 && lv_tick_elaps(restarted_at) < 4000;
    // Klipper uses "error" for failures during startup (such as an MCU that
    // cannot be configured), and "shutdown" for failures after it was ready.
    if ((state == "error" || state == "shutdown") && !message.empty() && !settling) {
      // the advice after the reason names a command; there is a button for it
      for (const char *advice : {"\nOnce the underlying issue is corrected", "\nPrinter is halted", "\nPrinter is shutdown"}) {
        message.erase(std::min(message.find(advice), message.size()));
      }
      if (message != error) {
        shown = message;
        MessageLog::add(message, true);
      }
      show_error(state == "error" ? "Klipper could not start" : "Klipper has stopped", message);
    } else if (down && lv_tick_elaps(down_since) > 20000 && !settling) {
      show_error("Klipper is not running", "It has not answered for a while.");
    }
  }
  if (!shown.empty()) {
    main_panel.append_console_output(shown);
  }
  return false;
}

// caller holds lv_lock
void InitPanel::show_error(const std::string &heading, const std::string &message) {
  if (error == message) {
    return;  // the same one, perhaps scrolled or behind the console by now
  }
  main_panel.setup.status(heading, true);
  error = message;
  step = nullptr;
  lv_label_set_text(title, fmt::format(LV_SYMBOL_WARNING "  {}", I18n::tr(heading.c_str())).c_str());
  // plain words first and Klipper's own below them, or only those
  const std::string first_line = message.substr(0, message.find('\n'));
  const char *help = service_down ? nullptr : error_help(message);
  lv_label_set_text(label, help != nullptr ? help : first_line.c_str());
  (lv_label_set_text)(reason, first_line.c_str());
  lv_obj_set_style_text_color(label, col(TEXT), 0);
  const auto show = [](lv_obj_t *obj, bool visible) {
    lv_obj_set_hidden(obj, !visible);
  };
  show(reason, help != nullptr);
  show(buttons, true);
  show(firmware_btn, !service_down);
  paint(klipper_btn, col(service_down ? SUCCESS : RAISED));
  lv_obj_set_style_border_width(cont, scale_r(2), 0);
  lv_obj_set_style_border_color(cont, col(DANGER), 0);
  lv_obj_scroll_to_y(cont, 0, LV_ANIM_OFF);
  refresh_scroll(cont);
  main_panel.show_home_page();  // whatever was open is no use now
  update_visibility();
  lv_display_trigger_activity(NULL);  // wakes a sleeping screen
}

// caller holds lv_lock: the timer
void InitPanel::ask_klippy_state() {
  if (connection == nullptr) {
    // off, asleep or at another address
    if (step == CONNECTING && !hinted && lv_tick_elaps(step_since) > 20000) {
      hinted = true;
      auto *conf = Config::get_instance();
      const std::string host = conf->printer(conf->printer_in_use()).host;
      if (host != "127.0.0.1" && host != "localhost") {  // the printer this screen is in is on
        lv_label_set_text(label, fmt::format(I18n::tr("No answer from {} yet. Is it switched on?"), host).c_str());
      }
      main_panel.setup.status(fmt::format(I18n::tr("No answer from {} yet. Is it switched on?"), host), true);
    }
    return;
  }
  if (!waiting || lifecycle != Lifecycle::WaitingForKlipper) {
    return;
  }
  auto *ws = connection;
  ws->send_jsonrpc("printer.info", [this, ws](json &info) {
    // ready without having said so: a notification that got lost
    if (show_klippy_state(info)) {
      klippy_ready(*ws);
    }
  });
}

// The service is Klipper's own process: when that is gone only Moonraker can
// start it.
void InitPanel::restart_klipper(bool service) {
  if (connection == nullptr) {
    return;
  }
  if (service) {
    connection->send_jsonrpc("machine.services.restart", {{"service", "klipper"}});
  } else {
    connection->send_jsonrpc("printer.firmware_restart");
  }
  restarted_at = lv_tick_get();
  down_since = restarted_at;
  set_message("Restarting Klipper", "This takes a few seconds.");
  update_visibility();
}

void InitPanel::initialization_complete(uint64_t generation) {
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (lifecycle != Lifecycle::Initializing || lifecycle_generation != generation) {
      return;
    }
    lifecycle = Lifecycle::Ready;
    waiting = false;
    restarted_at = 0;
    service_down = false;
    lv_timer_pause(poll_timer);
    update_visibility();
  }
  main_panel.set_klipper_ready(true);
}

void InitPanel::klippy_disconnected(KWebSocketClient &ws) {
  LOG_DEBUG("init panel Klipper disconnected");
  begin_waiting(STARTING, STARTING_DETAIL, false);
  // A config parse failure commonly reaches Moonraker as a disconnect rather
  // than notify_klippy_shutdown.  Query its retained state after that event;
  // it changes to "error" once Klipper has finished attempting the startup.
  ws.send_jsonrpc("printer.info", [this](json &info) { show_klippy_state(info); });
}

void InitPanel::klippy_shutdown(KWebSocketClient &ws) {
  LOG_DEBUG("init panel Klipper shutdown");
  begin_waiting(STARTING, STARTING_DETAIL, true);
  // Startup failures are kept in printer.info.state_message and may occur
  // before this client can receive a live gcode-response notification.
  ws.send_jsonrpc("printer.info", [this](json &info) { show_klippy_state(info); });
}

void InitPanel::websocket_disconnected(KWebSocketClient &ws) {
  LOG_DEBUG("init panel Moonraker disconnected");
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    connection = nullptr;
  }
  waiting_for_moonraker();
}

void InitPanel::waiting_for_moonraker() {
  begin_waiting(CONNECTING, CONNECTING_DETAIL, false);
}

void InitPanel::begin_waiting(const char *what, const char *detail, bool firmware_restart_available) {
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    ++lifecycle_generation;
    lifecycle = Lifecycle::WaitingForKlipper;
    // Messages from the previous Klipper session are stale as soon as it goes down.
    NotificationBanner::instance().clear_all();
    set_message(what, detail);
    waiting = true;
    lv_timer_resume(poll_timer);
    update_visibility();
  }
  main_panel.set_klipper_ready(false);
  main_panel.set_firmware_restart_available(firmware_restart_available);
}

// what it waits for, and nothing to do about it yet
void InitPanel::set_message(const char *what, const char *detail) {
  if (step == what) {
    return;  // each failed attempt to connect says so again
  }
  step = what;
  main_panel.setup.status(what, false);
  step_since = lv_tick_get();
  hinted = false;
  error.clear();
  lv_label_set_text(title, what);
  lv_label_set_text(label, detail);
  lv_obj_set_style_text_color(label, col(TEXT_DIM), 0);
  lv_obj_set_style_border_width(cont, border_w(), 0);
  lv_obj_set_style_border_color(cont, col(BORDER), 0);
  for (auto *part : {reason, buttons}) {
    lv_obj_set_hidden(part, true);
  }
}

void InitPanel::update_visibility() {
  if (waiting && main_panel.home_active() && !main_panel.setup.is_open()) {
    lv_obj_set_hidden(cont, false);
    lv_obj_move_to_index(cont, -1);
  } else {
    lv_obj_set_hidden(cont, true);
    lv_obj_move_to_index(cont, 0);
  }
}

void InitPanel::_tabview_event_cb(lv_event_t *event) {
  if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
    return;
  }
  static_cast<InitPanel *>(lv_event_get_user_data(event))->update_visibility();
}
