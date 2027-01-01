#include "test_settings.h"
#include "test_display.h"
#include "simple_dialog.h"
#include "preheat_popout.h"
#include "preview.h"
#include "tabs.h"
#include "extruder_panel.h"
#include "easter_eggs.h"
#include "message_log.h"
#include "mmu_panel.h"
#include "party.h"
#include "snake_game.h"
#include "stack_game.h"
#include "updates_page.h"
#include "dryer_panel.h"
#include "sensor_container.h"
#include "heat_eta.h"
#include "homing_panel.h"
#include "numpad.h"
#include "macro_editor.h"
#include "calibration_page.h"
#include "history_page.h"
#include "first_config.h"
#include "setup_wizard.h"
#include "printers_page.h"
#include "dial_list.h"
#include "icons.h"
#include "background.h"
#include "utils.h"
#include "config.h"
#include "guppyscreen.h"
#include "state.h"
#include "theme.h"
#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "lvgl/src/libs/lodepng/lodepng.h"
}

#include <cmath>
#include <algorithm>
#include <cassert>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <sys/stat.h>
#include <unistd.h>

// Exercise the panel's real asynchronous callbacks, with replies supplied in
// a controlled order instead of requiring a printer or a live network.
struct Request {
  std::string method;
  json params;
  std::function<void(json &)> callback;
};
static std::deque<Request> requests;
KWebSocketClient::KWebSocketClient(hv::EventLoopPtr loop) : WebSocketClient(loop), id(0) {}
KWebSocketClient::~KWebSocketClient() {}
int KWebSocketClient::connect(const char *, std::function<void()>, std::function<void()>,
    std::function<void()>, std::function<void()>, std::function<void()>) { return 0; }
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params, std::function<void(json &)> cb) {
  requests.push_back({method, params, cb});
  return 1;
}
int KWebSocketClient::send_jsonrpc(const std::string &method, std::function<void(json &)> cb) {
  return send_jsonrpc(method, json::object(), cb);
}
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params, NotifyConsumer *consumer) {
  return send_jsonrpc(method, params, [consumer](json &data) { consumer->consume(data); });
}
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params) {
  return send_jsonrpc(method, params, std::function<void(json &)>{});
}
int KWebSocketClient::send_jsonrpc(const std::string &method) { return send_jsonrpc(method, json::object()); }
int KWebSocketClient::gcode_script(const std::string &code) {
  return send_jsonrpc("printer.gcode.script", {{"script", code}});
}
int KWebSocketClient::gcode_script(const std::string &code, std::function<void(json &)> cb) {
  return send_jsonrpc("printer.gcode.script", {{"script", code}}, std::move(cb));
}
void KWebSocketClient::set_gcode_sent_callback(std::function<void(const std::string &)>) {}
void KWebSocketClient::register_notify_update(NotifyConsumer *) {}
void KWebSocketClient::unregister_notify_update(NotifyConsumer *) {}
void KWebSocketClient::register_method_callback(std::string, std::string, std::function<void(json &)>) {}

static Request take(const char *method) {
  assert(!requests.empty());
  auto request = requests.front();
  requests.pop_front();
  assert(request.method == method);
  return request;
}
static void reply(const char *method, json data) { take(method).callback(data); }

// Model the two Moonraker responses: the recursive G-code list and the root's
// directory entries, which can include an empty USB directory.
static void reply_files(json data, bool empty_usb = false) {
  const bool success = data.contains("result") && data["result"].is_array();
  bool usb = empty_usb;
  if (success) {
    for (const auto &file : data["result"]) {
      usb = usb || file["path"].get<std::string>().compare(0, 4, "usb/") == 0;
    }
  }
  reply("server.files.list", data);
  if (success) {
    auto directory = take("server.files.get_directory");
    assert(directory.params == json({{"path", "gcodes"}}));
    json response = {{"result", {{"dirs", usb ? json::array({{{"dirname", "usb"}}}) : json::array()}}}};
    directory.callback(response);
  }
}

static lv_obj_t *panel_root = nullptr;
// what a label says, also when a small screen left room for only its start
static bool says(lv_obj_t *label, const char *text) {
  const std::string shown = lv_label_get_text(label);
  if (lv_label_get_long_mode(label) == LV_LABEL_LONG_MODE_DOTS && shown.size() > 3 &&
      shown.compare(shown.size() - 3, 3, "...") == 0) {
    return std::strncmp(shown.c_str(), text, shown.size() - 3) == 0;
  }
  return shown == text;
}
static lv_obj_t *find_label(lv_obj_t *parent, const char *text, bool visible_only = false) {
  if (lv_obj_check_type(parent, &lv_label_class) && says(parent, text) &&
      (!visible_only || lv_obj_is_visible(lv_obj_get_parent(parent)))) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
    if (auto *found = find_label(lv_obj_get_child(parent, i), text, visible_only)) {
      return found;
    }
  }
  return nullptr;
}
static lv_obj_t *label(const char *text) {
  auto *found = find_label(lv_layer_top(), text, true);
  if (found == nullptr) {
    found = find_label(panel_root == nullptr ? lv_screen_active() : panel_root, text);
  }
  if (found == nullptr) {
    std::fprintf(stderr, "Missing label: %s\n", text);
  }
  assert(found);
  return found;
}
static lv_obj_t *find_spinner(lv_obj_t *parent) {
  if (lv_obj_check_type(parent, &lv_spinner_class)) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
    if (auto *spinner = find_spinner(lv_obj_get_child(parent, i))) {
      return spinner;
    }
  }
  return nullptr;
}

static void test_refresh_spinner(PrintPanel &panel) {
  assert(!find_spinner(panel_root));
  const auto idle_animations = lv_anim_count_running();
  panel.foreground();
  auto *spinner = find_spinner(panel_root);
  assert(spinner && lv_anim_get(spinner, nullptr));
  const json empty_listing = {{"result", json::array()}};
  reply_files(empty_listing);
  assert(!find_spinner(panel_root));
  assert(lv_anim_count_running() == idle_animations);

  panel.background();
  panel.foreground();
  spinner = find_spinner(panel_root);
  assert(spinner && lv_anim_get(spinner, nullptr));
  auto stale = take("server.files.list");
  panel.background();
  assert(!find_spinner(panel_root));
  assert(lv_anim_count_running() == idle_animations);
  auto listing = empty_listing;
  stale.callback(listing);
  assert(requests.empty());
}
static lv_obj_t *find_action(lv_obj_t *parent, const char *text) {
  auto *found = find_label(parent, text, true);
  if (found != nullptr && lv_obj_is_visible(lv_obj_get_parent(found))) {
    return lv_obj_get_parent(found);
  }
  return nullptr;
}
static void click(const char *text, lv_event_code_t code = LV_EVENT_CLICKED) {
  lv_obj_update_layout(panel_root);
  lv_obj_update_layout(lv_layer_top());
  auto *found = find_action(lv_layer_top(), text);
  if (found == nullptr) {
    found = find_action(panel_root, text);
  }
  if (found == nullptr) {
    std::fprintf(stderr, "Missing visible label: %s\n", text);
  }
  assert(found);
  lv_obj_send_event(found, code, nullptr);
}
static void choose(lv_obj_t *dialog, uint16_t index) {
  auto *buttons = simple_dialog_buttons(dialog);
  lv_buttonmatrix_set_selected_button(buttons, index);
  lv_obj_send_event(buttons, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_timer_handler(); // close the dialog's asynchronous overlay
}
static void printer_state(const char *state) {
  json data = {{"print_stats", {{"state", state}}}};
  State::get_instance()->set_data("printer_state", data, "");
}
static json metadata(int seconds = 123) {
  return {{"result", {{"estimated_time", seconds}, {"filament_weight_total", 4.5},
                       {"filament_type", "PLA"}, {"size", 1024}, {"thumbnails", json::array()}}}};
}
static json file_list(int count = 18) {
  json files = json::array({{{"path", "parts/a \"b\".gcode"}, {"modified", 50}}});
  for (int i = 0; i < count; ++i) {
    files.push_back({{"path", "part_" + std::to_string(i) + ".gcode"}, {"modified", 1000 - i}});
  }
  return {{"result", files}};
}

static lv_obj_t *refresh_spinner() {
  for (uint32_t i = 0; i < lv_obj_get_child_count(panel_root); ++i) {
    auto *child = lv_obj_get_child(panel_root, i);
    if (lv_obj_check_type(child, &lv_spinner_class)) {
      return child;
    }
  }
  return nullptr;
}

static void test_refresh_with_visible_tiles(PrintPanel &panel) {
  panel.foreground();
  assert(refresh_spinner());
  reply_files(file_list(2));
  assert(!refresh_spinner());
  auto preview = take("server.files.metadata");

  // A file-list notification can arrive while individual previews are loading.
  // Keep those tiles visible without covering them with the large spinner.
  panel.subscribe();
  assert(!refresh_spinner());
  reply_files(file_list(2));
  assert(!refresh_spinner());
  auto stale_metadata = metadata();
  preview.callback(stale_metadata);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  assert(!find_spinner(panel_root));

  panel.subscribe();
  assert(!refresh_spinner());
  auto stale = take("server.files.list");
  panel.background();
  auto listing = file_list(2);
  stale.callback(listing);
  assert(!find_spinner(panel_root) && requests.empty());
}

static int screen_width, screen_height;
static std::vector<unsigned char> screenshot;
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *map) {
  const auto *pixels = reinterpret_cast<const uint32_t *>(map);
  for (int y = area->y1; y <= area->y2; ++y) {
    for (int x = area->x1; x <= area->x2; ++x) {
      const uint32_t rgb = *pixels++;
      const auto offset = (y * screen_width + x) * 4;
      screenshot[offset] = (rgb >> 16) & 255;
      screenshot[offset + 1] = (rgb >> 8) & 255;
      screenshot[offset + 2] = rgb & 255;
      screenshot[offset + 3] = 255;
    }
  }
  lv_display_flush_ready(display);
}

static void test_drawn_rows() {
  auto *table = lv_table_create(lv_screen_active());
  lv_table_set_column_count(table, 1);
  for (const int count : {5, 2, 7, 1}) {  // fewer rows must not crash
    Theme::set_drawn_rows(table, count);
    assert(lv_table_get_row_count(table) == count);
  }
  lv_obj_delete(table);
}

static void test_pages() {
  auto *first = lv_obj_create(lv_screen_active());
  auto *second = lv_obj_create(lv_screen_active());
  const auto hidden = [](lv_obj_t *page) { return lv_obj_is_hidden(page); };
  Theme::open_page(first);
  Theme::open_page(second);
  assert(hidden(first) && !hidden(second));
  Theme::close_page(second);
  assert(!hidden(first) && hidden(second));
  Theme::open_page(second);
  lv_obj_delete(first);  // one under the open page
  Theme::close_page(second);
  lv_obj_delete(second);
}

static void test_vendors() {
  const std::string before = "Generic, Anycubic, Bambu Lab, Creality, Elegoo, eSUN, FlashForge, Hatchbox, Inland, Jayo, "
      "Kingroon, Overture, Polymaker, Prusament, Sovol, SUNLU, TINMORRY, Amolen, AzureFilm, ColorFabb, Eryone, "
      "Extrudr, Fiberlogy, FormFutura, Geeetech, MatterHackers, Push Plastic, Siraya Tech, Spectrum, Ziro";
  const auto has = [](const std::vector<std::string> &all) { return std::count(all.begin(), all.end(), "R3D"); };
  assert(has(offered_vendors("")) == 1 && has(offered_vendors(before)) == 1);
  std::string now = before;
  now.insert(now.find("Siraya"), "R3D, ");
  assert(offered_vendors(now) == offered_vendors(""));
  assert(offered_vendors("eSUN, Mine") == (std::vector<std::string>{"eSUN", "Mine"}));  // somebody's own
}

static void test_dial_list() {
  auto *body = lv_obj_create(lv_screen_active());
  lv_obj_set_size(body, screen_width, screen_height);
  lv_obj_set_hidden(body, true);  // filled before its page is opened
  int sent = 0;
  DialList dials(body, Icons::FAN, lv_color_white(), [&](const std::string &, int) { sent++; });
  const auto name = [](int i) { return "fan " + std::to_string(i); };
  for (int i = 0; i < 9; i++) {
    dials.add(name(i), name(i), i < 3 ? DialList::Control::None : DialList::Control::Percent);
  }
  dials.finish();
  auto *list = lv_obj_get_child(lv_obj_get_child(body, 0), 0);
  assert(lv_obj_is_scrollable(list));  // more than fit
  for (int i = 0; i < 9; i++) {  // the automatic ones last, and not to be picked
    assert(lv_obj_is_clickable(lv_obj_get_child(list, i)) == (i < 6));
  }
  assert(dials.current() == name(3));
  lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(body, 0), 1), 0), LV_EVENT_CLICKED, nullptr);  // All Off
  assert(sent == 6);
  // nothing to set at all: only the list
  dials.clear();
  dials.add(name(0), name(0), DialList::Control::None);
  dials.finish();
  assert(!lv_obj_is_hidden(lv_obj_get_child(body, 0)) && lv_obj_is_hidden(lv_obj_get_child(body, 1)));
  lv_obj_delete(body);
}

static lv_indev_data_t pointer_input;
static lv_indev_t *create_pointer() {
  auto *pointer = lv_indev_create();
  lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(pointer, [](lv_indev_t *, lv_indev_data_t *data) {
    data->point = pointer_input.point;
    data->state = pointer_input.state;
  });
  return pointer;
}

static void delete_pointer(lv_indev_t *pointer) {
  lv_anim_delete(pointer, nullptr);  // LVGL leaves a list it set gliding to run on
  lv_indev_delete(pointer);
}

static void pointer_event(lv_indev_t *pointer, int x, int y, lv_indev_state_t state) {
  pointer_input.point = {static_cast<int32_t>(x), static_cast<int32_t>(y)};
  pointer_input.state = state;
  lv_indev_read(pointer);
}

// A phone reads the finger every 8 ms: the dial has to keep up in steps that small.
static void test_dial_drag() {
  auto *body = lv_obj_create(lv_screen_active());
  lv_obj_set_size(body, screen_width, screen_height);
  int sent = -1;
  DialList dials(body, Icons::FAN, lv_color_white(), [&](const std::string &, int percent) { sent = percent; });
  dials.add("fan", "fan", DialList::Control::Percent);
  dials.finish();
  lv_obj_update_layout(body);
  auto *dial = lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(body, screen_height > screen_width ? 0 : 1), 1), 0);
  assert(lv_obj_check_type(dial, &lv_arc_class));
  const int r = lv_obj_get_width(dial) / 2 - Theme::scale_r(8);
  auto *pointer = create_pointer();
  for (const int target : {73, 21}) {
    const int from = lv_arc_get_value(dial);
    for (int step = 0; step <= 25; step++) {  // a fifth of a second
      const double angle = (135 + 2.7 * (from + (target - from) * step / 25.0)) * M_PI / 180;
      pointer_event(pointer, dial->coords.x1 + lv_obj_get_width(dial) / 2 + static_cast<int>(r * std::cos(angle)),
                    dial->coords.y1 + lv_obj_get_width(dial) / 2 + static_cast<int>(r * std::sin(angle)),
                    LV_INDEV_STATE_PRESSED);
      usleep(8000);
    }
    pointer_event(pointer, pointer_input.point.x, pointer_input.point.y, LV_INDEV_STATE_RELEASED);
    assert(std::abs(sent - target) <= 1);
  }
  delete_pointer(pointer);
  lv_obj_delete(body);
}

