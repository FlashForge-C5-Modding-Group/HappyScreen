#include "test_display.h"
#include "simple_dialog.h"
#include "config.h"
#include "guppyscreen.h"
#include "i18n_hooks.h"
#include "theme.h"
#include "updates_page.h"
#include "utils.h"
#include "wifi_panel.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unistd.h>

// Control supplicant replies without a live network or real-time waits, while
// exercising the panel's LVGL timers, retry button and result event handling.
static int starts = 0;
static int scans = 0;
static int commands = 0;
static const std::string normal_results = "bssid / frequency / signal level / flags / ssid\n"
    "00:11:22:33:44:55\t2412\t-42\t[WPA2-PSK-CCMP][ESS]\tHomeNet\n";
static std::string results = normal_results;
static const std::string networks_header = "network id / ssid / bssid / flags\n";
static std::string saved_networks = networks_header;
static std::vector<std::string> command_history;
static std::map<std::string, std::string> interface_ips;

namespace KUtils {
std::vector<std::string> get_interfaces() {
  std::vector<std::string> interfaces;
  for (const auto &entry : interface_ips) {
    interfaces.push_back(entry.first);
  }
  return interfaces;
}
std::string interface_ip(const std::string &interface) {
  const auto found = interface_ips.find(interface);
  return found == interface_ips.end() ? "0.0.0.0" : found->second;
}
std::string get_wifi_interface() { return interface_ips.count("wlan0") ? "wlan0" : ""; }
std::vector<std::string> split(const std::string &text, char delimiter) {
  std::vector<std::string> parts;
  std::istringstream input(text);
  std::string part;
  while (std::getline(input, part, delimiter)) {
    parts.push_back(part);
  }
  return parts;
}
}
WpaEvent::WpaEvent() : hv::EventLoopThread(nullptr) {}
WpaEvent::~WpaEvent() {}
void WpaEvent::start() { ++starts; }
void WpaEvent::scan() { ++scans; }
void WpaEvent::reconnect() {}
void WpaEvent::register_callback(const std::string &, std::function<void(const std::string &)>) {}
std::string WpaEvent::send_command(const std::string &command) {
  ++commands;
  command_history.push_back(command);
  if (command == "SCAN_RESULTS") {
    return results;
  }
  if (command == "LIST_NETWORKS") {
    return saved_networks;
  }
  if (command == "ADD_NETWORK") {
    return "7\n";
  }
  return "OK\n";
}

static lv_obj_t *find_object(lv_obj_t *parent, const lv_obj_class_t *type) {
  if (lv_obj_check_type(parent, type) && !lv_obj_is_hidden(parent)) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
    if (auto *found = find_object(lv_obj_get_child(parent, i), type)) {
      return found;
    }
  }
  return nullptr;
}

static lv_obj_t *find_label(lv_obj_t *parent, const char *text) {
  if (lv_obj_check_type(parent, &lv_label_class) &&
      std::strcmp(lv_label_get_text(parent), text) == 0) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
    if (auto *found = find_label(lv_obj_get_child(parent, i), text)) {
      return found;
    }
  }
  return nullptr;
}

static lv_timer_t *scan_timer(WifiPanel &panel) {
  for (auto *timer = lv_timer_get_next(nullptr); timer != nullptr; timer = lv_timer_get_next(timer)) {
    if (timer->timer_cb == WifiPanel::_handle_scan_timeout && timer->user_data == &panel) {
      return timer;
    }
  }
  return nullptr;
}

static void expire_scan(WifiPanel &panel) {
  assert(scan_timer(panel));
  lv_timer_ready(scan_timer(panel));
  lv_timer_handler();
  lv_obj_update_layout(lv_screen_active());
  assert(!scan_timer(panel));
  assert(!find_object(lv_screen_active(), &lv_spinner_class));
}

static void event(WifiPanel &panel, const char *event) {
  panel.handle_wpa_event(event);
  lv_obj_update_layout(lv_screen_active());
}

static lv_obj_t *visible(lv_obj_t *parent, const char *text) {
  auto *label = find_label(parent, text);
  return label != nullptr && lv_obj_is_visible(label) ? label : nullptr;
}

static bool is_row(lv_obj_t *obj) {
  return lv_obj_check_type(obj, &lv_button_class) && lv_obj_get_child_count(obj) == 4;
}

