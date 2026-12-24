#ifndef __WIFI_PANEL_H__
#define __WIFI_PANEL_H__

#include "wpa_event.h"
#include "lvgl/lvgl.h"
#include <mutex>

#include <map>
#include <string>
#include <vector>

struct WifiPanelOptions {
  lv_obj_t *parent = nullptr;
#ifdef GUPPY_BOOTSTRAP
  const char *footer_text = nullptr;
#endif
  bool flush = false;
};

class WifiPanel {
 public:
  WifiPanel(std::mutex &l, const WifiPanelOptions &options = {});
  
  ~WifiPanel();

  void foreground();
  // a network in the list was tapped, or its bin
  void choose(const std::string &ssid);
  void ask_forget(const std::string &ssid);
  // one that is not in the list, or hides its name: asks for that first
  void add_network();
  void submit_name(const std::string &name);
  void remove_network(uint32_t btn_idx);
  void handle_wpa_event(const std::string &events);
  void handle_kb_input(lv_event_t *e);
  void handle_password_visibility(lv_event_t *e);
  void cancel_password_dialog();
  // sets up and selects a new network; no password is an open one
  bool connect(const char *password);
  bool find_current_network();
  void start_ip_poll();
  void stop_ip_poll();
  void update_ethernet_status();
  void handle_connection_timeout();
  void handle_scan_timeout();
  void restart_wifi();
  void update_password_submit_state();
  void set_submit_enabled(bool enabled);
  void start_network();
  void show_password_dialog();
  void hide_password_dialog();
  void submit_password();
  void show_connection_error(const char *message);
  void discard_pending_network();

  static void _handle_kb_input(lv_event_t *e) {
    WifiPanel *panel = (WifiPanel*)e->user_data;
    panel->handle_kb_input(e);
  };

  static void _handle_password_visibility(lv_event_t *e) {
    WifiPanel *panel = (WifiPanel*)e->user_data;
    panel->handle_password_visibility(e);
  };

  static void _remove_network(lv_obj_t *, uint32_t btn_idx, void *user_data) {
    static_cast<WifiPanel *>(user_data)->remove_network(btn_idx);
  };

  static void _handle_ip_poll_timer(lv_timer_t *timer) {
    WifiPanel *panel = static_cast<WifiPanel *>(timer->user_data);
    panel->start_ip_poll();
  }

  static void _handle_connection_timeout(lv_timer_t *timer) {
    WifiPanel *panel = static_cast<WifiPanel *>(timer->user_data);
    panel->handle_connection_timeout();
  }

  static void _handle_scan_timeout(lv_timer_t *timer) {
    static_cast<WifiPanel *>(timer->user_data)->handle_scan_timeout();
  }

  static void _handle_ethernet_poll_timer(lv_timer_t *timer) {
    auto *panel = static_cast<WifiPanel *>(timer->user_data);
    if (lv_obj_is_visible(panel->cont)) {
      panel->update_ethernet_status();
    }
  }

  static void _handle_network_start_timer(lv_timer_t *timer) {
    WifiPanel *panel = static_cast<WifiPanel *>(timer->user_data);
    panel->network_start_timer = nullptr;
    panel->start_network();
  }

 private:
  void stop_scan();
  void show_scan_error(const char *message);
  void add_row(size_t index);
  // the connection card and what each network says of itself
  void refresh();
  void start_attempt();
  void end_attempt();
  void fail_attempt(const char *message);

  struct Network {
    std::string ssid;  // as WPA escapes it; labels are display text, not identity
    int signal;
    bool secured;
    lv_obj_t *row;
    lv_obj_t *status;
    lv_obj_t *forget;
  };

  std::mutex &lv_lock;
  WpaEvent wpa_event;
  lv_timer_t *scan_timeout_timer = nullptr;
  lv_timer_t *ethernet_poll_timer = nullptr;
  lv_timer_t *ip_poll_timer = nullptr;
  lv_timer_t *connection_timeout_timer = nullptr;
  lv_timer_t *network_start_timer = nullptr;
  bool owns_cont;
  lv_obj_t *cont;
  lv_obj_t *spinner;
  lv_obj_t *hero;
  lv_obj_t *hero_name;
  lv_obj_t *hero_status;
  lv_obj_t *hero_forget;
  lv_obj_t *ethernet;
  lv_obj_t *ethernet_address;
  lv_obj_t *scan_error_box;
  lv_obj_t *scan_error_label;
  lv_obj_t *list;
  lv_obj_t *credential_overlay;
  lv_obj_t *credential_box;
  lv_obj_t *credential_title;
  lv_obj_t *credential_status;
  lv_obj_t *password_row;
  lv_obj_t *password_input;
  lv_obj_t *password_visibility_btn;
#ifdef GUPPY_BOOTSTRAP
  lv_obj_t *footer_label;
#endif
  lv_obj_t *kb;
  std::string selected_network;
  std::string cur_network;
  std::map<std::string, std::string> list_networks;
  std::vector<Network> networks;  // in the order of the list
  std::map<std::string, std::string> failures;
  std::string forgetting;
  bool current_known = false;  // supplicant has answered at least once
  bool entering_password = false;
  bool entering_name = false;    // the same sheet, a step before the password
  std::string typed_network;     // looked for by its name, as it may hide it
  bool credential_connecting = false;
  bool connection_in_progress = false;
  bool restart_wifi_after_connect = false;
  bool waiting_for_ip = false;
  bool network_started = false;
  std::string pending_network_id;
  std::string restart_wifi_from_network;

};

#endif // __WIFI_PANEL_H__