// A Creator 5 with an ACE: four slots for the first head, three heads of their
// own, and then eight heads without a unit.
static void test_extruder_tools(KWebSocketClient &ws, std::mutex &lock) {
  const auto objects = [](int heads) {
    json names = json::array({"extruder"});
    for (int i = 1; i < heads; i++) {
      names.push_back("extruder" + std::to_string(i));
    }
    json data = {{"objects", names}};
    State::get_instance()->set_data("printer_objs", data, "");
  };
  objects(4);
  {
    ExtruderPanel panel(ws, lock);
    std::vector<int> loaded;
    panel.can_load = [](int slot) { return slot == 2; };
    panel.can_unload = [](int) { return false; };
    panel.load_slot = [&loaded](int slot) { loaded.push_back(slot); };
    std::vector<MmuSlot> slots(7);
    const char *maps[] = {"T0", "T4", "T5", "T6"};
    for (int i = 0; i < 7; i++) {
      slots[i].direct = i > 3;
      slots[i].head = i > 3 ? i - 3 : 0;
      slots[i].map = i > 3 ? "T" + std::to_string(i - 3) : maps[i];
      slots[i].name = i > 3 ? "Head" : "ACE " + std::to_string(i + 1);
    }
    panel.set_slots(slots);
    panel.foreground();
    auto *page = panel.get_container();
    auto *heads = lv_obj_get_child(lv_obj_get_child(page, 1), 0);
    const auto text = [&](int i) { return std::string(lv_label_get_text(lv_obj_get_child(lv_obj_get_child(heads, i), 0))); };
    assert(lv_obj_get_child_count(heads) == 7);
    for (int i = 0; i < 7; i++) {
      assert(text(i) == "T" + std::to_string(i));
    }
    const auto button = [page](const char *name) { return lv_obj_get_parent(find_label(page, name)); };
    assert(lv_obj_has_state(button("Load"), LV_STATE_DISABLED));  // nothing in the first
    lv_obj_send_event(lv_obj_get_child(heads, 5), LV_EVENT_CLICKED, nullptr);
    assert(requests.empty());  // its head is in use: picking it moves nothing
    assert(!lv_obj_has_state(button("Load"), LV_STATE_DISABLED));
    lv_obj_send_event(button("Load"), LV_EVENT_CLICKED, nullptr);
    lv_obj_send_event(button("Load"), LV_EVENT_CLICKED, nullptr);  // a bounce
    assert(loaded == std::vector<int>{2} && requests.empty());
    lv_obj_send_event(lv_obj_get_child(heads, 3), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"] == "ACTIVATE_EXTRUDER EXTRUDER=extruder3");

    // a temperature of one's own goes to the head in use
    json limits = {{"configfile", {{"settings", {{"extruder", {{"min_temp", -200.0}, {"max_temp", 350.0}}}}}}}};
    State::get_instance()->set_data("printer_state", limits, "");
    lv_obj_send_event(button("Custom"), LV_EVENT_CLICKED, nullptr);
    auto *pad = lv_obj_get_child(page, -1);
    lv_textarea_set_text(lv_obj_get_child(pad, 0), "235");
    lv_obj_send_event(lv_obj_get_child(pad, 0), LV_EVENT_READY, nullptr);
    assert(take("printer.gcode.script").params["script"] == "SET_HEATER_TEMPERATURE HEATER=extruder TARGET=235");
    assert(lv_obj_is_hidden(pad));
    // more than the head allows is put right, and sent only when confirmed
    lv_obj_send_event(button("Custom"), LV_EVENT_CLICKED, nullptr);
    lv_textarea_set_text(lv_obj_get_child(pad, 0), "999");
    lv_obj_send_event(lv_obj_get_child(pad, 0), LV_EVENT_READY, nullptr);
    assert(requests.empty());
    lv_obj_send_event(lv_obj_get_child(pad, 0), LV_EVENT_READY, nullptr);
    assert(take("printer.gcode.script").params["script"] == "SET_HEATER_TEMPERATURE HEATER=extruder TARGET=350");

    // a slot given another head's number goes by its own name
    slots[1].map = "T2";
    panel.set_slots(slots);
    assert(find_label(heads, "ACE 2") && find_label(heads, "T2"));

    panel.background();
    panel.set_slots({});
    objects(8);
    panel.foreground();
    assert(lv_obj_get_child_count(heads) == 8 && text(7) == "T7");
    lv_obj_send_event(lv_obj_get_child(heads, 7), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"] == "ACTIVATE_EXTRUDER EXTRUDER=extruder7");
    ws.unregister_notify_update(&panel);
  }
  State::get_instance()->reset();
}

// A cold nozzle is offered the heat its filament wants, and nothing to push.
static void test_cold_nozzle(KWebSocketClient &ws, std::mutex &lock) {
  json objects = {{"objects", {"extruder"}}};
  State::get_instance()->set_data("printer_objs", objects, "");
  const auto heater = [](int temperature, int target) {
    return json{{"params", {{{"extruder", {{"temperature", temperature}, {"target", target}}}}}}};
  };
  {
    ExtruderPanel panel(ws, lock);
    std::vector<MmuSlot> slots(1);
    slots[0].direct = true;
    slots[0].head = 0;
    slots[0].material = "PETG-CF";
    slots[0].tool_loaded = true;
    panel.set_slots(slots);
    panel.foreground();
    auto *page = panel.get_container();
    const auto button = [page](const char *name) { return lv_obj_get_parent(find_label(page, name)); };
    const auto shown = [&](const char *name) { return !lv_obj_is_hidden(button(name)); };
    assert(find_label(page, "PETG-CF"));
    assert(shown("Heat to 240°") && !shown("Extrude") && !shown("Retract"));
    slots[0].material = "PC-CF";  // as PC of "PC/HT"
    panel.set_slots(slots);
    assert(shown("Heat to 275°"));
    slots[0].material = "PETG-CF";
    panel.set_slots(slots);
    lv_obj_send_event(button("Heat to 240°"), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"] == "SET_HEATER_TEMPERATURE HEATER=extruder TARGET=240");
    json heating = heater(100, 240);
    panel.consume(heating);
    assert(!lv_obj_is_clickable(button("Heating to 240°")));
    json ready = heater(238, 240);
    panel.consume(ready);
    assert(shown("Extrude") && shown("Retract"));
    lv_obj_send_event(button("Extrude"), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"].get<std::string>().find("EXTRUDER_TEMP=240") != std::string::npos);
    // still warm from something else: too low a target is not what to extrude at
    json standby = heater(200, 60);
    panel.consume(standby);
    lv_obj_send_event(button("Load"), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"].get<std::string>().find("240") != std::string::npos);
    slots[0].tool_loaded = false;
    panel.set_slots(slots);
    assert(find_label(page, "Empty") && !find_label(page, "PETG-CF"));
  }
  State::get_instance()->reset();
}

static void test_move_area() {
  Travel t;
  t.low = {-2, -5, 0};
  t.high = {310, 260, 270};
  t.homed = {true, true, true};
  const auto area = [&](const char *setting, double docks) {
    t.allow(setting, docks);
    return std::array<double, 4>{t.from[0], t.to[0], t.from[1], t.to[1]};
  };
  using Area = std::array<double, 4>;
  const Area automatic = {-2, 257, -5, 260};
  assert(area("", 310) == (Area{-2, 310, -5, 260}));
  assert(area("", 257) == automatic);
  // what is no area at all
  for (const char *bad : {"x", "1,2,3", "1,2,3,4,5", "10,20,30,40mm", "100,50,0,200", "0,nan,0,200", "0,0,0,0",
                          "400,500,0,200", "0;250;0;250"}) {
    assert(area(bad, 257) == automatic);
  }
  assert(area("0, 250.5, 10, 200", 257) == (Area{0, 250.5, 10, 200}));
  assert(area("-999,999,-999,999", 257) == (Area{-2, 310, -5, 260}));  // no wider than the axes

  area("0,257,10,200", 257);
  t.at = {250, 100, 20};
  assert(t.clamp(0, 300) == 257 && t.clamp(1, 0) == 10 && !t.allows(258, 100) && t.allows(257, 200));
  // a step is cut short at the edge, and there is none from there on
  assert(t.step(0, 5) == 255 && t.step(0, 50) == 257 && t.step(0, -50) == 200 && t.step(1, -100) == 10);
  t.at[0] = 257;
  assert(t.step(0, 0.1) == 257 && t.step(0, -0.1) < 257);
  // in the no-go part in both: back in X, then back in Y
  t.at = {300, 250, 20};
  assert(t.step(0, 1) == 300 && t.step(0, -10) == 290 && t.step(0, -100) == 200);
  assert(t.step(1, 10) == 250 && t.step(1, -10) == 250);
  t.at[0] = 100;
  assert(t.step(0, 10) == 100 && t.step(1, 10) == 250 && t.step(1, -10) == 240);
  t.homed[1] = false;  // where it is means nothing yet
  assert(t.step(0, 10) == 110);
}

// The bed map sends the nozzle only inside the limits, up before across, and is
// there only while the printer is homed and idle.
static void test_bed_map(KWebSocketClient &ws, std::mutex &lock) {
  const auto report = [](const char *homed, const char *state, double x, double z, bool docks) {
    // a head 5 mm to the side of the machine's own position, 1 mm lower
    json now = {{"gcode_move", {{"gcode_position", {x, 100.0, z, 0.0}}}},
                {"print_stats", {{"state", state}}},
                {"toolhead", {{"position", {x + 5, 100.0, z + 1, 0.0}}, {"homed_axes", homed},
                              {"axis_minimum", {-2.0, -5.0, -10.0, 0.0}}, {"axis_maximum", {310.0, 260.0, 270.0, 0.0}}}}};
    if (docks) {
      now["creator5_toolchanger"] = {{"prep_approach_x", 250.0}};
    }
    State::get_instance()->reset();
    State::get_instance()->set_data("printer_state", now, "");
  };
  report("xyz", "standby", 20, 2, false);
  Travel travel{};
  assert(Travel::read(&travel));
  assert(travel.low[0] == -7 && travel.high[0] == 305 && travel.low[2] == 0);
  const auto moves = [](const std::string &script) {
    const auto start = script.find("G90\n") + 4;
    return script.substr(start, script.rfind("\nRESTORE") - start);
  };
  assert(moves(travel.to_xy(100, 50)) == "G1 Z10 F600\nG1 X100 Y50 F7800");
  assert(moves(travel.to_xy(999, -999)) == "G1 Z10 F600\nG1 X305 Y-5 F7800");
  report("xyz", "standby", 280, 2, true);  // beside the docks: up, then along X alone
  assert(Travel::read(&travel));
  assert(travel.high[0] == 305 && travel.to[0] == 250);
  assert(moves(travel.to_xy(290, 50)) == "G1 Z10 F600\nG1 X250 F7800\nG1 X250 Y50 F7800");
  json silent = {{"creator5_toolchanger", {{"prep_approach_x", nullptr}}}};  // one that does not say
  State::get_instance()->set_data("printer_state", silent, "");
  assert(Travel::read(&travel) && travel.to[0] == 257);

  {
    HomingPanel panel(ws, lock);
    auto *root = panel.get_container();
    const auto page = [] { return find_label(lv_screen_active(), "Move to position") != nullptr; };
    const auto open = [&](const char *coordinates) {
      auto *tile = lv_obj_get_parent(find_label(root, coordinates));
      if (!lv_obj_has_state(tile, LV_STATE_DISABLED)) {  // as a finger finds it
        lv_obj_send_event(tile, LV_EVENT_CLICKED, nullptr);
      }
      return page();
    };
    for (const char *homed : {"", "xy"}) {
      report(homed, "standby", 20, 2, false);
      panel.foreground();
      assert(!open("X --\nY --\nZ --"));
      assert((find_label(root, "Home the printer first to move it") != nullptr) == (homed[0] == '\0'));
    }
    report("xyz", "paused", 20, 2, false);
    panel.foreground();
    assert(!open("X 20.0\nY 100.0\nZ 2.0"));

    report("xyz", "standby", 20, 2, false);
    panel.foreground();
    assert(open("X 20.0\nY 100.0\nZ 2.0"));
    lv_obj_send_event(lv_obj_get_parent(find_label(lv_screen_active(), "Rear")), LV_EVENT_CLICKED, nullptr);
    assert(moves(take("printer.gcode.script").params["script"]) == "G1 Z10 F600\nG1 X149 Y250 F7800");
    // a print from elsewhere, or motors switched off, takes it away
    panel.set_allowed(false);
    assert(!page());
    panel.set_allowed(true);
    assert(open("X 20.0\nY 100.0\nZ 2.0"));
    report("", "standby", 20, 2, false);
    json off = {{"params", {{{"toolhead", {{"homed_axes", ""}}}}}}};
    panel.consume(off);
    assert(!page());

    // taps faster than Klipper tells where it is stop at the edge
    const auto key = [root](const char *name) { return lv_obj_get_parent(find_label(root, name)); };
    const auto usable = [&](const char *name) { return !lv_obj_has_state(key(name), LV_STATE_DISABLED); };
    report("xyz", "standby", 248.5, 20, true);
    panel.foreground();
    for (int i = 0; i < 3; i++) {
      lv_obj_send_event(key("X+"), LV_EVENT_CLICKED, nullptr);
    }
    assert(moves(take("printer.gcode.script").params["script"]) == "G1 X249.5 F7800");
    assert(moves(take("printer.gcode.script").params["script"]) == "G1 X250 F7800");
    assert(requests.empty());
    report("xyz", "standby", 250, 20, true);
    panel.foreground();
    assert(!usable("X+") && usable("X-") && usable("Y+") && usable("Y-"));
    report("xyz", "standby", 280, 20, true);
    panel.foreground();
    assert(!usable("X+") && usable("X-") && !usable("Y+") && !usable("Y-") && usable("Z+"));
    lv_obj_delete(root);  // its parent's, as a page of the home screen
  }
  State::get_instance()->reset();
}

static void test_heat_eta() {
  uint32_t now = 0xFFFFFFFF - 30000;  // the clock runs over on the way
  HeatEta eta;
  // degrees a second, up to where; the most it said on the way
  const auto heat = [&](int from, int to, int target, double rate) {
    int most = 0;
    int last = 100;
    for (int value = from; value <= to; value++) {
      eta.update(value, target, now);
      if (eta.minutes() > 0) {
        assert(eta.minutes() <= last);  // a steady rise only ever counts down
        last = eta.minutes();
      }
      most = std::max(most, eta.minutes());
      now += static_cast<uint32_t>(1000 / rate);
    }
    return most;
  };
  eta.update(20, 0, now);
  assert(eta.minutes() == 0);
  assert(heat(20, 100, 100, 0.25) == 5);  // (98 - 20 - some to measure by) * 4 s
  assert(eta.minutes() == 0);            // there
  eta.update(97, 100, now);
  assert(eta.minutes() == 0);            // a dip while it holds
  assert(heat(25, 60, 220, 3) == 1);
  eta.update(60, 0, now);
  assert(eta.minutes() == 0);
  // one that gets nowhere has no time to tell
  eta.update(60, 220, now);
  for (int i = 0; i < 10; i++) {
    now += 30000;
    eta.update(60 - i % 2, 220, now);
    assert(eta.minutes() == 0);
  }
}


// What the page of the running print says when it stops, and the fine tuning
// of a printer that takes its time to answer.
static void test_print_status(KWebSocketClient &ws, std::mutex &lock) {
  json printer = {{"objects", json::array({"extruder", "extruder1"})}};
  State::get_instance()->set_data("printer_objs", printer, "");
  auto *status = new PrintStatusPanel(ws, lock, lv_screen_active());  // for the whole run, as on the printer
  const auto update = [&](json patch) {
    State::get_instance()->set_data("printer_state", patch, "");
    json j = {{"params", json::array({patch})}};
    status->consume(j);
    status->get_finetune_panel().consume(j);
    lv_obj_update_layout(lv_screen_active());
  };
  auto *page = status->get_container();
  const auto has = [](lv_obj_t *root, const char *text) { return find_label(root, text) != nullptr; };
  const auto shown = [page](const char *name) {
    return !lv_obj_is_hidden(lv_obj_get_parent(find_label(page, name)));
  };
  update({{"toolhead", {{"extruder", "extruder1"}}},
          {"extruder1", {{"target", 210}, {"temperature", 210}, {"pressure_advance", 0.04}}},
          {"configfile", {{"settings", {{"extruder1", {{"pressure_advance", 0.04}}}}}}},
          {"creator5_toolchanger", {{"dock_positions", json::array()}}},
          {"gcode_move", {{"homing_origin", {0, 0, 2.86, 0}}, {"speed_factor", 1.15}, {"extrude_factor", 1.0}}},
          {"filament_switch_sensor extruder0_tool_start", {{"filament_detected", false}}},
          {"filament_switch_sensor extruder1_tool_start", {{"filament_detected", true}}},
          {"print_stats", {{"state", "printing"}, {"filename", "a.gcode"}, {"filament_used", 0}}}});
  auto file = take("server.files.metadata");
  json details = {{"result", {{"filament_total", 2000.0}, {"filament_weight_total", 6.0},
                              {"thumbnails", json::array()}}}};
  file.callback(details);
  assert(has(page, "Printing"));

  // an empty head that does not print is no reason, the printing one's is
  update({{"print_stats", {{"state", "paused"}}}});
  assert(has(page, "Paused"));
  update({{"display_status", {{"message", "Swap to red"}}}});
  assert(has(page, "Paused  •  Swap to red"));
  update({{"filament_switch_sensor extruder1_tool_start", {{"filament_detected", false}}}});
  assert(has(page, "Paused  •  T1 is out of filament"));
  update({{"AFC", {{"error_state", true}}}});
  assert(has(page, "Paused  •  Filament system error"));
  update({{"AFC", {{"error_state", false}}}, {"c5_motion_guard", {{"action", "pause"}, {"tripped", "X"}}}});
  assert(has(page, "Paused  •  Skipped steps"));
  // the guard stays tripped, but that pause is over
  update({{"print_stats", {{"state", "printing"}}},
          {"filament_switch_sensor extruder1_tool_start", {{"filament_detected", true}}}});
  assert(has(page, "Printing"));
  update({{"print_stats", {{"state", "paused"}}}});
  assert(has(page, "Paused"));
  lv_obj_send_event(lv_obj_get_parent(find_label(page, "Resume")), LV_EVENT_CLICKED, nullptr);
  take("printer.print.resume");
  update({{"print_stats", {{"state", "printing"}}}});

  auto *tune = status->get_finetune_panel().get_container();
  status->get_finetune_panel().foreground();
  const auto row = [tune](const char *name) { return lv_obj_get_parent(lv_obj_get_parent(find_label(tune, name))); };
  // 0 and 1: a card's - and +, 2: its Reset
  const auto tap = [&](const char *name, int which) {
    auto *button = which == 2 ? lv_obj_get_child(lv_obj_get_child(row(name), 0), 2)
                              : lv_obj_get_child(lv_obj_get_child(row(name), 1), which == 0 ? 0 : 2);
    assert(!lv_obj_has_state(button, LV_STATE_DISABLED));
    lv_obj_send_event(button, LV_EVENT_CLICKED, nullptr);
  };
  const auto script = [] { return take("printer.gcode.script").params["script"].get<std::string>(); };
  json ok = {{"result", "ok"}}, refused = {{"error", {{"message", "no"}}}};
  assert(has(tune, "115%"));
  tap("Speed", 1);
  tap("Speed", 1);  // before the first is answered
  assert(has(tune, "117%"));
  auto first = take("printer.gcode.script");
  auto second = take("printer.gcode.script");
  assert(first.params["script"] == "M220 S116" && second.params["script"] == "M220 S117");
  first.callback(ok);
  update({{"gcode_move", {{"speed_factor", 1.16}}}});  // on its way
  assert(has(tune, "117%"));
  second.callback(refused);
  assert(has(tune, "116%"));
  lv_obj_send_event(find_label(tune, "116%"), LV_EVENT_CLICKED, nullptr);
  assert(script() == "M220 S100");

  // the nozzle's own offset is not a change, and Reset never goes to zero
  assert(has(tune, "0 mm"));
  tap("Z offset", 0);
  tap("Z offset", 0);
  const bool notes = screen_width > 480;  // a small screen has no room for them
  assert(has(tune, "-0.02 mm") && has(tune, "Saved") == notes);
  take("printer.gcode.script").callback(ok);
  take("printer.gcode.script").callback(refused);
  assert(has(tune, "-0.01 mm"));
  tap("Z offset", 2);
  assert(script() == "SET_GCODE_OFFSET Z_ADJUST=+0.010 MOVE=1" && has(tune, "0 mm"));
  tap("Pressure adv.", 1);
  assert(script() == "SET_PRESSURE_ADVANCE ADVANCE=0.05" && has(tune, "Default: 0.04") == notes);

  update({{"print_stats", {{"state", "complete"}, {"filament_used", 1000.0}}}});
  assert(has(page, "Print complete") && has(page, "3.0 g  •  1.00 m"));
  assert(shown("Print again") && shown("Cooldown") && !shown("Pause"));
  update({{"extruder1", {{"target", 0}}}});
  assert(!shown("Cooldown"));

  // The display sleeps from here: only the state arrives as it changes, the rest comes
  // merged on waking up. Another print began and is still going...
  const auto asleep = [&](std::initializer_list<const char *> states, const char *file) {
    for (const char *state : states) {
      status->note_state(state);
    }
    json patch = {{"print_stats", {{"state", *(states.end() - 1)}, {"filename", file}}}};
    update(patch);
  };
  update({{"print_stats", {{"state", "printing"}, {"filename", "b.gcode"}}}});
  auto late = take("server.files.metadata");
  asleep({"complete", "standby", "printing"}, "c.gcode");
  assert(has(page, "c") && !has(page, "b") && has(page, "Printing"));
  assert(take("server.files.metadata").params["filename"] == "c.gcode");
  json layers_of_b = {{"result", {{"layer_count", 77}, {"thumbnails", json::array()}}}};
  late.callback(layers_of_b);  // the answer about the one before
  update({{"print_stats", {{"print_duration", 1}}}});
  assert(!has(page, "0 / 77"));
  // ... or is paused, or done as well
  asleep({"cancelled", "printing", "paused"}, "d.gcode");
  assert(has(page, "d") && shown("Resume") && !shown("Pause"));
  assert(take("server.files.metadata").params["filename"] == "d.gcode");
  asleep({"printing", "complete", "printing", "complete"}, "e.gcode");
  assert(has(page, "e") && has(page, "Print complete") && status->is_foreground());
  assert(take("server.files.metadata").params["filename"] == "e.gcode");
  // waking up during the same print changes nothing
  update({{"print_stats", {{"state", "printing"}, {"filename", "f.gcode"}}}});
  take("server.files.metadata");
  asleep({"paused", "printing"}, "f.gcode");
  assert(has(page, "f") && requests.empty());

  status->background();
  requests.clear();
  State::get_instance()->reset();
}

static void test_snake() {
  SnakeGame snake;
  snake.open();
  // round and round in a square it cannot catch its own four cells
  for (int i = 0; i < 40; i++) {
    const int turns[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
    snake.turn(turns[i % 4][0], turns[i % 4][1]);
    snake.step();
    lv_refr_now(nullptr);
  }
  assert(!snake.over() || snake.score() > 0);
  // it eats on its way across every row, and in the end meets itself
  for (int i = 0; i < 200000 && !snake.over(); i++) {
    snake.turn(i % 61 == 0 ? 0 : 1, i % 61 == 0 ? 1 : 0);
    snake.step();
  }
  assert(snake.score() > 0);
  snake.close();
}

static void test_stack() {
  StackGame stack;
  stack.open();
  stack.drop();  // at the edge, half way off the first layer or more
  for (int i = 0; i < 5000 && !stack.over(); i++) {
    stack.step();
    if (i % 7 == 0) {
      stack.drop();
    }
    lv_refr_now(nullptr);
  }
  assert(stack.over());
  stack.drop();  // again
  assert(!stack.over() && stack.score() == 0);
  stack.close();
}

static void test_easter_eggs() {
  assert(EasterEggs::answer("Hello  there!") == "General Kenobi!");
  assert(EasterEggs::answer("I LOVE YOU ") == "I know.");
  assert(!EasterEggs::answer("tell me a joke").empty());
  for (void (*show)() : {Party::confetti, Party::benchy, Party::spaghetti, Party::eyes, Party::bell}) {
    show();
    assert(Party::showing());
    int steps = 0;
    for (; Party::showing() && steps < 2000; steps++) {
      Party::step();
      lv_refr_now(nullptr);
    }
    assert(!Party::showing() && steps > 60);  // it ends by itself
  }
  Party::benchy();
  Party::eyes();  // in the middle of another
  Party::stop();
  assert(!Party::showing());
  for (const char *gcode : {"", "G28", "HELLO", "M117 hello", "SET_HEATER_TEMPERATURE HEATER=extruder TARGET=42"}) {
    assert(EasterEggs::answer(gcode).empty());
  }
}

static void test_background() {
  assert(std::string(KUtils::holiday_greeting(2026, 12, 24)) == "Merry Christmas!");
  assert(std::string(KUtils::holiday_greeting(2026, 1, 1)) == "Happy New Year!");
  assert(KUtils::holiday_greeting(2026, 12, 27) == nullptr && KUtils::holiday_greeting(2026, 1, 31) == nullptr);
  assert(std::string(KUtils::holiday_greeting(2026, 5, 4)) == "May the 4th be with you!");
  assert(std::string(KUtils::holiday_greeting(2026, 11, 13)) == "Friday the 13th. Fingers crossed!");
  assert(KUtils::holiday_greeting(2026, 12, 13) == nullptr);
  for (const auto &[year, month, day] : {std::tuple{2024, 3, 31}, {2025, 4, 20}, {2026, 4, 5}, {2027, 3, 28}, {2038, 4, 25}}) {
    assert(KUtils::is_easter(year, month, day) && !KUtils::is_easter(year, month, day - 1));
  }
  assert(KUtils::is_easter(2024, 4, 1) && !KUtils::is_easter(2024, 4, 2));
  assert(!Background::moving());  // off unless one is chosen
  Background::set_date(2026, 12, 24);  // a day the first one moves on
  for (size_t i = 0; i < std::size(Background::STYLES); i++) {
    Background::set_style(Background::STYLES[i].name);
    if (!Background::enabled()) {
      continue;
    }
    assert(Background::style() == static_cast<int>(i) && Background::moving());
    for (int pass = 0; pass < 200; pass++) {  // long enough to cross the edges
      lv_timer_t *timer = lv_timer_get_next(nullptr);
      timer->timer_cb(timer);  // the newest is first
      lv_refr_now(nullptr);
    }
    Background::set_printing(true);
    assert(!Background::moving());  // the print needs the processor
    Background::set_pause_in_print(false);
    assert(Background::moving());  // unless it was chosen to go on
    Background::set_pause_in_print(true);
    assert(!Background::moving());
    Background::set_asleep(true);
    Background::set_printing(false);
    assert(!Background::moving());
    Background::set_asleep(false);
    assert(Background::moving());
  }
  Background::set_style("no such style");
  assert(!Background::enabled() && !Background::moving());
  // left to itself it goes by the day, and is nothing while that is not known
  Background::set_style("auto");
  const auto on = [](int month, int day) {
    Background::set_date(2026, month, day);
    return std::string(Background::shown());
  };
  assert(on(0, 0) == "none" && !Background::moving());
  assert(on(10, 30) == "none" && on(11, 1) == "snow" && on(12, 24) == "snow" && on(2, 29) == "snow");
  assert(on(3, 1) == "rain" && on(5, 31) == "rain" && on(6, 1) == "none");
  assert(on(11, 1) == "snow" && Background::moving());
  assert(on(4, 5) == "eggs" && on(4, 7) == "rain");
  assert(on(2, 14) == "hearts" && on(10, 31) == "pumpkins");
  assert(on(12, 31) == "fireworks" && on(1, 1) == "fireworks" && on(1, 2) == "snow");
  Background::set_style("rain");
  assert(on(1, 1) == "rain");  // one that was picked stays
  Background::set_style("none");
  assert(on(1, 1) == "none" && !Background::moving());
}

static void test_sleep_animations() {
  auto *spinner = lv_spinner_create(lv_screen_active());
  auto *animation = lv_anim_get(spinner, nullptr);
  assert(animation != nullptr);
  const auto paused_time = animation->act_time;
  GuppyScreen::pause_animations(true);
  // If another callback resumes the animation timer, it is already due.
  lv_timer_ready(lv_anim_get_timer());

  int touch_reads = 0;
  auto *pointer = lv_indev_create();
  lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
  lv_indev_set_user_data(pointer, &touch_reads);
  lv_indev_set_read_cb(pointer, [](lv_indev_t *indev, lv_indev_data_t *data) {
    ++*static_cast<int *>(lv_indev_get_user_data(indev));
    data->state = LV_INDEV_STATE_RELEASED;
  });
  lv_timer_ready(lv_indev_get_read_timer(pointer));

  struct Update {
    lv_obj_t *spinner = nullptr;
    int calls = 0;
  } update;
  auto *timer = lv_timer_create([](lv_timer_t *timer) {
    auto *update = static_cast<Update *>(timer->user_data);
    ++update->calls;
    // A metadata/UI update can create animations after the loop paused them.
    update->spinner = lv_spinner_create(lv_screen_active());
  }, 1, &update);
  lv_timer_set_repeat_count(timer, 1);
  lv_timer_ready(timer);
  lv_timer_handler();
  assert(update.calls == 1 && touch_reads > 0);
  assert(lv_anim_get_timer()->paused);
  assert(animation->act_time == paused_time);
  auto *added_animation = lv_anim_get(update.spinner, nullptr);
  assert(added_animation != nullptr && added_animation->act_time == 0);

  usleep(40000);
  lv_timer_handler();
  assert(animation->act_time == paused_time && added_animation->act_time == 0);
  GuppyScreen::pause_animations(false);
  assert(!lv_anim_get_timer()->paused);
  usleep(40000);
  lv_timer_handler();
  assert(animation->act_time > paused_time && added_animation->act_time > 0);

  GuppyScreen::pause_animations(true);
  lv_obj_delete(spinner);
  lv_obj_delete(update.spinner);
  delete_pointer(pointer);
  GuppyScreen::pause_animations(false);
  assert(lv_anim_count_running() == 0 && lv_anim_get_timer()->paused);
  std::puts("display sleep pauses animations while input and UI timers keep running");
}

static void test_tile_captions(PrintPanel &panel, PrintStatusPanel &status) {
  // 14:35 on some day, then past midnight and three days on
  const int64_t now = 20000LL * 86400 + 14 * 3600 + 35 * 60;
  assert(KUtils::finish_text(now, now + 600, true) == "14:45");
  assert(KUtils::finish_text(now, now + 600, false) == "2:45 pm");
  assert(KUtils::finish_text(now, now + 10 * 3600, true) == "0:35 +1d");
  assert(KUtils::finish_text(now, now + 72 * 3600, false) == "2:35 pm +3d");
  struct Example {
    std::string filename;
    std::string caption;
    std::string material;
    json metadata_type;
    int seconds = 123;
    std::string time = "2m3s";
  };
  const std::vector<Example> examples = {
    {"pizza-Body_PLA_37m33s.gcode", "pizza-Body", "PLA", "PETG", 2253, "37m33s"},
    {"part_with_x_PETG-CF_2h7m.gcode", "part_with_x", "PETG-CF", "PETG-CF", 7620, "2h7m"},
    {"tower_PA6-CF_1d2h3m4s.gcode", "tower", "PA6-CF", "PA6-CF", 93784, "1d2h"},
    {"clip_PLA+_45s.gcode", "clip", "PLA+", "PLA+", 45, "45s"},
    {"part_ASA-Aero_2h.gcode", "part", "ASA-Aero", "ASA-Aero"},
    {"part_ABS_0s.GCODE", "part", "ABS", "ABS"},
    {"version.v2_PLA_37m.gcode", "version.v2", "PLA", "PLA"},
    {"plain_part.gcode", "plain_part", "TPU", "TPU"},
    {"part_PLA_37m33s_extra.gcode", "part_PLA_37m33s_extra", "PLA", "PLA"},
    {"part_PLA_37m_bad.gcode", "part_PLA_37m_bad", "PLA", "PLA"},
    {"part_PLA_.gcode", "part_PLA_", "PLA", "PLA"},
    {"part_lower_37m33s.gcode", "part_lower_37m33s", "PLA", "PLA"},
    {"part_37m33s.gcode", "part_37m33s", "PLA", "PLA"},
    {"mixed.gcode", "mixed", "PLA/PETG", json::array({"PLA", "PLA", "PETG"})},
    {"mixed.gcode", "mixed", "PLA/PETG", "[\"PLA\", \"PLA\", \"PETG\"]"},
    {"mixed.gcode", "mixed", "PLA/PETG", "PLA; PETG"},
    {"unknown.gcode", "unknown", "Unknown", nullptr},
  };
  bool check_start_path = true;
  for (const auto &example : examples) {
    const std::string path = "USB/models/" + example.filename;
    reply_files({{"result", json::array({{{"path", path}, {"modified", 1000}, {"size", 1024}}})}});
    auto *name = label(example.caption.c_str());
    auto *card = lv_obj_get_parent(name);
    auto *footer = lv_obj_get_child(card, -1);
    if (check_start_path) {
      assert(find_label(footer, "PLA")); // parsed material appears before metadata arrives
    }
    assert(requests.front().params["filename"] == path);
    auto details = metadata(example.seconds);
    details["result"]["filament_type"] = example.metadata_type;
    reply("server.files.metadata", details);
    assert(requests.empty());
    assert(says(name, example.caption.c_str()));
    auto *material = find_label(footer, example.material.c_str());
    auto *time = find_label(footer, example.time.c_str());
    auto *weight = find_label(footer, "4.5 g");
    assert(material && time && weight);
    lv_obj_update_layout(footer);
    // All three fields share the second line, without hiding time or weight.
    assert(lv_obj_get_y(material) == lv_obj_get_y(time));
    assert(lv_obj_get_y(time) == lv_obj_get_y(weight));
    assert(lv_obj_get_x(material) + lv_obj_get_width(material) <= lv_obj_get_x(time));
    assert(lv_obj_get_x(time) + lv_obj_get_width(time) <= lv_obj_get_x(weight));
    assert(lv_obj_get_x(weight) + lv_obj_get_width(weight) <=
        lv_obj_get_width(footer) - lv_obj_get_style_pad_right(footer, LV_PART_MAIN));
    if (check_start_path) {
      click(example.caption.c_str());
      assert(find_label(lv_layer_top(), path.c_str()));
      click("Print");
      assert(take("printer.print.start").params["filename"] == path);
      status.background();
      check_start_path = false;
    }
    panel.background();
    panel.foreground();
  }

  const std::string long_name = "a_very_long_model_name_that_should_scroll_across_the_tile_instead_of_being_shortened";
  const std::string long_path = long_name + "_PLA_37m33s.gcode";
  const std::string last_name = "another_long_model_name_in_a_folder_that_only_animates_when_scrolled_into_view";
  const std::string last_material = "A-MATERIAL-NAME-WIDER-THAN-THE-TILE";
  auto listing = file_list();
  listing["result"][1]["path"] = long_path;
  listing["result"][0]["path"] = "parts/" + last_name + "_" + last_material + "_1h2m.gcode";
  reply_files(listing);
  lv_obj_update_layout(panel_root);
  // a name too long for its card gets smaller and then dots; nothing slides
  auto *first = lv_obj_get_child(lv_obj_get_parent(label("part_1")), -2);
  auto *grid = lv_obj_get_parent(lv_obj_get_parent(first));
  auto *long_card = lv_obj_get_child(grid, 0);
  auto *long_label = lv_obj_get_child(long_card, -2);
  assert(std::strncmp(lv_label_get_text(long_label), "a_very_long", 11) == 0);
  assert(lv_obj_get_style_text_font(long_label, LV_PART_MAIN)->line_height <= lv_obj_get_style_text_font(first, LV_PART_MAIN)->line_height);
  assert(lv_obj_get_height(long_label) == lv_obj_get_height(first));
  assert(!lv_anim_get(long_label, nullptr));
  // its own page has the whole name
  lv_obj_send_event(long_card, LV_EVENT_CLICKED, nullptr);
  auto *modal_name = find_label(lv_layer_top(), long_path.c_str());
  assert(modal_name);
  lv_obj_update_layout(lv_layer_top());
  assert(lv_obj_get_height(modal_name) > lv_font_get_line_height(lv_obj_get_style_text_font(modal_name, LV_PART_MAIN)));
  reply("server.files.metadata", metadata());
  assert(std::strcmp(lv_label_get_text(modal_name), long_path.c_str()) == 0);
  click("Back");
  lv_obj_scroll_to_y(grid, LV_COORD_MAX, LV_ANIM_OFF);
  auto pending = take("server.files.metadata");
  panel.background();
  auto stale = metadata();
  pending.callback(stale);
  assert(requests.empty());
  panel.foreground();
}

// A picture as LVGL draws it, and whether it is kept for the next time.
struct Decoded {
  explicit Decoded(const void *source) {
    ok = source != nullptr && lv_image_decoder_open(&dsc, source, nullptr) == LV_RESULT_OK && dsc.decoded != nullptr;
    if (ok) {
      w = dsc.header.w;
      h = dsc.header.h;
      pixels = dsc.decoded->data;
      lv_image_decoder_close(&dsc);  // it stays in the cache
    }
  }
  bool ok;
  int w = 0, h = 0;
  const void *pixels = nullptr;

 private:
  lv_image_decoder_dsc_t dsc{};
};
static bool cached(const std::string &source) {
  lv_image_cache_data_t key{};
  key.src_type = LV_IMAGE_SRC_FILE;
  key.src = source.c_str();
  auto *cache = LV_GLOBAL_DEFAULT()->img_cache;
  auto *entry = lv_cache_acquire(cache, &key, nullptr);
  if (entry != nullptr) {
    lv_cache_release(cache, entry, nullptr);
  }
  return entry != nullptr;
}

static void test_preview_size() {
  const std::string path = "/tmp/happyscreen-preview-" + std::to_string(getpid()) + ".png";
  // red on the left, see-through on the right, a line of white in the last row
  constexpr int W = 301, H = 200;
  std::vector<unsigned char> rgba(W * H * 4);
  for (int i = 0; i < W * H; i++) {
    const bool left = i % W < W / 2, last = i / W == H - 1;
    const unsigned char pixel[] = {255, static_cast<unsigned char>(last ? 255 : left ? 0 : 9), static_cast<unsigned char>(last ? 255 : left ? 0 : 99),
                                   static_cast<unsigned char>(last || left ? 255 : 0)};
    std::copy(pixel, pixel + 4, &rgba[i * 4]);
  }
  unsigned char *png = nullptr;
  size_t size = 0;
  assert(lodepng_encode32(&png, &size, rgba.data(), W, H) == 0);
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(png), size);
  lv_free(png);

  auto *img = lv_image_create(lv_screen_active());
  const auto decoded = [&] { return Decoded(lv_image_get_src(img)); };
  Preview::show(img, path, 0, 0);  // no room yet
  assert(lv_image_get_src(img) == nullptr);
  Preview::show(img, path, 125, 125);
  assert(Preview::path(img) == path && lv_image_get_scale(img) == LV_SCALE_NONE);  // nothing left to zoom
  auto entry = decoded();
  assert(entry.ok && entry.w == 120 && entry.h == 79);
  const auto *pixels = static_cast<const lv_color32_t *>(entry.pixels);
  const auto at = [&](int x, int y) { return pixels[y * 120 + x]; };
  assert(at(0, 0).red == 255 && at(0, 0).green == 0 && at(0, 0).alpha == 255 && at(119, 0).alpha == 0);
  // the edge fades, and keeps its colour: what cannot be seen does not count
  assert(at(59, 40).red == 255 && at(59, 40).green == 0 && at(60, 40).alpha < 128);
  assert(at(10, 78).green > 80 && at(10, 78).green < 120 && at(110, 78).alpha > 80 && at(110, 78).green == 255);
  // low and wide, then with more room than it needs
  Preview::show(img, path, 305, 55);
  entry = decoded();
  assert(entry.ok && entry.w == 75 && entry.h == 50);
  Preview::show(img, path, 455, 455);
  entry = decoded();
  assert(entry.ok && entry.w == 450 && entry.h == 299 && lv_image_get_scale(img) == LV_SCALE_NONE);
  const auto *large = static_cast<const lv_color32_t *>(entry.pixels);
  const auto in_large = [&](int x, int y) { return large[y * 450 + x]; };
  assert(in_large(0, 0).red == 255 && in_large(0, 0).green == 0 && in_large(0, 0).alpha == 255);
  assert(in_large(449, 0).alpha == 0 && in_large(449, 298).alpha == 255 && in_large(449, 298).green == 255);
  int faded = 0;  // the edge, still in its colour
  for (int x = 0; x < 450; x++) {
    const lv_color32_t p = in_large(x, 100);
    faded += p.alpha > 0 && p.alpha < 255;
    assert(p.alpha == 0 || (p.red == 255 && p.green == 0 && p.blue == 0));
  }
  assert(faded >= 1 && faded <= 2);
  Preview::show(img, path, 1000, 1000);  // twice its size and no more
  entry = decoded();
  assert(entry.ok && entry.w == 2 * W && entry.h == 2 * H);
  Preview::show(img, path, 455, 455);
  assert(decoded().ok);
  const std::string source = static_cast<const char *>(lv_image_get_src(img));
  assert(cached(source));
  Preview::forget(path);
  assert(!cached(source));
  // sliced again: another picture of the same name
  unsigned char *smaller = nullptr;
  assert(lodepng_encode32(&smaller, &size, rgba.data(), 40, 20) == 0);
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(smaller), size);
  lv_free(smaller);
  lv_image_set_src(img, nullptr);
  Preview::show(img, path, 455, 455);
  entry = decoded();
  assert(entry.ok && entry.w == 80 && entry.h == 40);
  Preview::forget(path);
  // gone, or not a picture
  std::ofstream(path) << "no";
  Preview::show(img, path, 125, 125);
  assert(!decoded().ok);
  std::remove(path.c_str());
  Preview::show(img, path, 135, 135);
  assert(!decoded().ok);
  lv_obj_delete(img);
  std::puts("preview size tests passed");
}

static void test_preview_cache(PrintPanel &panel) {
  char directory[] = "/tmp/grumpy-preview-cache-XXXXXX";
  assert(mkdtemp(directory));
  const std::string image_path = std::string(directory) + "/preview.png";
  unsigned char rgba[] = {40, 180, 100, 255};
  unsigned char *png = nullptr;
  size_t size = 0;
  assert(lodepng_encode32(&png, &size, rgba, 1, 1) == 0);
  {
    std::ofstream image_file(image_path, std::ios::binary);
    image_file.write(reinterpret_cast<const char *>(png), size);
  }
  lv_free(png);
  json roots = json::array({{{"name", "gcodes"}, {"path", directory}}});
  State::get_instance()->set_data("roots", roots, "");
  auto preview = metadata();
  preview["result"]["thumbnails"] = json::array({{{"width", 1}, {"height", 1}, {"relative_path", "preview.png"}}});
  json listing = {{"result", json::array({
      {{"path", "cache_0.gcode"}, {"modified", 1000.0}, {"size", 1024}},
      {{"path", "cache_1.gcode"}, {"modified", 999.0}, {"size", 1024}},
      {{"path", "cache_2.gcode"}, {"modified", 998.0}, {"size", 1024}}})}};
  auto load_previews = [&] {
    int count = 0;
    while (!requests.empty()) {
      const bool has_image = requests.front().params["filename"] == "cache_0.gcode";
      reply("server.files.metadata", has_image ? preview : metadata());
      ++count;
    }
    return count;
  };
  reply_files(listing);
  auto *loading_card = lv_obj_get_parent(label("cache_0"));
  auto *loading_spinner = find_spinner(loading_card);
  assert(loading_spinner && lv_anim_get(loading_spinner, nullptr));
  assert(load_previews() == 3);
  auto *card = lv_obj_get_parent(label("cache_0"));
  auto *grid = lv_obj_get_parent(card);
  assert(!find_spinner(grid)); // success, including files without previews, stops animation
  auto *image = lv_obj_get_child(lv_obj_get_child(card, 0), 0);
  const void *source = lv_image_get_src(image);
  assert(lv_image_src_get_type(source) == LV_IMAGE_SRC_FILE);
  const Decoded decoded(source);
  assert(decoded.ok);
  click("cache_0");
  click("Back");
  assert(requests.empty());

  click("cache_1");
  click("Delete");
  choose(lv_obj_get_parent(find_label(lv_layer_top(), "Delete file")), 1);
  auto deletion = take("server.files.delete_file");
  assert(deletion.params["path"] == "gcodes/cache_1.gcode");
  json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
  // Moonraker's notification and the delete reply can both request a refresh.
  panel.handle_file_list_change(changed);
  json deleted = {{"result", {{"action", "delete_file"}}}};
  deletion.callback(deleted);
  listing["result"].erase(1);
  reply_files(listing);
  reply_files(listing);
  assert(requests.empty()); // no metadata requests for surviving files
  assert(!find_spinner(grid)); // cached cards do not restart their spinners
  assert(lv_obj_get_child_count(grid) == 2);
  assert(lv_obj_get_parent(label("cache_0")) == card);
  assert(lv_image_get_src(image) == source);
  assert(Decoded(source).pixels == decoded.pixels);
  assert(find_label(card, "PLA"));
  assert(find_label(card, "2m3s"));

  // Modification times retain their subsecond precision; size also versions a file.
  for (const char *field : {"modified", "size"}) {
    listing["result"][0][field] = std::strcmp(field, "modified") == 0 ? 1000.25 : 2048.0;
    panel.handle_file_list_change(changed);
    reply_files(listing);
    assert(requests.size() == 1);
    assert(requests.front().params["filename"] == "cache_0.gcode");
    assert(find_spinner(card));
    reply("server.files.metadata", preview);
    assert(!find_spinner(grid));
    assert(requests.empty());
    assert(lv_obj_get_parent(label("cache_0")) == card);
  }
  const std::string shown = static_cast<const char *>(lv_image_get_src(image));
  assert(Decoded(shown.c_str()).ok && cached(shown));
  panel.background();
  assert(lv_obj_get_child_count(grid) == 0);
  assert(!cached(shown)); // decoded image memory was released
  panel.foreground();
  reply_files(listing);
  assert(load_previews() == 2); // a new visit starts with an empty cache

  // Neither late metadata nor a late list reply may repopulate a hidden panel.
  panel.background();
  panel.foreground();
  reply_files(listing);
  auto stale = take("server.files.metadata");
  loading_spinner = find_spinner(grid);
  assert(loading_spinner && lv_anim_get(loading_spinner, nullptr));
  panel.background();
  assert(!lv_anim_get(loading_spinner, nullptr));
  stale.callback(preview);
  assert(lv_obj_get_child_count(grid) == 0 && requests.empty());
  panel.foreground();
  stale = take("server.files.list");
  panel.background();
  panel.foreground();
  stale.callback(listing);
  assert(lv_obj_get_child_count(grid) == 0);
  reply_files(listing);
  assert(load_previews() == 2);
  panel.background();
  panel.foreground(); // leave the original fixture's list request pending
  std::remove(image_path.c_str());
  rmdir(directory);
}

static MainPanel &create_navigation(KWebSocketClient &ws, std::mutex &lock) {
  auto &spoolman = *new SpoolmanPanel(ws, lock);
  auto &mmu = *new MmuPanel(ws, lock);
  auto &main = *new MainPanel(ws, lock, &spoolman, &mmu);
  main.create_panel();
  main.set_klipper_ready(true);
  requests.clear();
  return main;
}

static lv_obj_t *navigation() {
  for (uint32_t i = 0; i < lv_obj_get_child_count(lv_screen_active()); ++i) {
    auto *child = lv_obj_get_child(lv_screen_active(), i);
    if (Tabs::is(child)) {
      return child;
    }
  }
  assert(false);
  return nullptr;
}

static void select_page(lv_obj_t *tabs, uint16_t index) {
  lv_obj_update_layout(tabs);
  auto *buttons = Tabs::buttons(tabs);
  const auto &area = reinterpret_cast<lv_buttonmatrix_t *>(buttons)->button_areas[index];
  const int x = buttons->coords.x1 + (area.x1 + area.x2) / 2;
  const int y = buttons->coords.y1 + (area.y1 + area.y2) / 2;
  auto *pointer = create_pointer();
  for (auto state : {LV_INDEV_STATE_PRESSED, LV_INDEV_STATE_RELEASED}) {
    pointer_event(pointer, x, y, state);
  }
  delete_pointer(pointer);
  lv_obj_update_layout(tabs);
}

static lv_obj_t *file_tabs() {
  for (uint32_t i = 0; i < lv_obj_get_child_count(panel_root); ++i) {
    auto *child = lv_obj_get_child(panel_root, i);
    if (Tabs::is(child)) {
      return child;
    }
  }
  assert(false);
  return nullptr;
}

static lv_obj_t *gallery() {
  auto *tabs = file_tabs();
  auto *page = lv_obj_get_child(Tabs::pages(tabs), Tabs::selected(tabs));
  return lv_obj_get_child(lv_obj_get_child(page, 0), 0);
}

static void test_tile_activation(PrintPanel &panel) {
  auto listing = file_list();
  for (int i = 0; i < 18; ++i) {
    listing["result"].push_back({{"path", "usb/usb_" + std::to_string(i) + ".gcode"}, {"modified", 1000 - i}});
  }
  reply_files(listing);
  for (uint16_t source : {0, 1}) {
    select_page(file_tabs(), source);
    auto *grid = gallery();
    lv_obj_scroll_to_y(grid, 0, LV_ANIM_OFF);
    while (!requests.empty()) {
      reply("server.files.metadata", metadata());
    }
    lv_obj_update_layout(panel_root);
    auto *tile = lv_obj_get_parent(label(source == 0 ? "part_0" : "usb_0"));
    const int x = (tile->coords.x1 + tile->coords.x2) / 2;
    const int y = (tile->coords.y1 + tile->coords.y2) / 2;
    auto *pointer = create_pointer();
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    assert(pointer->pointer.act_obj == tile);
    assert(!find_action(lv_layer_top(), "Print")); // it opens on release
    pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
    assert(find_action(lv_layer_top(), "Print"));
    assert(!find_label(lv_layer_top(), "Delete file", true));
    assert(requests.empty()); // the opening tap cannot start a print or delete
    click("Back");
    assert(!find_action(lv_layer_top(), "Print"));

    // A slow tap opens it too, once the finger lifts.
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    usleep((pointer->long_press_time + 1) * 1000);
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    assert(!find_action(lv_layer_top(), "Print"));
    pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
    assert(find_action(lv_layer_top(), "Print"));
    click("Back");

    // A touch that catches the list while it glides only stops it.
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    pointer_event(pointer, x, y - Theme::scale_r(30), LV_INDEV_STATE_PRESSED);
    pointer_event(pointer, x, y - Theme::scale_r(60), LV_INDEV_STATE_PRESSED);
    pointer_event(pointer, x, y - Theme::scale_r(60), LV_INDEV_STATE_RELEASED);
    assert(pointer->pointer.scroll_obj == grid); // still gliding
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    assert(pointer->pointer.scroll_obj == nullptr);
    pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
    assert(!find_action(lv_layer_top(), "Print"));
    lv_obj_scroll_to_y(grid, 0, LV_ANIM_OFF);
    lv_obj_update_layout(panel_root);
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
    assert(find_action(lv_layer_top(), "Print")); // and the next tap opens
    click("Back");

    // Pausing mid-scroll past the hold threshold must not open a dialog.
    lv_obj_set_scroll_momentum(grid, false);
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    const int drag_y = y - Theme::scale_r(50);
    pointer_event(pointer, x, drag_y, LV_INDEV_STATE_PRESSED);
    assert(lv_indev_get_scroll_obj(pointer) == grid);
    usleep((pointer->long_press_time + 1) * 1000);
    pointer_event(pointer, x, drag_y, LV_INDEV_STATE_PRESSED);
    assert(!find_action(lv_layer_top(), "Print"));
    pointer_event(pointer, x, drag_y, LV_INDEV_STATE_RELEASED);
    assert(lv_obj_get_scroll_y(grid) > 0);
    assert(!find_action(lv_layer_top(), "Print"));
    lv_obj_set_scroll_momentum(grid, true);
    delete_pointer(pointer);
    while (!requests.empty()) {
      reply("server.files.metadata", metadata());
    }
  }
  panel.background();
  panel.foreground();
  std::puts("print tile taps, holds and paused scrolling passed");
}

static void test_large_library(PrintPanel &panel) {
  constexpr int count = 2003; // a partial final row at both screen sizes
  json listing = {{"result", json::array()}};
  for (const char *directory : {"models/", "usb/models/"}) {
    for (int i = 0; i < count; ++i) {
      listing["result"].push_back({{"path", std::string(directory) + "archive_" + std::to_string(i) + ".gcode"},
                                   {"modified", count - i}, {"size", 1024}});
    }
  }
  reply_files(listing);
  auto *grid = gallery();
  int saved_scroll[2];
  for (uint16_t source : {0, 1}) {
    select_page(file_tabs(), source);
    const std::string directory = source == 0 ? "models/" : "usb/models/";
    const std::string first_path = directory + "archive_0.gcode";
    auto first_preview = take("server.files.metadata");
    assert(first_preview.params["filename"] == first_path);
    assert(find_label(grid, "archive_0"));
    assert(!find_label(grid, "archive_2002"));
    // File names remain lightweight data; widget count stays bounded even
    // when jumping through thousands of files with a request still pending.
    const size_t widget_count = lv_obj_get_child_count(grid);
    assert(widget_count <= 17);
    std::vector<lv_obj_t *> widgets;
    for (size_t i = 0; i < widget_count; ++i) {
      widgets.push_back(lv_obj_get_child(grid, i));
    }
    const int bottom = lv_obj_get_scroll_bottom(grid);
    assert(bottom > 10000);
    for (int step = 1; step <= 10; ++step) {
      lv_obj_scroll_to_y(grid, bottom * step / 10, LV_ANIM_OFF);
      assert(lv_obj_get_child_count(grid) == widget_count);
      for (size_t i = 0; i < widget_count; ++i) {
        assert(std::find(widgets.begin(), widgets.end(), lv_obj_get_child(grid, i)) != widgets.end());
      }
    }
    assert(find_label(grid, "archive_2002"));
    assert(!find_label(grid, "archive_0"));
    auto first_data = metadata(111);
    first_data["result"]["filament_type"] = "INITIAL";
    first_preview.callback(first_data); // cache the reply after its tile was recycled
    if (source == 0) {
      auto pending_preview = take("server.files.metadata");
      click("archive_2002");
      assert(lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
      // Uploads can move an open file outside the recycled tile window. The
      // dialog must finish loading it even while its card has no widget.
      auto expanded = listing;
      for (int i = 0; i < 40; ++i) {
        expanded["result"].push_back({{"path", "new_" + std::to_string(i) + ".gcode"}, {"modified", count + i}});
      }
      json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
      panel.handle_file_list_change(changed);
      reply_files(expanded);
      assert(!find_label(grid, "archive_2002"));
      assert(requests.front().params["filename"] == "models/archive_2002.gcode");
      reply("server.files.metadata", metadata());
      assert(!lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
      assert(find_label(lv_layer_top(), "models/archive_2002.gcode", true));
      auto stale_data = metadata();
      pending_preview.callback(stale_data);
      panel.handle_file_list_change(changed);
      reply_files(listing);
      assert(find_label(lv_layer_top(), "models/archive_2002.gcode", true));
      click("Back");
    }
    while (!requests.empty()) {
      assert(requests.front().params["filename"] != first_path);
      reply("server.files.metadata", metadata());
    }
    click("archive_2002");
    assert(find_label(lv_layer_top(), (directory + "archive_2002.gcode").c_str(), true));
    click("Delete");
    auto *title = find_label(lv_layer_top(), "Delete file");
    assert(title);
    auto *dialog = lv_obj_get_parent(title);
    choose(dialog, 0);
    click("Back");
    assert(lv_obj_get_scroll_y(grid) == bottom);

    lv_obj_scroll_to_y(grid, 0, LV_ANIM_OFF);
    auto *first = lv_obj_get_parent(label("archive_0"));
    assert(find_label(first, "INITIAL"));
    auto *image = lv_obj_get_child(lv_obj_get_child(first, 0), 0);
    assert(lv_image_src_get_type(lv_image_get_src(image)) == LV_IMAGE_SRC_SYMBOL);
    while (!requests.empty()) {
      assert(requests.front().params["filename"] != first_path); // reuse the cached reply
      reply("server.files.metadata", metadata());
    }

    // Actual swipes must keep scrolling when tile widgets are recycled.
    lv_obj_set_scroll_momentum(grid, false);
    auto *pointer = create_pointer();
    const int columns = screen_width == 480 ? 3 : 4;
    const int pitch = lv_obj_get_height(first) + Theme::gap();
    for (int swipe = 0; swipe < 6; ++swipe) {
      const int row = (lv_obj_get_scroll_y(grid) + pitch - 1) / pitch;
      const auto caption = "archive_" + std::to_string(row * columns);
      auto *card = lv_obj_get_parent(label(caption.c_str()));
      const int x = (card->coords.x1 + card->coords.x2) / 2;
      const int y = (card->coords.y1 + card->coords.y2) / 2;
      pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
      assert(pointer->pointer.act_obj == card);
      pointer_event(pointer, x, y - pitch / 3, LV_INDEV_STATE_PRESSED);
      assert(lv_indev_get_scroll_obj(pointer) == grid);
      pointer_event(pointer, x, y - pitch / 3, LV_INDEV_STATE_RELEASED);
      assert(lv_obj_get_child_count(grid) == widget_count);
      assert(!find_action(lv_layer_top(), "Print"));
    }
    delete_pointer(pointer);
    lv_obj_set_scroll_momentum(grid, true);
    while (!requests.empty()) {
      reply("server.files.metadata", metadata());
    }

    lv_obj_scroll_to_y(grid, bottom / 2, LV_ANIM_OFF);
    auto stale = take("server.files.metadata");
    const int scroll_y = lv_obj_get_scroll_y(grid);
    json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
    panel.handle_file_list_change(changed);
    reply_files(listing);
    assert(lv_obj_get_scroll_y(grid) == scroll_y);
    assert(lv_obj_get_child_count(grid) == widget_count);
    auto stale_data = metadata();
    stale_data["result"]["filament_type"] = "STALE";
    stale.callback(stale_data);
    while (!requests.empty()) {
      reply("server.files.metadata", metadata());
    }
    assert(!find_label(grid, "STALE"));
    saved_scroll[source] = scroll_y;
  }
  select_page(file_tabs(), 0);
  assert(lv_obj_get_scroll_y(grid) == saved_scroll[0]);
  select_page(file_tabs(), 1);
  assert(lv_obj_get_scroll_y(grid) == saved_scroll[1]);
  // Shrinking a still-large library clamps the saved position to its new end.
  json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
  auto shorter = listing;
  shorter["result"].erase(shorter["result"].begin() + 30, shorter["result"].end());
  panel.handle_file_list_change(changed);
  reply_files(shorter);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  assert(lv_obj_get_scroll_y(grid) < saved_scroll[1]);
  assert(lv_obj_get_scroll_bottom(grid) == 0);
  assert(find_label(grid, "archive_29"));
  // Switching back to an ordinary library removes the virtual scroll range.
  panel.handle_file_list_change(changed);
  reply_files(file_list(1));
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  assert(lv_obj_get_child_count(grid) == 2);
  assert(lv_obj_get_scroll_y(grid) == 0);
  panel.background();
  panel.foreground();
  std::puts("large Printer/USB libraries, recycled tiles, cached replies and refresh tests passed");
}

static void search_for(const char *text) {
  click("Search");
  auto *box = lv_obj_get_child(lv_obj_get_child(lv_screen_active(), -1), 0);
  auto *entry = lv_obj_get_child(box, 1);
  assert(lv_obj_check_type(entry, &lv_textarea_class));
  lv_textarea_set_text(entry, text);
  lv_obj_send_event(entry, LV_EVENT_READY, nullptr);
  lv_timer_handler();
}

static void test_sort_and_search(PrintPanel &panel) {
  const std::string config = "/tmp/grumpy-files-" + std::to_string(getpid()) + ".cfg";
  Config::get_instance()->set_override_path(config);
  const auto loaded = [] {
    while (!requests.empty()) {
      reply("server.files.metadata", metadata());
    }
  };
  const auto shown = [](int i) {
    return std::string(lv_label_get_text(lv_obj_get_child(lv_obj_get_child(gallery(), i), -2)));
  };
  json listing = {{"result", json::array()}};
  for (int i = 0; i < 500; ++i) {
    listing["result"].push_back({{"path", "clips/Cable_Clip_" + std::to_string(i) + ".gcode"}, {"modified", 1000 + i}});
  }
  listing["result"].push_back({{"path", "bolt.gcode"}, {"modified", 1}});
  reply_files(listing);
  loaded();
  assert(shown(0) == "Cable_Clip_499" && find_label(panel_root, "Files: 501"));

  // back on the page it is where it was left, until there is something newer
  const auto reopen = [&] {
    panel.background();
    panel.foreground();
    reply_files(listing);
    loaded();
  };
  lv_obj_scroll_to_y(gallery(), 3000, LV_ANIM_OFF);
  loaded();
  reopen();
  assert(lv_obj_get_scroll_y(gallery()) == 3000);
  listing["result"].push_back({{"path", "axle.gcode"}, {"modified", 5000}});
  reopen();
  assert(lv_obj_get_scroll_y(gallery()) == 0 && shown(0) == "axle");

  // by name: any case, and 2 before 10
  lv_obj_scroll_to_y(gallery(), 3000, LV_ANIM_OFF);
  click("Newest first");
  loaded();
  assert(lv_obj_get_scroll_y(gallery()) == 0);
  assert(shown(0) == "axle" && shown(1) == "bolt" && shown(2) == "Cable_Clip_0" && shown(4) == "Cable_Clip_2");
  assert(Config::get_instance()->get<bool>("/ui/files_by_name"));

  // every word, in any order and case, but not in the extension
  search_for(" 49 cable ");
  loaded();
  assert(lv_obj_get_child_count(gallery()) == 15 && shown(0) == "Cable_Clip_49" && shown(14) == "Cable_Clip_499");
  assert(find_label(panel_root, "Files: 15"));
  // a file that arrives meanwhile does not end the search
  json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
  listing["result"].push_back({{"path", "cable_x49.gcode"}, {"modified", 6000}});
  panel.handle_file_list_change(changed);
  reply_files(listing);
  loaded();
  assert(find_label(panel_root, "Files: 16"));
  click(LV_SYMBOL_CLOSE "   49 cable ");
  loaded();
  assert(find_label(panel_root, "Files: 503") && find_label(panel_root, "Search"));
  search_for("gcode");
  assert(find_label(gallery(), "No files found") && requests.empty());
  // a small library during a search keeps the way out of it, which then goes
  panel.handle_file_list_change(changed);
  reply_files(file_list(1));
  click(LV_SYMBOL_CLOSE "  gcode");
  lv_timer_handler();
  loaded();
  assert(lv_obj_get_child_count(gallery()) == 2 && !find_label(panel_root, "Search"));
  panel.handle_file_list_change(changed);
  reply_files(listing);
  loaded();
  click("A to Z");
  loaded();
  assert(shown(0) == "cable_x49");
  Config::get_instance()->set_override_path("");
  std::remove(config.c_str());
  panel.background();
  panel.foreground();
  std::puts("file order, search and the kept place passed");
}

static void test_last_print(PrintPanel &panel) {
  reply_files(file_list(2));
  auto *card = lv_obj_get_parent(label("part_0"));
  auto printed = metadata();
  printed["result"]["job_id"] = "00002A";
  reply("server.files.metadata", printed);
  auto job = take("server.history.get_job");
  assert(job.params["uid"] == "00002A" && requests.size() == 1);  // the next preview does not wait for it
  assert(!find_label(card, LV_SYMBOL_OK));
  json answer = {{"result", {{"job", {{"status", "completed"}, {"end_time", 86400 * 365 + 43200}}}}}};
  job.callback(answer);
  assert(find_label(card, LV_SYMBOL_OK));
  click("part_0");
  assert(find_label(lv_layer_top(), (Theme::recolor(Theme::SUCCESS) + LV_SYMBOL_OK "#  Printed 1971-01-01").c_str()));
  click("Back");

  // one cancelled, and one whose job is no longer in the history
  reply("server.files.metadata", printed);
  answer["result"]["job"] = {{"status", "cancelled"}, {"end_time", nullptr}};
  take("server.history.get_job").callback(answer);
  card = lv_obj_get_parent(label("part_1"));
  assert(find_label(card, LV_SYMBOL_CLOSE));
  reply("server.files.metadata", printed);
  reply("server.history.get_job", {{"error", {{"message", "Invalid job uid"}}}});
  assert(requests.empty());
  // an answer after the page closed goes nowhere
  panel.background();
  job.callback(answer);
  panel.foreground();
  std::puts("last print marks passed");
}

static void test_source_tabs(PrintPanel &panel) {
  auto tab_count = [] {
    return lv_obj_get_child_count(Tabs::pages(file_tabs()));
  };
  json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
  reply_files({{"result", json::array()}});
  assert(tab_count() == 1);
  assert(std::strcmp(lv_buttonmatrix_get_button_text(Tabs::buttons(file_tabs()), 0), "Printer") == 0);
  assert(find_label(gallery(), "No G-code files"));
  assert(!lv_obj_is_visible(Tabs::buttons(file_tabs())));
  lv_obj_update_layout(panel_root);
  const int full_gallery_height = lv_obj_get_height(gallery());
  const int full_gallery_top = gallery()->coords.y1;

  panel.handle_file_list_change(changed);
  reply_files({{"result", json::array()}}, true);
  assert(tab_count() == 2); // directory existence is sufficient, even with no files
  assert(std::strcmp(lv_buttonmatrix_get_button_text(Tabs::buttons(file_tabs()), 1), "USB") == 0);
  assert(lv_obj_is_visible(Tabs::buttons(file_tabs())));
  lv_obj_update_layout(panel_root);
  assert(lv_obj_get_height(gallery()) < full_gallery_height);
  assert(gallery()->coords.y1 > full_gallery_top);
  select_page(file_tabs(), 1);
  assert(Tabs::selected(file_tabs()) == 1);
  assert(find_label(gallery(), "No G-code files"));
  assert(requests.empty());

  // Losing the USB directory removes the header and restores the gallery space.
  panel.handle_file_list_change(changed);
  reply_files({{"result", json::array()}});
  assert(tab_count() == 1 && Tabs::selected(file_tabs()) == 0);
  assert(!lv_obj_is_visible(Tabs::buttons(file_tabs())));
  assert(lv_obj_get_height(gallery()) == full_gallery_height);
  assert(gallery()->coords.y1 == full_gallery_top);

  auto listing = file_list();
  for (const auto &path : {"usb_backup/backup.gcode", "parts/usb/nested.gcode", "usb.gcode"}) {
    listing["result"].push_back({{"path", path}, {"modified", 25}});
  }
  for (int i = 0; i < 20; ++i) {
    listing["result"].push_back({{"path", "usb/models/usb_" + std::to_string(i) + ".gcode"},
                                 {"modified", 2000 - i}});
  }
  panel.handle_file_list_change(changed);
  reply_files(listing);
  auto *grid = gallery();
  assert(lv_obj_get_child_count(grid) == 22);
  assert(find_label(grid, "backup") && find_label(grid, "nested") && find_label(grid, "usb"));
  assert(!find_label(grid, "usb_0"));
  while (!requests.empty()) {
    assert(requests.front().params["filename"].get<std::string>().compare(0, 4, "usb/") != 0);
    reply("server.files.metadata", metadata());
  }
  lv_obj_scroll_to_y(grid, LV_COORD_MAX, LV_ANIM_OFF);
  const int printer_scroll = lv_obj_get_scroll_y(grid);
  lv_obj_send_event(grid, LV_EVENT_SCROLL_END, nullptr);
  auto old_preview = take("server.files.metadata");
  select_page(file_tabs(), 1);
  assert(gallery() == grid);
  assert(lv_obj_get_scroll_y(grid) == 0);
  assert(lv_obj_get_child_count(grid) == 20);
  assert(!find_label(grid, "part_0") && !find_label(grid, "backup"));
  assert(lv_obj_get_parent(label("usb_0")) == lv_obj_get_child(grid, 0));
  assert(lv_obj_get_parent(label("usb_1")) == lv_obj_get_child(grid, 1));
  auto stale_data = metadata(999);
  stale_data["result"]["filament_type"] = "STALE";
  old_preview.callback(stale_data);
  assert(requests.size() == 1);
  while (!requests.empty()) {
    assert(requests.front().params["filename"].get<std::string>().compare(0, 4, "usb/") == 0);
    reply("server.files.metadata", metadata());
  }
  assert(!find_label(grid, "STALE"));
  lv_obj_scroll_to_y(grid, LV_COORD_MAX, LV_ANIM_OFF);
  const int usb_scroll = lv_obj_get_scroll_y(grid);
  select_page(file_tabs(), 0);
  assert(lv_obj_get_scroll_y(grid) == printer_scroll);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  // Switching source during a file refresh must not invalidate that refresh.
  panel.handle_file_list_change(changed);
  select_page(file_tabs(), 1);
  reply_files(listing);
  assert(lv_obj_get_scroll_y(grid) == usb_scroll);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  assert(!find_spinner(panel_root));

  // A late directory reply cannot repopulate a closed or reopened browser.
  panel.handle_file_list_change(changed);
  reply("server.files.list", listing);
  auto directory = take("server.files.get_directory");
  panel.background();
  panel.foreground();
  json old_directory = {{"result", {{"dirs", json::array({{{"dirname", "usb"}}})}}}};
  directory.callback(old_directory);
  assert(lv_obj_get_child_count(grid) == 0);
  reply_files(file_list(1));
  assert(tab_count() == 1);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }

  // If the directory query fails, listed USB files must still be reachable.
  panel.handle_file_list_change(changed);
  reply("server.files.list", listing);
  reply("server.files.get_directory", {{"error", {{"message", "Directory unavailable"}}}});
  assert(tab_count() == 2);
  select_page(file_tabs(), 1);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  assert(find_label(gallery(), "usb_0"));
  panel.background();
  panel.foreground();
}

static void test_usb_metadata_scan(PrintPanel &panel) {
  char directory[] = "/tmp/grumpy-usb-preview-XXXXXX";
  assert(mkdtemp(directory));
  const std::string root = std::string(directory) + "/gcodes";
  const std::string drive = std::string(directory) + "/drive";
  assert(mkdir(root.c_str(), 0700) == 0);
  assert(mkdir(drive.c_str(), 0700) == 0);
  assert(mkdir((drive + "/models").c_str(), 0700) == 0);
  assert(symlink(drive.c_str(), (root + "/usb").c_str()) == 0);
  unsigned char rgba[] = {40, 180, 100, 255};
  unsigned char *png = nullptr;
  size_t size = 0;
  assert(lodepng_encode32(&png, &size, rgba, 1, 1) == 0);
  {
    std::ofstream image_file(drive + "/models/preview.png", std::ios::binary);
    image_file.write(reinterpret_cast<const char *>(png), size);
  }
  lv_free(png);
  json roots = json::array({{{"name", "gcodes"}, {"path", root}}});
  State::get_instance()->set_data("roots", roots, "");
  const std::string path = "usb/models/usb_preview.gcode";
  const json listing = {{"result", json::array({{{"path", path}, {"modified", 1000}, {"size", 1024}}})}};
  const json missing = {{"error", {{"code", -32601}, {"message", "Metadata not available for <" + path + ">"}}}};
  auto preview = metadata();
  preview["result"]["thumbnails"] = json::array({{{"width", 1}, {"height", 1}, {"relative_path", "preview.png"}}});
  reply_files(listing);
  assert(requests.empty()); // no USB scans while browsing Printer
  select_page(file_tabs(), 1);
  assert(requests.front().params == json({{"filename", path}}));
  reply("server.files.metadata", missing);
  assert(requests.size() == 1 && requests.front().method == "server.files.metascan");
  assert(requests.front().params == json({{"filename", path}}));
  auto *card = lv_obj_get_parent(label("usb_preview"));
  assert(find_spinner(card));
  click("usb_preview");
  assert(lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
  reply("server.files.metascan", preview);
  assert(requests.empty() && !find_spinner(card));
  assert(find_label(card, "2m3s") && find_label(card, "4.5 g"));
  assert(!lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
  auto *image = lv_obj_get_child(lv_obj_get_child(card, 0), 0);
  assert(Preview::path(image) == root + "/usb/models/preview.png");
  assert(Decoded(lv_image_get_src(image)).ok); // decode through the USB symlink
  click("Back");
  select_page(file_tabs(), 0);
  select_page(file_tabs(), 1);
  assert(requests.empty()); // switching sources reuses the scanned metadata

  panel.background();
  panel.foreground();
  reply_files(listing);
  select_page(file_tabs(), 1);
  reply("server.files.metadata", missing);
  reply("server.files.metascan", missing);
  assert(requests.empty()); // a failed scan must not recurse
  card = lv_obj_get_parent(label("usb_preview"));
  assert(!find_spinner(card) && find_label(card, "Unavailable"));

  // Upstream Moonraker uses 404 for the same missing-metadata response.
  click("usb_preview");
  auto not_found = missing;
  not_found["error"]["code"] = 404;
  reply("server.files.metadata", not_found);
  auto stale_scan = take("server.files.metascan");
  json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
  panel.handle_file_list_change(changed);
  reply_files({{"result", json::array()}}); // unplug while the scan is pending
  stale_scan.callback(preview);
  assert(requests.empty());
  assert(find_label(gallery(), "No G-code files"));
  assert(!find_action(lv_layer_top(), "Print"));

  panel.handle_file_list_change(changed);
  reply_files(listing);
  select_page(file_tabs(), 1);
  auto stale_metadata = take("server.files.metadata");
  select_page(file_tabs(), 0);
  auto missing_data = missing;
  stale_metadata.callback(missing_data);
  assert(requests.empty()); // do not scan a source that is no longer displayed
  panel.background();
  panel.foreground();
  assert(unlink((root + "/usb").c_str()) == 0);
  std::remove((drive + "/models/preview.png").c_str());
  rmdir((drive + "/models").c_str());
  rmdir(drive.c_str());
  rmdir(root.c_str());
  rmdir(directory);
}

static void stress_preview_scrolling(const json &fixture) {
  auto *grid = gallery();
  auto *pointer = create_pointer();
  int frames = 0;
  auto frame = [&] {
    usleep(5000); // use real ticks, as the SDL build does
    lv_timer_handler();
    lv_refr_now(nullptr);
    if (!requests.empty() && requests.front().method == "server.history.get_job") {
      take("server.history.get_job");
    } else if (++frames % 4 == 0 && !requests.empty()) {
      const auto path = requests.front().params["filename"].get<std::string>();
      reply("server.files.metadata", {{"result", fixture["metadata"][path]}});
    }
  };
  for (int swipe = 0; swipe < 40; ++swipe) {
    const int x = grid->coords.x2 - (swipe % 4);
    const bool upwards = swipe % 4 < 2;
    const int start = grid->coords.y1 + lv_obj_get_height(grid) * (upwards ? 3 : 1) / 4;
    const int direction = upwards ? -1 : 1;
    pointer_event(pointer, x, start, LV_INDEV_STATE_PRESSED);
    for (int step = 1; step <= 8; ++step) {
      pointer_event(pointer, x + step % 3, start + direction * step * lv_obj_get_height(grid) / 12,
          LV_INDEV_STATE_PRESSED);
      frame();
    }
    pointer_event(pointer, x + 2, start + direction * 8 * lv_obj_get_height(grid) / 12,
        LV_INDEV_STATE_RELEASED);
    for (int settle = 0; settle < 20; ++settle) {
      frame(); // exercise momentum, label animations and actual PNG decoding
    }
  }
  delete_pointer(pointer);
  std::puts("edge scrolling with momentum and thumbnail rendering passed");
}

static lv_obj_t *find_chart(lv_obj_t *parent) {
  if (lv_obj_check_type(parent, &lv_chart_class)) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
    if (auto *chart = find_chart(lv_obj_get_child(parent, i))) {
      return chart;
    }
  }
  return nullptr;
}

static lv_obj_t *button_of(lv_obj_t *parent, const char *text) {
  auto *obj = find_label(parent, text);
  if (obj == nullptr) {
    std::fprintf(stderr, "Missing button: %s\n", text);
  }
  assert(obj);
  while (!lv_obj_is_clickable(obj)) {
    obj = lv_obj_get_parent(obj);
  }
  return obj;
}

// The materials are the user's: added, renamed, moved, removed and brought back.
static void test_preheat_editor() {
  const std::string path = "/tmp/preheat-" + std::to_string(getpid()) + ".cfg";
  Config::get_instance()->set_override_path(path);
  Config::get_instance()->set_ui("preheat_presets", "PLA 220/60, ABS 250/100");
  const auto saved = [] { return Config::get_instance()->get<std::string>("/ui/preheat_presets", ""); };
  const auto settle = [] { lv_timer_handler(); lv_timer_handler(); };
  PreheatEditor editor;
  editor.open();
  auto *page = lv_obj_get_child(lv_screen_active(), -1);
  const auto tap = [](lv_obj_t *obj) { lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr); };
  std::function<lv_obj_t *(lv_obj_t *)> entry = [&entry](lv_obj_t *in) -> lv_obj_t * {
    if (lv_obj_check_type(in, &lv_textarea_class)) {
      return in;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(in); i++) {
      if (auto *found = entry(lv_obj_get_child(in, static_cast<int32_t>(i)))) {
        return found;
      }
    }
    return nullptr;
  };
  const auto popout = [] { return lv_obj_get_child(lv_screen_active(), -1); };
  const auto name_it = [&](const char *name) {
    auto *text = entry(popout());
    lv_textarea_set_text(text, name);
    lv_obj_send_event(text, LV_EVENT_READY, nullptr);
    settle();
  };
  tap(button_of(page, "Add a material"));
  name_it("PC/HT");
  assert(saved() == "PLA 220/60, ABS 250/100, PC/HT 220/60" && parse_preheat_presets(saved()).back().chamber == 60);
  tap(button_of(page, "Add a material"));
  name_it("");  // nothing typed, nothing added
  assert(saved() == "PLA 220/60, ABS 250/100, PC/HT 220/60");
  tap(button_of(page, "PC/HT"));
  tap(button_of(popout(), LV_SYMBOL_UP));
  tap(button_of(popout(), LV_SYMBOL_UP));
  tap(button_of(popout(), LV_SYMBOL_UP));  // the first already
  assert(find_label(popout(), "1 / 3"));
  assert(saved() == "PC/HT 220/60, PLA 220/60, ABS 250/100");
  name_it("HT, 1");  // a comma and a space would be another entry
  assert(saved() == "HT1 220/60/60, PLA 220/60, ABS 250/100");
  tap(button_of(page, "HT1"));
  tap(button_of(popout(), LV_SYMBOL_TRASH));
  settle();
  assert(saved() == "PLA 220/60, ABS 250/100" && !find_label(page, "HT1"));
  tap(button_of(page, "ABS"));
  tap(button_of(popout(), LV_SYMBOL_TRASH));
  settle();
  tap(button_of(page, "PLA"));
  assert(!find_label(popout(), LV_SYMBOL_TRASH));  // the last one stays
  name_it("PLA+");
  assert(saved() == "PLA+ 220/60");
  editor.close();
  settle();
  std::remove(path.c_str());
  assert(load_shipped_config());  // the usual materials, for the next tests
  std::puts("preheat editor tests passed");
}

// Preheat: which heaters a material goes to, and for how long.
static void test_preheat(KWebSocketClient &ws) {
  const auto text = [](const char *presets) { return preheat_presets_text(parse_preheat_presets(presets)); };
  const auto presets = parse_preheat_presets("PLA 220/60, ABS 250/100, ASA 255/100/0, PCTG 250/75, PC-ABS 270/100, TPU x");
  assert(presets.size() == 5 && presets[0].chamber == 0 && presets[1].chamber == 60);
  assert(presets[2].chamber == 0 && presets[3].chamber == 0 && presets[4].chamber == 60);
  assert(text("PLA 220/60, ABS 250/100, ASA 255/100/0") == "PLA 220/60, ABS 250/100, ASA 255/100/0");
  assert(text("PLA 220/60/35, ABS 250/100/60") == "PLA 220/60/35, ABS 250/100");

  const auto printer = [](std::vector<std::string> objects, std::vector<std::string> heaters, json state) {
    json names = {{"objects", objects}};
    State::get_instance()->set_data("printer_objs", names, "");
    state["heaters"]["available_heaters"] = heaters;
    state["toolhead"]["extruder"] = objects[0] == "extruder" ? "extruder" : objects[0];
    State::get_instance()->set_data("printer_state", state, "");
  };
  PreheatPopout popout(ws);
  const auto open = [&popout] {
    popout.open(0);
    return lv_obj_get_child(lv_screen_active(), -1);
  };
  const auto tap = [](lv_obj_t *obj) { lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr); };
  const auto chosen = [](lv_obj_t *page, const char *name) { return lv_obj_has_state(button_of(page, name), LV_STATE_CHECKED); };
  const auto script = [] { return take("printer.gcode.script").params["script"].get<std::string>(); };
  const std::string heat = "SET_HEATER_TEMPERATURE HEATER=";

  // one nozzle, however many filaments an ACE feeds it, and no chamber heater
  printer({"extruder", "extruder_stepper lane1", "AFC_lane lane1", "AFC_lane lane2", "gcode_macro T0", "gcode_macro T1",
           "heater_bed"}, {"heater_bed", "extruder"}, json::object());
  auto *page = open();
  assert(chosen(page, "Nozzle") && chosen(page, "Bed"));
  assert(!find_label(page, "Chamber") && !find_label(page, "Nozzle T0") && !find_label(page, "Nozzle T1"));
  tap(button_of(page, "ABS/ASA"));
  assert(script() == heat + "heater_bed TARGET=100\n" + heat + "extruder TARGET=250");
  // not all of them can be left out
  tap(button_of(page, "Nozzle"));
  tap(button_of(page, "Bed"));
  assert(!chosen(page, "Nozzle") && chosen(page, "Bed"));
  tap(button_of(page, "PLA"));
  assert(script() == heat + "heater_bed TARGET=60");

  // an extruder with another's heater is no toolhead of its own
  printer({"extruder", "extruder1", "heater_bed"}, {"heater_bed", "extruder"}, json::object());
  page = open();
  assert(chosen(page, "Nozzle") && !find_label(page, "Nozzle T1"));

  // a toolchanger: the head in use, and any other
  json state = {{"configfile", {{"settings", {{"heater_generic chamber_heater", {{"max_temp", 55.0}}},
                                              {"idle_timeout", {{"timeout", 600.0}}}}}}},
                {"idle_timeout", {{"idle_timeout", 600.0}}}};
  const std::vector<std::string> heads = {"extruder2", "extruder", "extruder3", "extruder1", "heater_bed",
                                          "heater_generic Chamber_Heater", "heater_generic dryer"};
  printer(heads, heads, state);
  page = open();
  // by their short name where the long ones would be cut to the same
  const bool shorter = find_label(page, "T0") != nullptr;
  const auto head = [shorter](int i) { return (shorter ? "T" : "Nozzle T") + std::to_string(i); };
  assert(!chosen(page, head(0).c_str()) && !chosen(page, head(1).c_str()) && chosen(page, head(2).c_str()) && !chosen(page, head(3).c_str()));
  assert(chosen(page, "Bed") && chosen(page, "Chamber") && !find_label(page, "Nozzle"));
  assert(lv_obj_get_index(button_of(page, head(0).c_str())) == 0 && lv_obj_get_index(button_of(page, head(3).c_str())) == 3);
  tap(button_of(page, head(0).c_str()));
  tap(button_of(page, head(2).c_str()));
  tap(button_of(page, head(3).c_str()));
  tap(button_of(page, "ABS/ASA"));
  // no more than the chamber heater takes, and nobody changes tools
  assert(script() == heat + "heater_bed TARGET=100\n" + heat + "Chamber_Heater TARGET=55\n" + heat +
                         "extruder TARGET=250\n" + heat + "extruder3 TARGET=250");
  json heated = {{"params", json::array({{{"heater_bed", {{"target", 100.0}}}, {"extruder", {{"target", 250.0}}},
      {"extruder3", {{"target", 250.0}}}, {"heater_generic Chamber_Heater", {{"target", 55.0}}}}})}};
  State::get_instance()->consume(heated);
  popout.update();
  assert(lv_obj_has_state(button_of(page, "ABS/ASA"), LV_STATE_USER_1) && !lv_obj_has_state(button_of(page, "PLA"), LV_STATE_USER_1));
  // a material that needs no warm chamber lets it cool
  tap(button_of(page, "Bed"));
  tap(button_of(page, "PLA"));
  assert(script() == heat + "Chamber_Heater TARGET=0\n" + heat + "extruder TARGET=220\n" + heat + "extruder3 TARGET=220");
  // opened again it is about the heads that are hot
  page = open();
  assert(chosen(page, head(0).c_str()) && !chosen(page, head(2).c_str()) && chosen(page, head(3).c_str()));

  // the switch is Klipper's idle timeout
  const auto endless = [&page] {
    auto *row = lv_obj_get_parent(lv_obj_get_parent(find_label(page, "Infinite preheat")));
    auto *control = lv_obj_get_child(row, -1);
    assert(lv_obj_check_type(control, &lv_switch_class));
    return control;
  };
  const auto flip = [&](bool on) {
    if (on) {
      lv_obj_add_state(endless(), LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(endless(), LV_STATE_CHECKED);
    }
    lv_obj_send_event(endless(), LV_EVENT_VALUE_CHANGED, nullptr);
  };
  const auto says = [&](double seconds) {
    json update = {{"params", json::array({{{"idle_timeout", {{"idle_timeout", seconds}}}}})}};
    State::get_instance()->consume(update);
    popout.update();
    return lv_obj_has_state(endless(), LV_STATE_CHECKED);
  };
  assert(!lv_obj_has_state(endless(), LV_STATE_CHECKED) && find_label(page, "The heaters turn off after 10 min without use"));
  flip(true);
  assert(script() == "SET_IDLE_TIMEOUT TIMEOUT=31536000");
  popout.update();  // before Klipper got to it
  assert(lv_obj_has_state(endless(), LV_STATE_CHECKED) && find_label(page, "The heaters stay on until you turn them off"));
  assert(says(31536000.0));
  page = open();  // and after a restart of the screen
  assert(lv_obj_has_state(endless(), LV_STATE_CHECKED));
  assert(!says(600.0));  // a web page, or RESUME, set it back
  flip(true);
  assert(script() == "SET_IDLE_TIMEOUT TIMEOUT=31536000" && says(31536000.0));
  flip(false);
  assert(script() == "SET_IDLE_TIMEOUT TIMEOUT=600" && !says(600.0));

  // Klipper itself does not say what it is set to
  state.erase("idle_timeout");
  printer(heads, heads, state);
  page = open();
  flip(true);
  script();
  page = open();
  assert(lv_obj_has_state(endless(), LV_STATE_CHECKED));
  popout.reset();
  page = open();
  assert(!lv_obj_has_state(endless(), LV_STATE_CHECKED));

  // nothing to switch where the heaters never turn off
  state["configfile"]["settings"]["idle_timeout"]["timeout"] = 0.0;
  printer(heads, heads, state);
  page = open();
  assert(!find_label(page, "Infinite preheat"));
  popout.close();
  assert(requests.empty());
  State::get_instance()->reset();
  std::puts("preheat tests passed");
}

// Heater cards of any number, with the graph staying put below them.
static void test_home_temperatures(MainPanel &main, lv_obj_t *home) {
  auto *chart = find_chart(home);
  assert(chart);
  auto *view = lv_obj_get_parent(chart);
  auto *box = lv_obj_get_parent(view);
  lv_obj_update_layout(home);
  const auto bounds = box->coords;
  assert(lv_obj_get_height(box) >= Theme::scale_h(60));
  for (int count : {1, 2, 3, 4, 6, 8, 0, 6}) {
    json sensors = json::object();
    for (int i = 0; i < count; ++i) {
      sensors["extruder" + std::to_string(i)] = {
        {"display_name", "Tool " + std::to_string(i)}, {"controllable", true}, {"color", "red"}};
    }
    main.create_sensors(sensors);
    lv_obj_update_layout(home);
    int series_count = 0;
    for (auto *series = lv_chart_get_series_next(chart, nullptr); series != nullptr;
         series = lv_chart_get_series_next(chart, series)) {
      ++series_count;
    }
    assert(series_count == count);
    assert(std::memcmp(&box->coords, &bounds, sizeof(bounds)) == 0);
    if (count == 0) {
      continue;
    }
    const int columns = count == 4 ? 2 : std::min(count, 3);
    auto *first = button_of(home, "Tool 0");
    auto *list = lv_obj_get_parent(lv_obj_get_parent(first));
    for (int i = 0; i < count; ++i) {
      auto *card = button_of(home, ("Tool " + std::to_string(i)).c_str());
      assert(std::abs(lv_obj_get_width(card) - lv_obj_get_width(first)) <= 1);
      assert((card->coords.y1 == first->coords.y1) == (i < columns));
      // the reading is under the name, inside the card
      auto *name = find_label(card, ("Tool " + std::to_string(i)).c_str());
      auto *temps = lv_obj_get_child(card, -1);
      assert(temps->coords.y1 > name->coords.y2 && temps->coords.y2 <= card->coords.y2);
    }
    assert(lv_obj_is_scrollable(list) == (count > 2 * columns));
  }

  // Tapping the graph opens it on its own page, where a heater's line can be
  // hidden; closing brings the same graph back whole.
  lv_obj_send_event(chart, LV_EVENT_CLICKED, nullptr);
  auto *graph_page = lv_obj_get_child(lv_screen_active(), -1);
  assert(find_chart(graph_page) == chart && find_chart(home) == nullptr);
  lv_obj_update_layout(graph_page);
  assert(lv_obj_get_height(box) > 3 * lv_area_get_height(&bounds) / 2);
  assert(lv_obj_get_scroll_right(view) <= 1);
  for (const char *span : {"5 min", "15 min", "1 h", "2.5 h"}) {
    lv_obj_send_event(button_of(graph_page, span), LV_EVENT_CLICKED, nullptr);
    assert(lv_obj_has_state(button_of(graph_page, span), LV_STATE_CHECKED));
    assert(lv_obj_get_scroll_right(view) <= 1);  // still at the newest reading
  }
  auto *item = button_of(graph_page, "Tool 0");
  auto *line = static_cast<lv_chart_series_t *>(lv_obj_get_user_data(item));
  lv_obj_add_state(item, LV_STATE_CHECKED);
  lv_obj_send_event(item, LV_EVENT_VALUE_CHANGED, nullptr);
  assert(line->hidden);
  lv_obj_send_event(lv_obj_get_child(graph_page, 0), LV_EVENT_CLICKED, nullptr);
  lv_obj_update_layout(lv_screen_active());
  assert(find_chart(home) == chart && !line->hidden && !lv_obj_is_visible(graph_page));
  assert(std::memcmp(&box->coords, &bounds, sizeof(bounds)) == 0);
  assert(lv_obj_get_scroll_right(view) <= 1);  // at the newest reading
  // losing Klipper or new heaters close it too
  lv_obj_send_event(chart, LV_EVENT_CLICKED, nullptr);
  main.set_klipper_ready(false);
  assert(find_chart(home) == chart);
  main.set_klipper_ready(true);
  lv_obj_send_event(chart, LV_EVENT_CLICKED, nullptr);
  json one = {{"extruder", {{"display_name", "Tool 0"}, {"controllable", true}, {"color", "red"}}}};
  main.create_sensors(one);
  assert(find_chart(home) == chart);

  // The keypad opens over half the page.
  lv_obj_send_event(button_of(home, "Tool 0"), LV_EVENT_CLICKED, nullptr);
  auto *page = lv_obj_get_child(home, 0);
  auto *keypad = lv_obj_get_child(page, -1);
  lv_obj_update_layout(home);
  assert(lv_obj_check_type(lv_obj_get_child(keypad, -1), &lv_keyboard_class));
  assert(lv_obj_get_width(keypad) >= lv_obj_get_content_width(page) / 2);
  lv_obj_send_event(lv_obj_get_child(keypad, 0), LV_EVENT_CANCEL, nullptr);
}

// Nothing may move or heat from the screen during a print, or while Klipper is
// away -- from the control page or from the home pages.
static void test_print_lockout(MainPanel &main, lv_obj_t *home, lv_obj_t *control) {
  const auto disabled = [](lv_obj_t *parent, const char *text) {
    return lv_obj_has_state(button_of(parent, text), LV_STATE_DISABLED);
  };
  const auto expect = [&](bool off) {
    for (const char *text : {"Move", "Extruder", "Preheat"}) {
      assert(disabled(control, text) == off);
    }
    for (const char *text : {"Preheat", "Cooldown"}) {
      assert(disabled(home, text) == off);
    }
    // the axes are not homed here, so only these say whether moving is allowed
    for (const char *text : {"Home All", "XY", "Motors Off"}) {
      assert(disabled(home, text) == off);
    }
    assert(disabled(home, "X+") && disabled(home, "Z-"));
  };
  expect(false);
  const auto say = [&](const char *state) {
    printer_state(state);
    json update = {{"params", json::array({{{"print_stats", {{"state", state}}}}})}};
    main.consume(update);
  };
  say("printing");
  expect(true);
  assert(!disabled(control, "Fans") && !disabled(control, "Fine Tune"));
  say("standby");
  expect(false);
  // Homing again is always possible, but not onto a paused print.
  const auto homed = [&](const char *axes) {
    json toolhead = {{"toolhead", {{"homed_axes", axes}, {"position", {50.0, 50.0, 20.0, 0.0}},
                                   {"axis_minimum", {0.0, 0.0, 0.0, 0.0}}, {"axis_maximum", {200.0, 200.0, 200.0, 0.0}}}},
                     {"gcode_move", {{"gcode_position", {50.0, 50.0, 20.0, 0.0}}}}};
    State::get_instance()->set_data("printer_state", toolhead, "");
    main.set_klipper_ready(true);  // the pad reads the state again
  };
  homed("xyz");
  for (const char *text : {"Home All", "XY", "X+", "Z-"}) {
    assert(!disabled(home, text));
  }
  say("paused");
  assert(disabled(home, "Home All") && disabled(home, "XY") && !disabled(home, "X+"));
  homed("xyz");
  assert(disabled(home, "Home All"));
  say("standby");
  assert(!disabled(home, "Home All"));
  homed("");
  main.set_klipper_ready(false);
  expect(true);
  assert(disabled(control, "Fans") && disabled(control, "Macros"));
  main.set_klipper_ready(true);
  expect(false);
}

// Holding a widget opens the editor; what it leaves is saved and comes back.
static void test_home_editor(lv_obj_t *tabs, lv_obj_t *home) {
  requests.clear();  // it asked for the last print
  const std::string path = "/tmp/grumpy-home-" + std::to_string(getpid()) + ".cfg";
  std::remove(path.c_str());
  Config::get_instance()->set_override_path(path);
  lv_obj_update_layout(home);
  auto *bed = button_of(home, "Bed");
  auto *pointer = create_pointer();
  const int x = (bed->coords.x1 + bed->coords.x2) / 2;
  const int y = (bed->coords.y1 + bed->coords.y2) / 2;
  pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
  usleep((pointer->long_press_time + 1) * 1000);
  pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
  assert(find_label(home, "Add a page"));
  pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
  delete_pointer(pointer);
  assert(requests.empty());  // letting go does not press the widget
  auto *done = button_of(home, "Done");
  assert(lv_obj_is_visible(done));

  // its cross is the first on the page after the print card's two and the nozzle's
  std::vector<lv_obj_t *> crosses;
  std::function<void(lv_obj_t *)> collect = [&](lv_obj_t *obj) {
    if (lv_obj_check_type(obj, &lv_label_class) && std::strcmp(lv_label_get_text(obj), LV_SYMBOL_CLOSE) == 0) {
      crosses.push_back(lv_obj_get_parent(obj));
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
      collect(lv_obj_get_child(obj, i));
    }
  };
  collect(home);
  assert(crosses.size() >= 6);  // last print, print, nozzle, bed, temperatures, move
  lv_obj_send_event(crosses[3], LV_EVENT_CLICKED, nullptr);
  lv_timer_handler();
  lv_obj_send_event(done, LV_EVENT_CLICKED, nullptr);
  lv_timer_handler();
  assert(!find_label(home, "Add a page") && !lv_obj_is_visible(button_of(home, "Done")));
  const auto saved = Config::get_instance()->get<std::string>("/ui/home_pages");
  assert(saved == "print:3x1@0,0 nozzle@0,1 filament@2,1 fans@3,0 light@3,1 | temperatures@0,0 | move@0,0");
  // the main config predates the setting: the override still brings it back
  assert(load_shipped_config());
  assert(Config::get_instance()->load_override(path));
  assert(Config::get_instance()->get<std::string>("/ui/home_pages") == saved);
  std::remove(path.c_str());
  assert(load_shipped_config());
  select_page(tabs, 0);
}

// A tap switches a light and brings its brightness back; holding opens the page
// for it, unless there is nothing there to set.
static void test_lights(MainPanel &main, lv_obj_t *home, lv_obj_t *control) {
  auto *tile = button_of(control, "LED");
  const auto script = [] { return take("printer.gcode.script").params["script"].get<std::string>(); };
  const auto tap = [&] { lv_obj_send_event(tile, LV_EVENT_CLICKED, nullptr); };
  const auto state = [](json data) { State::get_instance()->set_data("printer_state", data, ""); };
  json only = json::array({{{"id", "output_pin light"}, {"display_name", "Light"}, {"pwm", true}}});
  requests.clear();
  state({{"output_pin light", {{"value", 0.4}}}});
  main.create_leds(only);
  assert(find_label(tile, "40%"));
  tap();
  assert(script() == "SET_PIN PIN=light VALUE=0" && find_label(tile, "Off"));
  tap();
  assert(script() == "SET_PIN PIN=light VALUE=0.4");

  lv_obj_send_event(tile, LV_EVENT_LONG_PRESSED, nullptr);
  auto *page = lv_obj_get_child(lv_screen_active(), -1);
  lv_obj_send_event(button_of(page, "75%"), LV_EVENT_CLICKED, nullptr);
  assert(script() == "SET_PIN PIN=light VALUE=0.75");
  json nothing = json::object();
  main.consume(nothing);
  assert(find_label(tile, "75%"));
  lv_obj_move_to_index(page, 0);

  // several: one tap for all of them, a line for each
  json several = json::array({{{"id", "output_pin light"}, {"display_name", "Light"}, {"pwm", true}},
                              {{"id", "led bar"}, {"display_name", "Bar"}, {"pwm", false}}});
  main.create_leds(several);
  tap();
  assert(requests.size() == 2 && script() == "SET_PIN PIN=light VALUE=0" && script() == "SET_LED LED=bar WHITE=0");
  tap();
  assert(requests.size() == 2 && script().rfind("SET_PIN PIN=light VALUE=0.", 0) == 0 && script() == "SET_LED LED=bar WHITE=1");
  lv_obj_send_event(tile, LV_EVENT_LONG_PRESSED, nullptr);
  lv_obj_update_layout(page);
  assert(lv_obj_get_child(lv_screen_active(), -1) == page && lv_obj_is_visible(find_label(page, "Bar")));
  lv_obj_send_event(button_of(page, "Bar"), LV_EVENT_CLICKED, nullptr);
  assert(lv_obj_is_hidden(button_of(page, "50%")));  // it only switches
  lv_obj_move_to_index(page, 0);

  // Colours where Klipper has them, at the brightness in use; the white LED for
  // white where there is one.
  state({{"configfile", {{"settings", {{"led rgbw", {{"red_pin", "a"}, {"green_pin", "b"}, {"blue_pin", "c"},
                                                      {"white_pin", "d"}}},
                                       {"neopixel strip", {{"color_order", json::array({"GRB"})}}}}}}},
         {"led rgbw", {{"color_data", json::array({json::array({0.0, 0.0, 0.5, 0.0})})}}}});
  json coloured = json::array({{{"id", "led rgbw"}, {"display_name", "Ring"}}});
  main.create_leds(coloured);
  assert(find_label(tile, "50%"));
  lv_obj_send_event(tile, LV_EVENT_LONG_PRESSED, nullptr);
  auto *line = lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(button_of(page, "25%"))), 2);
  assert(lv_obj_get_child_count(line) == 10 && !lv_obj_is_hidden(line));
  lv_obj_send_event(lv_obj_get_child(line, 2), LV_EVENT_CLICKED, nullptr);
  assert(script() == "SET_LED LED=rgbw RED=0.5 GREEN=0 BLUE=0 WHITE=0");
  lv_obj_send_event(button_of(page, "Max"), LV_EVENT_CLICKED, nullptr);
  assert(script() == "SET_LED LED=rgbw RED=1 GREEN=0 BLUE=0 WHITE=0");
  tap();
  tap();
  assert(script() == "SET_LED LED=rgbw RED=0 GREEN=0 BLUE=0 WHITE=0");
  assert(script() == "SET_LED LED=rgbw RED=1 GREEN=0 BLUE=0 WHITE=0");
  lv_obj_send_event(lv_obj_get_child(line, 0), LV_EVENT_CLICKED, nullptr);
  assert(script() == "SET_LED LED=rgbw RED=0 GREEN=0 BLUE=0 WHITE=1");
  json strip = json::array({{{"id", "neopixel strip"}, {"display_name", "Strip"}}});
  main.create_leds(strip);
  tap();
  assert(script() == "SET_LED LED=strip RED=1 GREEN=1 BLUE=1 WHITE=0");
  lv_obj_move_to_index(page, 0);

  // one that only switches has no page
  json simple = json::array({{{"id", "led bar"}, {"display_name", "Bar"}, {"pwm", false}}});
  main.create_leds(simple);
  auto *front = lv_obj_get_child(lv_screen_active(), -1);
  lv_obj_send_event(tile, LV_EVENT_LONG_PRESSED, nullptr);
  assert(lv_obj_get_child(lv_screen_active(), -1) == front && requests.empty());
  (void)home;
}

// Holding a tile gives it another colour, on the home pages too.
static void test_tile_colours(MainPanel &main, lv_obj_t *home, lv_obj_t *control) {
  const std::string path = "/tmp/happyscreen-tiles-" + std::to_string(getpid()) + ".cfg";
  auto *conf = Config::get_instance();
  const std::string before = conf->get_path();
  std::ofstream(path) << "[ui]\nlanguage: en\n";
  assert(conf->load(path));
  const auto fill = [](lv_obj_t *obj) { return lv_color_to_u32(lv_obj_get_style_bg_color(obj, LV_PART_MAIN)); };
  const auto row = [](uint32_t i) {  // the names, the tiles, the colours
    return lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), -1), 0), i);
  };
  const auto tap = [](lv_obj_t *obj) { lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr); };
  auto *fans = button_of(control, "Fans");
  auto *home_fans = button_of(home, "Fans");
  auto *macros = button_of(control, "Macros");
  const uint32_t usual = fill(fans), other = fill(macros);
  const uint32_t pages = lv_obj_get_child_count(lv_screen_active());
  lv_obj_send_event(fans, LV_EVENT_LONG_PRESSED, nullptr);
  assert(lv_obj_get_child_count(lv_screen_active()) == pages + 1 && find_label(row(0), "Fans"));
  auto *reset = lv_obj_get_child(row(0), 1);
  assert(lv_obj_has_state(reset, LV_STATE_DISABLED));
  tap(lv_obj_get_child(row(2), 3));
  assert(fill(fans) != usual && fill(fans) == fill(home_fans) && fill(macros) == other);
  assert(conf->get<std::string>("/ui/tile_colours") == "fans D0557F" && !lv_obj_has_state(reset, LV_STATE_DISABLED));
  // another tile from the same popout
  tap(lv_obj_get_child(row(1), 5));
  assert(find_label(row(0), "Macros") && lv_obj_has_state(reset, LV_STATE_DISABLED));
  tap(lv_obj_get_child(row(2), 8));
  assert(fill(macros) != other);
  assert(conf->load(path) && conf->get<std::string>("/ui/tile_colours") == "fans D0557F, macros 424951");
  tap(reset);
  assert(fill(macros) == other && conf->get<std::string>("/ui/tile_colours") == "fans D0557F");
  tap(lv_obj_get_child(row(1), 3));
  tap(reset);
  assert(fill(fans) == usual && fill(home_fans) == usual);
  // the light has its colour only while it is on
  auto *light = button_of(control, "LED");
  json state = {{"output_pin light", {{"value", 0.0}}}};
  json only = json::array({{{"id", "output_pin light"}, {"display_name", "Light"}, {"pwm", true}}});
  const auto lit = [&](double value) {
    state["output_pin light"]["value"] = value;
    State::get_instance()->set_data("printer_state", state, "");
    main.create_leds(only);
    json nothing = json::object();
    main.consume(nothing);
    return fill(light);
  };
  const uint32_t off = lit(0), on = lit(1);
  tap(lv_obj_get_child(row(1), 7));
  tap(lv_obj_get_child(row(2), 1));
  assert(fill(light) != on && fill(light) != off);
  assert(lit(0) == off);
  tap(lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), -1), 0), 3));  // Done
  lv_timer_handler();
  assert(lv_obj_get_child_count(lv_screen_active()) == pages);
  // what is not a colour is not one
  std::ofstream(path) << "[ui]\nlanguage: en\ntile_colours: fans, , macros zzz, light\n";
  assert(conf->load(path));
  assert(lv_color_eq(TileColours::of("fans", lv_color_black()), lv_color_black()));
  assert(lv_color_eq(TileColours::of("macros", lv_color_black()), lv_color_black()));
  unlink(path.c_str());
  assert(conf->load(before));
  requests.clear();
}

