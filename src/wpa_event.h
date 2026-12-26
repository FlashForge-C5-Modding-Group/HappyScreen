#ifndef __WPA_EVENT_H__
#define __WPA_EVENT_H__

#include "hv/hloop.h"
#include "hv/EventLoop.h"
#include "hv/EventLoopThread.h"

#include <map>
#include <functional>
#include <memory>
#include <mutex>

class NetworkManager;

class WpaEvent : private hv::EventLoopThread {
 public:
  WpaEvent();
  ~WpaEvent();

  void start();
  void stop();
  void reconnect();
  void scan();

  void register_callback(const std::string &name, std::function<void(const std::string&)>);
  void init_wpa();
  void handle_wpa_events(void *data, int len);
  std::string send_command(const std::string &cmd);

  static void _handle_wpa_events(hio_t *io, void *data, int readbyte) {
    WpaEvent* wpa_event = (WpaEvent*)hio_context(io);
    wpa_event->handle_wpa_events(data, readbyte);
  }

 private:
  std::string find_wpa_socket() const;
  bool use_network_manager(const std::string &wpa_socket);
  void close_connections();
  void schedule_reconnect();

  struct wpa_ctrl *conn;
  struct wpa_ctrl *mon_conn;
  hio_t *mon_io;
  std::mutex conn_mutex;
  bool reconnect_scheduled = false;
  int attempts = 0;
  std::shared_ptr<NetworkManager> network_manager;
  std::map<std::string, std::function<void(const std::string&)>> callbacks;
};

#endif // __WPA_EVENT_H__
