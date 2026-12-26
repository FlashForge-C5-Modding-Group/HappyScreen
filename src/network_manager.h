#ifndef __NETWORK_MANAGER_H__
#define __NETWORK_MANAGER_H__

#include "hv/EventLoop.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Wi-Fi on a board that runs NetworkManager. It answers the few wpa_supplicant
// commands the Wi-Fi page uses and sends the same events, through nmcli.
class NetworkManager {
 public:
  using Emit = std::function<void(const std::string &)>;

  NetworkManager(hv::EventLoopPtr loop, Emit emit);
  ~NetworkManager();

  static bool running();

  std::string command(const std::string &cmd);

 private:
  class Process;
  struct Network {
    std::string uuid;  // empty until NetworkManager knows it
    std::string ssid;
    std::string psk;
    bool hidden = false;
  };

  static std::string active_uuid();
  std::string list();
  std::string set(const std::string &args);
  std::string select(int id);
  std::string remove(int id);

  // on the event loop only
  void scan(bool fresh = true);
  void scanned();
  void connect(const std::string &uuid, bool restoring);
  void connected();
  void restore();
  void watch();
  void check_link();

  hv::EventLoopPtr loop;
  Emit emit;

  std::mutex lock;
  std::map<int, Network> networks;
  int next_id = 0;
  std::string results;
  std::map<std::string, std::string> security;  // by name, from the last scan
  std::string previous;  // to go back to when a connection fails

  std::unique_ptr<Process> scanning;
  int scan_ticks = 0;  // left before the known networks have to do
  std::unique_ptr<Process> connecting;
  std::string connecting_uuid;
  bool restoring = false;
  bool watching = false;
  int link = -1;
};

#endif // __NETWORK_MANAGER_H__
