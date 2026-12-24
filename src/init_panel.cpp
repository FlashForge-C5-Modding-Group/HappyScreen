#include "init_panel.h"
#include "utils.h"
#include "state.h"
#include "config.h"
#include "mmu_panel.h"
#include "notification_banner.h"
#include "logger.h"
#include "theme.h"

using namespace Theme;

#include <algorithm>
#include <cctype>
#include <set>
#include <cstdio>

// Klipper's settings are mostly the text of every macro: some 200 KB on a
// Creator 5, for the handful of values the panels read. Keep those, and the
// macros that have a button here (their parameters are in the text).
static void drop_unused_settings(json &reply) {
  const auto ptr = "/result/status/configfile/settings"_json_pointer;
  if (!reply.contains(ptr) || !reply[ptr].is_object()) {
    return;
  }
  std::set<std::string> macros;
  for (const auto &macro : Config::get_instance()->get_objects("/macro")) {
    std::string name = macro.value("id", std::string());
    name.erase(std::min(name.find(' '), name.size()));
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
    macros.insert("gcode_macro " + name);
  }
  static constexpr const char *READ[] = {"extruder", "heater_", "temperature_fan ", "stepper_x", "stepper_y",
                                         "screws_tilt_adjust", "output_pin ", "led ", "neopixel ", "dotstar ", "pca9"};
  json kept = json::object();
  for (auto &section : reply[ptr].items()) {
    const std::string &name = section.key();
    const bool read = name == "afc" || std::any_of(std::begin(READ), std::end(READ),
                                  [&](const char *prefix) { return name.rfind(prefix, 0) == 0; });
    if (read) {
      kept[name] = std::move(section.value());
    } else if (macros.count(name) != 0 && section.value().contains("gcode")) {
      kept[name]["gcode"] = std::move(section.value()["gcode"]);
    }
  }
  reply[ptr] = std::move(kept);
}

InitPanel::InitPanel(MainPanel &mp, std::mutex& l)
  : cont(lv_obj_create(lv_scr_act()))
  , title(lv_label_create(cont))
  , label(lv_label_create(cont))
  , buttons(create_row(cont))
  , main_panel(mp)
  , lv_lock(l)
{
  // a centred card: one line while Klipper starts; its error, however long, and
  // the buttons for it when it does not
  lv_obj_add_style(cont, &styles().panel, 0);
  lv_obj_set_size(cont, std::min<int>(scale_w(300), lv_disp_get_hor_res(NULL) - 4 * gap()), LV_SIZE_CONTENT);
  lv_obj_set_style_max_height(cont, lv_disp_get_ver_res(NULL) - 4 * gap(), 0);
  lv_obj_set_style_pad_all(cont, 2 * gap(), 0);
  lv_obj_set_style_pad_row(cont, 2 * gap(), 0);
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_align(cont, LV_ALIGN_CENTER, tall() ? 0 : scale_w(24), tall() ? -scale_r(24) : 0);  // clear of the navigation
  manage_scroll(cont);

  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  lv_obj_set_width(label, LV_PCT(100));
  lv_obj_set_size(buttons, LV_PCT(100), scale_r(42));
  lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
  auto *restart = create_text_btn(buttons, "Restart Klipper", [](lv_event_t *e) {
    static_cast<InitPanel *>(lv_event_get_user_data(e))->restart_klipper(false);
  }, this);
  auto *console = create_text_btn(buttons, "Console", [](lv_event_t *e) {
    static_cast<InitPanel *>(lv_event_get_user_data(e))->main_panel.open_console_page();
  }, this);
  paint(restart, col(SUCCESS));
  for (auto *button : {restart, console}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, button == restart ? 2 : 1);
  }
  set_message(LV_SYMBOL_WARNING " Waiting for Moonraker to start...");

  // Moonraker does not always say when a start fails, so ask while it waits.
  poll_timer = lv_timer_create([](lv_timer_t *timer) {
    static_cast<InitPanel *>(timer->user_data)->ask_klippy_state();
  }, 2000, this);

  main_panel.add_tab_change_cb(&InitPanel::_tabview_event_cb, this);
  update_visibility();
}

InitPanel::~InitPanel() {
  main_panel.remove_tab_change_cb(&InitPanel::_tabview_event_cb, this);
  lv_timer_del(poll_timer);
  if (cont != NULL) {
    lv_obj_del(cont);
    cont = NULL;
  }
}

