#include "config.h"
#include "error_help.h"
#include "guppyscreen.h"
#include "icons.h"
#include "state.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <vector>

// Control the order of startup replies, including replies from old sessions.
struct Request {
  std::string method;
  std::function<void(json &)> callback;
};
static std::vector<Request> requests;
static std::vector<std::string> gcodes;
KWebSocketClient::KWebSocketClient(hv::EventLoopPtr loop) : WebSocketClient(loop), id(0) {}
KWebSocketClient::~KWebSocketClient() {}
int KWebSocketClient::connect(const char *, std::function<void()>, std::function<void()>,
    std::function<void()>, std::function<void()>, std::function<void()>) { return 0; }
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &, std::function<void(json &)> cb) {
  requests.push_back({method, std::move(cb)});
  return 1;
}
int KWebSocketClient::send_jsonrpc(const std::string &method, std::function<void(json &)> cb) {
  return send_jsonrpc(method, json::object(), std::move(cb));
}
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params, NotifyConsumer *consumer) {
  return send_jsonrpc(method, params, [consumer](json &data) { consumer->consume(data); });
}
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params) {
  return send_jsonrpc(method, params, std::function<void(json &)>{});
}
int KWebSocketClient::send_jsonrpc(const std::string &method) { return send_jsonrpc(method, json::object()); }
int KWebSocketClient::gcode_script(const std::string &code) {
  gcodes.push_back(code);
  return send_jsonrpc("printer.gcode.script", {{"script", code}});
}
int KWebSocketClient::gcode_script(const std::string &code, std::function<void(json &)> cb) {
  gcodes.push_back(code);
  return send_jsonrpc("printer.gcode.script", {{"script", code}}, std::move(cb));
}
void KWebSocketClient::set_gcode_sent_callback(std::function<void(const std::string &)>) {}
void KWebSocketClient::register_notify_update(NotifyConsumer *) {}
void KWebSocketClient::unregister_notify_update(NotifyConsumer *) {}
void KWebSocketClient::register_method_callback(std::string, std::string, std::function<void(json &)>) {}

static bool pending(const char *method) {
  return std::any_of(requests.begin(), requests.end(), [method](const Request &r) { return r.method == method; });
}

static Request take(const char *method) {
  auto it = std::find_if(requests.begin(), requests.end(), [method](const Request &r) { return r.method == method; });
  assert(it != requests.end());
  auto request = std::move(*it);
  requests.erase(it);
  return request;
}

static void reply(const char *method, json data) {
  auto request = take(method);
  assert(request.callback);
  request.callback(data);
}

static json components(bool spoolman) {
  return {{"result", {{"components", spoolman ? json::array({"spoolman"}) : json::array()}}}};
}

static lv_obj_t *find_label(lv_obj_t *parent, const char *text) {
  if (lv_obj_check_type(parent, &lv_label_class) && std::strcmp(lv_label_get_text(parent), text) == 0) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(parent); ++i) {
    if (auto *found = find_label(lv_obj_get_child(parent, i), text)) {
      return found;
    }
  }
  return nullptr;
}

static lv_obj_t *find_icon(lv_obj_t *parent, const lv_img_dsc_t *source) {
  if (lv_obj_check_type(parent, &lv_img_class) && lv_img_get_src(parent) == source) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(parent); ++i) {
    if (auto *found = find_icon(lv_obj_get_child(parent, i), source)) {
      return found;
    }
  }
  return nullptr;
}

// the newest one: an earlier fixture's main panel stays on the screen
static lv_obj_t *main_tabview() {
  for (int i = (int)lv_obj_get_child_cnt(lv_scr_act()) - 1; i >= 0; --i) {
    auto *child = lv_obj_get_child(lv_scr_act(), i);
    if (lv_obj_check_type(child, &lv_tabview_class)) {
      return child;
    }
  }
  return nullptr;
}