// The bell on Home: a dot while something is new, and the list behind it
static void test_notifications(MainPanel &main, lv_obj_t *home) {
  // on a copy: what is found goes to the config
  auto *conf = Config::get_instance();
  const std::string before = conf->get_path();
  const std::string path = "/tmp/happyscreen-eggs-" + std::to_string(getpid()) + ".cfg";
  std::ofstream(path) << "[ui]\nsnake_best: 3\n";
  assert(conf->load(path));
  assert(EasterEggs::found().empty());
  EasterEggs::changed();
  std::function<lv_obj_t *(lv_obj_t *)> egg_in = [&](lv_obj_t *parent) -> lv_obj_t * {
    if (lv_obj_check_type(parent, &lv_image_class) && lv_image_get_src(parent) == Icons::EGG) {
      return lv_obj_get_parent(parent);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
      if (auto *found = egg_in(lv_obj_get_child(parent, i))) {
        return found;
      }
    }
    return nullptr;
  };
  auto *eggs_btn = egg_in(lv_screen_active());
  assert(eggs_btn && lv_obj_is_hidden(eggs_btn));

  auto *bell = lv_obj_get_parent(find_label(home, LV_SYMBOL_BELL));
  auto *dot = lv_obj_get_child(bell, 1);
  const auto warn = [&](json warnings) {
    json update = {{"params", json::array({{{"configfile", {{"warnings", std::move(warnings)}}}}})}};
    main.consume(update);
  };
  MessageLog::clear();
  assert(!lv_obj_is_hidden(bell) && lv_obj_is_hidden(dot));
  const char *text = "Option 'off_below' in section 'fan' is deprecated.";
  warn(json::array({{{"type", "deprecated_option"}, {"message", text}}, {{"type", "odd"}, {"message", nullptr}}}));
  assert(!lv_obj_is_hidden(dot));
  json other = {{"params", json::array({{{"heater_bed", {{"temperature", 20.0}}}}})}};
  main.consume(other);  // says nothing of the warnings, so they stay
  assert(!lv_obj_is_hidden(dot));

  lv_obj_send_event(bell, LV_EVENT_CLICKED, nullptr);
  auto *sheet = lv_obj_get_child(lv_layer_top(), -1);
  assert(find_label(sheet, "Notifications") && find_label(sheet, text) && find_label(sheet, "Stays here until it is fixed"));
  assert(!find_label(sheet, LV_SYMBOL_TRASH));  // it cannot be cleared from here
  assert(lv_obj_is_hidden(dot));
  lv_obj_send_event(button_of(sheet, LV_SYMBOL_CLOSE), LV_EVENT_CLICKED, nullptr);
  lv_timer_handler();

  warn(json::array());
  lv_obj_send_event(bell, LV_EVENT_CLICKED, nullptr);
  sheet = lv_obj_get_child(lv_layer_top(), -1);
  assert(find_label(sheet, "No errors or warnings") && !find_label(sheet, text));
  lv_obj_send_event(button_of(sheet, LV_SYMBOL_CLOSE), LV_EVENT_CLICKED, nullptr);
  lv_timer_handler();

  // held, it rings instead of opening the list
  auto *pointer = create_pointer();
  lv_obj_update_layout(lv_screen_active());
  const int x = (bell->coords.x1 + bell->coords.x2) / 2, y = (bell->coords.y1 + bell->coords.y2) / 2;
  const auto above = lv_obj_get_child_count(lv_layer_top());
  pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
  usleep((pointer->long_press_time + 1) * 1000);
  pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
  assert(Party::showing());
  pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
  assert(lv_obj_get_child_count(lv_layer_top()) == above + 1);  // the show, and no list
  assert(!lv_obj_has_state(bell, LV_STATE_PRESSED));
  Party::stop();
  lv_timer_handler();
  delete_pointer(pointer);

  // The console has a button for them from now on, and its list this one and
  // not a word of the others
  const auto saved = [&](const char *line) {
    std::ifstream file(path);
    return std::string(std::istreambuf_iterator<char>(file), {}).find(std::string(line) + "\n") != std::string::npos;
  };
  const auto open_eggs = [&] {
    lv_obj_send_event(eggs_btn, LV_EVENT_CLICKED, nullptr);
    return lv_obj_get_child(lv_layer_top(), -1);
  };
  assert(!lv_obj_is_hidden(eggs_btn) && saved("easter_eggs: bell"));
  sheet = open_eggs();
  assert(find_label(sheet, "Easter eggs") && find_label(sheet, "Ding dong") && find_label(sheet, "> ring the bell"));
  assert(!find_label(sheet, "Googly eyes") && !find_label(sheet, "> hello there"));
  // tapped there, it is typed again: the answer is in the console
  lv_obj_send_event(button_of(sheet, LV_SYMBOL_PLAY), LV_EVENT_CLICKED, nullptr);
  assert(Party::showing());
  Party::stop();
  lv_timer_handler();

  assert(EasterEggs::answer("Hello there!") == "General Kenobi!" && EasterEggs::answer("look at me") == "I see you.");
  Party::stop();
  EasterEggs::find("bell");  // again
  assert(saved("easter_eggs: bell, hello there, eyes"));
  sheet = open_eggs();
  assert(find_label(sheet, "Googly eyes") && find_label(sheet, "> hello there") && find_label(sheet, "General Kenobi!"));
  assert(!find_label(sheet, "Spaghetti"));
  lv_obj_send_event(button_of(sheet, LV_SYMBOL_CLOSE), LV_EVENT_CLICKED, nullptr);
  lv_timer_handler();
  assert(!EasterEggs::start("no such egg") && EasterEggs::answer("G28").empty() && EasterEggs::found().size() == 3);
  assert(conf->load(path) && EasterEggs::found().size() == 3);  // the next start knows them

  // the developers' line has to be exact, and saves every one at once
  assert(EasterEggs::answer("AScreenTooHappyIsGood,IfScreenGrumpy,MakeitHappy.").empty() && EasterEggs::found().size() == 3);
  assert(!EasterEggs::answer("AScreenTooHappyisGood,IfScreenGrumpy,MakeitHappy.").empty());
  assert(conf->load(path));
  const auto all = EasterEggs::found();
  assert(all.size() == 18 && !Party::showing());
  sheet = open_eggs();
  for (const auto *egg : all) {
    assert(find_label(sheet, egg->title != nullptr ? egg->title : (std::string("> ") + egg->said).c_str()));
  }
  lv_obj_send_event(button_of(sheet, LV_SYMBOL_CLOSE), LV_EVENT_CLICKED, nullptr);
  lv_timer_handler();
  unlink(path.c_str());
  assert(conf->load(before));
  EasterEggs::changed();
  lv_timer_handler();
  std::puts("notification tests passed");
}