void InitPanel::websocket_connected(KWebSocketClient &ws) {
  LOG_DEBUG("init panel websocket connected");
  begin_waiting(LV_SYMBOL_WARNING " Waiting for Klipper to start...", false);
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
      begin_waiting(klipper_connected
                        ? LV_SYMBOL_WARNING " Waiting for Klipper to be ready..."
                        : LV_SYMBOL_WARNING " Waiting for Klipper to start...",
                    klipper_connected);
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

    auto display_sensors = state->get_display_sensors();
    this->main_panel.create_sensors(display_sensors);

    auto display_fans = state->get_display_fans();
    this->main_panel.create_fans(display_fans);

    auto display_leds = state->get_display_leds();
    this->main_panel.create_leds(display_leds);

    // Everything except what nothing here reads: MCU and host stats change on
    // every update, and configfile's raw config doubles its settings
    const auto objects_ptr = "/result/objects"_json_pointer;
    if (d.contains(objects_ptr) && !d[objects_ptr].is_null()) {
      auto objs = d[objects_ptr];
      json sub_objs;
      const char *skip_prefixes[] = {"gcode_macro ", "mcu ", "tmc"};
      const char *skip_names[] = {"mcu", "system_stats", "gcode", "stepper_enable", "bed_mesh"};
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
        if (obj_name == "configfile") {
          sub_objs[obj_name] = json::array({"settings"});
        } else {
          sub_objs[obj_name] = nullptr;
        }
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
  error = message;
  lv_label_set_text(title, fmt::format(LV_SYMBOL_WARNING "  {}", I18n::tr(heading.c_str())).c_str());
  lv_label_set_text(label, message.c_str());
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
  for (auto *part : {title, buttons}) {
    lv_obj_clear_flag(part, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_set_style_border_width(cont, scale_r(2), 0);
  lv_obj_set_style_border_color(cont, col(DANGER), 0);
  lv_obj_scroll_to_y(cont, 0, LV_ANIM_OFF);
  refresh_scroll(cont);
  main_panel.show_home_page();  // whatever was open is no use now
  update_visibility();
  lv_disp_trig_activity(NULL);  // wakes a sleeping screen
}

// caller holds lv_lock: the timer
void InitPanel::ask_klippy_state() {
  if (!waiting || connection == nullptr || lifecycle != Lifecycle::WaitingForKlipper) {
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

// A firmware restart also brings back a controller that shut down. When Klipper
// itself is gone only Moonraker can start it.
void InitPanel::restart_klipper(bool service) {
  if (connection == nullptr) {
    return;
  }
  if (service_down || service) {
    connection->send_jsonrpc("machine.services.restart", {{"service", "klipper"}});
  } else {
    connection->send_jsonrpc("printer.firmware_restart");
  }
  restarted_at = lv_tick_get();
  down_since = restarted_at;
  set_message(LV_SYMBOL_REFRESH "  Restarting Klipper...");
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
    set_message("");
    update_visibility();
  }
  main_panel.set_klipper_ready(true);
}

void InitPanel::klippy_disconnected(KWebSocketClient &ws) {
  LOG_DEBUG("init panel Klipper disconnected");
  begin_waiting(LV_SYMBOL_WARNING " Waiting for Klipper to start...", false);
  // A config parse failure commonly reaches Moonraker as a disconnect rather
  // than notify_klippy_shutdown.  Query its retained state after that event;
  // it changes to "error" once Klipper has finished attempting the startup.
  ws.send_jsonrpc("printer.info", [this](json &info) { show_klippy_state(info); });
}

void InitPanel::klippy_shutdown(KWebSocketClient &ws) {
  LOG_DEBUG("init panel Klipper shutdown");
  begin_waiting(LV_SYMBOL_WARNING " Waiting for Klipper to be ready...", true);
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
  begin_waiting(LV_SYMBOL_WARNING " Waiting for Moonraker to start...", false);
}

void InitPanel::begin_waiting(const char *message, bool firmware_restart_available) {
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    ++lifecycle_generation;
    lifecycle = Lifecycle::WaitingForKlipper;
    // Messages from the previous Klipper session are stale as soon as it goes down.
    NotificationBanner::instance().clear_all();
    set_message(message);
    waiting = true;
    update_visibility();
  }
  main_panel.set_klipper_ready(false);
  main_panel.set_firmware_restart_available(firmware_restart_available);
}

// one line, and nothing to do about it yet
void InitPanel::set_message(const char *message) {
  error.clear();
  lv_label_set_text(label, message);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_border_width(cont, 0, 0);
  for (auto *part : {title, buttons}) {
    lv_obj_add_flag(part, LV_OBJ_FLAG_HIDDEN);
  }
}

void InitPanel::update_visibility() {
  if (waiting && main_panel.home_active()) {
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(cont);
  } else {
    lv_obj_add_flag(cont, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_background(cont);
  }
}

void InitPanel::_tabview_event_cb(lv_event_t *event) {
  if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
    return;
  }
  static_cast<InitPanel *>(lv_event_get_user_data(event))->update_visibility();
}