static void select_page(lv_obj_t *tabs, uint16_t index) {
  lv_tabview_set_act(tabs, index, LV_ANIM_OFF);
  lv_event_send(tabs, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_update_layout(tabs);
}

struct Fixture {
  KWebSocketClient ws{nullptr};
  std::mutex lock;
  MmuPanel mmu{ws, lock};
  SpoolmanPanel spoolman{ws, lock};
#ifdef MMU_BACKEND_AFC
  AfcBackend afc{ws};
#endif
#ifdef MMU_BACKEND_HH
  HhBackend hh{ws};
#endif
  // Like the app, these panels live until process exit.
  MainPanel &main = *new MainPanel(ws, lock, &spoolman, &mmu);
  InitPanel &init = *new InitPanel(main, lock);
  Fixture() {
#ifdef MMU_BACKEND_AFC
    mmu.add_backend(&afc);
#endif
#ifdef MMU_BACKEND_HH
    mmu.add_backend(&hh);
#endif
    main.create_panel();
    requests.clear();
  }
  lv_obj_t *tabs() { return main_tabview(); }
  lv_obj_t *pages() { return lv_tabview_get_content(tabs()); }
  bool disabled(int index) {
    return lv_btnmatrix_has_btn_ctrl(lv_tabview_get_tab_btns(tabs()), index, LV_BTNMATRIX_CTRL_DISABLED);
  }
};

static json printer_status(const char *object) {
  json status = {{"print_stats", {{"state", "standby"}}}};
  if (object != nullptr && std::strcmp(object, "AFC") == 0) {
    status["AFC"] = {{"lanes", json::array({"lane1"})}, {"current_state", "Idle"}};
    status["AFC_lane lane1"] = {{"prep", true}, {"load", true}, {"map", "T0"}};
  }
  if (object != nullptr && std::strcmp(object, "mmu") == 0) {
    status["mmu"] = {{"num_gates", 1}, {"gate_status", json::array({1})},
                     {"ttg_map", json::array({0})}, {"action", "Idle"}};
  }
  return status;
}

static Request start_ready(Fixture &f, const char *object) {
  f.init.klippy_ready(f.ws);
  assert(!pending("server.info"));
  reply("printer.info", {{"result", {{"state", "ready"}}}});
  assert(!pending("server.info")); // No Spoolman check before the object list.
  json objects = json::array({"print_stats"});
  if (object != nullptr) {
    objects.push_back(object);
    if (std::strcmp(object, "AFC") == 0) {
      objects.push_back("AFC_lane lane1");
    }
  }
  reply("printer.objects.list", {{"result", {{"objects", objects}}}});
  return take("server.info");
}

static void finish_ready(Fixture &f, const char *object) {
  reply("printer.objects.subscribe", {{"result", {{"status", printer_status(object)}}}});
}

static void disconnect(Fixture &f) {
  f.init.klippy_disconnected(f.ws);
  reply("printer.info", {{"result", {{"state", "disconnected"}}}});
}

static lv_obj_t *browser() {
  // Wi-Fi Retry shares the refresh icon; identify Spoolman's Reload action.
  auto *reload = find_label(lv_scr_act(), "Reload");
  assert(reload);
  return lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(reload)));
}

// the title bar, which goes back when it is a page and not a tab
static lv_obj_t *browser_back() {
  return lv_obj_get_child(lv_obj_get_child(browser(), 0), 0);
}

static const char *supported_object() {
#ifdef MMU_BACKEND_AFC
  return "AFC";
#elif defined(MMU_BACKEND_HH)
  return "mmu";
#else
  return nullptr;
#endif
}

static void test_spoolman() {
  Fixture f;
  assert(lv_obj_get_child_cnt(f.pages()) == 4);
  auto *print_page = lv_obj_get_child(f.pages(), 1);
  auto *console_page = lv_obj_get_child(f.pages(), 2);
  auto *settings_page = lv_obj_get_child(f.pages(), 3);
  assert(f.disabled(1));
  assert(lv_obj_has_flag(browser(), LV_OBJ_FLAG_HIDDEN));

  f.init.websocket_connected(f.ws);
  reply("printer.info", {{"result", {{"state", "startup"}}}});
  assert(lv_obj_get_child_cnt(f.pages()) == 4);
  assert(!pending("server.info") && !pending("printer.objects.list"));

  auto absent = start_ready(f, nullptr);
  auto off = components(false);
  absent.callback(off);
  finish_ready(f, nullptr);
  assert(lv_obj_get_child_cnt(f.pages()) == 4);
  assert(!f.disabled(lv_obj_get_index(print_page)));
  disconnect(f);

  // A positive reply from a startup interrupted by a restart cannot add a slot.
  auto stale = start_ready(f, nullptr);
  disconnect(f);
  auto on = components(true);
  stale.callback(on);
  assert(lv_obj_get_child_cnt(f.pages()) == 4);
  // Discard the old pending subscription; its generation is tested below too.
  auto stale_subscription = take("printer.objects.subscribe");

  auto detected = start_ready(f, nullptr);
  finish_ready(f, nullptr);
  select_page(f.tabs(), lv_obj_get_index(console_page));
  assert(lv_obj_get_child_cnt(f.pages()) == 4);
  // Spoolman can be discovered after the printer subscription has completed.
  detected.callback(on);
  assert(lv_obj_get_child_cnt(f.pages()) == 5);
  auto *page = lv_obj_get_child(f.pages(), 1);
  assert(lv_obj_get_parent(browser()) == page);
  assert(lv_obj_get_index(print_page) == 2 && lv_obj_get_index(console_page) == 3);
  assert(lv_obj_get_index(settings_page) == 4);
  assert(lv_tabview_get_tab_act(f.tabs()) == lv_obj_get_index(console_page));
  assert(!f.disabled(1) && !f.disabled(2));
  detected.callback(on);
  assert(lv_obj_get_child_cnt(f.pages()) == 5); // No duplicate on repeat detection.

  select_page(f.tabs(), 1);
  assert(lv_obj_is_visible(browser()));
  assert(!lv_obj_has_flag(browser_back(), LV_OBJ_FLAG_CLICKABLE));
  disconnect(f);
  assert(f.main.home_active() && f.disabled(1));
  assert(lv_obj_get_child(f.pages(), 1) == page);
  assert(lv_obj_get_child_cnt(f.pages()) == 5);
  auto initial = json{{"result", {{"status", printer_status(nullptr)}}}};
  stale_subscription.callback(initial);
  detected.callback(on);
  assert(f.disabled(1));

  // Even an MMU appearing later cannot replace the already selected Spoolman.
  auto missing = start_ready(f, supported_object());
  missing.callback(off);
  finish_ready(f, supported_object());
  assert(lv_obj_get_child_cnt(f.pages()) == 5 && f.disabled(1));
  assert(lv_obj_get_parent(browser()) == page);
  assert(!find_label(page, "MMU Standby"));
  disconnect(f);

  auto restored = start_ready(f, supported_object());
  finish_ready(f, supported_object());
  restored.callback(on);
  assert(!f.disabled(1) && lv_obj_get_child(f.pages(), 1) == page);
  f.init.websocket_disconnected(f.ws);
  assert(lv_obj_get_child_cnt(f.pages()) == 5 && f.disabled(1));
  assert(f.disabled(lv_obj_get_index(print_page)));

  std::puts("Dynamic Spoolman startup, persistence and stale-reply tests passed");
}