// the networks listed, from the top, without the one the card shows
static std::vector<lv_obj_t *> rows(lv_obj_t *parent = nullptr) {
  std::vector<lv_obj_t *> found;
  parent = parent != nullptr ? parent : lv_screen_active();
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
    auto *child = lv_obj_get_child(parent, i);
    if (is_row(child)) {
      if (!lv_obj_is_hidden(child)) {
        found.push_back(child);
      }
      continue;
    }
    const auto more = rows(child);
    found.insert(found.end(), more.begin(), more.end());
  }
  return found;
}

static std::string text_of(lv_obj_t *row, int child) { return lv_label_get_text(lv_obj_get_child(row, child)); }

static lv_obj_t *row_of(const std::string &name) {
  for (auto *row : rows()) {
    if (text_of(row, 0) == name) {
      return row;
    }
  }
  return nullptr;
}

static void tap(lv_obj_t *obj) {
  assert(obj);
  lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr);
  lv_obj_update_layout(lv_screen_active());
  lv_obj_update_layout(lv_layer_top());
}

static void assert_wifi_cleared() { assert(rows().empty() && !find_label(lv_screen_active(), "No networks found")); }

static void poll_ethernet(WifiPanel &panel) {
  lv_timer_t *poll_timer = nullptr;
  for (auto *timer = lv_timer_get_next(nullptr); timer != nullptr; timer = lv_timer_get_next(timer)) {
    if (timer->timer_cb == WifiPanel::_handle_ethernet_poll_timer && timer->user_data == &panel) {
      poll_timer = timer;
      break;
    }
  }
  assert(poll_timer);
  const int commands_before = commands;
  lv_timer_ready(poll_timer);
  lv_timer_handler();
  lv_obj_update_layout(lv_screen_active());
  assert(commands == commands_before); // Ethernet updates never wait for WPA.
}

static bool sent(const char *command) {
  return std::find(command_history.begin(), command_history.end(), command) != command_history.end();
}

static int32_t width_of(const std::string &text, const lv_font_t *font) {
  lv_text_attributes_t attributes{};
  return lv_text_get_width(text.c_str(), text.size(), font, &attributes);
}

static void assert_ssid_glyphs(const lv_font_t *font) {
  for (uint32_t letter : {0x0401, 0x0404, 0x0407, 0x0410, 0x042F, 0x0451}) {
    lv_font_glyph_dsc_t glyph;
    assert(lv_font_get_glyph_dsc(font, &glyph, letter, 0) && !glyph.is_placeholder);
    assert(glyph.box_w && glyph.box_h);
    auto *drawn = lv_draw_buf_create(glyph.box_w, glyph.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    assert(lv_font_get_glyph_bitmap(&glyph, drawn));
    lv_draw_buf_destroy(drawn);
  }
  const uint32_t base_glyphs[] = {'A', '0', 0xF1EB};
  for (uint32_t letter : base_glyphs) {
    lv_font_glyph_dsc_t glyph;
    assert(lv_font_get_glyph_dsc(font, &glyph, letter, 0) && !glyph.is_placeholder);
    assert(glyph.resolved_font == font); // ASCII and icons keep the base font.
  }
#ifndef COSMOS
  // The theme's accented letters stay reachable behind the Cyrillic fallback.
  lv_font_glyph_dsc_t accented;
  assert(lv_font_get_glyph_dsc(font, &accented, 0x00E9, 0) && !accented.is_placeholder);
#endif
}

static lv_obj_t *find_dialog(lv_obj_t *parent) {
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
    auto *child = lv_obj_get_child(parent, i);
    if (is_simple_dialog(child)) {
      return child;
    }
    if (auto *found = find_dialog(child)) {
      return found;
    }
  }
  return nullptr;
}

static void close_dialog() {
  auto *dialog = find_dialog(lv_layer_top());
  assert(dialog);
  lv_obj_delete(lv_obj_get_parent(dialog));
}

static void expire_attempt(WifiPanel &panel) {
  for (auto *timer = lv_timer_get_next(nullptr); timer != nullptr; timer = lv_timer_get_next(timer)) {
    if (timer->timer_cb == WifiPanel::_handle_connection_timeout && timer->user_data == &panel) {
      lv_timer_ready(timer);
      lv_timer_handler();
      lv_obj_update_layout(lv_screen_active());
      return;
    }
  }
  assert(!"no attempt running");
}

