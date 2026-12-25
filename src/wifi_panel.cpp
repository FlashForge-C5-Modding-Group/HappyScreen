extern "C" {
#include "wpa_supplicant/src/utils/includes.h"
#include "wpa_supplicant/src/utils/common.h"
}

#include "wifi_panel.h"
#include "config.h"
#include "utils.h"
#include "logger.h"
#include "theme.h"
#include "subprocess.hpp"
#include "simple_dialog.h"

#include <sstream>
#include <iostream>
#include <utility>
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace sp = subprocess;

namespace {

std::string ssid_bytes(const std::string &encoded) {
  std::vector<unsigned char> bytes(encoded.size() + 1);
  const size_t length = printf_decode(bytes.data(), bytes.size(), encoded.c_str());
  return std::string(reinterpret_cast<const char *>(bytes.data()), length);
}

std::string ssid_label(const std::string &encoded) {
  const auto text = ssid_bytes(encoded);
  // SSIDs are arbitrary bytes. Keep their escaped form if they contain control
  // characters or invalid UTF-8, so LVGL cannot truncate or misread the name.
  for (size_t i = 0; i < text.size();) {
    const unsigned char first = text[i++];
    uint32_t codepoint = first;
    unsigned int remaining = 0;
    uint32_t minimum = 0;
    if (first >= 0xC2 && first <= 0xDF) {
      codepoint = first & 0x1F;
      remaining = 1;
      minimum = 0x80;
    } else if (first >= 0xE0 && first <= 0xEF) {
      codepoint = first & 0x0F;
      remaining = 2;
      minimum = 0x800;
    } else if (first >= 0xF0 && first <= 0xF4) {
      codepoint = first & 0x07;
      remaining = 3;
      minimum = 0x10000;
    } else if (first >= 0x80) {
      return encoded;
    }
    while (remaining > 0) {
      if (i == text.size() || (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
        return encoded;
      }
      codepoint = (codepoint << 6) | (text[i++] & 0x3F);
      --remaining;
    }
    if (codepoint < minimum || codepoint > 0x10FFFF ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF) ||
        codepoint < 0x20 || (codepoint >= 0x7F && codepoint <= 0x9F)) {
      return encoded;
    }
  }
  return text;
}

// typed text the way WPA escapes a name
std::string ssid_encode(const std::string &text) {
  std::string encoded;
  for (const unsigned char c : text) {
    if (c == '"' || c == '\\') {
      encoded += '\\';
    }
    encoded += c >= 0x20 && c <= 0x7E ? std::string(1, static_cast<char>(c)) : fmt::format("\\x{:02x}", c);
  }
  return encoded;
}

std::string ssid_hex(const std::string &encoded) {
  std::string hex;
  for (unsigned char byte : ssid_bytes(encoded)) {
    hex += fmt::format("{:02x}", byte);
  }
  return hex;
}

}  // namespace

// A hidden network has no name, or as many zero bytes as its name is long.
static bool is_hidden(const std::string &encoded) {
  static const std::string ZERO = "\\x00";
  size_t at = 0;
  while (encoded.compare(at, ZERO.size(), ZERO) == 0) {
    at += ZERO.size();
  }
  return at == encoded.size();
}

// a name in its own size, smaller when it is long; a name beyond ASCII keeps
// the one size that has the letters
static void show_ssid(lv_obj_t *label, const std::string &encoded, int px) {
  const std::string text = ssid_label(encoded);
  const bool ascii = std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x80; });
  lv_obj_set_style_text_font(label, ascii ? Theme::scale_font(px) : Theme::scale_font(px), 0);
  (lv_label_set_text)(label, text.c_str());  // a name, never a word to translate
  lv_event_send(label, LV_EVENT_REFRESH, nullptr);
}

static std::string wifi_address() {
  const auto iface = KUtils::get_wifi_interface();
  const auto ip = iface.empty() ? "0.0.0.0" : KUtils::interface_ip(iface);
  return ip == "0.0.0.0" ? "" : ip;
}

static constexpr const char *SECURITY[] = {"WPA", "RSN", "SAE", "WEP"};
static constexpr const char *WRONG_PASSWORD = "Wrong password";

// Four bars, as many of them lit as the signal is worth.
static void draw_signal(lv_event_t *e) {
  auto *obj = lv_event_get_target(e);
  const int dbm = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(obj)));
  const int lit = dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1;
  const int w = lv_obj_get_width(obj);
  const int h = lv_obj_get_height(obj);
  const int space = std::max(1, w / 10);
  const int bar = (w - 3 * space) / 4;
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = std::max(1, bar / 3);
  for (int i = 0; i < 4; i++) {
    dsc.bg_color = Theme::col(i < lit ? Theme::TEXT : Theme::DISABLED);
    dsc.bg_opa = i < lit ? LV_OPA_COVER : LV_OPA_50;
    const lv_coord_t x = obj->coords.x1 + i * (bar + space);
    const lv_area_t area = {x, static_cast<lv_coord_t>(obj->coords.y2 + 1 - h * (i + 1) / 4),
                            static_cast<lv_coord_t>(x + bar - 1), obj->coords.y2};
    lv_draw_rect(lv_event_get_draw_ctx(e), &dsc, &area);
  }
}