// a start that fails says why in plain words, with a way out, and goes by itself
static void test_klipper_error() {
  Fixture f;
  auto *card = lv_obj_get_parent(find_label(lv_scr_act(), "Connecting to the printer"));
  const auto shown = [card](const char *text) {
    lv_obj_update_layout(card);
    auto *label = find_label(card, text);
    return label != nullptr && lv_obj_is_visible(label);
  };
  const auto press = [card](const char *text) {
    lv_event_send(lv_obj_get_parent(find_label(card, text)), LV_EVENT_CLICKED, nullptr);
  };
  const std::string advice = "\n\nOnce the underlying issue is corrected, use the \"RESTART\"\ncommand\nPrinter is halted\n";
  const std::string pid = "pid_profile: 'control' has to be specified in [pid_profile extruder default].";
  f.init.websocket_disconnected(f.ws);
  assert(shown("Connecting to the printer"));
  f.init.websocket_connected(f.ws);
  assert(shown("The printer is starting") && !shown("Connecting to the printer"));
  const json failed = {{"result", {{"state", "error"}, {"state_message", pid + advice}}}};
  reply("printer.info", failed);
  assert(shown(LV_SYMBOL_WARNING "  Klipper could not start") && shown(pid.c_str()) && shown("Restart Klipper"));
  assert(shown(error_help(pid)));
  // one nobody has other words for is shown as it is, once
  f.init.klippy_shutdown(f.ws);
  assert(!shown("Restart firmware"));
  reply("printer.info", {{"result", {{"state", "shutdown"}, {"state_message", "Something new\nand more of it" + advice}}}});
  assert(shown(LV_SYMBOL_WARNING "  Klipper has stopped") && shown("Something new"));
  requests.clear();
  press("Restart firmware");
  assert(pending("printer.firmware_restart") && shown("Restarting Klipper") && !shown("Restart firmware"));
  // back again: the card is gone
  start_ready(f, nullptr);
  finish_ready(f, nullptr);
  assert(!shown("Restarting Klipper") && !shown("The printer is starting"));
  requests.clear();
}