static void test_connecting(std::mutex &lock) {
  results = "bssid / frequency / signal level / flags / ssid\n"
      "00:11:22:33:44:01\t2412\t-80\t[WPA2-PSK-CCMP][ESS]\tHome\n"
      "00:11:22:33:44:02\t2412\t-70\t[WPA2-PSK-CCMP][ESS]\tFar\n"
      "00:11:22:33:44:03\t2412\t-50\t[ESS]\tCafe\n"
      "00:11:22:33:44:04\t2412\t-85\t[WPA2-PSK-CCMP][ESS]\tOffice\n"
      "00:11:22:33:44:05\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\tFar\n";
  saved_networks = networks_header + "0\tHome\tany\t[CURRENT]\n1\tOffice\tany\t\n";
  interface_ips = {{"wlan0", "192.168.1.40"}};
  WifiPanel panel(lock);
  panel.foreground();
  panel.start_network();
  assert(!visible(lv_screen_active(), "Not connected"));  // nothing is claimed before supplicant answers
  event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
  // the card has the connection; saved ones lead, then by the best signal
  assert(visible(lv_screen_active(), "Home") && visible(lv_screen_active(), "192.168.1.40"));
  auto listed = rows();
  assert(listed.size() == 3);
  assert(text_of(listed[0], 0) == "Office" && text_of(listed[0], 1) == "Saved");
  assert(text_of(listed[1], 0) == "Far" && text_of(listed[1], 1).empty());
  assert(text_of(listed[2], 0) == "Cafe" && text_of(listed[2], 1) == "No password");
  assert(!lv_obj_is_hidden(lv_obj_get_child(listed[0], 2)));
  assert(lv_obj_is_hidden(lv_obj_get_child(listed[1], 2)));

  // supplicant scanning by itself does not move the list
  results = normal_results;
  event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
  assert(rows() == listed);

  // a saved network connects at a tap; without an answer the old one returns
  command_history.clear();
  tap(row_of("Office"));
  assert(sent("SELECT_NETWORK 1") && visible(lv_screen_active(), "Connecting...") && !row_of("Office"));
  assert(row_of("Home"));
  command_history.clear();
  tap(row_of("Home"));  // changing one's mind is allowed
  assert(sent("SELECT_NETWORK 0"));
  tap(row_of("Office"));
  expire_attempt(panel);
  assert(sent("ENABLE_NETWORK all"));
  assert(text_of(row_of("Office"), 1) == "Could not connect");
  assert(visible(lv_screen_active(), "192.168.1.40") && !row_of("Home"));

  // an open one needs no password
  command_history.clear();
  tap(row_of("Cafe"));
  assert(sent("SET_NETWORK 7 key_mgmt NONE") && sent("SELECT_NETWORK 7"));
  assert(!visible(lv_layer_top(), "Connect to Cafe"));
  event(panel, "<3>CTRL-EVENT-ASSOC-REJECT status_code=17");
  assert(sent("REMOVE_NETWORK 7") && sent("ENABLE_NETWORK all"));
  assert(text_of(row_of("Cafe"), 1) == "Connection rejected");
  command_history.clear();
  tap(row_of("Cafe"));
  saved_networks = networks_header + "0\tHome\tany\t\n1\tOffice\tany\t\n7\tCafe\tany\t[CURRENT]\n";
  event(panel, "<3>CTRL-EVENT-CONNECTED - id=7");
  assert(sent("SAVE_CONFIG") && !sent("REMOVE_NETWORK 7"));
  assert(!row_of("Cafe") && row_of("Home") && visible(lv_screen_active(), "Cafe"));

  // a secured one asks, and the cross leaves everything as it was
  command_history.clear();
  tap(row_of("Far"));
  assert(visible(lv_layer_top(), "Connect to Far") && command_history.back() == "LIST_NETWORKS");
  tap(lv_obj_get_parent(visible(lv_layer_top(), LV_SYMBOL_CLOSE)));
  assert(!visible(lv_layer_top(), "Connect to Far") && !sent("ENABLE_NETWORK all"));
  assert(visible(lv_screen_active(), "Cafe") && visible(lv_screen_active(), "192.168.1.40"));

  // forgetting the bin's network and the card's
  tap(lv_obj_get_child(row_of("Office"), 2));
  assert(visible(lv_layer_top(), "Delete Office?"));
  panel.remove_network(0);
  assert(!sent("REMOVE_NETWORK 1"));
  panel.remove_network(1);
  assert(sent("REMOVE_NETWORK 1"));
  close_dialog();
  assert(text_of(row_of("Office"), 1).empty());
  tap(lv_obj_get_parent(visible(lv_screen_active(), "Forget")));
  panel.remove_network(1);
  assert(sent("REMOVE_NETWORK 7") && visible(lv_screen_active(), "Not connected") && row_of("Cafe"));
  close_dialog();
  interface_ips.clear();
  results = normal_results;
  saved_networks = networks_header;
}