// plugins' tiles on the control page: on pages after the first, and no others
static void test_control_pages() {
  auto *tab = lv_obj_create(lv_screen_active());
  lv_obj_set_size(tab, LV_PCT(100), LV_PCT(100));
  ControlPages pages(tab);
  auto *pager = pages.get_container();
  const auto at = [&](lv_obj_t *tile) { return lv_obj_get_index(lv_obj_get_parent(tile)); };
  const auto fills = [&] {
    lv_obj_update_layout(tab);
    return lv_obj_get_width(pages.first()) == lv_obj_get_content_width(pager);
  };
  assert(lv_obj_get_child_count(pager) == 1 && !lv_obj_has_flag(pager, LV_OBJ_FLAG_SCROLLABLE) && fills());
  std::vector<lv_obj_t *> tiles;
  for (int i = 0; i < 9; i++) {
    tiles.push_back(lv_obj_create(tab));
    pages.add(std::string(1, static_cast<char>('i' - i)), tiles.back());  // the last to come is the first by name
  }
  assert(lv_obj_get_child_count(pager) == 3 && lv_obj_has_flag(pager, LV_OBJ_FLAG_SCROLLABLE) && fills());
  assert(at(tiles[0]) == 2 && at(tiles[1]) == 1 && at(tiles[8]) == 1);
  lv_obj_update_layout(tab);
  assert(lv_obj_get_y(tiles[8]) == 0 && lv_obj_get_x(tiles[8]) == 0 && lv_obj_get_width(tiles[8]) > 20);
  lv_obj_scroll_to_x(pager, 10000, LV_ANIM_OFF);
  for (int i = 0; i < 9; i++) {
    pages.remove(std::string(1, static_cast<char>('i' - i)));
    lv_obj_delete(tiles[i]);
  }
  pages.remove("never there");
  assert(lv_obj_get_child_count(pager) == 1 && lv_obj_get_scroll_x(pager) == 0 && fills());
  lv_obj_delete(tab);
}