WifiPanel::WifiPanel(std::mutex &l, const WifiPanelOptions &options)
  : lv_lock(l)
  , owns_cont(options.parent == nullptr)
  , cont(Theme::create_screen(options.parent))
  , spinner(nullptr)
  , hero(lv_obj_create(cont))
  , hero_name(lv_label_create(hero))
  , hero_status(lv_label_create(hero))
  , hero_forget(Theme::create_text_btn(hero, "Forget", [](lv_event_t *e) {
      auto *self = static_cast<WifiPanel *>(lv_event_get_user_data(e));
      self->ask_forget(self->cur_network);
    }, this))
  , ethernet(lv_obj_create(cont))
  , ethernet_address(nullptr)
  , scan_error_box(Theme::create_row(cont))
  , scan_error_label(lv_label_create(scan_error_box))
  , list(nullptr)
  , credential_overlay(lv_obj_create(lv_layer_top()))
  , credential_box(lv_obj_create(credential_overlay))
  , credential_title(lv_label_create(credential_box))
  , credential_status(lv_label_create(credential_box))
  , password_row(Theme::create_row(credential_box))
  , password_input(lv_textarea_create(password_row))
  , password_visibility_btn(Theme::create_text_btn(password_row, LV_SYMBOL_EYE_OPEN,
        &WifiPanel::_handle_password_visibility, this))
#ifdef GUPPY_BOOTSTRAP
  , footer_label(options.footer_text != nullptr ? lv_label_create(cont) : nullptr)