// a saved network whose password was changed, and a letter mistyped on the way
static void test_wrong_password(std::mutex &lock) {
  const char *wrong_key = "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=1 ssid=\"Office\" auth_failures=1 duration=10 reason=WRONG_KEY";
  results = "bssid / frequency / signal level / flags / ssid\n"
      "00:11:22:33:44:01\t2412\t-60\t[WPA2-PSK-CCMP][ESS]\tHome\n"
      "00:11:22:33:44:04\t2412\t-85\t[WPA2-PSK-CCMP][ESS]\tOffice\n";
  saved_networks = networks_header + "0\tHome\tany\t[CURRENT]\n1\tOffice\tany\t\n";
  interface_ips = {{"wlan0", "192.168.1.40"}};
  {
    WifiPanel panel(lock);
    panel.foreground();
    event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
    tap(row_of("Office"));
    event(panel, wrong_key);
    assert(text_of(row_of("Office"), 1) == "Wrong password");
    command_history.clear();
    tap(row_of("Office"));  // asks for the new one instead of trying the old one again
    assert(visible(lv_layer_top(), "Connect to Office") && !sent("SELECT_NETWORK 1"));
    auto *input = find_object(lv_layer_top(), &lv_textarea_class);
    lv_textarea_set_text(input, "newpasswird");
    panel.submit_password();
    assert(sent("SELECT_NETWORK 7") && !sent("REMOVE_NETWORK 1"));
    event(panel, wrong_key);
    assert(visible(lv_layer_top(), "Incorrect password. Please try again."));
    assert(std::string(lv_textarea_get_text(input)) == "newpasswird" && !lv_obj_has_state(input, LV_STATE_DISABLED));
    lv_textarea_set_text(input, "newpassword");
    panel.submit_password();
    assert(sent("SET_NETWORK 7 psk \"newpassword\"") && !sent("REMOVE_NETWORK 1"));
    saved_networks = networks_header + "0\tHome\tany\t\n1\tOffice\tany\t\n7\tOffice\tany\t[CURRENT]\n";
    event(panel, "<3>CTRL-EVENT-CONNECTED - id=7");
    // only now the one with the old password goes, and it is the one saved
    assert(sent("REMOVE_NETWORK 1") && !sent("REMOVE_NETWORK 7") && command_history.back() == "SAVE_CONFIG");
    assert(!visible(lv_layer_top(), "Connect to Office"));
  }
  interface_ips.clear();
  results = normal_results;
  saved_networks = networks_header;
}

#ifndef COSMOS
static void test_update_changes() {
  const auto changes = [](const char *info) { return UpdatesPage::changes_of(json::parse(info)); };
  assert(changes(R"({"configured_type": "git_repo", "commits_behind_count": 5,
      "commits_behind": [{"subject": "One"}, {"subject": null}, 3, {"subject": "Two"}]})") == "• One\n• Two\nand 3 more");
  assert(changes(R"({"configured_type": "git_repo", "commits_behind_count": 5})").empty());
  assert(changes(R"({"configured_type": "system", "package_count": 2, "package_list": ["curl", "nginx"]})") == "• curl\n• nginx");
  assert(changes(R"({"configured_type": "web"})").empty());
}
#endif