static void test_mmu() {
  Fixture f;
  assert(lv_obj_get_child_cnt(f.pages()) == 4);
  auto *console_page = lv_obj_get_child(f.pages(), 2);
  auto on = components(true);
  auto off = components(false);
  std::vector<std::pair<const char *, MmuBackend *>> backends;
#ifdef MMU_BACKEND_AFC
  backends.push_back({"AFC", &f.afc});
#endif
#ifdef MMU_BACKEND_HH
  backends.push_back({"mmu", &f.hh});
#endif
#ifdef MMU_BACKEND_AFC
  backends.push_back({"AFC", &f.afc});
#endif
  lv_obj_t *page = nullptr;
  for (const auto &entry : backends) {
    select_page(f.tabs(), lv_obj_get_index(console_page));
    auto spoolman = start_ready(f, entry.first);
    // MMU is added before any Spoolman reply, preserving the current page.
    assert(lv_obj_get_child_cnt(f.pages()) == 5 && !f.disabled(1));
    assert(lv_tabview_get_tab_act(f.tabs()) == lv_obj_get_index(console_page));
    if (page == nullptr) {
      page = lv_obj_get_child(f.pages(), 1);
    }
    assert(lv_obj_get_child(f.pages(), 1) == page);
    assert(lv_obj_get_parent(browser()) == lv_scr_act());
    assert(!find_icon(page, Icons::REFRESH_IMG));
    finish_ready(f, entry.first);
    select_page(f.tabs(), 1);
    auto *spoolman_icon = find_icon(page, Icons::NAV_SPOOLMAN);
    assert(spoolman_icon);
    auto *shortcut = lv_obj_get_parent(spoolman_icon);
    assert(lv_obj_has_state(shortcut, LV_STATE_DISABLED));
    spoolman.callback(on);
    assert(!lv_obj_has_state(shortcut, LV_STATE_DISABLED));
    assert(lv_obj_get_child_cnt(f.pages()) == 5 && !f.disabled(1));
    lv_event_send(shortcut, LV_EVENT_CLICKED, nullptr);
    assert(lv_obj_is_visible(browser()));
    auto *back = browser_back();
    assert(lv_obj_is_visible(back) && lv_obj_has_flag(back, LV_OBJ_FLAG_CLICKABLE));
    lv_event_send(back, LV_EVENT_CLICKED, nullptr);
    assert(lv_obj_has_flag(browser(), LV_OBJ_FLAG_HIDDEN));
    assert(lv_tabview_get_tab_act(f.tabs()) == 1);

    bool picked = false;
    f.mmu.pick_spool("S1", -1, [&](int) { picked = true; });
    assert(lv_obj_is_visible(find_label(browser(), "Spool for S1")));
    lv_event_send(back, LV_EVENT_CLICKED, nullptr);
    assert(!picked && lv_obj_has_flag(browser(), LV_OBJ_FLAG_HIDDEN));

    auto *label = find_label(page, "S1 (T0)");
    assert(label);
    auto *card = lv_obj_get_parent(label);
    while (!lv_obj_has_flag(card, LV_OBJ_FLAG_CLICKABLE)) {
      card = lv_obj_get_parent(card);
    }
    lv_event_send(card, LV_EVENT_CLICKED, nullptr);
    auto *edit = lv_obj_get_child(lv_scr_act(), -1);
    assert(!lv_obj_has_flag(edit, LV_OBJ_FLAG_HIDDEN));
    assert(find_label(edit, "Edit"));
    f.mmu.pick_spool("S1", -1, [&](int) { picked = true; });
    disconnect(f);
    assert(f.main.home_active() && f.disabled(1));
    assert(lv_obj_has_flag(edit, LV_OBJ_FLAG_HIDDEN));
    assert(!picked && lv_obj_has_flag(browser(), LV_OBJ_FLAG_HIDDEN));
    assert(!entry.second->changed);
    assert(lv_obj_has_state(shortcut, LV_STATE_DISABLED));
    spoolman.callback(on);
    assert(f.disabled(1) && lv_obj_has_state(shortcut, LV_STATE_DISABLED));
    assert(!f.mmu.open_tool_map(json::object(), "test.gcode", [] {}));
  }

  if (page != nullptr) {
    // Removing the MMU must not replace its button with Spoolman on restart.
    auto disappeared = start_ready(f, nullptr);
    disappeared.callback(on);
    finish_ready(f, nullptr);
    assert(lv_obj_get_child(f.pages(), 1) == page && f.disabled(1));
    assert(lv_obj_get_child_cnt(f.pages()) == 5);
    assert(lv_obj_get_parent(browser()) == lv_scr_act());
    disconnect(f);

    // The MMU can return with Spoolman removed: enable MMU alone.
    auto no_spoolman = start_ready(f, backends.front().first);
    finish_ready(f, backends.front().first);
    no_spoolman.callback(off);
    assert(!f.disabled(1));
    auto *shortcut = lv_obj_get_parent(find_icon(page, Icons::NAV_SPOOLMAN));
    assert(lv_obj_has_state(shortcut, LV_STATE_DISABLED));
    lv_event_send(shortcut, LV_EVENT_CLICKED, nullptr);
    assert(lv_obj_has_flag(browser(), LV_OBJ_FLAG_HIDDEN));
  }
  std::puts("Dynamic MMU detection, priority, controls and reconnect tests passed");
}

#ifdef MMU_BACKEND_AFC
// a label ends in dots until it has been laid out
static void tap(const char *text) {
  lv_obj_update_layout(lv_scr_act());
  auto *label = find_label(lv_scr_act(), text);
  if (!label || !lv_obj_is_visible(label)) {
    std::fprintf(stderr, "Missing visible label: %s\n", text);
  }
  assert(label && lv_obj_is_visible(label));
  assert(lv_obj_get_width(label) > 10);  // there is room to read it
  lv_event_send(lv_obj_get_parent(label), LV_EVENT_CLICKED, nullptr);
}