static void test_home_actions(MainPanel &main, lv_obj_t *tabs) {
  {  // a print that starts wakes the screen when that is on; one that goes on after a pause doesn't
    const auto idle_after = [&](const char *state) {
      lv_display_get_default()->last_activity_time = lv_tick_get() - 60000;
      json now = {{"params", json::array({{{"print_stats", {{"state", state}}}}})}};
      State::get_instance()->consume(now);
      main.consume(now);
      return lv_display_get_inactive_time(NULL);
    };
    idle_after("standby");
    assert(idle_after("printing") >= 60000);
    Config::get_instance()->set_session("ui", "wake_on_print", true);
    assert(idle_after("complete") >= 60000 && idle_after("printing") < 1000);
    assert(idle_after("paused") >= 60000 && idle_after("printing") >= 60000);
    Config::get_instance()->set_session("ui", "wake_on_print", false);
    idle_after("standby");
    requests.clear();
  }
  auto *pages = Tabs::pages(tabs);
  auto *home = lv_obj_get_child(pages, 0);
  const auto control_index = lv_obj_get_child_count(pages) - 2;
  auto *control = lv_obj_get_child(pages, control_index);
  test_notifications(main, home);
  auto *stop_label = find_label(tabs, "Stop");
  assert(stop_label);
  auto *stop = lv_obj_get_parent(stop_label);
  lv_obj_update_layout(lv_screen_active());
  assert(lv_obj_get_parent(stop) == tabs);
  assert(!find_label(home, "Stop"));
  auto *buttons = Tabs::buttons(tabs);
  auto *matrix = reinterpret_cast<lv_buttonmatrix_t *>(buttons);
  // Stop lines up with the tabs above it and keeps clear of them
  const auto &last = matrix->button_areas[matrix->btn_cnt - 1];
  assert(stop->coords.x1 == buttons->coords.x1 + last.x1 && std::abs(stop->coords.x2 - (buttons->coords.x1 + last.x2)) <= 1);
  assert(buttons->coords.y1 + last.y2 < stop->coords.y1);
  assert(stop->coords.y2 < screen_height && lv_obj_get_height(stop) >= Theme::scale_r(36));

  json fans = {{"fan", {{"display_name", "Part cooling"}}}, {"fan_generic aux", {{"display_name", "Aux"}}},
               {"heater_fan hotend", {{"display_name", "Hotend"}}}};
  main.create_fans(fans);
  json leds = json::array({{{"id", "output_pin light"}, {"display_name", "Light"}, {"pwm", true}}});
  main.create_leds(leds);
  test_lights(main, home, control);
  test_tile_colours(main, home, control);
  test_home_temperatures(main, home);
  test_print_lockout(main, home, control);
  test_home_editor(tabs, home);
  requests.clear();

  for (const auto &action : {std::make_pair("Extruder", "Load"), std::make_pair("Fans", "All On"),
                             std::make_pair("Macros", "No macros configured"),
                             std::make_pair("Preheat", "PETG"), std::make_pair("Fine Tune", "Flow")}) {
    auto open = [&] {
      select_page(tabs, control_index);
      lv_obj_send_event(button_of(control, action.first), LV_EVENT_CLICKED, nullptr);
      auto *panel = lv_obj_get_child(lv_screen_active(), -1);
      lv_obj_update_layout(lv_screen_active());
      auto *content = find_label(panel, action.second);
      if (content == nullptr || !lv_obj_is_visible(content)) {
        std::fprintf(stderr, "Missing page content: %s\n", action.second);
      }
      assert(content && lv_obj_is_visible(content));
      assert(panel->coords.x2 == screen_width - 1);
      assert(panel->coords.y1 == 0 && panel->coords.y2 == screen_height - 1);
      return panel;
    };
    auto *panel = open();
    // the header is the way back, all along the top of the page
    auto *header = lv_obj_get_child(panel, 0);
    assert(header->coords.y1 == 0 && lv_obj_get_width(header) == lv_obj_get_width(panel));
    assert(lv_obj_get_height(header) >= Theme::scale_r(34));
    auto *pointer = create_pointer();
    const int x = (header->coords.x1 + header->coords.x2) / 2;
    const int y = (header->coords.y1 + header->coords.y2) / 2;
    pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
    assert(pointer->pointer.act_obj == header);
    pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
    delete_pointer(pointer);
    lv_timer_handler();
    lv_obj_update_layout(lv_screen_active());
    assert(lv_obj_get_child(lv_screen_active(), -1) == tabs || !lv_obj_is_visible(lv_obj_get_child(lv_screen_active(), -1)));
    assert(requests.empty());
  }

  // A sidebar tab leaves whatever page is open.
  select_page(tabs, control_index);
  lv_obj_send_event(button_of(control, "Fans"), LV_EVENT_CLICKED, nullptr);
  auto *fan_page = lv_obj_get_child(lv_screen_active(), -1);
  select_page(tabs, 0);
  assert(main.home_active() && lv_obj_get_index(fan_page) < lv_obj_get_index(tabs));

  // Half speed is one tap, for the fan it is under.
  lv_obj_send_event(button_of(fan_page, "50%"), LV_EVENT_CLICKED, nullptr);
  assert(take("printer.gcode.script").params["script"].get<std::string>().rfind("M106 S127", 0) == 0);

  // A fan that measures its speed has it in the list and in the dial, the others nothing.
  const auto measure = [&](double rpm) {
    json state = {{"fan", {{"speed", 0.5}, {"rpm", rpm}}}, {"fan_generic aux", {{"speed", 0.5}}}};
    State::get_instance()->set_data("printer_state", state, "");
    select_page(tabs, control_index);
    lv_obj_send_event(button_of(control, "Fans"), LV_EVENT_CLICKED, nullptr);
  };
  assert(!find_label(fan_page, "5700 rpm"));
  measure(5698.3);
  assert(find_label(fan_page, "5700 rpm", true));
  measure(0);
  assert(find_label(fan_page, "0 rpm", true) && !find_label(fan_page, "5700 rpm"));
  select_page(tabs, 0);

  // The tile has a line for each that can be set, the speed alone when it is
  // the only one, and nothing without one.
  const auto tile_says = [&](const char *text) {
    json turning = {{"heater_fan hotend", {{"speed", 1.0}}}};
    State::get_instance()->set_data("printer_state", turning, "");
    json changed = {{"params", json::array({turning})}};
    main.consume(changed);
    return find_label(button_of(control, "Fans"), text) != nullptr;
  };
  assert(tile_says("Part cooling\nAux") && tile_says("50%\n50%"));
  json hotend = {{"heater_fan hotend", {{"display_name", "Hotend"}}}};
  main.create_fans(hotend);
  assert(!tile_says("0%") && !tile_says("100%") && !tile_says("50%\n50%"));
  assert(find_label(fan_page, "Hotend") && lv_obj_is_hidden(find_label(fan_page, "None found")));
  json no_fans = json::object();
  main.create_fans(no_fans);
  assert(!lv_obj_is_hidden(find_label(fan_page, "None found")));
  hotend["fan"] = {{"display_name", "Part cooling"}};
  main.create_fans(hotend);
  assert(tile_says("50%") && !tile_says("Part cooling"));
  hotend["fan_generic a"] = {{"display_name", "Chamber Exhaust"}};
  hotend["fan_generic b"] = {{"display_name", "Chamber Recirc"}};
  main.create_fans(hotend);
  assert(tile_says("Part cooling\nExhaust\nRecirc") && tile_says("50%\n0%\n0%"));
  // the fan stays on the tile, clear of its name and of the list
  lv_obj_update_layout(lv_screen_active());
  auto *fan_tile = button_of(control, "Fans");
  auto *fan_icon = lv_obj_get_child(fan_tile, 0);
  assert(!lv_obj_is_hidden(fan_icon) && lv_obj_get_width(fan_icon) > 0);
  for (const char *text : {"Fans", "Part cooling\nExhaust\nRecirc", "50%\n0%\n0%"}) {
    lv_area_t both;
    assert(!lv_area_intersect(&both, &fan_icon->coords, &find_label(fan_tile, text)->coords));
  }
  // French has the shared word first, so what tells them apart has to stay
  assert(I18n::load("fr"));
  json french = {{"fan", {{"display_name", "Part Cooling"}}},
                 {"fan_generic a", {{"display_name", "Chamber Cooling"}}},
                 {"fan_generic b", {{"display_name", "Chamber Exhaust"}}}};
  main.create_fans(french);
  assert(tile_says("Pièce\nChambre\nExtraction"));
  I18n::load("en");
  main.create_fans(fans);
  requests.clear();

  // One that follows a heater shows its speed and cannot be picked, or set.
  assert(lv_obj_is_clickable(button_of(fan_page, "Part cooling")));
  assert(!lv_obj_is_clickable(lv_obj_get_parent(find_label(fan_page, "Hotend"))));
  lv_obj_send_event(button_of(fan_page, "All On"), LV_EVENT_CLICKED, nullptr);
  assert(requests.size() == 2);
  assert(take("printer.gcode.script").params["script"].get<std::string>().rfind("M106 S255", 0) == 0);
  assert(take("printer.gcode.script").params["script"] == "SET_FAN_SPEED FAN=aux SPEED=1");

  // Preheat heats what is chosen, and Move opens the pad on its home page.
  select_page(tabs, control_index);
  lv_obj_send_event(button_of(control, "Preheat"), LV_EVENT_CLICKED, nullptr);
  auto *preheat = lv_obj_get_child(lv_screen_active(), -1);
  lv_obj_send_event(button_of(preheat, "PETG"), LV_EVENT_CLICKED, nullptr);
  assert(take("printer.gcode.script").params["script"].get<std::string>().rfind(
             "SET_HEATER_TEMPERATURE HEATER=heater_bed TARGET=75", 0) == 0);
  select_page(tabs, control_index);
  lv_obj_send_event(button_of(control, "Move"), LV_EVENT_CLICKED, nullptr);
  lv_obj_update_layout(lv_screen_active());
  assert(main.home_active() && lv_obj_is_visible(button_of(home, "Home All")));
  assert(requests.empty());

  // The nav E-stop is reachable while a home action covers the page.
  select_page(tabs, control_index);
  lv_obj_send_event(button_of(control, "Fans"), LV_EVENT_CLICKED, nullptr);
  auto *pointer = create_pointer();
  const int x = (stop->coords.x1 + stop->coords.x2) / 2;
  const int y = (stop->coords.y1 + stop->coords.y2) / 2;
  pointer_event(pointer, x, y, LV_INDEV_STATE_PRESSED);
  assert(pointer->pointer.act_obj == stop);
  pointer_event(pointer, x, y, LV_INDEV_STATE_RELEASED);
  delete_pointer(pointer);
  assert(requests.empty()); // A normal tap requires confirmation.
  auto *dialog = lv_obj_get_parent(find_label(lv_screen_active(), "Emergency Stop"));
  choose(dialog, 0);
  assert(requests.empty());
  lv_obj_send_event(stop, LV_EVENT_CLICKED, nullptr);
  dialog = lv_obj_get_parent(find_label(lv_screen_active(), "Emergency Stop"));
  choose(dialog, 1);
  take("printer.emergency_stop");
  assert(requests.empty());

  const std::string config_path = "/tmp/grumpy-navigation-" + std::to_string(getpid()) + ".cfg";
  {
    std::ofstream config(config_path);
    config << "[ui]\nprompt_emergency_stop: false\n";
  }
  assert(Config::get_instance()->load_override(config_path));
  lv_obj_send_event(stop, LV_EVENT_CLICKED, nullptr);
  assert(requests.empty()); // With confirmation off, only a long press fires.
  lv_obj_send_event(stop, LV_EVENT_LONG_PRESSED, nullptr);
  take("printer.emergency_stop");
  lv_obj_send_event(stop, LV_EVENT_CLICKED, nullptr);
  assert(requests.empty());
  assert(load_shipped_config());
  std::remove(config_path.c_str());
  select_page(tabs, 0);
  main.set_klipper_ready(false);
  assert(lv_obj_has_state(stop, LV_STATE_DISABLED));
  main.set_klipper_ready(true);
  assert(!lv_obj_has_state(stop, LV_STATE_DISABLED));
}