static void test_fit_text() {
  auto *box = lv_obj_create(lv_screen_active());
  auto *label = lv_label_create(box);
  const auto *base = Theme::scale_font(18);
  lv_obj_set_style_text_font(label, base, 0);
  const std::string longer = "Firmware Restart";  // fits in a smaller size
  lv_obj_set_width(label, width_of(longer, Theme::scale_font(14)) + 2);
  Theme::fit_text(label);
  const auto font = [&] {
    lv_obj_update_layout(box);
    return lv_obj_get_style_text_font(label, LV_PART_MAIN);
  };
  lv_label_set_text(label, "Fans");
  assert(font() == base);
  const auto height = lv_obj_get_height(label);
  lv_label_set_text(label, longer.c_str());
  assert(font()->line_height < base->line_height && lv_obj_get_height(label) == height);
  assert(longer == lv_label_get_text(label));
  const std::string endless(80, 'w');
  lv_label_set_text(label, endless.c_str());
  font();
  assert(lv_label_get_long_mode(label) == LV_LABEL_LONG_MODE_DOTS && lv_obj_get_height(label) == height);
  lv_obj_set_width(label, width_of(endless, base) + 2);
  assert(font() == base && endless == lv_label_get_text(label));  // room again
  lv_obj_set_style_text_font(label, Theme::scale_font(14), 0);
  assert(font() == Theme::scale_font(14));
  // a new size counts, also when the label had shrunk to that one already
  lv_label_set_text(label, "Firmware Restart");
  lv_obj_set_width(label, Theme::scale_w(70));
  const auto *shrunk = font();
  Theme::set_fit_font(label, shrunk);
  lv_obj_set_width(label, Theme::scale_w(300));
  assert(shrunk != Theme::scale_font(14) && font() == shrunk);
  lv_obj_delete(box);

  // a button's text fits the button, whichever order they are sized in
  auto *button = Theme::create_text_btn(lv_screen_active(), "Restore everything", nullptr, nullptr);
  lv_obj_update_layout(button);
  auto *text = lv_obj_get_child(button, 0);
  const auto *normal = lv_obj_get_style_text_font(text, LV_PART_MAIN);
  lv_obj_set_width(button, lv_obj_get_width(button) - Theme::scale_w(12));
  lv_obj_update_layout(button);
  assert(lv_obj_get_style_text_font(text, LV_PART_MAIN)->line_height < normal->line_height ||
         normal == Theme::scale_font(1));
  lv_obj_delete(button);
}