static bool showing(const char *text) {
  lv_obj_update_layout(lv_scr_act());
  auto *label = find_label(lv_scr_act(), text);
  return label && lv_obj_is_visible(label);
}

// Offered only for a file that is still there, and never started by one tap.
static void test_print_again() {
  Fixture f;
  auto spoolman = start_ready(f, nullptr);
  finish_ready(f, nullptr);
  // the print's own page has a button of that name too
  auto *again = lv_obj_get_parent(find_label(lv_obj_get_child(f.pages(), 0), "Print again"));
  assert(!lv_obj_is_visible(again));
  const auto history = [](json jobs) { return json{{"result", {{"jobs", jobs}}}}; };
  reply("server.history.list", history(json::array({{{"filename", "a/cube.gcode"}, {"exists", true}}})));
  assert(showing("Last print: cube") && lv_obj_is_visible(again));

  lv_event_send(again, LV_EVENT_CLICKED, nullptr);
  assert(!pending("printer.print.start"));
  reply("server.files.metadata", {{"result", {{"filename", "a/cube.gcode"}}}});
  assert(!pending("printer.print.start"));
  auto *box = lv_obj_get_child(lv_obj_get_child(lv_layer_top(), -1), 0);
  auto *buttons = lv_msgbox_get_btns(box);
  assert(std::strcmp(lv_btnmatrix_get_btn_text(buttons, 1), "Print") == 0);
  reinterpret_cast<lv_btnmatrix_t *>(buttons)->btn_id_sel = 1;
  lv_event_send(buttons, LV_EVENT_VALUE_CHANGED, nullptr);
  take("printer.print.start");
  lv_timer_handler();

  // put away, also after a reconnect, until something else is printed
  const std::string saved = "/tmp/test_print_again." + std::to_string(getpid()) + ".cfg";
  Config::get_instance()->set_override_path(saved);
  const auto job = [&history](const char *id) {
    return history(json::array({{{"job_id", id}, {"filename", "a/cube.gcode"}, {"exists", true}}}));
  };
  const auto reconnect = [&f](const json &answer) {
    disconnect(f);
    start_ready(f, nullptr);
    finish_ready(f, nullptr);
    reply("server.history.list", answer);
  };
  reconnect(job("000012"));
  auto *card = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(again)));
  auto *forget = lv_obj_get_parent(find_label(card, LV_SYMBOL_CLOSE));
  auto *preview = lv_obj_get_child(card, 0);
  assert(!lv_obj_is_visible(preview));  // it has none
  assert(lv_obj_is_visible(again) && lv_obj_is_visible(forget));
  lv_event_send(forget, LV_EVENT_CLICKED, nullptr);
  assert(!lv_obj_is_visible(again) && !lv_obj_is_visible(forget) && showing("Pick a file from the printer"));
  assert(Config::get_instance()->load("happyscreen.cfg") && Config::get_instance()->load_override(saved));  // a restart
  reconnect(job("000012"));
  assert(!lv_obj_is_visible(again));
  // the picture stays with it until it is put away
  json pictured = job("000013");
  pictured["result"]["jobs"][0]["metadata"] = {{"thumbnails", {{{"width", 300}, {"relative_path", ".thumbs/cube.png"}}}}};
  reconnect(pictured);
  assert(lv_obj_is_visible(again) && lv_obj_is_visible(preview));
  const std::string source = static_cast<const char *>(lv_img_get_src(lv_obj_get_child(preview, 0)));
  assert(source.rfind("A:", 0) == 0 && source.find("/a/.thumbs/cube.png") != std::string::npos);
  lv_event_send(forget, LV_EVENT_CLICKED, nullptr);
  assert(!lv_obj_is_visible(preview) && lv_img_get_src(lv_obj_get_child(preview, 0)) == nullptr);
  reconnect(job("000014"));
  assert(lv_obj_is_visible(again) && !lv_obj_is_visible(preview));
  std::remove(saved.c_str());
  Config::get_instance()->set_override_path("");

  // gone by the time it is wanted
  lv_event_send(again, LV_EVENT_CLICKED, nullptr);
  reply("server.files.metadata", {{"error", {{"message", "File not found"}}}});
  assert(showing("Pick a file from the printer") && !lv_obj_is_visible(again));

  // no history, or one of a file that was deleted
  for (const json &answer : {json{{"error", {{"message", "Method not found"}}}}, history(json::array()),
                             history(json::array({{{"filename", "cube.gcode"}, {"exists", false}}}))}) {
    disconnect(f);
    start_ready(f, nullptr);
    finish_ready(f, nullptr);
    reply("server.history.list", answer);
    assert(showing("Pick a file from the printer") && !lv_obj_is_visible(again));
  }
  disconnect(f);
  std::puts("Print again tests passed");
}