// The sidebar in another order, Stop among it: every button opens the page of
// its icon and Stop has a place of its own.
static void test_sidebar_order(MainPanel &main, lv_obj_t *tabs) {
  auto *pages = Tabs::pages(tabs);
  auto *buttons = Tabs::buttons(tabs);
  auto *matrix = reinterpret_cast<lv_buttonmatrix_t *>(buttons);
  auto *stop = lv_obj_get_parent(find_label(tabs, "Stop"));
  auto *home = lv_obj_get_child(pages, 0);
  auto *control = lv_obj_get_child(pages, lv_obj_get_child_count(pages) - 2);
  Config::get_instance()->set_override_path("/tmp/grumpy-sidebar-" + std::to_string(getpid()) + ".cfg");
  auto *print_page = lv_obj_get_child(pages, lv_obj_get_child_count(pages) - 3);
  const auto order = [&](const char *text) {
    Config::get_instance()->set_ui("sidebar", std::string(text));
    main.order_tabs();
    lv_obj_update_layout(lv_screen_active());
  };
  const auto check = [&](int stop_row) {
    const auto &places = matrix->button_areas;
    const int rows = stop_row + 1 > matrix->btn_cnt ? stop_row + 1 : matrix->btn_cnt;
    assert(std::abs(stop->coords.y1 * rows / screen_height - stop_row) <= 0);
    for (uint16_t i = 0; i < matrix->btn_cnt; ++i) {
      const bool hidden = lv_buttonmatrix_has_button_ctrl(buttons, i, LV_BUTTONMATRIX_CTRL_HIDDEN);
      const bool apart = buttons->coords.y1 + places[i].y2 < stop->coords.y1 ||
                         buttons->coords.y1 + places[i].y1 > stop->coords.y2;
      assert(hidden == (i == stop_row) && apart == !hidden);
    }
  };
  order("control stop home print settings");
  assert(lv_obj_get_index(control) == 0 && lv_obj_get_index(home) == 2);
  check(1);
  select_page(tabs, 0);
  assert(!main.home_active() && lv_obj_is_visible(button_of(control, "Fans")));
  main.show_home_page();
  assert(main.home_active() && Tabs::selected(tabs) == 2);
  // one left out of the setting is still there
  order("stop home print control");
  assert(lv_obj_get_child_count(pages) == 5 && lv_obj_get_index(home) == 1 && lv_obj_get_index(print_page) == 2);
  check(0);
  order("home print control settings stop");
  assert(lv_obj_get_index(home) == 0 && lv_obj_get_index(control) == 2);
  check(4);
  std::remove(("/tmp/grumpy-sidebar-" + std::to_string(getpid()) + ".cfg").c_str());
  lv_obj_update_layout(lv_screen_active());
}

static void test_navigation(KWebSocketClient &ws, std::mutex &lock) {
  auto &main = create_navigation(ws, lock);
  assert(!find_spinner(lv_screen_active())); // Idle Wi-Fi and file panels need no spinner animations.
  auto *tabs = navigation();
  test_control_pages();
  test_home_actions(main, tabs);
  auto *buttons = Tabs::buttons(tabs);
  auto *pages = Tabs::pages(tabs);
  const auto print_index = lv_obj_get_child_count(pages) - 3;
  auto *page = lv_obj_get_child(pages, print_index);
  panel_root = lv_obj_get_child(page, 0);
  assert(lv_obj_is_hidden(panel_root));
  assert(!find_label(tabs, "Print")); // printing is a nav icon, not a Home action
  select_page(tabs, print_index);
  assert(!lv_obj_is_hidden(panel_root));
  assert(lv_obj_is_visible(buttons));
  assert(requests.size() == 1 && requests.front().method == "server.files.list");
  select_page(tabs, print_index);
  assert(requests.size() == 1); // reselecting does not reload
  reply_files(file_list());
  auto *grid = lv_obj_get_parent(lv_obj_get_parent(label("part_0")));
  const int columns = screen_width == 480 ? 3 : 4;
  auto *row_start = lv_obj_get_parent(label("part_0"));
  auto *row_end = lv_obj_get_parent(label(("part_" + std::to_string(columns - 1)).c_str()));
  auto *next_row = lv_obj_get_parent(label(("part_" + std::to_string(columns)).c_str()));
  assert(lv_obj_get_y(row_start) == lv_obj_get_y(row_end));
  assert(lv_obj_get_y(next_row) > lv_obj_get_y(row_start));
  assert(!find_label(panel_root, "Back"));
  assert(lv_obj_get_scrollbar_mode(grid) == LV_SCROLLBAR_MODE_OFF);
  // Swiping directly on a file scrolls the gallery without opening its modal.
  lv_obj_update_layout(tabs);
  const int swipe_x = (row_end->coords.x1 + row_end->coords.x2) / 2;
  const int swipe_y = (row_end->coords.y1 + row_end->coords.y2) / 2;
  auto *pointer = create_pointer();
  lv_obj_set_scroll_momentum(grid, false);
  pointer_event(pointer, swipe_x, swipe_y, LV_INDEV_STATE_PRESSED);
  assert(pointer->pointer.act_obj == row_end);
  pointer_event(pointer, swipe_x, swipe_y - Theme::scale_r(50), LV_INDEV_STATE_PRESSED);
  pointer_event(pointer, swipe_x, swipe_y - Theme::scale_r(50), LV_INDEV_STATE_RELEASED);
  assert(lv_obj_get_scroll_y(grid) > 0);
  assert(!find_action(lv_layer_top(), "Print"));
  lv_obj_set_scroll_momentum(grid, true);
  delete_pointer(pointer);
  auto stale = take("server.files.metadata");
  select_page(tabs, 0);
  assert(lv_obj_is_hidden(panel_root));
  assert(lv_obj_get_child_count(grid) == 0); // leaving the tab releases its cards
  auto details = metadata();
  stale.callback(details);
  assert(requests.empty());

  select_page(tabs, print_index);
  reply_files(file_list(1));
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  click("part_0");
  click("Print");
  assert(take("printer.print.start").params["filename"] == "part_0.gcode");
  assert(main.home_active()); // starting a print leaves the file browser
  auto *status_panel = lv_obj_get_child(lv_screen_active(), -1);
  lv_obj_update_layout(lv_screen_active());
  assert(find_label(status_panel, "Fine Tune"));
  assert(!find_label(status_panel, "Stop"));
  assert(status_panel->coords.x1 == lv_obj_get_width(buttons));
  select_page(tabs, 0);
  assert(lv_obj_get_index(status_panel) < lv_obj_get_index(tabs));
  assert(lv_obj_is_hidden(panel_root));
  main.set_klipper_ready(false); // close the print-status overlay
  main.set_klipper_ready(true);
  select_page(tabs, print_index);
  stale = take("server.files.list");
  printer_state("printing");
  json update = {{"params", json::array({{{"print_stats", {{"state", "printing"}}}}})}};
  main.consume(update);
  assert(main.home_active());
  select_page(tabs, print_index);  // the running print now, not the files
  status_panel = lv_obj_get_child(lv_screen_active(), -1);
  assert(find_label(status_panel, "Fine Tune"));
  assert(lv_obj_is_hidden(panel_root));
  auto listing = file_list();
  stale.callback(listing);
  assert(lv_obj_get_child_count(grid) == 0 && requests.empty());
  printer_state("standby");
  main.set_klipper_ready(false);
  test_sidebar_order(main, tabs);
  lv_obj_move_to_index(tabs, 0);
  panel_root = nullptr;
}

static lv_obj_t *find_table(lv_obj_t *parent) {
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
    lv_obj_t *child = lv_obj_get_child(parent, i);
    lv_obj_t *found = lv_obj_check_type(child, &lv_table_class) ? child : find_table(child);
    if (found != nullptr) {
      return found;
    }
  }
  return nullptr;
}

// a temperature shrinks beside its target, and never breaks its degree sign off
static void test_temperature_on_one_line() {
  auto *root = lv_obj_create(lv_screen_active());
  lv_obj_set_size(root, 800, 480);
  KWebSocketClient ws(nullptr);
  {
    Numpad numpad(root);
    auto *cell = lv_obj_create(root);
    lv_obj_set_size(cell, 168, 204);
    lv_obj_set_style_pad_all(cell, 0, 0);
    lv_obj_set_style_border_width(cell, 0, 0);
    SensorContainer sensor(ws, cell, Icons::EXTRUDER, "Nozzle T0", lv_color_white(), false, true, numpad, "extruder",
                           nullptr, nullptr);
    sensor.card();
    for (const int target : {0, 215, 60, 300, 0}) {
      sensor.update_target(target);
      for (int value = 20; value <= 300; value++) {
        sensor.update_value(value);
        lv_obj_update_layout(root);
        auto *label = lv_obj_get_child(lv_obj_get_child(sensor.get_sensor(), -1), 0);
        assert(lv_label_get_text(label) == std::to_string(value) + "°");
        lv_point_t size;
        lv_text_get_size(&size, lv_label_get_text(label), lv_obj_get_style_text_font(label, LV_PART_MAIN), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        assert(size.x <= lv_obj_get_width(label));
      }
    }
  }
  lv_obj_delete(root);
}

// The number pad's own presets, and a heater that is off but still hot.
static void test_heater_pad() {
  auto *root = lv_obj_create(lv_screen_active());
  lv_obj_set_size(root, 400, 400);
  KWebSocketClient ws(nullptr);
  {
    Numpad numpad(root);
    numpad.cover_from(0);
    auto *pad = lv_obj_get_child(root, 0);
    SensorContainer sensor(ws, root, Icons::BED, "Bed", lv_color_white(), true, true, numpad, "heater_bed", nullptr, nullptr);
    sensor.card();
    sensor.update_target(0);
    sensor.update_value(50);
    const auto cooling = [root] { return !lv_obj_is_hidden(find_label(root, "Cooling")); };
    assert(cooling());
    sensor.update_value(47);
    assert(cooling());  // no flicker at the limit
    sensor.update_value(46);
    assert(!cooling());

    lv_obj_send_event(sensor.get_sensor(), LV_EVENT_CLICKED, nullptr);
    assert(!find_label(pad, "Off"));  // it is
    lv_obj_send_event(lv_obj_get_parent(find_label(pad, "PETG 75°")), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"] == "SET_HEATER_TEMPERATURE HEATER=heater_bed TARGET=75");
    assert(lv_obj_is_hidden(pad));
    lv_timer_handler();  // gone, as it is not in use
    assert(!find_label(pad, "PETG 75°"));
    sensor.update_target(75);
    lv_obj_send_event(sensor.get_sensor(), LV_EVENT_CLICKED, nullptr);
    lv_obj_send_event(lv_obj_get_parent(find_label(pad, "Off")), LV_EVENT_CLICKED, nullptr);
    assert(take("printer.gcode.script").params["script"] == "SET_HEATER_TEMPERATURE HEATER=heater_bed TARGET=0");
    lv_timer_handler();

    printer_state("printing");
    lv_obj_send_event(sensor.get_sensor(), LV_EVENT_CLICKED, nullptr);
    assert(!find_label(pad, "Off") && !find_label(pad, "PETG 75°"));
    numpad.background();
    State::get_instance()->reset();
    lv_timer_handler();
    assert(lv_obj_has_state(sensor.get_sensor(), LV_STATE_USER_1));

    // a fan's target is when it starts to cool: shown, but nothing heats
    SensorContainer fan(ws, root, Icons::HEATER, "Chamber", lv_color_white(), true, false, numpad,
                        "temperature_fan chamber_fan", nullptr, nullptr);
    fan.card();
    fan.update_target(35);
    assert(!lv_obj_has_state(fan.get_sensor(), LV_STATE_USER_1));
    assert(!lv_obj_is_hidden(find_label(fan.get_sensor(), "/ 35°")));
  }
  lv_obj_delete(root);
}

static void test_dryers() {
  std::vector<std::string> sent;
  DryerPanel panel([&sent](const std::string &gcode) { sent.push_back(gcode); });
  lv_obj_t *tab = lv_obj_create(lv_screen_active());
  lv_obj_set_size(tab, 700, 480);
  const auto report = [](json status) {
    State::get_instance()->reset();
    json result = {{"result", {{"status", status}}}};
    State::get_instance()->set_data("printer_state", result, "/result/status");
  };
  // neither: no strip, and nothing of the tab taken
  report({{"AFC", json::object()}});
  panel.detect();
  panel.attach(tab, true);
  assert(!panel.available() && lv_obj_get_child_count(tab) == 0);

  const auto chamber = [](bool drying, int minutes) {
    return json{{"drying", drying}, {"temperature", 42}, {"humidity", 30}, {"remaining_minutes", minutes}};
  };
  json vds = {{"connected", true}, {"in_bootloader", false}, {"chambers", {{"A", chamber(true, 95)}, {"B", chamber(false, 0)}}}};
  const auto ace = [](double duration, double remain) {
    return json{{"ace_connected", true}, {"ace_dryer", "drying"}, {"ace_temp", 40.6}, {"ace_dryer_target", 50},
                {"ace_dryer_duration", duration}, {"ace_dryer_remain", remain}};
  };
  report({{"creator5_dryer", vds}, {"AFC_ACE one", ace(240, 14000)}, {"AFC_ACE2 two", ace(28800, 28773)},
          {"AFC_lane lane1", {{"unit", "one"}, {"material", "PLA"}, {"color", "#ff0000"}, {"prep", true}}},
          {"AFC_lane lane9", {{"unit", "Tools"}, {"material", "PLA"}}},
          {"configfile", {{"settings", {{"afc_ace2 two", {{"max_dryer_temperature", 65.0}}}}}}}});
  panel.detect();
  panel.attach(tab, true);
  assert(panel.units(false).size() == 2 && panel.units(true).empty() && lv_obj_get_child_count(tab) == 1);
  const auto &one = panel.units(false)[0];
  assert(one.minutes_left == 234 && one.temperature == 41 && one.humidity == -1 && one.hottest == 55);  // was seconds
  assert(one.percent == 2 && panel.units(false)[1].percent == 0);
  assert(one.spools.size() == 1 && one.spools[0].filled);
  assert(panel.units(false)[1].minutes_left == 480 && panel.units(false)[1].hottest == 65);
  panel.show(false);
  panel.start(panel.units(false)[1], 65, 12, true);
  assert(sent.back() == "AFC_ACE_DRY UNIT=two TEMP=65 DURATION=720");

  // too hot for what is in it: nothing is sent before that is answered
  for (const auto &known : std::vector<std::pair<const char *, int>>{{"PLA", 55}, {"pla+ silk", 55}, {"PLA-CF", 55},
       {"PETG HF", 70}, {"PCTG", 70}, {"TPU 95A", 70}, {"ASA", 80}, {"PVA", 80}, {"PAHT-CF", 85}, {"PA6", 85}, {"PC", 0}, {"", 0}}) {
    assert(DryerPanel::limit_of(known.first) == known.second);
  }
  const auto lane = [](const char *material, bool filled) {
    return json{{"unit", "two"}, {"material", material}, {"prep", filled}};
  };
  const auto press = [](const char *text) {
    auto *label = find_label(lv_screen_active(), text);
    assert(label);
    lv_obj_send_event(lv_obj_get_parent(label), LV_EVENT_CLICKED, nullptr);
    lv_timer_handler();
  };
  report({{"AFC_ACE2 two", ace(0, 0)}, {"AFC_lane lane1", lane("PETG", true)}, {"AFC_lane lane2", lane("PLA Silk", true)},
          {"AFC_lane lane3", lane("PC", true)}});
  panel.detect();
  panel.attach(tab, true);
  panel.show(false);
  sent.clear();
  panel.ask(panel.units(false)[0], 55, 8, false);  // as hot as PLA goes
  assert(sent.size() == 1 && !find_label(lv_screen_active(), "Dry at 55°"));
  panel.ask(panel.units(false)[0], 70, 12, false);
  assert(sent.size() == 1 && find_label(lv_screen_active(), "70° is too hot for PLA Silk"));
  press("Cancel");
  assert(sent.size() == 1);
  panel.ask(panel.units(false)[0], 70, 12, false);
  press("Dry at 55°");
  assert(sent.back() == "AFC_ACE_DRY UNIT=two TEMP=55 DURATION=720");
  panel.ask(panel.units(false)[0], 70, 12, false);
  press("Dry at 70° anyway");
  assert(sent.size() == 3 && sent.back() == "AFC_ACE_DRY UNIT=two TEMP=70 DURATION=720");
  // a slot remembers what was in it, which says nothing once it is empty
  report({{"AFC_ACE2 two", ace(0, 0)}, {"AFC_lane lane1", lane("PETG", true)}, {"AFC_lane lane2", lane("PLA", false)}});
  panel.detect();
  panel.attach(tab, true);
  panel.show(false);
  panel.ask(panel.units(false)[0], 70, 8, false);
  assert(sent.size() == 4);

  // the sheet starts from what the most delicate of the filled slots can take
  for (const bool pla : {false, true}) {
    report({{"AFC_ACE2 two", {{"ace_connected", true}, {"ace_dryer", "stop"}, {"ace_temp", 25}, {"ace_humidity", 40}}},
            {"AFC_lane lane1", lane("PETG", true)}, {"AFC_lane lane2", lane("PLA", pla)}});
    panel.detect();
    panel.attach(tab, true);
    panel.show(false);
    press("Dry");
    assert(find_label(lv_screen_active(), pla ? "Loaded: PETG, PLA" : "Loaded: PETG"));
    press("Start drying");
    assert(sent.back() == (pla ? "AFC_ACE_DRY UNIT=two TEMP=55 DURATION=480" : "AFC_ACE_DRY UNIT=two TEMP=70 DURATION=480"));
  }

  // drying by itself: only where Kalico offers it, and sent as it is touched
  json offers = {{"ace_connected", true}, {"ace_dryer", "stop"}, {"ace_temp", 25}, {"ace_humidity", 45},
                 {"ace_auto_dry", false}, {"ace_auto_dry_humidity", 40}, {"ace_auto_dry_state", ""}};
  for (const bool can : {false, true}) {
    report({{"AFC_ACE2 two", can ? offers : json{{"ace_connected", true}, {"ace_dryer", "stop"}, {"ace_humidity", 45}}}});
    panel.detect();
    panel.attach(tab, true);
    panel.show(false);
    press("Dry");
    auto *label = find_label(lv_screen_active(), "Dry when humid");
    assert((label != nullptr) == can);
    if (can) {
      auto *toggle = lv_obj_get_child(lv_obj_get_parent(label), -1);
      lv_obj_add_state(toggle, LV_STATE_CHECKED);
      lv_obj_send_event(toggle, LV_EVENT_VALUE_CHANGED, nullptr);
      assert(sent.back() == "AFC_ACE_AUTO_DRY UNIT=two ENABLE=1 HUMIDITY=40");
      // the steppers are the two after that row: minus, the value, plus
      auto *row = lv_obj_get_parent(label);
      auto *sheet = lv_obj_get_parent(row);
      const auto step = [&](int which, int button) {
        lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(sheet, lv_obj_get_index(row) + which), button), LV_EVENT_CLICKED, nullptr);
      };
      step(1, 2);
      assert(sent.back() == "AFC_ACE_AUTO_DRY UNIT=two ENABLE=1 HUMIDITY=45");
      // one that can be told the temperature: off its end is by material again
      press("Start drying");
      offers["ace_auto_dry_temperature"] = 0;
      report({{"AFC_ACE2 two", offers}});
      panel.detect();
      panel.attach(tab, true);
      panel.show(false);
      press("Dry");
      row = lv_obj_get_parent(find_label(lv_screen_active(), "Dry when humid"));
      sheet = lv_obj_get_parent(row);
      for (const auto &want : std::vector<std::pair<int, int>>{{2, 45}, {2, 50}, {0, 45}, {0, 0}, {0, 0}}) {
        step(2, want.first);
        assert(sent.back() == "AFC_ACE_AUTO_DRY UNIT=two ENABLE=0 HUMIDITY=40 TEMP=" + std::to_string(want.second));
      }
      for (int i = 0; i < 9; i++) {
        step(2, 2);
      }
      assert(sent.back().find("TEMP=70") != std::string::npos);
    }
    press("Start drying");
  }
  offers["ace_auto_dry"] = true;
  for (const char *state : {"dry", "gave_up"}) {
    offers["ace_auto_dry_state"] = state;
    report({{"AFC_ACE2 two", offers}});
    panel.detect();
    DryerPanel again([](const std::string &) {});
    again.detect();
    again.attach(tab, true);
    again.show(false);
    assert(find_label(tab, std::string(state) == "dry" ? "Dries by itself from 40%" : "Still humid after drying"));
    again.attach(nullptr, true);
  }

  // Four units: each by the number AFC gives it, whatever its kind, with its slots in
  // order past lane 9, and a dryer of its own.
  json four = {{"AFC", {{"units", {"ACE2 left", "ACE2 back", "ACE old", "ACE2 right", "Toolchanger Tools"}}}}};
  for (const char *unit : {"AFC_ACE2 left", "AFC_ACE2 back", "AFC_ACE old", "AFC_ACE2 right"}) {
    four[unit] = {{"ace_connected", true}, {"ace_dryer", "stop"}, {"ace_temp", 25}, {"ace_humidity", 40}};
  }
  for (int i = 0; i < 16; i++) {
    const char *units[] = {"left", "back", "old", "right"};
    four["AFC_lane lane" + std::to_string(i + 1)] = {{"unit", units[i / 4]}, {"lane", i % 4 + 1}, {"prep", true},
                                                     {"material", "M" + std::to_string(i + 1)}};
  }
  report(four);
  panel.detect();
  panel.attach(tab, true);
  panel.show(false);
  const auto &all_four = panel.units(false);
  assert(all_four.size() == 4);
  for (size_t i = 0; i < 4; i++) {
    assert(all_four[i].title == "ACE " + std::to_string(i + 1) && all_four[i].spools.size() == 4);
    for (size_t k = 0; k < 4; k++) {
      assert(all_four[i].spools[k].material == "M" + std::to_string(4 * i + k + 1));
    }
  }
  assert(all_four[2].name == "old");
  lv_obj_update_layout(tab);
  for (int i = 0; i < 4; i++) {  // all in sight
    auto *title = find_label(tab, ("ACE " + std::to_string(i + 1)).c_str());
    assert(title && (screen_width == 480 || lv_obj_is_visible(title)));
  }
  panel.start(all_four[2], 50, 4, false);
  assert(sent.back() == "AFC_ACE_DRY UNIT=old TEMP=50 DURATION=240");
  // one that has not answered yet does not change the others' numbers
  four["AFC_ACE2 left"]["ace_connected"] = false;
  DryerPanel later([](const std::string &) {});
  report(four);
  later.detect();
  assert(later.units(false).size() == 3 && later.units(false)[0].title == "ACE 2");

  // a VDS only without an ACE
  report({{"creator5_dryer", vds}});
  panel.detect();
  panel.attach(tab, true);
  assert(panel.units(false).empty() && panel.units(true).size() == 2);
  assert(panel.units(true)[0].drying && panel.units(true)[0].minutes_left == 95 && !panel.units(true)[1].drying);
  // a VDS says only what is left: how far it is shows once a start was seen
  for (const auto &step : std::vector<std::pair<int, int>>{{480, 0}, {360, 25}}) {
    vds["chambers"]["B"] = chamber(true, step.first);
    report({{"creator5_dryer", vds}});
    panel.detect();
    assert(panel.units(true)[0].percent == -1 && panel.units(true)[1].percent == step.second);
  }
  vds["chambers"]["B"] = chamber(false, 0);
  report({{"creator5_dryer", vds}});
  panel.detect();
  panel.attach(tab, true);

  panel.show(true);
  assert(lv_obj_get_child_count(tab) == 2);
  panel.start(panel.units(true)[1], 70, 8, false);
  assert(sent.back() == "C5_DRYER_START CHAMBER=B TEMP=70 HOURS=8");
  panel.start(panel.units(true)[1], 70, 8, true);
  assert(sent.back() == "C5_DRYER_START CHAMBER=B TEMP=70 HOURS=8\nC5_DRYER_DEHUMIDIFY CHAMBER=B ENABLE=1");
  panel.start(panel.units(true)[1], 70, 8, false);
  assert(sent.back() == "C5_DRYER_START CHAMBER=B TEMP=70 HOURS=8\nC5_DRYER_DEHUMIDIFY CHAMBER=B ENABLE=0");

  // AFC knows what is loaded, though not in which chamber
  report({{"creator5_dryer", vds}, {"AFC_lane extruder0", {{"unit", "Tools"}, {"material", "PETG"}, {"load", true}}},
          {"AFC_lane extruder1", {{"unit", "Tools"}, {"material", "PLA"}, {"load", true}}}});
  panel.detect();
  panel.attach(tab, true);
  panel.show(true);
  sent.clear();
  panel.ask(panel.units(true)[1], 80, 12, true);
  assert(sent.empty() && find_label(lv_screen_active(), "80° is too hot for PLA"));
  press("Dry at 55°");
  assert(sent.back() == "C5_DRYER_START CHAMBER=B TEMP=55 HOURS=12\nC5_DRYER_DEHUMIDIFY CHAMBER=B ENABLE=1");
  panel.ask(panel.units(true)[1], 55, 8, true);
  assert(sent.size() == 2);

  // set up but switched off shows nothing until it answers
  DryerPanel off([](const std::string &) {});
  int found = 0;
  off.found = [&found] { found++; };
  vds["connected"] = false;
  report({{"creator5_dryer", vds}, {"AFC_ACE one", {{"ace_connected", false}}}});
  off.detect();
  assert(!off.available());
  vds["connected"] = true;
  report({{"creator5_dryer", vds}, {"AFC_ACE one", {{"ace_connected", false}}}});
  json answers = {{"params", {{{"creator5_dryer", json::object()}}}}};
  off.consume(answers);
  assert(found == 1 && off.units(true).size() == 2 && off.units(false).empty());

  // unplugged, and then a printer without either
  vds["connected"] = false;
  report({{"creator5_dryer", vds}});
  panel.detect();
  panel.attach(tab, false);
  assert(panel.units(false).empty() && !panel.units(true)[0].connected && !panel.units(true)[0].drying);
  json update = {{"params", {{{"creator5_dryer", json::object()}}}}};
  panel.consume(update);
  report({{"AFC", json::object()}});
  panel.detect();
  panel.attach(tab, true);
  assert(lv_obj_get_child_count(tab) == 0);
  lv_obj_delete(tab);
  State::get_instance()->reset();
}