static void test_ssid_names(std::mutex &lock) {
  // Theme fonts fall back to Cyrillic and then to accented letters.
  // Replay the escaped Cyrillic name from #545; scan and saved replies both
  // use WPA's printable representation, even for the currently joined AP.
  const std::string cyrillic = R"(\xd0\xa5\xd0\xbe\xd1\x80\xd0\xb8\xd0\xb7\xd0\xbe\xd0\xbd\xd1\x82)";
  results = normal_results +
      "00:11:22:33:44:66\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\t" + cyrillic + "\n" +
      "00:11:22:33:44:88\t5220\t-30\t[WPA2-PSK-CCMP][ESS]\t\\x00\\x00\\x00\n"  // hidden: not listed
      "00:11:22:33:44:77\t2412\t-60\t[ESS]\tCaf\\xc3\\xa9\n";
  saved_networks = networks_header + "3\t" + cyrillic + "\tany\t[CURRENT]\n";
  interface_ips = {{"wlan0", "192.168.1.40"}};
  {
    WifiPanel panel(lock);
    panel.foreground();
    event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
    auto *name = visible(lv_screen_active(), u8"Хоризонт");
    assert(name && visible(lv_screen_active(), "192.168.1.40") && row_of(u8"Café") && rows().size() == 2);
    assert_ssid_glyphs(lv_obj_get_style_text_font(name, LV_PART_MAIN));

    // A decoded label must still select/forget the original saved network.
    command_history.clear();
    saved_networks = networks_header + "3\t" + cyrillic + "\tany\t\n";
    event(panel, "<3>CTRL-EVENT-DISCONNECTED reason=3");
    auto *row = row_of(u8"Хоризонт");
    assert(row);
    assert_ssid_glyphs(lv_obj_get_style_text_font(lv_obj_get_child(row, 0), LV_PART_MAIN));
    tap(lv_obj_get_child(row, 2));
    auto *confirmation = visible(lv_layer_top(), u8"Delete Хоризонт?");
    assert(confirmation);
    assert_ssid_glyphs(lv_obj_get_style_text_font(confirmation, LV_PART_MAIN));
    close_dialog();
    tap(row);
    assert(sent("SELECT_NETWORK 3"));
    panel.remove_network(1);
    assert(sent("REMOVE_NETWORK 3"));
  }
  interface_ips.clear();
  saved_networks = networks_header;

  // Keep display text separate from network identity, including literal
  // escape-looking names and binary names that cannot safely be LVGL text.
  struct Sample { const char *encoded; const char *label; const char *hex; };
  const Sample samples[] = {
    {R"(\xd0\xa5\xd0\xbe\xd1\x80\xd0\xb8\xd0\xb7\xd0\xbe\xd0\xbd\xd1\x82)", u8"Хоризонт", "d0a5d0bed180d0b8d0b7d0bed0bdd182"},
    {R"(Caf\xc3\xa9)", u8"Café", "436166c3a9"},
    {R"(\xe7\xbd\x91\xe7\xbb\x9c)", u8"网络", "e7bd91e7bb9c"},
    {R"(A\"B\\C)", R"(A"B\C)", "4122425c43"},
    {R"(\\xd0\\xa5)", R"(\xd0\xa5)", "5c7864305c786135"},
    {R"(A\x00B)", R"(A\x00B)", "410042"},
    {R"(A\\x00B)", R"(A\x00B)", "415c78303042"},
    {R"(\xff)", R"(\xff)", "ff"},
    {R"(\xc0\xaf)", R"(\xc0\xaf)", "c0af"},
    {R"(\xe0\x80\xaf)", R"(\xe0\x80\xaf)", "e080af"},
    {R"(\xed\xa0\x80)", R"(\xed\xa0\x80)", "eda080"},
    {R"(\xf4\x90\x80\x80)", R"(\xf4\x90\x80\x80)", "f4908080"},
    {R"(A\nB\tC\rD\e)", R"(A\nB\tC\rD\e)", "410a4209430d441b"},
    {"No networks found", "No networks found", "4e6f206e6574776f726b7320666f756e64"},
  };
  results = "bssid / frequency / signal level / flags / ssid\n";
  for (const auto &sample : samples) {
    results += std::string("00:11:22:33:44:55\t2412\t-42\t[WPA2-PSK-CCMP][ESS]\t") + sample.encoded + "\n";
  }
  {
    WifiPanel panel(lock);
    panel.foreground();
    event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
    assert(rows().size() == std::size(samples));
    for (size_t row = 0; row < std::size(samples); ++row) {
      const auto &sample = samples[row];
      // labels may repeat, so the order says which network a row is
      assert(text_of(rows()[row], 0) == sample.label);
      panel.choose(sample.encoded);
      lv_obj_update_layout(lv_layer_top());
      const auto title = std::string("Connect to ") + sample.label;
      auto *label = find_label(lv_layer_top(), title.c_str());
      assert(label && lv_obj_is_visible(label));
      if (row == 0) {
        assert_ssid_glyphs(lv_obj_get_style_text_font(label, LV_PART_MAIN));
        auto *password = find_object(lv_layer_top(), &lv_textarea_class);
        assert(password && lv_obj_get_style_text_font(password, LV_PART_MAIN) == Theme::scale_font(18));
      }
      command_history.clear();
      assert(panel.connect("password"));
      assert(sent((std::string("SET_NETWORK 7 ssid ") + sample.hex).c_str()));
      panel.cancel_password_dialog();
      assert(sent("REMOVE_NETWORK 7"));
    }
  }
  results = normal_results;

  // typed in: looked for by name, whatever is in it, and with or without a password
  {
    WifiPanel panel(lock);
    panel.foreground();
    panel.add_network();
    auto *input = find_object(lv_layer_top(), &lv_textarea_class);
    assert(input && !lv_textarea_get_password_mode(input));
    panel.submit_password();  // no name yet
    lv_textarea_set_text(input, "My \"net\\");
    command_history.clear();
    panel.submit_password();
    assert(lv_textarea_get_password_mode(input) && std::string(lv_textarea_get_text(input)).empty());
    lv_textarea_set_text(input, "password");
    panel.submit_password();
    assert(sent("SET_NETWORK 7 ssid 4d7920226e65745c") && sent("SET_NETWORK 7 scan_ssid 1"));
    panel.cancel_password_dialog();
    panel.add_network();
    lv_textarea_set_text(input, "open one");
    panel.submit_password();
    command_history.clear();
    panel.submit_password();
    assert(sent("SET_NETWORK 7 scan_ssid 1") && sent("SET_NETWORK 7 key_mgmt NONE"));
    panel.cancel_password_dialog();
  }
}