static lv_obj_t *find_textarea(lv_obj_t *parent) {
  if (lv_obj_check_type(parent, &lv_textarea_class) && lv_obj_is_visible(parent)) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(parent); ++i) {
    if (auto *found = find_textarea(lv_obj_get_child(parent, i))) {
      return found;
    }
  }
  return nullptr;
}

static void type_amount(const char *grams) {
  tap("Custom...");
  auto *input = find_textarea(lv_scr_act());
  assert(input);
  lv_textarea_set_text(input, grams);
  lv_event_send(input, LV_EVENT_READY, nullptr);
}

static void lane_update(Fixture &f, json status) {
  json j = {{"params", json::array({status})}};
  State::get_instance()->consume(j);
  f.mmu.consume(j);
}

static void test_filament_setup() {
  Fixture f;
  auto spoolman = start_ready(f, "AFC");
  finish_ready(f, "AFC");
  spoolman.callback(*new json(components(false)));
  // AFC forgets a lane that empties, and takes what goes in for a full spool
  const json out = {{"AFC_lane lane1", {{"prep", false}, {"load", false}, {"material", ""}, {"color", ""},
                                        {"weight", 0}, {"initial_weight", 1000}}}};
  const json in = {{"AFC_lane lane1", {{"prep", true}, {"load", true}, {"weight", 1000}}}};

  // sensors settling after the connect, then a print: nothing is asked
  lane_update(f, out);
  lane_update(f, in);
  assert(!showing("New filament in Lane 1"));
  f.mmu.settle_ms = 0;
  for (const char *state : {"printing", "paused"}) {
    lane_update(f, {{"print_stats", {{"state", state}}}});
    lane_update(f, out);
    lane_update(f, in);
    assert(!showing("New filament in Lane 1"));
  }
  lane_update(f, {{"print_stats", {{"state", "standby"}}}});

  // put in by hand: material, colour, amount, and nothing sent before Save
  lane_update(f, out);
  lane_update(f, in);
  assert(showing("New filament in Lane 1"));
  gcodes.clear();
  tap("Choose material and colour");
  tap("PETG");
  tap("Red");
  assert(showing("Lane 1: Red PETG"));
  assert(showing("How full is the spool? (1000g)"));
  tap("3 kg");
  assert(showing("How full is the spool? (3000g)"));
  type_amount("1750");
  assert(showing("How full is the spool? (1750g)"));
  assert(!find_textarea(lv_scr_act()));
  type_amount("");   // nothing typed, or 0: as it was
  type_amount("0");
  assert(showing("How full is the spool? (1750g)"));
  type_amount("99999");  // too much: held back for a second OK
  assert(showing("How full is the spool? (1750g)"));
  auto *too_much = find_textarea(lv_scr_act());
  assert(too_much && std::string(lv_textarea_get_text(too_much)) == "10000");
  tap("Half");
  assert(!find_textarea(lv_scr_act()));
  assert(showing("How full is the spool? (500g)"));
  assert(gcodes.empty());
  tap("Save");
  assert(gcodes == std::vector<std::string>({"SET_MATERIAL LANE=lane1 MATERIAL=PETG",
                                             "SET_COLOR LANE=lane1 COLOR=F44336",
                                             "SET_WEIGHT LANE=lane1 WEIGHT=500"}));
  assert(!showing("Lane 1: Red PETG"));
  // some of it is used; the lane's own screen shows what is left
  lane_update(f, {{"AFC_lane lane1", {{"material", "PETG"}, {"color", "#F44336"}, {"weight", 430}}}});

  // the same spool taken out and put back, with the lane's settings forgotten
  lane_update(f, out);
  lane_update(f, in);
  gcodes.clear();
  tap("Same as before: Red PETG");
  tap("Save");
  assert(gcodes == std::vector<std::string>({"SET_MATERIAL LANE=lane1 MATERIAL=PETG",
                                             "SET_COLOR LANE=lane1 COLOR=F44336",
                                             "SET_WEIGHT LANE=lane1 WEIGHT=430"}));

  // what AFC remembers of a lane shows only with filament in it
  select_page(f.tabs(), 1);
  lane_update(f, out);
  lane_update(f, {{"AFC_lane lane1", {{"material", "PETG"}, {"color", "#F44336"}, {"weight", 370}}}});
  assert(!showing("37%"));
  lane_update(f, {{"AFC_lane lane1", {{"prep", true}, {"load", true}}}});
  assert(showing("37%"));
  lane_update(f, {{"AFC_lane lane1", {{"weight", 2450}}}});
  assert(showing("2.5kg") || showing("2.4kg"));  // a 3 kg spool, part used
  lane_update(f, {{"AFC_lane lane1", {{"weight", 500}}}});

  // a spool tag answers while the question is up; filament pulled out again
  // withdraws it
  lane_update(f, out);
  lane_update(f, in);
  assert(showing("New filament in Lane 1"));
  lane_update(f, {{"AFC_lane lane1", {{"material", "ABS"}, {"color", "#212121"}}}});
  assert(!showing("New filament in Lane 1"));
  lane_update(f, out);
  lane_update(f, in);
  assert(showing("New filament in Lane 1"));
  lane_update(f, out);
  assert(!showing("New filament in Lane 1"));
  lane_update(f, in);
  tap("Not now");
  assert(!showing("New filament in Lane 1"));

  // an AFC that takes a brand is asked for one, and what is not in the lists is typed
  const auto type = [](const char *text) {
    tap("Other...");
    auto *input = find_textarea(lv_scr_act());
    input = input ? input : find_textarea(lv_layer_top());
    assert(input);
    lv_textarea_set_text(input, text);
    lv_event_send(input, LV_EVENT_READY, nullptr);
    lv_timer_handler();  // it is taken once the keyboard is done with its event
  };
  lane_update(f, {{"AFC_lane lane1", {{"filament_id", ""}, {"spool_vendor", ""}}}});
  lane_update(f, out);
  lane_update(f, in);
  gcodes.clear();
  tap("Choose material and colour");
  type("   ");  // nothing: still the same question
  assert(showing("PETG"));
  type(" PLA \"Silk\" ");
  assert(showing("No brand"));
  type("My Brand");
  tap("Red");
  assert(showing("Lane 1: My Brand Red PLA Silk"));
  assert(gcodes.empty());
  tap("Save");
  assert(gcodes.size() >= 3);
  assert(gcodes[0] == "SET_MATERIAL LANE=lane1 MATERIAL=\"PLA Silk\"");
  assert(gcodes[1] == "SET_FILAMENT_INFO LANE=lane1 VENDOR=\"My Brand\"");
  assert(gcodes[2] == "SET_COLOR LANE=lane1 COLOR=F44336");

  // what was set up lately is one tap, the newest first, and saved
  assert(Config::get_instance()->get<std::string>("/ui/recent_filaments") ==
         "F44336|My Brand|PLA Silk,F44336||PETG");
  lane_update(f, {{"AFC_lane lane1", {{"material", "PETG"}, {"color", "#F44336"}, {"spool_vendor", ""}}}});
  lane_update(f, out);
  lane_update(f, in);
  assert(showing("New filament in Lane 1") && showing("Same as before: Red PETG"));
  assert(!showing("PETG"));  // not twice
  gcodes.clear();
  assert(showing("My Brand"));
  tap("PLA Silk");
  assert(showing("Lane 1: My Brand Red PLA Silk"));
  assert(gcodes.empty());
  tap("Save");
  assert(gcodes.size() == 4 && gcodes[0] == "SET_MATERIAL LANE=lane1 MATERIAL=\"PLA Silk\"");
  assert(Config::get_instance()->get<std::string>("/ui/recent_filaments") ==
         "F44336|My Brand|PLA Silk,F44336||PETG");

  // nearly out, and what the unit is doing with it
  lane_update(f, {{"AFC_lane lane1", {{"weight", 80}}}});
  assert(showing("Low 8%"));
  lane_update(f, {{"AFC", {{"current_state", "Loading"}, {"current_lane", "lane1"}}}});
  assert(showing("Loading S1 (T0)..."));
  lane_update(f, {{"AFC", {{"current_state", "Idle"}}}});
  assert(!showing("Loading S1 (T0)..."));

  // going offline leaves nothing on top
  lane_update(f, out);
  lane_update(f, in);
  assert(showing("New filament in Lane 1"));
  disconnect(f);
  assert(!showing("New filament in Lane 1"));
  std::puts("Guided filament setup tests passed");
}
#endif