static void test_macro_buttons() {
  const std::string path = "/tmp/happyscreen-macros-" + std::to_string(getpid()) + ".cfg";
  const std::string before = Config::get_instance()->get_path();
  std::ofstream(path) << "[ui]\nlanguage: en\n\n[macro \"A_B\"]\ndisplay_name: Mine\nicon: fan\n\n"
                         "[macro \"SET {MODE:x,y}\"]\ndisplay_name: Mode\n";
  auto *conf = Config::get_instance();
  assert(conf->load(path));
  json state = {{"result", {{"status", {{"configfile", {{"settings", {
    {"gcode_macro clean_nozzle", {{"gcode", "G28"}}}, {"gcode_macro _hidden", {{"gcode", ""}}},
    {"gcode_macro a_b", {{"gcode", ""}}}, {"gcode_macro pause", {{"rename_existing", "BASE"}}},
    {"gcode_macro unload_all", {{"gcode", ""}}}, {"heater_bed", json::object()}}}}}}}}}};
  State::get_instance()->set_data("printer_state", state, "/result/status");
  const auto names = [](const std::vector<MacroButton> &list) {
    std::string text;
    for (const MacroButton &m : list) {
      text += m.name + ";";
    }
    return text;
  };
  assert(names(macro_buttons()) == "Mine;Mode;");  // all of the config's until some are chosen
  assert(names(macro_candidates()) == "Mine;Mode;Clean Nozzle;Unload All;");

  std::string sent;
  MacroPanel panel(lv_screen_active(), [&sent](const std::string &gcode) { sent = gcode; });
  MacroEditor editor;
  editor.open([&panel] { panel.reload(); });
  editor.toggle(3);
  editor.toggle(0);
  editor.toggle(99);
  editor.open([] {});  // closes it, which gives the page its new buttons
  // it is in the file, a comma in a parameter's choices included
  assert(conf->load(path) && names(macro_buttons()) == "Mode;Unload All;" && macro_buttons()[1].icon == "unload_filament");
  assert(names(macro_candidates()) == "Mode;Unload All;Clean Nozzle;Mine;");
  assert(macro_candidates()[3].icon == "fan");  // taken away, but not forgotten
  assert(save_macro_buttons({}) && macro_buttons().empty() && macro_candidates().size() == 4);
  panel.reload();
  assert(save_macro_buttons({"CLEAN_NOZZLE"}));
  panel.reload();
  unlink(path.c_str());
  assert(conf->load(before));
  State::get_instance()->reset();
}

static std::string text_of(lv_obj_t *box) { return lv_label_get_text(simple_dialog_text(box)); }
static lv_obj_t *top_box() { return lv_obj_get_child(lv_obj_get_child(lv_layer_top(), -1), 0); }
static void answer_box(uint16_t button) {
  lv_obj_t *box = top_box();
  lv_buttonmatrix_set_selected_button(simple_dialog_buttons(box), button);
  lv_obj_send_event(simple_dialog_buttons(box), LV_EVENT_VALUE_CHANGED, nullptr);
  lv_timer_handler();
}

static void test_calibrations() {
  const std::string path = "/tmp/happyscreen-calibrations-" + std::to_string(getpid()) + ".cfg";
  const std::string before = Config::get_instance()->get_path();
  std::ofstream(path) << "[ui]\nlanguage: en\n";
  auto *conf = Config::get_instance();
  assert(conf->load(path));
  KWebSocketClient ws(nullptr);
  lv_obj_t *root = Theme::create_screen(nullptr);
  std::mutex lock;
  CalibrationPage page(ws, lock, root);
  assert(!CalibrationPage::any());  // Klipper has not said what it has
  json state = {{"result", {{"status", {{"print_stats", {{"state", "standby"}}}, {"configfile", {{"settings", {
    {"gcode_macro shaper_menu", json::object()}, {"gcode_macro level_save_menu", json::object()},
    {"gcode_macro c5_screws_tilt", json::object()}, {"gcode_macro my_own", json::object()}}}}}}}}}};
  State::get_instance()->set_data("printer_state", state, "/result/status");
  const auto gcodes = [](const std::vector<MacroButton> &list) {
    std::string text;
    for (const MacroButton &m : list) {
      text += m.gcode + ";";
    }
    return text;
  };
  const auto press = [root](uint32_t row) {
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(root, row), -1), LV_EVENT_CLICKED, nullptr);
  };
  assert(CalibrationPage::any() && gcodes(CalibrationPage::shown()) == "LEVEL_SAVE_MENU;C5_SCREWS_TILT;SHAPER_MENU;");
  assert(gcodes(CalibrationPage::candidates()) == "LEVEL_SAVE_MENU;C5_SCREWS_TILT;SHAPER_MENU;MY_OWN;");
  page.open();
  assert(lv_obj_get_child_count(root) == 4);  // and the way to choose others
  // one with a question of its own starts at once, another asks here
  press(0);
  assert(take("printer.gcode.script").params["script"] == "LEVEL_SAVE_MENU");
  press(1);
  assert(requests.empty() && text_of(top_box()).find("Is the bed clear?") != std::string::npos);
  answer_box(0);
  assert(requests.empty());
  press(1);
  answer_box(1);
  assert(take("printer.gcode.script").params["script"] == "C5_SCREWS_TILT");
  printer_state("printing");
  press(0);
  assert(requests.empty());
  answer_box(0);
  // others, in the order they were chosen; one the printer lost is left out
  state["result"]["status"]["print_stats"]["state"] = "standby";
  State::get_instance()->set_data("printer_state", state, "/result/status");
  assert(save_macro_list("calibrations", {"MY_OWN", "GONE", "SHAPER_MENU"}) && conf->load(path));
  assert(gcodes(CalibrationPage::shown()) == "MY_OWN;SHAPER_MENU;");
  page.open();
  press(0);
  answer_box(1);
  assert(take("printer.gcode.script").params["script"] == "MY_OWN");
  assert(save_macro_list("calibrations", {}) && CalibrationPage::shown().empty() && CalibrationPage::any());
  page.open();
  assert(lv_obj_get_child_count(root) == 1);
  // OpenCreator's stand in for Klipper's own
  json &settings = state["result"]["status"]["configfile"]["settings"];
  const auto klipper = [&state] {
    State::get_instance()->reset();  // or it is merged into what was there
    State::get_instance()->set_data("printer_state", state, "/result/status");
  };
  settings["bed_mesh"] = json::object();
  klipper();
  assert(gcodes(CalibrationPage::candidates()) == "LEVEL_SAVE_MENU;C5_SCREWS_TILT;SHAPER_MENU;MY_OWN;");
  // another printer: with macros alone there is still a page to choose them on
  std::ofstream(path) << "[ui]\nlanguage: en\n";
  assert(conf->load(path));
  settings = {{"gcode_macro my_own", json::object()}};
  klipper();
  assert(CalibrationPage::any() && CalibrationPage::shown().empty());
  page.open();
  assert(lv_obj_get_child_count(root) == 1);
  settings = json::object();
  klipper();
  assert(!CalibrationPage::any());
  // and with Klipper's own; a heater that is not on PID is left alone
  settings = {{"bed_mesh", json::object()}, {"screws_tilt_adjust", json::object()}, {"extruder", {{"control", "mpc"}}},
              {"heater_bed", {{"control", "pid"}}}};
  klipper();
  assert(gcodes(CalibrationPage::shown()) ==
         "SCREWS_TILT_CALCULATE;BED_MESH_CALIBRATE;PID_CALIBRATE HEATER=heater_bed TARGET=60;");
  page.open();
  const auto begin = [&](uint32_t row) {
    press(row);
    answer_box(1);
    return take("printer.gcode.script");
  };
  assert(begin(0).params["script"] == "G28\nSCREWS_TILT_CALCULATE");
  state["result"]["status"]["toolhead"]["homed_axes"] = "xy";
  klipper();
  assert(begin(1).params["script"] == "G28\nBED_MESH_CALIBRATE");
  state["result"]["status"]["toolhead"]["homed_axes"] = "xyz";
  klipper();
  auto mesh = begin(1);
  assert(mesh.params["script"] == "BED_MESH_CALIBRATE");
  // it is done: save it or not, but never while something prints
  json ok = {{"result", "ok"}};
  json error = {{"error", {{"message", "probe"}}}};
  const uint32_t boxes = lv_obj_get_child_count(lv_layer_top());
  mesh.callback(error);
  assert(lv_obj_get_child_count(lv_layer_top()) == boxes);
  mesh.callback(ok);
  assert(text_of(top_box()).find("Save the result?") != std::string::npos);
  answer_box(0);
  assert(requests.empty());
  mesh.callback(ok);
  answer_box(1);
  assert(take("printer.gcode.script").params["script"] == "SAVE_CONFIG");
  mesh.callback(ok);
  printer_state("printing");
  answer_box(1);
  assert(requests.empty());
  mesh.callback(ok);
  assert(lv_obj_get_child_count(lv_layer_top()) == boxes);
  klipper();
  assert(begin(2).params["script"] == "PID_CALIBRATE HEATER=heater_bed TARGET=60");  // needs no homing
  // the bed is made level before it is measured
  for (const auto &[section, command] : {std::pair<const char *, std::string>{"quad_gantry_level", "QUAD_GANTRY_LEVEL"},
                                         {"z_tilt", "Z_TILT_ADJUST"}, {"z_tilt_ng", "Z_TILT_ADJUST"}}) {
    settings = {{section, json::object()}, {"bed_mesh", json::object()}};
    klipper();
    assert(gcodes(CalibrationPage::shown()) == command + ";BED_MESH_CALIBRATE;");
    page.open();
    assert(begin(0).params["script"] == command + "\nG28 Z");
    assert(begin(1).params["script"] == command + "\nG28 Z\nBED_MESH_CALIBRATE");
  }
  page.close();
  assert(lv_obj_get_child_count(root) == 0);
  lv_obj_delete(root);
  unlink(path.c_str());
  assert(conf->load(before));
  State::get_instance()->reset();
  std::puts("calibration page tests passed");
}

static void test_first_config() {
  const std::string path = "/tmp/happyscreen-first-" + std::to_string(getpid()) + ".cfg";
  auto *conf = Config::get_instance();
  const std::string before = conf->get_path();
  auto *wizard = new SetupWizard;
  const uint32_t pages = lv_obj_get_child_count(lv_screen_active());
  // a config without colours has the default ones, and so does a colour that is none
  std::ofstream(path) << "[theme]\nprimary_colour: banana\nbg_colour: 0x123456\n";
  assert(conf->load(path));
  assert(Theme::cfg_hex("primary_colour") == "0x3B93C4" && lv_color_eq(Theme::cfg_col("primary_colour"), lv_color_hex(0x3B93C4)));
  assert(Theme::cfg_hex("bg_colour") == "0x123456");
  std::ofstream(path) << "[moonraker]\nhost: 127.0.0.1\n";
  assert(conf->load(path));
  for (const char *key : {"primary", "secondary", "bg", "surface", "raised", "border", "border_dim", "text", "text_dim", "icon",
                          "disabled", "on_primary", "danger", "warning", "success", "info"}) {
    assert(Theme::cfg_hex((std::string(key) + "_colour").c_str()).size() == 8);
  }
  // and one that is picked is kept
  assert(conf->set_theme("primary_colour", "0xE53935") && conf->load(path) && Theme::cfg_hex("primary_colour") == "0xE53935");
  // with a config there is no setup
  std::ofstream(path) << "[ui]\nlanguage: en\n";
  assert(conf->load(path) && !FirstConfig::pending());
  wizard->open();
  assert(!wizard->is_open());
  // one that is set up is known by what is in it, whatever the option says
  for (const char *section : {"[monitored_sensor \"extruder\"]\ndisplay_name: E\ncolor: red\ncontrollable: true\n",
                              "[fan \"fan\"]\ndisplay_name: F\n", "[led \"led x\"]\ndisplay_name: L\n",
                              "[macro \"M\"]\ndisplay_name: M\n"}) {
    std::ofstream(path) << "[ui]\nfirst_setup: true\n" << section;
    assert(conf->load(path) && !FirstConfig::pending());
    wizard->found({"extruder"});
    assert(!wizard->is_open());
  }
  wizard->status("Connecting to the printer", false);
  // without one: the defaults, but for the hardware and the commands of others
  assert(FirstConfig::write(path) && conf->load(path) && FirstConfig::pending());
  assert(conf->get_objects("/monitored_sensor").empty() && conf->get_objects("/fan").empty() && conf->get_objects("/led").empty());
  assert(conf->get<std::string>("/theme/primary_colour") == "0x3B93C4" && conf->get<uint32_t>("/moonraker/port") == 7125);
  for (const char *macro : {"extrude", "retract", "load_filament", "unload_filament"}) {
    assert(conf->get<std::string>(std::string("/default_macros/") + macro).empty());
  }
  assert(conf->get<std::string>("/commands/factory_reset_cmd").empty() && conf->get<int32_t>("/ui/display_rotate", 9) == 0);
  const std::vector<std::string> objects = {"extruder", "extruder1", "extruder_stepper x", "fan_generic side_fan", "heater_bed",
                                            "fan", "heater_generic box", "fan_generic fanM106", "heater_fan hotend",
                                            "gcode_macro LOAD_FILAMENT", "led chamber_led", "output_pin disabled",
                                            "output_pin case_light", "neopixel strip", "output_pin LED2"};
  auto parts = FirstConfig::parts(objects);
  std::string found;
  for (const auto &part : parts) {
    found += part.id + "=" + part.name + (part.kind == FirstConfig::Kind::FAN ? "*;" : ";");
  }
  assert(found == "extruder=Extruder;extruder1=Extruder 1;heater_bed=Bed;fan_generic side_fan=Side Fan*;fan=Part Cooling*;"
                  "fan_generic fanM106=Part Cooling*;led chamber_led=Chamber Light;output_pin case_light=Case Light;"
                  "neopixel strip=Strip;output_pin LED2=Led2;");
  assert(FirstConfig::parts({}).empty());
  assert(FirstConfig::changer(objects).empty() && FirstConfig::changer({"extruder", "AFC", "AFC_lane lane1"}) == "AFC");
  assert(FirstConfig::changer({"mmu", "mmu_machine"}) == "Happy Hare" && FirstConfig::changer({"mcu", "AFC_hub x"}).empty());

  // step by step: nothing past the printer until it has said what it has
  wizard->open();
  auto *page = lv_obj_get_child(lv_screen_active(), -1);
  assert(wizard->is_open() && find_label(page, "Choose your language"));
  wizard->back();
  wizard->next();
  assert(find_label(page, "Your printer") && find_label(page, "127.0.0.1"));
  wizard->next();
  assert(find_label(page, "Your printer"));
  wizard->status("Klipper could not start", true);
  assert(find_label(page, "Klipper could not start"));
  wizard->found(objects);
  assert(find_label(page, "Connected"));
  wizard->next();
  assert(find_label(page, "Nozzles and bed") && find_label(page, "Extruder 1") && !find_label(page, "Side Fan"));
  wizard->next();
  assert(find_label(page, "Side Fan") && find_label(page, "Chamber Light") && !find_label(page, "Extruder 1"));
  auto *control = lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(find_label(page, "Side Fan"))), -1);
  lv_obj_remove_state(control, LV_STATE_CHECKED);
  lv_obj_send_event(control, LV_EVENT_VALUE_CHANGED, nullptr);
  wizard->found(objects);  // Klipper restarted: what was turned off stays off
  wizard->next();
  assert(find_label(page, "All set") && find_label(page, "Extruder, Extruder 1, Bed, Part Cooling, Part Cooling, Chamber Light, Case Light, Strip, Led2"));
  assert(find_label(page, "5 / 5"));
  wizard->back();
  assert(find_label(page, "Side Fan"));
  // a filament changer has a step of its own
  auto more = objects;
  more.push_back("mmu");
  wizard->found(more);
  wizard->next();
  assert(find_label(page, "Filament changer") && find_label(page, "Happy Hare") && find_label(page, "5 / 6"));
  wizard->next();
  assert(find_label(page, "All set") && find_label(page, "6 / 6"));
  wizard->back();
  wizard->found(objects);  // and no more when it is gone
  assert(find_label(page, "Side Fan"));
  wizard->status("The printer is starting", false);
  wizard->skip();  // no printer: put off, not done
  lv_timer_handler();
  assert(!wizard->is_open() && FirstConfig::pending() && lv_obj_get_child_count(lv_screen_active()) == pages);
  wizard->found({"extruder"});
  assert(wizard->is_open());
  delete wizard;
  lv_timer_handler();
  unsetenv("HAPPYSCREEN_SETUP_STEP");

  // what is on is in the file, once
  parts[3].on = false;
  assert(FirstConfig::finish(parts, objects) && !FirstConfig::pending());
  json printer = {{"objects", objects}};
  auto *state = State::get_instance();
  state->reset();
  state->set_data("printer_objs", printer, "");
  for (int i = 0; i < 2; i++) {  // now, and read back from the file
    assert(conf->get<std::string>("/default_macros/load_filament") == "LOAD_FILAMENT EXTRUDER_TEMP={}" &&
           conf->get<std::string>("/default_macros/unload_filament").empty());
    assert(!FirstConfig::pending() && state->get_display_sensors().size() == 3 && state->get_display_fans().size() == 2);
    assert(state->get_display_leds().size() == 4 && state->get_display_leds()[0]["display_name"] == "Chamber Light");
    assert(state->get_display_sensors()["extruder1"]["color"] == 9 && !state->get_display_fans().contains("fan_generic side_fan"));
    assert(conf->load(path));
  }
  assert(!FirstConfig::write("/nowhere/happyscreen.cfg"));
  unlink(path.c_str());
  assert(conf->load(before));
  state->reset();
  std::puts("first config and setup wizard tests passed");
}