static void test_ethernet_without_wifi(std::mutex &lock) {
  interface_ips = {{"eth0", "192.168.1.10"}};
  const int commands_before = commands;
  WifiPanel panel(lock);
  panel.foreground();
  panel.start_network();
  lv_obj_update_layout(lv_screen_active());
  assert(visible(lv_screen_active(), "Ethernet"));
  auto *ethernet = lv_obj_get_parent(find_label(lv_screen_active(), "Ethernet"));
  assert(text_of(ethernet, 1) == "192.168.1.10");
  assert(!lv_obj_is_clickable(ethernet));
  assert(commands == commands_before); // Visible before any supplicant response.

  expire_scan(panel);
  auto *error = find_label(lv_screen_active(), "Wi-Fi scan timed out. Please try again.");
  assert(error && lv_obj_is_visible(error) && lv_obj_is_visible(ethernet));
  lv_area_t ethernet_bounds, error_bounds;
  lv_obj_get_coords(ethernet, &ethernet_bounds);
  lv_obj_get_coords(lv_obj_get_parent(error), &error_bounds);
  assert(ethernet_bounds.y2 < error_bounds.y1);
  assert(error_bounds.y2 < lv_display_get_vertical_resolution(nullptr));

  auto *retry = find_label(lv_screen_active(), "Retry");
  assert(retry && lv_obj_is_visible(retry));
  lv_obj_send_event(lv_obj_get_parent(retry), LV_EVENT_CLICKED, nullptr);
  results = normal_results;
  event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
  assert(lv_obj_is_visible(ethernet) && !lv_obj_is_visible(error));
  assert(rows().size() == 1 && row_of("HomeNet"));

  panel.foreground();
  assert_wifi_cleared();
  assert(lv_obj_is_visible(ethernet));
  event(panel, "<3>CTRL-EVENT-SCAN-FAILED ret=-1");
  error = find_label(lv_screen_active(), "Wi-Fi scan failed. Please try again.");
  assert(error && lv_obj_is_visible(error) && lv_obj_is_visible(ethernet));
  assert_wifi_cleared();
  panel.foreground();
  results.clear();
  event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
  error = find_label(lv_screen_active(), "Could not read Wi-Fi scan results. Please try again.");
  assert(error && lv_obj_is_visible(error) && lv_obj_is_visible(ethernet));
  assert_wifi_cleared();

  interface_ips["eth0"] = "0.0.0.0";
  poll_ethernet(panel);
  assert(text_of(ethernet, 1) == "Not connected");
  interface_ips["eth0"] = "192.168.1.20";
  poll_ethernet(panel);
  assert(text_of(ethernet, 1) == "192.168.1.20");
  interface_ips.clear();
  poll_ethernet(panel);
  assert(!lv_obj_is_visible(ethernet));
  assert_wifi_cleared();
  interface_ips["enp3s0"] = "192.168.1.30";
  poll_ethernet(panel);
  assert(lv_obj_is_visible(ethernet));
  assert(text_of(ethernet, 1) == "192.168.1.30");
  interface_ips.clear();
}