// It says only what it was given, stays on the screen, gets to every side of it,
// and stands still while the display is off.
static void test_screensaver() {
  Screensaver saver;
  auto *cover = lv_obj_get_child(lv_layer_sys(), -1);
  auto *box = lv_obj_get_child(cover, 0);
  assert(!saver.shown());
  saver.show({"Bench", "1:05 pm", "", -1, "Done at 2:00 pm"});
  assert(saver.shown());
  const auto says = [&](const char *text) {
    auto *label = find_label(cover, text);
    return label && !lv_obj_has_flag(label, LV_OBJ_FLAG_HIDDEN);
  };
  assert(says("Bench") && says("1:05") && says("pm"));
  assert(!says("Done at 2:00 pm"));  // there is no print
  saver.update({"Bench", "13:05", "10.0.0.5", 42, "Done at 14:35"});
  assert(says("13:05") && !says("pm") && says("10.0.0.5") && says("42%") && says("Done at 14:35"));
  saver.update({"Bench", "", "", 42, ""});
  assert(!says("13:05") && !says("10.0.0.5") && says("42%") && !says("Done at 14:35"));

  lv_timer_t *timer = lv_timer_get_next(nullptr);
  while (timer && timer->user_data != &saver) {
    timer = lv_timer_get_next(timer);
  }
  assert(timer);
  bool left = false, right = false, top = false, bottom = false;
  for (int i = 0; i < 4000; i++) {
    timer->timer_cb(timer);
    lv_obj_update_layout(cover);
    const int x = lv_obj_get_x(box), y = lv_obj_get_y(box);
    const int max_x = lv_obj_get_width(cover) - lv_obj_get_width(box);
    const int max_y = lv_obj_get_height(cover) - lv_obj_get_height(box);
    assert(x >= 0 && x <= max_x && y >= 0 && y <= max_y);
    left = left || x == 0;
    right = right || x == max_x;
    top = top || y == 0;
    bottom = bottom || y == max_y;
  }
  assert(left && right && top && bottom);

  assert(!timer->paused);
  saver.set_asleep(true);
  assert(timer->paused);
  saver.set_asleep(false);
  assert(!timer->paused);
  saver.hide();
  assert(!saver.shown() && timer->paused);
  saver.set_asleep(false);  // waking up does not bring it back
  assert(timer->paused);
  std::puts("Screensaver tests passed");
}