static void test_found_lights() {
  const std::string path = "/tmp/happyscreen-lights-" + std::to_string(getpid()) + ".cfg";
  const std::string before = Config::get_instance()->get_path();
  std::ofstream(path) << "[led \"neopixel case\"]\ndisplay_name: Case\n[led \"led bar\"]\ndisplay_name: Bar\n"
                         "[led \"dotstar gone\"]\ndisplay_name: Gone\n";
  assert(Config::get_instance()->load(path));
  json printer = {{"objects", {"neopixel case", "neopixel other", "led bar"}}};
  State::get_instance()->reset();
  State::get_instance()->set_data("printer_objs", printer, "");
  const json lights = State::get_instance()->get_display_leds();
  assert(lights.size() == 2 && lights[0]["display_name"] == "Case" && lights[1]["display_name"] == "Bar");
  unlink(path.c_str());
  assert(Config::get_instance()->load(before));
  State::get_instance()->reset();
}

static void test_history() {
  const auto job = [](int i, const char *status) {
    return json{{"filename", "dir/part_" + std::to_string(i) + ".gcode"}, {"status", status}, {"start_time", 1766577900.0},
                {"print_duration", 7980.0}, {"filament_used", 500.0}, {"exists", i % 2 == 0},
                {"metadata", {{"filament_total", 1000.0}, {"filament_weight_total", 68.0}, {"filament_type", "PLA;PETG"}}}};
  };
  const std::string path = "/tmp/happyscreen-history-" + std::to_string(getpid()) + ".cfg";
  const std::string before = Config::get_instance()->get_path();
  std::ofstream(path) << "[ui]\nclock_utc_offset_min: 60\n";
  assert(Config::get_instance()->load(path));
  const auto read = HistoryPage::read(job(2, "cancelled"));
  assert(read.grams == 34 && read.material == "PLA" && read.exists);  // half of it was printed
  const std::string line = HistoryPage::line(read);
  assert(line.rfind("2025-12-24 13:05", 0) == 0 && line.find("34 g PLA") != std::string::npos);
  // what can be missing, null or something else
  const json odd = {{"filename", nullptr}, {"status", 3}, {"start_time", nullptr}, {"metadata", nullptr}, {"exists", 1}};
  assert(HistoryPage::line(HistoryPage::read(odd)).empty() && !HistoryPage::read(odd).exists);

  std::mutex lock;
  KWebSocketClient ws(nullptr);
  HistoryPage history(ws, lock);
  std::string again;
  history.print = [&again](const std::string &file) { again = file; };
  const uint32_t pages = lv_obj_get_child_count(lv_screen_active());
  history.open();
  auto stale = take("server.history.list");
  history.close();
  assert(lv_obj_get_child_count(lv_screen_active()) == pages);
  json none = {{"result", {{"jobs", json::array()}}}};
  stale.callback(none);  // for a page that is gone
  history.open();
  stale.callback(none);  // or for the one before
  lv_obj_t *list = lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), -1), 1), 1);
  assert(lv_obj_check_type(list, &lv_table_class) && lv_obj_is_hidden(list));
  // a full answer means there can be more; the print that runs is not history
  json jobs = json::array();
  for (int i = 0; i < 30; i++) {
    jobs.push_back(job(i, i == 0 ? "in_progress" : i % 10 == 1 ? "klippy_shutdown" : "completed"));
  }
  auto first = take("server.history.list");
  assert(first.params["start"] == 0 && first.params["limit"] == 30);
  json answer = {{"result", {{"jobs", jobs}}}};
  first.callback(answer);
  assert(requests.empty() && lv_table_get_row_count(list) == 29);
  // few of them failed, so more are asked for at once
  history.show(HistoryPage::UNFINISHED);
  assert(lv_table_get_row_count(list) == 3);
  auto second = take("server.history.list");
  assert(second.params["start"] == 30);
  answer = {{"result", {{"jobs", json::array({job(31, "error"), job(32, "completed")})}}}};
  second.callback(answer);
  assert(requests.empty() && lv_table_get_row_count(list) == 4);
  history.show(HistoryPage::FINISHED);
  assert(requests.empty() && lv_table_get_row_count(list) == 27);
  // printed again only while the file is there, and not during a print
  printer_state("standby");
  history.select(0);  // part_2
  answer_box(1);
  assert(again == "dir/part_2.gcode");
  history.select(1);  // part_3 is gone
  assert(text_of(top_box()).find("no longer on the printer") != std::string::npos);
  assert(std::strlen(lv_buttonmatrix_get_button_text(simple_dialog_buttons(top_box()), 1) ? "x" : "") == 0);
  answer_box(0);
  history.select(999);
  history.close();
  // an answer that is an error
  history.open();
  reply("server.history.list", {{"error", {{"message", "no history"}}}});
  assert(requests.empty());
  history.close();
  lv_timer_handler();
  unlink(path.c_str());
  assert(Config::get_instance()->load(before));
  State::get_instance()->reset();
  std::puts("print history tests passed");
}

static void test_printers() {
  Config::Printer p;
  const auto good = [&](const char *text, const char *host, uint32_t port) {
    return PrintersPage::parse(text, &p) && p.host == host && p.port == port;
  };
  assert(good("192.168.1.50", "192.168.1.50", 7125) && good(" http://printer.local:80/ ", "printer.local", 80));
  assert(good("", "", 7125));
  for (const char *bad : {"192.168.1", "192.168.1.256", "1.2.3.4.5", "1..2.3", "h:x", "host:", ":7125", "h:0",
                          "h:70000", "h:123456", "a_b", "x#y"}) {
    assert(!PrintersPage::parse(bad, &p));
  }
  assert(PrintersPage::text({"10.0.0.2", 7125}) == "10.0.0.2" && PrintersPage::text({"10.0.0.2", 80}) == "10.0.0.2:80");

  // kept in the file, the second beside the first, and read back
  const std::string path = "/tmp/happyscreen-printers-" + std::to_string(getpid()) + ".cfg";
  std::ofstream(path) << "[moonraker]\nhost: 127.0.0.1\nport: 7125\n\n[ui]\nlanguage: en\n";
  const std::string before = Config::get_instance()->get_path();
  auto *conf = Config::get_instance();
  assert(conf->load(path) && conf->printer_in_use() == 1 && conf->printer(2).host.empty());
  assert(conf->use_printer(2) && conf->printer_in_use() == 1);  // there is none yet
  assert(conf->set_printer(2, {"192.168.1.50", 7126}) && conf->printer_in_use() == 2);
  assert(conf->load(path) && conf->printer_in_use() == 2 && conf->printer(2).host == "192.168.1.50" &&
         conf->printer(2).port == 7126 && conf->printer(1).host == "127.0.0.1");
  // as many as wanted, and a number that was given up is used again
  using Numbers = std::vector<int>;
  assert(conf->free_printer() == 3 && conf->set_printer(3, {"c.local", 7125}));
  for (int i = 4; i <= 12; i++) {
    assert(conf->free_printer() == i && conf->set_printer(i, {"10.0.0." + std::to_string(i), 7125}));
  }
  assert(conf->use_printer(12) && conf->load(path) && conf->printer_in_use() == 12);
  assert((conf->printers() == Numbers{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}));
  assert(conf->set_printer(2, {"", 7125}) && conf->load(path) && conf->free_printer() == 2);
  assert(conf->printers().size() == 11 && conf->printer(3).host == "c.local" && conf->printer_in_use() == 12);
  assert(conf->set_printer(12, {"", 7125}) && conf->printer_in_use() == 1);

  // the page: one is added, and then removed
  PrintersPage page;
  page.open();
  auto *root = lv_obj_get_child(lv_screen_active(), -1);
  assert(find_label(root, "Printer 3") && !find_label(root, "Printer 2") && find_label(root, "c.local"));
  const auto type = [&](const char *address) {
    auto *box = lv_obj_get_child(lv_obj_get_child(lv_screen_active(), -1), 0);
    auto *input = lv_obj_get_child(box, 1);
    lv_textarea_set_text(input, address);
    lv_obj_send_event(input, LV_EVENT_READY, nullptr);
    lv_timer_handler();
  };
  lv_obj_send_event(button_of(root, "Add printer"), LV_EVENT_CLICKED, nullptr);
  type("");  // not one yet: it stays open
  type("new.local");
  assert(find_label(root, "Printer 2") && find_label(root, "new.local"));
  page.edit(2);
  type("");
  assert(!find_label(root, "Printer 2") && conf->printers().size() == 10);

  // from the file for changes too, where the printer's own knows nothing of them
  const std::string changes = path + ".changes";
  std::ofstream(changes) << "[moonraker]\nhost_2: b\nhost_3: d\nport_3: 80\nuse: 3\n";
  std::ofstream(path) << "[moonraker]\nhost: 127.0.0.1\n";
  assert(conf->load(path) && conf->load_override(changes));
  assert((conf->printers() == Numbers{1, 2, 3}) && conf->printer_in_use() == 3 && conf->printer(3).port == 80);
  unlink(changes.c_str());
  unlink(path.c_str());
  assert(conf->load(before));
}

static void test_updates_page() {
  std::mutex lock;
  KWebSocketClient ws(nullptr);
  lv_obj_t *root = Theme::create_screen(nullptr);
  UpdatesPage updates(ws, lock, root);
  updates.small_memory = true;
  // costs nothing until it is opened, nor when Moonraker connects
  updates.reconnected();
  assert(requests.empty() && lv_obj_get_child_count(root) == 0);
  updates.open();
  updates.open();
  assert(requests.size() == 1);
  const auto git = [](int behind) {
    return json{{"configured_type", "git_repo"}, {"version", "v1"}, {"remote_version", "v2"},
                {"commits_behind_count", behind}, {"is_valid", true}, {"is_dirty", false}};
  };
  json changed = git(1);
  changed["is_dirty"] = true;
  const json status = {{"result", {{"busy", false}, {"version_info", {
    {"klipper", git(5000)}, {"moonraker", git(0)}, {"opencreator", git(3)}, {"oc-plugin-x", changed},
    {"fluidd", {{"configured_type", "web"}, {"version", "v1"}, {"remote_version", "?"}}}}}}}};
  reply("machine.update.status", status);
  assert(lv_obj_get_child_count(root) == 6);
  // OpenCreator and Klipper have a button; the plugin was changed, and "?" is not
  // a newer version
  for (uint32_t i = 1; i < 6; i++) {
    assert(lv_obj_get_child_count(lv_obj_get_child(root, i)) == (i <= 2 ? 2 : 1));
  }
  // a check is one at a time, all of them on any printer
  lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(root, 0), 1), LV_EVENT_CLICKED, nullptr);
  int checked = 0;
  while (requests.front().method == "machine.update.refresh") {
    assert(requests.size() == 1);
    reply("machine.update.refresh", {{"result", json::object()}});
    checked++;
  }
  assert(checked == 5);
  reply("machine.update.status", status);
  // Klipper's update can be tapped with little memory too, after a warning
  for (const bool small : {true, false}) {
    updates.small_memory = small;
    const uint32_t before = lv_obj_get_child_count(lv_layer_top());
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(root, 2), 1), LV_EVENT_CLICKED, nullptr);
    assert(lv_obj_get_child_count(lv_layer_top()) == before + 1);
    lv_obj_t *box = lv_obj_get_child(lv_obj_get_child(lv_layer_top(), -1), 0);
    const bool warned = std::strstr(lv_label_get_text(simple_dialog_text(box)), "little memory") != nullptr;
    assert(warned == small);
    lv_buttonmatrix_set_selected_button(simple_dialog_buttons(box), 1);
    lv_obj_send_event(simple_dialog_buttons(box), LV_EVENT_VALUE_CHANGED, nullptr);
    const Request update = take("machine.update.client");
    assert(update.params["name"] == "klipper");
    json done = {{"result", "ok"}};
    update.callback(done);
    reply("machine.update.status", status);
    lv_timer_handler();
  }
  // an answer after it was left is dropped, and nothing stays
  lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(root, 0), 1), LV_EVENT_CLICKED, nullptr);
  updates.close();
  assert(lv_obj_get_child_count(root) == 0);
  reply("machine.update.refresh", {{"result", json::object()}});
  assert(requests.empty());
  updates.open();
  updates.close();
  reply("machine.update.status", status);
  assert(requests.empty() && lv_obj_get_child_count(root) == 0);
  lv_obj_delete(root);
}

// opened as a page, where nothing ever changes the list's size
static void test_spoolman_page() {
  std::mutex lock;
  KWebSocketClient ws(nullptr);
  SpoolmanPanel panel(ws, lock);
  panel.foreground();
  lv_obj_t *page = lv_obj_get_child(lv_screen_active(), -1);
  lv_obj_t *table = find_table(page);
  assert(table != nullptr);
  lv_obj_set_hidden(table, false);  // it has no spools here
  lv_obj_update_layout(page);
  assert(lv_obj_get_content_width(table) > lv_display_get_horizontal_resolution(nullptr) / 2);
  assert(lv_table_get_column_width(table, 0) == lv_obj_get_content_width(table));
  requests.clear();  // what it asked Spoolman
}

// every character of the Japanese text, at every size, is a letter and not a box
static void test_japanese_font() {
  Theme::load_language_font("ja");
  std::ifstream file("languages/ja.json");
  const std::string text{std::istreambuf_iterator<char>(file), {}};
  int checked = 0;
  uint32_t at = 0;
  while (at < text.size()) {
    const uint32_t letter = lv_text_encoded_next(text.c_str(), &at);
    if (letter < 0x80 || (letter >= 0xE000 && letter < 0xF900)) {
      continue;
    }
    for (int px = 10; px <= 24; px += 2) {
      lv_font_glyph_dsc_t glyph;
      assert(lv_font_get_glyph_dsc(Theme::scale_font(px), &glyph, letter, 0) && !glyph.is_placeholder);
    }
    checked++;
  }
  assert(checked > 1000);
  // and the ones before it still are
  lv_font_glyph_dsc_t glyph;
  for (const uint32_t letter : {0x41, 0xE9, 0x416}) {
    assert(lv_font_get_glyph_dsc(Theme::scale_font(14), &glyph, letter, 0) && !glyph.is_placeholder);
  }
}

int main(int argc, char **argv) {
  assert(load_shipped_config());
  screen_width = argc > 1 && std::strcmp(argv[1], "--small") == 0 ? 480 : 800;
  screen_height = screen_width == 480 ? 272 : 480;
  screenshot.resize(screen_width * screen_height * 4);
  lv_init();
  auto *display = create_test_display(screen_width, screen_height, flush);
  auto *theme = lv_theme_default_init(display, Theme::cfg_col("primary_colour"),
      Theme::cfg_col("secondary_colour"), true, Theme::scale_font(12));
  lv_display_set_theme(display, theme);
  static lv_theme_t custom_theme = *theme;
  lv_theme_set_parent(&custom_theme, theme);
  lv_theme_set_apply_cb(&custom_theme, GuppyScreen::new_theme_apply_cb);
  lv_display_set_theme(display, &custom_theme);

  test_drawn_rows();
  test_pages();
  test_vendors();
  test_dial_list();
  test_dial_drag();
  test_background();
  test_spoolman_page();
  test_updates_page();
  test_printers();
  test_macro_buttons();
  test_calibrations();
  test_first_config();
  test_preview_size();
  test_found_lights();
  test_history();
  test_dryers();
  test_temperature_on_one_line();
  test_heat_eta();
  test_heater_pad();
  test_japanese_font();
  test_snake();
  test_stack();
  test_easter_eggs();
  test_sleep_animations();
  KWebSocketClient ws(nullptr);
  std::mutex lock;
  test_preheat(ws);
  test_preheat_editor();
  test_extruder_tools(ws, lock);
  test_cold_nozzle(ws, lock);
  test_move_area();
  test_bed_map(ws, lock);
  test_print_status(ws, lock);
  printer_state("standby");

  // Optional fixture from the simulator for inspecting the actual rendered UI.
  if (const char *fixture = std::getenv("PRINT_PANEL_FIXTURE")) {
    create_navigation(ws, lock);
    auto *tabs = navigation();
    auto *pages = Tabs::pages(tabs);
    const auto print_index = lv_obj_get_child_count(pages) - 3;
    select_page(tabs, print_index);
    panel_root = lv_obj_get_child(lv_obj_get_child(pages, print_index), 0);
    json data;
    std::ifstream(fixture) >> data;
    json roots = json::array({{{"name", "gcodes"}, {"path", data["root"]}}});
    State::get_instance()->set_data("roots", roots, "");
    reply_files({{"result", data["files"]}}, access((data["root"].get<std::string>() + "/usb").c_str(), F_OK) == 0);
    if (std::getenv("PRINT_PANEL_USB") != nullptr) {
      select_page(file_tabs(), 1);
    }
    const char *limit_setting = std::getenv("PRINT_PANEL_METADATA_LIMIT");
    const int limit = limit_setting == nullptr ? -1 : std::atoi(limit_setting);
    int loaded = 0;
    while (!requests.empty() && (limit < 0 || loaded < limit)) {
      if (requests.front().method == "server.history.get_job") {
        reply("server.history.get_job", {{"result", {{"job", {{"status", "completed"}, {"end_time", 1000000000}}}}}});
        continue;
      }
      const auto path = requests.front().params["filename"].get<std::string>();
      reply("server.files.metadata", {{"result", data["metadata"][path]}});
      ++loaded;
    }
    if (std::getenv("PRINT_PANEL_STRESS") != nullptr) {
      stress_preview_scrolling(data);
    }
    if (const char *selected = std::getenv("PRINT_PANEL_FILE")) {
      click(selected);
    }
    if (std::getenv("PRINT_PANEL_HOME") != nullptr) {
      select_page(tabs, 0);
    }
    lv_refr_now(nullptr);
    if (const char *out = std::getenv("PRINT_PANEL_SCREENSHOT")) {
      unsigned char *png = nullptr;
      size_t size = 0;
      assert(lodepng_encode32(&png, &size, screenshot.data(), screen_width, screen_height) == 0);
      std::ofstream output(out, std::ios::binary);
      output.write(reinterpret_cast<const char *>(png), size);
      lv_free(png);
    }
    std::puts("print panel screenshot saved");
    return 0;
  }

  test_navigation(ws, lock);
  auto &status = *new PrintStatusPanel(ws, lock, lv_screen_active());
  {
    auto *parent = lv_obj_create(lv_screen_active());
    PrintPanel embedded(ws, lock, status, nullptr, parent);
    embedded.foreground();
    auto stale = take("server.files.list");
    lv_obj_delete(parent); // tabview teardown owns the embedded gallery's widgets
    assert(embedded.get_container() == nullptr);
    auto listing = file_list();
    stale.callback(listing);
    assert(requests.empty());
  }
  PrintPanel panel(ws, lock, status, nullptr);
  lv_obj_update_layout(lv_screen_active());
  panel_root = panel.get_container();
  requests.clear();
  test_refresh_spinner(panel);
  test_refresh_with_visible_tiles(panel);
  panel.foreground();
  test_tile_captions(panel, status);
  test_preview_cache(panel);
  test_source_tabs(panel);
  test_tile_activation(panel);
  test_large_library(panel);
  test_sort_and_search(panel);
  test_last_print(panel);
  test_usb_metadata_scan(panel);
  reply_files(file_list());
  auto *grid = lv_obj_get_parent(lv_obj_get_parent(label("part_0")));
  auto *first = lv_obj_get_parent(label("part_0"));
  auto *second = lv_obj_get_parent(label("part_1"));
  const int columns = screen_width == 480 ? 3 : 4;
  auto *row_end = lv_obj_get_parent(label(("part_" + std::to_string(columns - 1)).c_str()));
  auto *next_row = lv_obj_get_parent(label(("part_" + std::to_string(columns)).c_str()));
  lv_obj_update_layout(grid);
  assert(lv_obj_get_height(label("part_0")) == lv_font_get_line_height(Theme::scale_font(12)));
  assert(lv_obj_get_x(first) < lv_obj_get_x(second));
  assert(lv_obj_get_y(first) == lv_obj_get_y(second));
  assert(lv_obj_get_y(row_end) == lv_obj_get_y(first));
  assert(lv_obj_get_y(next_row) > lv_obj_get_y(first));
  // Nested files are cards in the same gallery; folders never take a slot.
  assert(lv_obj_get_child_count(grid) == 19);
  assert(!find_label(grid, "parts"));
  assert(find_label(grid, "a \"b\""));
  lv_area_t grid_bounds;
  lv_obj_get_coords(grid, &grid_bounds);
  assert(!find_label(panel_root, "Back"));
  assert(grid_bounds.x2 >= screen_width - Theme::gap() - 1);
  assert(lv_obj_get_scroll_bottom(grid) > 0);
  assert(find_spinner(first));
  assert(!find_spinner(lv_obj_get_parent(label("a \"b\"")))); // offscreen tiles do not animate
  reply("server.files.metadata", {{"error", {{"message", "Missing metadata"}}}});
  assert(!find_spinner(first));
  assert(requests.front().params["filename"] == "part_1.gcode");
  click("part_0");
  assert(find_spinner(first)); // retrying a failed preview restarts its spinner
  // A failed tile can be retried while another preview is still in flight.
  reply("server.files.metadata", metadata());
  assert(requests.front().params["filename"] == "part_0.gcode");
  auto unknown = metadata();
  unknown["result"]["estimated_time"] = nullptr;
  unknown["result"]["filament_weight_total"] = nullptr;
  unknown["result"]["filament_type"] = nullptr;
  reply("server.files.metadata", unknown);
  assert(!find_spinner(first));
  assert(find_label(first, "Unknown"));
  assert(find_label(first, "Time ?"));
  assert(find_label(first, "? g"));
  assert(!lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
  click("Back");
  int loaded = 0;
  while (!requests.empty()) {
    assert(requests.size() == 1); // at most one preview request at a time
    reply("server.files.metadata", metadata());
    ++loaded;
  }
  assert(loaded > 0 && loaded < 18); // offscreen files are not loaded eagerly
  assert(find_label(grid, "PLA"));
  assert(find_label(grid, "2m3s"));
  assert(find_label(grid, "4.5 g"));
  lv_obj_scroll_to_y(grid, LV_COORD_MAX, LV_ANIM_OFF);
  lv_obj_send_event(grid, LV_EVENT_SCROLL_END, nullptr);
  assert(!requests.empty());
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  const int saved_scroll = lv_obj_get_scroll_y(grid);
  json changed = {{"params", json::array({{{"item", {{"root", "gcodes"}}}}})}};
  panel.handle_file_list_change(changed);
  reply_files(file_list());
  assert(requests.empty());
  assert(lv_obj_get_scroll_y(grid) == saved_scroll);

  lv_obj_scroll_to_y(grid, saved_scroll / 2, LV_ANIM_OFF);
  lv_obj_send_event(grid, LV_EVENT_SCROLL_END, nullptr);

  // A USB insertion adds a separate source while an old preview is pending.
  auto stale = take("server.files.metadata");
  lv_obj_scroll_to_y(grid, 0, LV_ANIM_OFF);
  panel.handle_file_list_change(changed);
  auto with_usb = file_list();
  with_usb["result"].push_back({{"path", "usb/models/a \"b\".gcode"}, {"modified", 2000}});
  reply_files(with_usb);
  assert(lv_obj_get_child_count(grid) == 19);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  select_page(file_tabs(), 1);
  auto stale_data = metadata(999);
  stale_data["result"]["filament_type"] = "STALE";
  stale.callback(stale_data);
  assert(requests.size() == 1); // stale replies do not start a duplicate request
  assert(requests.front().params["filename"] == "usb/models/a \"b\".gcode");
  reply("server.files.metadata", metadata(42));
  assert(!find_label(grid, "STALE"));
  assert(lv_obj_get_child_count(grid) == 1);
  assert(!find_label(grid, "USB"));
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  // The USB and printer files share a basename but retain their full paths.
  click("a \"b\"");
  assert(find_label(lv_layer_top(), "usb/models/a \"b\".gcode"));
  assert(lv_obj_is_visible(find_label(panel_root, "a \"b\""))); // the gallery remains behind the modal
  auto *modal = lv_obj_get_parent(lv_obj_get_parent(label("Back")));
  lv_obj_update_layout(modal);
  assert(lv_obj_get_width(modal) == screen_width && lv_obj_get_height(modal) == screen_height);
  assert(!lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
  click("Print");
  assert(take("printer.print.start").params["filename"] == "usb/models/a \"b\".gcode");
  status.background();
  panel.foreground();
  reply_files(with_usb);
  select_page(file_tabs(), 1);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  click("a \"b\"");
  click("Delete");
  for (const char *state : {"printing", "paused"}) {
    printer_state(state);
    json update = {{"params", json::array({{{"print_stats", {{"state", state}}}}})}};
    panel.consume(update);
    lv_timer_handler();
    assert(!find_action(lv_layer_top(), "Print"));
    assert(!find_label(lv_layer_top(), "Delete file", true));
    panel.foreground();
    assert(lv_obj_is_hidden(panel_root));
    assert(requests.empty());
  }
  printer_state("standby");
  panel.foreground();
  reply_files(with_usb);
  select_page(file_tabs(), 1);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  click("a \"b\"");
  assert(find_action(lv_layer_top(), "Print"));
  click("Delete");
  assert(find_label(lv_layer_top(), "Delete file"));
  auto *dialog = lv_obj_get_parent(find_label(lv_layer_top(), "Delete file"));
  choose(dialog, 0); // cancel
  assert(requests.empty());
  click("Delete");
  dialog = lv_obj_get_parent(find_label(lv_layer_top(), "Delete file"));
  choose(dialog, 1);
  assert(requests.front().params["path"] == "gcodes/usb/models/a \"b\".gcode");
  reply("server.files.delete_file", {{"result", {{"action", "delete_file"}}}});
  reply_files({{"result", json::array()}}, true);
  assert(lv_obj_get_child_count(Tabs::pages(file_tabs())) == 2);
  assert(find_label(lv_screen_active(), "No G-code files"));
  assert(!find_action(lv_layer_top(), "Print"));

  // Unplugging USB while its selected file is loading returns to the gallery.
  panel.handle_file_list_change(changed);
  reply_files({{"result", json::array({with_usb["result"].back()})}});
  click("a \"b\"");
  assert(lv_obj_has_state(lv_obj_get_parent(label("Print")), LV_STATE_DISABLED));
  stale = take("server.files.metadata");
  panel.handle_file_list_change(changed);
  reply_files(file_list(1));
  stale_data = metadata(999);
  stale.callback(stale_data);
  while (!requests.empty()) {
    reply("server.files.metadata", metadata());
  }
  assert(lv_obj_get_child_count(grid) == 2);
  assert(!find_label(lv_layer_top(), "usb/models/a \"b\".gcode", true));
  assert(!find_action(lv_layer_top(), "Print"));
  panel.background();
  panel.foreground();
  reply_files({{"error", {{"message", "Test list failure"}}}});
  assert(find_label(lv_layer_top(), "File list failed"));
  std::puts("print card layout, Printer/USB tabs, lazy metadata, print and delete tests passed");
}