int main(int argc, char **argv) {
  const bool small = argc > 1 && std::strcmp(argv[1], "--small") == 0;
  assert(Config::get_instance()->load("happyscreen.cfg"));
  lv_init();
  auto *display = create_test_display(small ? 480 : 800, small ? 272 : 480);
  auto *theme = lv_theme_default_init(display, Theme::cfg_col("primary_colour"),
      Theme::cfg_col("secondary_colour"), true, Theme::scale_font(12));
  static lv_theme_t custom_theme = *theme;
  lv_theme_set_parent(&custom_theme, theme);
  lv_theme_set_apply_cb(&custom_theme, GuppyScreen::new_theme_apply_cb);
  lv_display_set_theme(display, &custom_theme);
  std::mutex lock;

  {
    WifiPanel panel(lock);
    panel.foreground();
    auto *timer = scan_timer(panel);
    assert(timer);
    assert(find_object(lv_screen_active(), &lv_spinner_class));
    panel.foreground();
    assert(scan_timer(panel) == timer); // Reopening must not postpone the deadline.
    assert(commands == 0);
    panel.start_network();
    assert(starts == 1);

    // Supplicant never attaches or never emits a completion event.
    expire_scan(panel);
    auto *error = find_label(lv_screen_active(), "Wi-Fi scan timed out. Please try again.");
    assert(error && lv_obj_is_visible(error));
    auto *retry = find_label(lv_screen_active(), "Retry");
    assert(retry && lv_obj_is_visible(retry));
    lv_obj_update_layout(lv_screen_active());
    assert(lv_obj_get_scroll_bottom(lv_obj_get_parent(error)) == 0);
    lv_obj_send_event(lv_obj_get_parent(retry), LV_EVENT_CLICKED, nullptr);
    assert(scans == 1 && commands == 0); // Refresh queues work instead of blocking the UI.
    assert(scan_timer(panel) && !lv_obj_is_visible(error));

    results = normal_results + "00:11:22:33:44:66\t5180\t-55\t[WPA2-PSK-CCMP][ESS]\tWorkshop_5G\n";
    event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
    assert(rows().size() == 2 && text_of(rows()[0], 0) == "HomeNet");
    assert(!scan_timer(panel) && !find_object(lv_screen_active(), &lv_spinner_class));
    assert(!lv_obj_is_visible(error));

    panel.foreground();
    assert_wifi_cleared(); // Old entries disappear as soon as a scan starts.
    expire_scan(panel);
    assert(lv_obj_is_visible(error));
    assert_wifi_cleared(); // A failed refresh must not restore stale results.
    event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
    assert(!lv_obj_is_visible(error)); // A delayed successful scan can recover.
    assert(rows().size() == 2);

    panel.foreground();
    assert_wifi_cleared();
    event(panel, "<3>CTRL-EVENT-SCAN-FAILED ret=-1");
    error = find_label(lv_screen_active(), "Wi-Fi scan failed. Please try again.");
    assert(error && lv_obj_is_visible(error) && !scan_timer(panel));
    assert_wifi_cleared();

    for (const auto &invalid : {"", "FAIL\n"}) {
      results = invalid;
      panel.foreground();
      event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
      error = find_label(lv_screen_active(), "Could not read Wi-Fi scan results. Please try again.");
      assert(error && lv_obj_is_visible(error) && !scan_timer(panel));
      assert_wifi_cleared();
    }
    results = "bssid / frequency / signal level / flags / ssid\n";
    panel.foreground();
    event(panel, "<3>CTRL-EVENT-SCAN-RESULTS");
    assert(!scan_timer(panel) && !lv_obj_is_visible(error));
    assert(visible(lv_screen_active(), "No networks found"));
    panel.foreground(); // Destruction must remove a pending timeout and spinner.
  }
  test_ethernet_without_wifi(lock);
  test_ssid_names(lock);
  test_connecting(lock);
  test_wrong_password(lock);
#ifndef COSMOS
  test_update_changes();
#endif
  test_fit_text();
  assert(!find_object(lv_screen_active(), &lv_spinner_class));
  for (auto *timer = lv_timer_get_next(nullptr); timer != nullptr; timer = lv_timer_get_next(timer)) {
    assert(timer->timer_cb != WifiPanel::_handle_scan_timeout);
    assert(timer->timer_cb != WifiPanel::_handle_ethernet_poll_timer);
  }

  const auto config_path = "/tmp/grumpyscreen-wifi-test-" + std::to_string(getpid()) + ".cfg";
  for (const auto &value : {"", "0", "-1", "invalid", "1", "2", "30", "4294967", "4294968", "9223372036854775807"}) {
    std::ofstream(config_path) << "[ui]\nwifi_scan_timeout_sec: " << value << '\n';
    assert(Config::get_instance()->load("happyscreen.cfg"));
    assert(Config::get_instance()->load_override(config_path));
    WifiPanel panel(lock);
    panel.foreground();
    const uint32_t expected = std::strcmp(value, "1") == 0 ? 1000
        : std::strcmp(value, "2") == 0 ? 2000
        : std::strcmp(value, "30") == 0 ? 30000
        : std::strcmp(value, "4294967") == 0 ? 4294967000U : 15000;
    assert(scan_timer(panel) && scan_timer(panel)->period == expected);
  }
  std::ofstream(config_path) << "[ui]\n"; // Older configs do not have the setting.
  assert(Config::get_instance()->load(config_path));
  {
    WifiPanel panel(lock);
    panel.foreground();
    assert(scan_timer(panel) && scan_timer(panel)->period == 15000);
  }
  std::remove(config_path.c_str());
  std::puts("wifi panel tests passed");
}