// Off by itself, and back as bright as it was; only what this turned off.
static void test_light_rests() {
  KWebSocketClient ws{nullptr};
  std::mutex lock;
  const auto objects = [](std::vector<std::string> names) {
    json j = {{"objects", names}};
    State::get_instance()->set_data("printer_objs", j, "");
  };
  LedPanel panel(ws, lock);
  json leds = {{{"id", "led chamber_led"}, {"display_name", "Light"}}, {{"id", "output_pin lamp"}, {"pwm", false}}};
  objects({"led chamber_led", "output_pin lamp"});
  panel.init(leds);
  const auto report = [&](double light, double lamp) {
    json j = {{"params", {{{"led chamber_led", {{"color_data", {{0, 0, 0, light}}}}}, {"output_pin lamp", {{"value", lamp}}}}}}};
    panel.consume(j);
  };
  report(0.6, 0);
  gcodes.clear();
  panel.rest();
  assert(!panel.is_on() && panel.rests());
  assert(gcodes == std::vector<std::string>({"SET_LED LED=chamber_led WHITE=0"}));
  report(0, 0);
  assert(panel.rests());
  gcodes.clear();
  panel.restore();
  assert(panel.is_on() && !panel.rests());
  assert(gcodes == std::vector<std::string>({"SET_LED LED=chamber_led WHITE=0.6"}));  // the lamp was off already
  // Klipper is told, where it has something to do with it
  objects({"led chamber_led", "gcode_macro _OC_LIGHT"});
  gcodes.clear();
  panel.rest();
  assert(gcodes.back() == "SET_GCODE_VARIABLE MACRO=_OC_LIGHT VARIABLE=back VALUE=0.6");
  report(1, 0);  // turned on from Fluidd
  assert(panel.is_on() && !panel.rests());
  State::get_instance()->reset();
  std::puts("Resting light tests passed");
}

int main(int argc, char **argv) {
  assert(Config::get_instance()->load("happyscreen.cfg"));
  const std::string saved = "/tmp/test_mmu_lifecycle." + std::to_string(getpid()) + ".cfg";
  Config::get_instance()->set_override_path(saved);
  const std::string mode = argc > 1 ? argv[1] : "";
  const bool small = mode == "--small" || mode == "--spoolman-small";
  lv_init();
  static lv_color_t pixels[800];
  lv_disp_draw_buf_t buffer;
  lv_disp_draw_buf_init(&buffer, pixels, nullptr, 800);
  lv_disp_drv_t driver;
  lv_disp_drv_init(&driver);
  driver.hor_res = small ? 480 : 800;
  driver.ver_res = small ? 272 : 480;
  driver.draw_buf = &buffer;
  driver.flush_cb = [](lv_disp_drv_t *drv, const lv_area_t *, lv_color_t *) { lv_disp_flush_ready(drv); };
  lv_disp_drv_register(&driver);

  if (mode == "--startup") {
    new GuppyScreen();
    auto *tabs = main_tabview();
    assert(tabs);
    assert(lv_obj_get_child_cnt(lv_tabview_get_content(tabs)) == 4);
    assert(lv_btnmatrix_has_btn_ctrl(lv_tabview_get_tab_btns(tabs), 1, LV_BTNMATRIX_CTRL_DISABLED));
    assert(lv_obj_has_flag(browser(), LV_OBJ_FLAG_HIDDEN));
    std::puts("Startup has neither MMU nor Spoolman navigation placeholder");
  } else if (mode == "--spoolman" || mode == "--spoolman-small") {
    test_spoolman();
  } else {
    test_klipper_error();
    test_screensaver();
    test_light_rests();
    test_mmu();
#ifdef MMU_BACKEND_AFC
    test_filament_setup();
    test_print_again();
#endif
  }
  std::remove(saved.c_str());
}