#endif
  , kb(lv_keyboard_create(credential_box))
{
  if (options.flush) {
    lv_obj_set_style_pad_left(cont, Theme::tall() ? Theme::gap() : 0, LV_STATE_DEFAULT);
  }
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_add_flag(cont, LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_CLICKABLE);
  if (options.parent != nullptr && options.flush) {
    lv_obj_set_style_pad_right(cont, Theme::gap(), 0);
  }

  // the connection: its name, address and the way to drop it
  lv_obj_add_style(hero, &Theme::styles().row_card, 0);
  lv_obj_clear_flag(hero, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(hero, LV_PCT(100), Theme::scale_r(38));
  lv_obj_set_style_pad_ver(hero, Theme::gap() / 2, 0);
  lv_obj_set_style_pad_hor(hero, 2 * Theme::gap(), 0);
  lv_obj_set_width(hero_name, LV_PCT(68));
  lv_obj_set_style_text_font(hero_name, Theme::scale_font(14), 0);
  Theme::fit_text(hero_name);
  lv_obj_set_style_text_font(hero_status, Theme::scale_font(11), 0);
  lv_obj_align(hero_name, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_align(hero_status, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_size(hero_forget, LV_PCT(28), Theme::scale_r(28));
  lv_obj_align(hero_forget, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_flag(hero, LV_OBJ_FLAG_HIDDEN);

  lv_obj_add_style(ethernet, &Theme::styles().row_card, 0);
  lv_obj_clear_flag(ethernet, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(ethernet, LV_PCT(100), Theme::scale_r(34));
  lv_obj_set_style_pad_hor(ethernet, 2 * Theme::gap(), 0);
  lv_obj_set_flex_flow(ethernet, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(ethernet, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_label_set_text(lv_label_create(ethernet), "Ethernet");
  ethernet_address = lv_label_create(ethernet);
  lv_label_set_text(ethernet_address, "");
  lv_obj_add_flag(ethernet, LV_OBJ_FLAG_HIDDEN);

  auto *heading = Theme::create_row(cont);
  lv_obj_set_size(heading, LV_PCT(100), Theme::scale_r(26));
  lv_obj_set_flex_flow(heading, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(heading, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *title = lv_label_create(heading);
  lv_label_set_text(title, "Networks");
  lv_obj_set_flex_grow(title, 1);
  lv_obj_add_style(title, &Theme::styles().dim_label, 0);
  auto *add = Theme::create_text_btn(heading, LV_SYMBOL_PLUS, [](lv_event_t *e) {
    static_cast<WifiPanel *>(lv_event_get_user_data(e))->add_network();
  }, this);
  lv_obj_set_size(add, Theme::scale_r(44), LV_PCT(100));
  auto *rescan = Theme::create_text_btn(heading, LV_SYMBOL_REFRESH, [](lv_event_t *e) {
    static_cast<WifiPanel *>(lv_event_get_user_data(e))->foreground();
  }, this);
  lv_obj_set_size(rescan, Theme::scale_r(44), LV_PCT(100));

  lv_obj_set_size(scan_error_box, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(scan_error_box, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(scan_error_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                       LV_FLEX_ALIGN_CENTER);
  lv_obj_move_foreground(scan_error_box);
  lv_obj_add_flag(scan_error_box, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_width(scan_error_label, 0);
  lv_obj_set_flex_grow(scan_error_label, 1);
  lv_label_set_long_mode(scan_error_label, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(scan_error_label, Theme::col(Theme::DANGER), 0);
  auto *retry = Theme::create_text_btn(scan_error_box, "Retry", [](lv_event_t *e) {
    static_cast<WifiPanel *>(lv_event_get_user_data(e))->foreground();
  }, this);
  lv_obj_set_size(retry, Theme::scale_w(90), Theme::touch_h());

  list = Theme::create_row(cont);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  Theme::manage_scroll(list);

  // One modal credential sheet owns the form and keyboard.  It remains fixed
  // in place during authentication; its inputs are disabled until supplicant
  // either connects or reports an error.
  lv_obj_remove_style_all(credential_overlay);
  lv_obj_set_size(credential_overlay, LV_PCT(100), LV_PCT(100));
  lv_obj_add_style(credential_overlay, &Theme::styles().popout, 0);
  lv_obj_add_flag(credential_overlay, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(credential_overlay, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_add_style(credential_box, &Theme::styles().popout_box, 0);
  // keys no taller than on a wide screen
  lv_obj_set_size(credential_box, Theme::popout_w(), std::min(Theme::popout_max_h(), Theme::scale_r(266)));
  lv_obj_set_flex_flow(credential_box, LV_FLEX_FLOW_COLUMN);
  lv_obj_clear_flag(credential_box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_center(credential_box);

  lv_obj_set_width(credential_title, LV_PCT(100));
  if (Theme::tall()) {
    lv_obj_set_style_pad_hor(credential_title, Theme::scale_r(42), 0);  // clear of the button beside it
    Theme::fit_text(credential_title);
  }
  lv_obj_set_style_text_align(credential_title, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(credential_title, Theme::scale_font(18), 0);

  auto *close = Theme::create_text_btn(credential_box, LV_SYMBOL_CLOSE, [](lv_event_t *e) {
    static_cast<WifiPanel *>(lv_event_get_user_data(e))->cancel_password_dialog();
  }, this);
  lv_obj_add_flag(close, LV_OBJ_FLAG_FLOATING);
  lv_obj_set_size(close, Theme::scale_r(40), Theme::scale_r(34));
  lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, 0);

  lv_obj_set_width(credential_status, LV_PCT(100));
  lv_obj_set_style_text_align(credential_status, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(credential_status, Theme::col(Theme::TEXT_DIM), 0);

  lv_obj_set_size(password_row, LV_PCT(100), Theme::touch_h());
  lv_obj_set_flex_flow(password_row, LV_FLEX_FLOW_ROW);

  lv_obj_set_size(password_input, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_min_height(password_input, Theme::scale_r(34), 0);
  lv_obj_set_style_pad_right(password_input, Theme::touch_h() + Theme::gap(), LV_PART_MAIN);
  const lv_font_t *password_font = Theme::scale_font(18);
  lv_obj_set_style_text_font(password_input, password_font, LV_PART_MAIN);
  lv_textarea_set_one_line(password_input, true);
  lv_textarea_set_password_mode(password_input, true);
  lv_textarea_set_placeholder_text(password_input, "Password");

  lv_obj_set_size(password_visibility_btn, Theme::touch_h(), LV_PCT(100));
  lv_obj_add_flag(password_visibility_btn, LV_OBJ_FLAG_FLOATING);
  lv_obj_set_style_bg_opa(password_visibility_btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
  lv_obj_set_style_bg_opa(password_visibility_btn, LV_OPA_20, LV_STATE_PRESSED);
  lv_obj_align(password_visibility_btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_t *password_visibility_label = lv_obj_get_child(password_visibility_btn, 0);
  lv_obj_set_style_text_font(password_visibility_label, Theme::scale_font(22), 0);
  lv_obj_update_layout(password_visibility_label);
  lv_obj_center(password_visibility_label);
  // Font Awesome's eye sits low within the font's line box. Keep the button's
  // full-height hit area centered, but optically center the glyph in the entry.
  lv_obj_set_style_translate_y(password_visibility_label, -Theme::scale_r(3), 0);

  lv_keyboard_set_textarea(kb, password_input);
  lv_obj_set_style_bg_color(kb, Theme::col(Theme::SURFACE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_size(kb, LV_PCT(100), 0);
  lv_obj_set_flex_grow(kb, 1);
  lv_obj_set_style_opa(kb, LV_OPA_50, LV_STATE_DISABLED);
  lv_obj_add_event_cb(password_input, &WifiPanel::_handle_kb_input, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(password_input, &WifiPanel::_handle_kb_input, LV_EVENT_READY, this);
  lv_obj_add_event_cb(password_input, &WifiPanel::_handle_kb_input, LV_EVENT_CANCEL, this);
  lv_obj_add_event_cb(kb, &WifiPanel::_handle_kb_input, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_move_background(cont);

#ifdef GUPPY_BOOTSTRAP
  if (footer_label != nullptr) {
    lv_label_set_text(footer_label, options.footer_text);
    lv_obj_set_style_text_color(footer_label, Theme::col(Theme::TEXT_DIM), 0);
    lv_obj_move_foreground(footer_label);  // under the list
  }
#endif

  wpa_event.register_callback("WifiPanel",
      [this](const std::string &event) { this->handle_wpa_event(event); });
}

WifiPanel::~WifiPanel() {
  stop_scan();
  if (ethernet_poll_timer != nullptr) {
    lv_timer_del(ethernet_poll_timer);
    ethernet_poll_timer = nullptr;
  }
  if (network_start_timer != nullptr) {
    lv_timer_del(network_start_timer);
    network_start_timer = nullptr;
  }
  stop_ip_poll();
  end_attempt();
  if (credential_overlay != nullptr) {
    lv_obj_del(credential_overlay);
    credential_overlay = nullptr;
  }
  if (owns_cont && cont != NULL) {
    lv_obj_del(cont);
    cont = NULL;
  }
}

void WifiPanel::foreground() {
  LOG_TRACE("wifi panel fg");
  lv_obj_move_foreground(cont);
  update_ethernet_status();
  if (ethernet_poll_timer == nullptr) {
    ethernet_poll_timer = lv_timer_create(&WifiPanel::_handle_ethernet_poll_timer, 1000, this);
  }
  if (scan_timeout_timer != nullptr) {
    return;
  }
  stop_ip_poll();
  networks.clear();
  failures.clear();
  lv_obj_clean(list);
  refresh();
  lv_obj_add_flag(scan_error_box, LV_OBJ_FLAG_HIDDEN);
  Theme::set_loading_spinner(cont, spinner, true);
  const auto timeout_sec = Config::get_instance()->get<int64_t>("/ui/wifi_scan_timeout_sec", 15);
  const uint32_t timeout_ms = timeout_sec > 0 && timeout_sec <= UINT32_MAX / 1000
      ? static_cast<uint32_t>(timeout_sec) * 1000 : 15000;
  scan_timeout_timer = lv_timer_create(&WifiPanel::_handle_scan_timeout, timeout_ms, this);
  lv_timer_set_repeat_count(scan_timeout_timer, 1);
  if (!network_started) {
    // Draw the loading state first, then start WPA after this tab-click callback returns.
    if (network_start_timer == nullptr) {
      network_start_timer = lv_timer_create(&WifiPanel::_handle_network_start_timer, 1, this);
      lv_timer_set_repeat_count(network_start_timer, 1);
    }
    return;
  }
  // A dead supplicant can block control requests for seconds. Keep them on
  // the WPA worker so the UI can still run the scan timeout and offer Retry.
  wpa_event.scan();
}

void WifiPanel::stop_scan() {
  if (scan_timeout_timer != nullptr) {
    lv_timer_del(scan_timeout_timer);
    scan_timeout_timer = nullptr;
  }
  Theme::set_loading_spinner(cont, spinner, false);
}

void WifiPanel::show_scan_error(const char *message) {
  stop_scan();
  lv_label_set_text(scan_error_label, message);
  lv_obj_clear_flag(scan_error_box, LV_OBJ_FLAG_HIDDEN);
}

void WifiPanel::handle_scan_timeout() {
  scan_timeout_timer = nullptr;
  LOG_ERROR("Wi-Fi scan timed out");
  show_scan_error("Wi-Fi scan timed out. Please try again.");
}

void WifiPanel::start_network() {
  if (network_started) {
    return;
  }

  if (network_start_timer != nullptr) {
    lv_timer_del(network_start_timer);
    network_start_timer = nullptr;
  }
  network_started = true;
  wpa_event.start();
}

void WifiPanel::ask_forget(const std::string &ssid) {
  static const char *btns[] = {"Cancel", "Forget", ""};
  forgetting = ssid;
  SimpleDialogOptions opts;
  opts.buttons = btns;
  opts.highlighted_button_idx = 1;  // deleting is the destructive choice
  opts.result_cb = _remove_network;
  opts.user_data = this;
  opts.body_font = Theme::scale_font(16);
  create_configurable_dialog(lv_layer_top(), "Forget network",
                             fmt::format(I18n::tr("Delete {}?"), ssid_label(ssid)).c_str(), opts);
}

void WifiPanel::remove_network(uint32_t btn_idx) {
  if (btn_idx != 1) {
    return;
  }
  LOG_INFO("Removing network {}", ssid_label(forgetting));
  const auto network = list_networks.find(forgetting);
  if (network == list_networks.end()) {
    return;
  }
  const auto response = wpa_event.send_command(fmt::format("REMOVE_NETWORK {}", network->second));
  if (response.rfind("OK", 0) != 0) {
    failures[forgetting] = "Could not forget";
    refresh();
    return;
  }
  list_networks.erase(network);
  failures.erase(forgetting);
  wpa_event.send_command("SAVE_CONFIG");
  if (forgetting == selected_network) {
    end_attempt();
    restart_wifi_after_connect = false;
    restart_wifi_from_network.clear();
  }
  if (forgetting == cur_network) {
    stop_ip_poll();
    cur_network.clear();
  }
  refresh();
}

void WifiPanel::choose(const std::string &ssid) {
  if (connection_in_progress && ssid == selected_network) {
    return;
  }
  find_current_network();
  if (ssid == cur_network && !connection_in_progress) {
    refresh();
    start_ip_poll();
    return;
  }
  end_attempt();  // of another network
  discard_pending_network();
  stop_ip_poll();
  const auto failure = failures.find(ssid);
  const bool wrong_password = failure != failures.end() && failure->second == WRONG_PASSWORD;
  if (failure != failures.end()) {
    failures.erase(failure);
  }
  selected_network = ssid;
  restart_wifi_after_connect = cur_network != ssid;
  restart_wifi_from_network = restart_wifi_after_connect ? cur_network : "";

  const auto saved = list_networks.find(ssid);
  const auto network = std::find_if(networks.begin(), networks.end(), [&](const Network &n) { return n.ssid == ssid; });
  if (saved == list_networks.end() && (network == networks.end() || network->secured)) {
    show_password_dialog();
    return;
  }
  if (saved != list_networks.end() && wrong_password) {
    // trying the same one again would only fail again
    show_password_dialog();
    lv_label_set_text(credential_status, "The saved password does not work. Enter the new one.");
    return;
  }
  start_attempt();
  if (saved == list_networks.end()) {
    if (!connect(nullptr)) {
      fail_attempt("Could not connect");
    }
    return;
  }
  if (wpa_event.send_command(fmt::format("SELECT_NETWORK {}", saved->second)).rfind("OK", 0) != 0) {
    fail_attempt("Could not connect");
    return;
  }
  wpa_event.send_command("SAVE_CONFIG");
}

void WifiPanel::start_attempt() {
  connection_in_progress = true;
  if (connection_timeout_timer != nullptr) {
    lv_timer_del(connection_timeout_timer);
  }
  connection_timeout_timer = lv_timer_create(&WifiPanel::_handle_connection_timeout, 15000, this);
  lv_timer_set_repeat_count(connection_timeout_timer, 1);
  refresh();
}

void WifiPanel::end_attempt() {
  connection_in_progress = false;
  if (connection_timeout_timer != nullptr) {
    lv_timer_del(connection_timeout_timer);
    connection_timeout_timer = nullptr;
  }
}

void WifiPanel::fail_attempt(const char *message) {
  end_attempt();
  discard_pending_network();
  restart_wifi_after_connect = false;
  restart_wifi_from_network.clear();
  failures[selected_network] = message;
  if (std::none_of(networks.begin(), networks.end(), [this](const Network &n) { return n.ssid == selected_network; })) {
    // no row of its own to say it on
    create_simple_dialog(lv_layer_top(), ssid_label(selected_network).c_str(), message, true, true);
  }
  // selecting a network turned the others off, the one in use before included
  wpa_event.send_command("ENABLE_NETWORK all");
  refresh();
}

void WifiPanel::add_row(size_t index) {
  Network &network = networks[index];
  auto *row = lv_btn_create(list);
  network.row = row;
  lv_obj_set_size(row, LV_PCT(100), Theme::scale_r(40));
  lv_obj_set_style_pad_hor(row, 2 * Theme::gap(), 0);
  lv_obj_set_style_pad_ver(row, 0, 0);
  lv_obj_set_style_pad_column(row, Theme::gap(), 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *name = lv_label_create(row);
  lv_obj_set_flex_grow(name, 1);
  lv_obj_set_width(name, 0);
  Theme::fit_text(name);
  show_ssid(name, network.ssid, 12);
  network.status = lv_label_create(row);
  lv_label_set_text(network.status, "");
  network.forget = Theme::create_text_btn(row, LV_SYMBOL_TRASH, [](lv_event_t *e) {
    auto *self = static_cast<WifiPanel *>(lv_event_get_user_data(e));
    const auto index = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)));
    self->ask_forget(self->networks[index].ssid);
  }, this);
  lv_obj_set_size(network.forget, Theme::scale_r(34), Theme::scale_r(30));
  auto *signal = Theme::create_row(row);
  lv_obj_clear_flag(signal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(signal, Theme::scale_r(18), Theme::scale_r(14));
  lv_obj_set_user_data(signal, reinterpret_cast<void *>(static_cast<intptr_t>(network.signal)));
  lv_obj_add_event_cb(signal, draw_signal, LV_EVENT_DRAW_MAIN, nullptr);
  for (auto *button : {row, network.forget}) {
    lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<uintptr_t>(index)));
  }
  lv_obj_add_event_cb(row, [](lv_event_t *e) {
    auto *self = static_cast<WifiPanel *>(lv_event_get_user_data(e));
    const auto index = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)));
    self->choose(self->networks[index].ssid);
  }, LV_EVENT_CLICKED, this);
}

void WifiPanel::refresh() {
  const bool connecting = connection_in_progress;
  if (current_known || connecting) {
    lv_obj_clear_flag(hero, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(hero, LV_OBJ_FLAG_HIDDEN);
  }
  const std::string &shown = connecting ? selected_network : cur_network;
  const std::string address = connecting || shown.empty() ? "" : wifi_address();
  if (shown.empty()) {
    lv_obj_set_style_text_font(hero_name, Theme::scale_font(14), 0);
    lv_label_set_text(hero_name, "Not connected");
    lv_label_set_text(hero_status, "Choose a network below");
  } else {
    show_ssid(hero_name, shown, 14);
    Theme::set_label_if_changed(hero_status, address.empty() ? "Connecting..." : address.c_str());
  }
  Theme::paint(hero, address.empty() ? Theme::col(Theme::SURFACE) : Theme::theme_primary());
  if (connecting || shown.empty()) {
    lv_obj_add_flag(hero_forget, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(hero_forget, LV_OBJ_FLAG_HIDDEN);
  }

  for (const auto &network : networks) {
    const bool trying = connecting && network.ssid == selected_network;
    if (trying || (!connecting && network.ssid == cur_network)) {
      lv_obj_add_flag(network.row, LV_OBJ_FLAG_HIDDEN);  // it is the card above
      continue;
    }
    lv_obj_clear_flag(network.row, LV_OBJ_FLAG_HIDDEN);
    const bool saved = list_networks.count(network.ssid) != 0;
    if (saved) {
      lv_obj_clear_flag(network.forget, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(network.forget, LV_OBJ_FLAG_HIDDEN);
    }
    const auto failure = failures.find(network.ssid);
    const bool failed = failure != failures.end();
    Theme::set_label_if_changed(network.status, failed ? failure->second.c_str() : saved ? "Saved"
                                              : network.secured ? "" : "No password");
    lv_obj_set_style_text_color(network.status, Theme::col(failed ? Theme::DANGER : Theme::TEXT_DIM), 0);
  }
}

void WifiPanel::handle_wpa_event(const std::string &event) {
  if (event.rfind("<3>CTRL-EVENT-SCAN-RESULTS", 0) == 0) {
    // Keep the table stable for the full visible connection lifecycle. WPA
    // can report CONNECTED (and trigger another scan after a Wi-Fi restart)
    // before DHCP assigns an address, while the row still shows its spinner.
    if (entering_password || connection_in_progress || waiting_for_ip) {
      return;
    }
    LOG_TRACE("got scan result event");
    const auto results = wpa_event.send_command("SCAN_RESULTS");
    if (results.rfind("bssid", 0) != 0) {
      std::lock_guard<std::mutex> lock(lv_lock);
      if (scan_timeout_timer != nullptr) {
        show_scan_error("Could not read Wi-Fi scan results. Please try again.");
      }
      return;
    }
    const bool has_current = find_current_network();

    std::lock_guard<std::mutex> lock(lv_lock);
    if (scan_timeout_timer == nullptr && !networks.empty()) {
      // one of supplicant's own scans: the list stays put under the finger
      refresh();
      return;
    }
    networks.clear();
    lv_obj_clean(list);
    std::istringstream lines(results);
    std::string line;
    while (std::getline(lines, line)) {
      const auto parts = KUtils::split(line, '\t');
      if (line.rfind("bss", 0) == 0 || parts.size() != 5 || is_hidden(parts[4])) {
        continue;
      }
      const int signal = std::atoi(parts[2].c_str());
      const auto known = std::find_if(networks.begin(), networks.end(),
                                      [&](const Network &n) { return n.ssid == parts[4]; });
      if (known != networks.end()) {
        known->signal = std::max(known->signal, signal);  // another access point of it
        continue;
      }
      const bool secured = std::any_of(std::begin(SECURITY), std::end(SECURITY), [&](const char *kind) {
        return parts[3].find(kind) != std::string::npos;
      });
      networks.push_back({parts[4], signal, secured, nullptr, nullptr, nullptr});
    }
    std::stable_sort(networks.begin(), networks.end(), [this](const Network &a, const Network &b) {
      const bool a_saved = list_networks.count(a.ssid) != 0;
      const bool b_saved = list_networks.count(b.ssid) != 0;
      return a_saved != b_saved ? a_saved : a.signal > b.signal;
    });
    for (size_t i = 0; i < networks.size(); i++) {
      add_row(i);
    }
    if (networks.empty()) {
      auto *none = lv_label_create(list);
      lv_label_set_text(none, "No networks found");
      lv_obj_add_style(none, &Theme::styles().dim_label, 0);
    }
    refresh();
    if (has_current) {
      start_ip_poll();
    }
    Theme::refresh_scroll(list);
    stop_scan();
    lv_obj_add_flag(scan_error_box, LV_OBJ_FLAG_HIDDEN);
  } else if (event.rfind("<3>CTRL-EVENT-SCAN-FAILED", 0) == 0) {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (scan_timeout_timer != nullptr) {
      show_scan_error("Wi-Fi scan failed. Please try again.");
    }
  } else if (event.rfind("<3>CTRL-EVENT-CONNECTED", 0) == 0) {
    const bool has_current = find_current_network();
    const bool joined = has_current && cur_network == selected_network;
    if (joined && !pending_network_id.empty()) {
      // entered anew for a saved network: the one with the old password goes
      std::string &saved = list_networks[selected_network];
      if (saved != pending_network_id) {
        wpa_event.send_command(fmt::format("REMOVE_NETWORK {}", saved));
        saved = pending_network_id;
      }
      // Persist the newly authenticated network before restart_wifi() tears
      // down supplicant and DHCP state.
      wpa_event.send_command("SAVE_CONFIG");
      pending_network_id.clear();
    }
    {
      std::lock_guard<std::mutex> lock(lv_lock);
      end_attempt();
      failures.erase(cur_network);
      if (joined && entering_password) {
        hide_password_dialog();
      }
      refresh();
    }
    if (joined && restart_wifi_after_connect) {
      restart_wifi();
    }
    std::lock_guard<std::mutex> lock(lv_lock);
    start_ip_poll();
  } else if (event.find("CTRL-EVENT-SSID-TEMP-DISABLED") != std::string::npos &&
             event.find("WRONG_KEY") != std::string::npos) {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (credential_connecting) {
      show_connection_error("Incorrect password. Please try again.");
    } else if (connection_in_progress) {
      fail_attempt(WRONG_PASSWORD);
    }
  } else if (event.find("CTRL-EVENT-ASSOC-REJECT") != std::string::npos) {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (credential_connecting) {
      show_connection_error("The access point rejected the connection. Try again.");
    } else if (connection_in_progress) {
      fail_attempt("Connection rejected");
    }
  } else if (event.find("CTRL-EVENT-NETWORK-NOT-FOUND") != std::string::npos) {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (credential_connecting) {
      show_connection_error("Network not found. Check that it is still available.");
    } else if (connection_in_progress) {
      fail_attempt("Not found");
    }
  } else if (event.rfind("<3>CTRL-EVENT-DISCONNECTED", 0) == 0) {
    find_current_network();
    std::lock_guard<std::mutex> lock(lv_lock);
    stop_ip_poll();
    refresh();
  }
}

// Until the connection has an address, look for it twice a second.
void WifiPanel::start_ip_poll() {
  refresh();
  if (cur_network.empty() || !wifi_address().empty()) {
    stop_ip_poll();
    return;
  }
  waiting_for_ip = true;
  if (ip_poll_timer == nullptr) {
    ip_poll_timer = lv_timer_create(&WifiPanel::_handle_ip_poll_timer, 500, this);
  }
}

void WifiPanel::stop_ip_poll() {
  waiting_for_ip = false;
  if (ip_poll_timer != nullptr) {
    lv_timer_del(ip_poll_timer);
    ip_poll_timer = nullptr;
  }
}

void WifiPanel::update_ethernet_status() {
  std::string ip;
  bool has_ethernet = false;
  for (const auto &iface : KUtils::get_interfaces()) {
    if (!iface.empty() && iface[0] == 'e') {
      has_ethernet = true;
      const auto candidate = KUtils::interface_ip(iface);
      if (candidate != "0.0.0.0") {
        ip = candidate;
        break;
      }
    }
  }
  if (!has_ethernet) {
    lv_obj_add_flag(ethernet, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  Theme::set_label_if_changed(ethernet_address, ip.empty() ? I18n::tr("Not connected") : ip.c_str());
  lv_obj_clear_flag(ethernet, LV_OBJ_FLAG_HIDDEN);
}

void WifiPanel::handle_kb_input(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_VALUE_CHANGED) {
    update_password_submit_state();
  } else if (code == LV_EVENT_READY) {
    submit_password();
  } else if (code == LV_EVENT_CANCEL && !credential_connecting) {
    cancel_password_dialog();
  }
}

void WifiPanel::update_password_submit_state() {
  const char *password = lv_textarea_get_text(password_input);
  const size_t password_length = password == nullptr ? 0 : std::strlen(password);
  if (entering_name) {
    set_submit_enabled(password_length > 0);
    return;
  }
  // An empty field means the user is dismissing the dialog. Once they begin
  // entering a password, require a valid WPA passphrase before allowing submit.
  set_submit_enabled(password_length == 0 || password_length >= 8);
}

void WifiPanel::set_submit_enabled(bool enabled) {
  const char **map = lv_btnmatrix_get_map(kb);
  uint16_t btn_id = 0;
  for (uint16_t map_id = 0; map[map_id][0] != '\0'; ++map_id) {
    if (std::strcmp(map[map_id], "\n") == 0) {
      continue;
    }

    if (std::strcmp(map[map_id], LV_SYMBOL_OK) == 0) {
      if (enabled) {
        lv_btnmatrix_clear_btn_ctrl(kb, btn_id, LV_BTNMATRIX_CTRL_DISABLED);
      } else {
        lv_btnmatrix_set_btn_ctrl(kb, btn_id, LV_BTNMATRIX_CTRL_DISABLED);
      }
      break;
    }
    ++btn_id;
  }
}

void WifiPanel::handle_password_visibility(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
    return;
  }

  const bool was_masked = lv_textarea_get_password_mode(password_input);
  lv_textarea_set_password_mode(password_input, !was_masked);
  Theme::set_btn_label(password_visibility_btn,
                       was_masked ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN);
}

void WifiPanel::cancel_password_dialog() {
  end_attempt();
  if (!pending_network_id.empty()) {
    discard_pending_network();
    wpa_event.send_command("ENABLE_NETWORK all");  // back to the one before
  }
  restart_wifi_after_connect = false;
  restart_wifi_from_network.clear();
  hide_password_dialog();
  find_current_network();
  start_ip_poll();
}

bool WifiPanel::connect(const char *password) {
  if (pending_network_id.empty()) {
    pending_network_id = wpa_event.send_command("ADD_NETWORK");
    const auto end = pending_network_id.find_last_not_of("\r\n \t");
    pending_network_id = end == std::string::npos
        ? std::string()
        : pending_network_id.substr(0, end + 1);
    if (pending_network_id.find_first_not_of("0123456789") != std::string::npos) {
      pending_network_id.clear();
    }
  }
  LOG_TRACE("pending network {}", pending_network_id);
  if (!pending_network_id.empty()) {
    const auto command_ok = [this](const std::string &command) {
      return wpa_event.send_command(command).rfind("OK", 0) == 0;
    };
    // Hex preserves the SSID's exact bytes; quoted strings do not decode WPA's
    // escapes and fmt's debug quoting would double literal backslashes.
    return command_ok(fmt::format("SET_NETWORK {} ssid {}", pending_network_id, ssid_hex(selected_network))) &&
           (typed_network != selected_network ||
            command_ok(fmt::format("SET_NETWORK {} scan_ssid 1", pending_network_id))) &&
           command_ok(password == nullptr
                          ? fmt::format("SET_NETWORK {} key_mgmt NONE", pending_network_id)
                          : fmt::format("SET_NETWORK {} psk {:?}", pending_network_id, password)) &&
           command_ok(fmt::format("ENABLE_NETWORK {}", pending_network_id)) &&
           command_ok(fmt::format("SELECT_NETWORK {}", pending_network_id));
  } else {
    restart_wifi_after_connect = false;
    restart_wifi_from_network.clear();
    return false;
  }
}

void WifiPanel::add_network() {
  selected_network.clear();
  show_password_dialog();
  entering_password = false;
  entering_name = true;
  lv_label_set_text(credential_title, "Add a network");
  lv_label_set_text(credential_status, "Enter the network name");
  lv_textarea_set_password_mode(password_input, false);
  lv_textarea_set_placeholder_text(password_input, "Network name");
  lv_textarea_set_max_length(password_input, 32);  // as long as a name can be
  lv_obj_add_flag(password_visibility_btn, LV_OBJ_FLAG_HIDDEN);
  update_password_submit_state();
}

void WifiPanel::submit_name(const std::string &name) {
  const std::string ssid = ssid_encode(name);
  hide_password_dialog();
  typed_network = ssid;
  choose(ssid);
}

void WifiPanel::show_password_dialog() {
  entering_password = true;
  entering_name = false;
  lv_textarea_set_placeholder_text(password_input, "Password");
  lv_textarea_set_max_length(password_input, 0);
  lv_obj_clear_flag(password_visibility_btn, LV_OBJ_FLAG_HIDDEN);
  credential_connecting = false;
  lv_label_set_text(credential_title, fmt::format(I18n::tr("Connect to {}"), ssid_label(selected_network)).c_str());
  lv_label_set_text(credential_status, typed_network == selected_network && !typed_network.empty()
                                           ? "Enter the password, or leave it empty if there is none"
                                           : "Enter the network password");
  lv_obj_set_style_text_color(credential_status, Theme::col(Theme::TEXT_DIM), 0);
  lv_textarea_set_text(password_input, "");
  lv_textarea_set_password_mode(password_input, true);
  Theme::set_btn_label(password_visibility_btn, LV_SYMBOL_EYE_OPEN);
  lv_obj_clear_state(password_input, LV_STATE_DISABLED);
  lv_obj_clear_state(kb, LV_STATE_DISABLED);
  update_password_submit_state();
  lv_obj_clear_flag(credential_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(credential_overlay);
}

void WifiPanel::hide_password_dialog() {
  entering_password = false;
  entering_name = false;
  credential_connecting = false;
  lv_textarea_set_text(password_input, "");
  lv_obj_add_flag(credential_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_background(credential_overlay);
}

void WifiPanel::submit_password() {
  if (credential_connecting) {
    return;
  }
  const char *password = lv_textarea_get_text(password_input);
  const size_t password_length = password == nullptr ? 0 : std::strlen(password);
  if (entering_name) {
    if (password_length > 0) {
      submit_name(password);
    }
    return;
  }
  if (password_length == 0) {
    if (selected_network != typed_network) {
      cancel_password_dialog();
      return;
    }
    hide_password_dialog();
    start_attempt();
    if (!connect(nullptr)) {
      fail_attempt("Could not connect");
    }
    return;
  }
  if (password_length < 8) {
    lv_label_set_text(credential_status, "Password must be at least 8 characters");
    lv_obj_set_style_text_color(credential_status, Theme::col(Theme::DANGER), 0);
    return;
  }

  credential_connecting = true;
  lv_label_set_text(credential_status, "Connecting...");
  lv_obj_set_style_text_color(credential_status, Theme::col(Theme::TEXT_DIM), 0);
  lv_obj_add_state(password_input, LV_STATE_DISABLED);
  lv_obj_add_state(kb, LV_STATE_DISABLED);

  start_attempt();
  if (!connect(password)) {
    show_connection_error("Could not start the connection. Try again.");
  }
}

void WifiPanel::show_connection_error(const char *message) {
  credential_connecting = false;
  end_attempt();
  refresh();
  lv_label_set_text(credential_status, message);
  lv_obj_set_style_text_color(credential_status, Theme::col(Theme::DANGER), 0);
  // what was typed stays: one letter to correct, or only OK to try again
  lv_obj_clear_state(password_input, LV_STATE_DISABLED);
  lv_obj_clear_state(kb, LV_STATE_DISABLED);
}

void WifiPanel::handle_connection_timeout() {
  connection_timeout_timer = nullptr;
  if (credential_connecting) {
    show_connection_error("Connection timed out. Check the password and try again.");
  } else if (connection_in_progress) {
    fail_attempt("Could not connect");
  }
}

void WifiPanel::discard_pending_network() {
  if (!pending_network_id.empty()) {
    wpa_event.send_command(fmt::format("REMOVE_NETWORK {}", pending_network_id));
    pending_network_id.clear();
  }
}

void WifiPanel::restart_wifi() {
  const std::string previous_network = std::move(restart_wifi_from_network);
  restart_wifi_after_connect = false;
  restart_wifi_from_network.clear();

  const auto cmd = Config::get_instance()->get<std::string>("/commands/restart_wifi_cmd");
  if (cmd.empty()) {
    LOG_DEBUG("WiFi restart command is not configured");
    return;
  }

  if (previous_network.empty()) {
    LOG_INFO("Restarting WiFi after connecting to {}", ssid_label(selected_network));
  } else {
    LOG_INFO("Restarting WiFi after switching from {} to {}", ssid_label(previous_network), ssid_label(selected_network));
  }
  try {
    const int ret = sp::call(cmd);
    if (ret != 0) {
      LOG_ERROR("WiFi restart command '{}' exited with status {}", cmd, ret);
    }
  } catch (const std::exception &e) {
    LOG_ERROR("Failed to execute WiFi restart command '{}': {}", cmd, e.what());
  }
  wpa_event.reconnect();
}

bool WifiPanel::find_current_network() {
  const std::string nets = wpa_event.send_command("LIST_NETWORKS");
  LOG_TRACE("nets = {}", nets);

  std::istringstream f(nets);
  std::string line;
  std::string next_current_network;
  std::map<std::string, std::string> next_list_networks;
  bool response_header_found = false;
  bool found = false;
  while (std::getline(f, line)) {
    auto wifi_parts = KUtils::split(line, '\t');
    if (line.rfind("network id", 0) == 0) {
      response_header_found = true;
      continue;
    }
    if (wifi_parts.size() == 4 && line.find("[CURRENT]") != std::string::npos) {
      next_current_network = wifi_parts[1];
      next_list_networks.insert({wifi_parts[1], wifi_parts[0]});
      found = true;
    }
    if (wifi_parts.size() > 1) {
      next_list_networks.insert({wifi_parts[1], wifi_parts[0]});
    }
  }

  if (!response_header_found) {
    LOG_DEBUG("LIST_NETWORKS unavailable; retaining the last known network list");
    return !cur_network.empty();
  }

  current_known = true;
  cur_network = std::move(next_current_network);
  list_networks = std::move(next_list_networks);
  return found;
}
