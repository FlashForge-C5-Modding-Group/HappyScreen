#include "network_manager.h"
#include "logger.h"
#include "ssid.h"
#include "utils.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <spawn.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

// nmcli, running on its own
class NetworkManager::Process {
 public:
  explicit Process(std::vector<std::string> args) {
    args.insert(args.begin(), "nmcli");
    std::vector<char *> argv;
    for (auto &arg : args) {
      argv.push_back(&arg[0]);
    }
    argv.push_back(nullptr);

    // English, because connection errors are recognised by their text
    std::string locale = "LC_ALL=C.UTF-8", language = "LANGUAGE=";
    std::vector<char *> env;
    for (char **entry = environ; *entry != nullptr; ++entry) {
      if (std::strncmp(*entry, "LC_ALL=", 7) != 0 && std::strncmp(*entry, "LANGUAGE=", 9) != 0) {
        env.push_back(*entry);
      }
    }
    env.push_back(&locale[0]);
    env.push_back(&language[0]);
    env.push_back(nullptr);

    int out_pipe[2], error_pipe[2];
    if (pipe2(out_pipe, O_CLOEXEC | O_NONBLOCK) != 0) {
      return;
    }
    if (pipe2(error_pipe, O_CLOEXEC | O_NONBLOCK) != 0) {
      close(out_pipe[0]);
      close(out_pipe[1]);
      return;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, error_pipe[1], STDERR_FILENO);
    if (posix_spawnp(&pid, "nmcli", &actions, nullptr, argv.data(), env.data()) != 0) {
      pid = -1;
    }
    posix_spawn_file_actions_destroy(&actions);
    close(out_pipe[1]);
    close(error_pipe[1]);
    fds[0] = out_pipe[0];
    fds[1] = error_pipe[0];
  }

  ~Process() {
    if (pid > 0) {
      ::kill(pid, SIGKILL);
      waitpid(pid, nullptr, 0);
    }
    for (int fd : fds) {
      if (fd >= 0) {
        close(fd);
      }
    }
  }

  Process(const Process &) = delete;
  Process &operator=(const Process &) = delete;

  bool finished() {
    if (pid <= 0) {
      return true;
    }
    drain();
    int state;
    const pid_t done = waitpid(pid, &state, WNOHANG);
    if (done == 0 || (done < 0 && errno == EINTR)) {
      return false;
    }
    drain();
    pid = -1;
    status = done > 0 && WIFEXITED(state) ? WEXITSTATUS(state) : -1;
    return true;
  }

  bool wait(int seconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!finished()) {
      if (std::chrono::steady_clock::now() > end) {
        return false;
      }
      pollfd ready[] = {{fds[0], POLLIN, 0}, {fds[1], POLLIN, 0}};
      // both pipes hang up as it exits, so this is a short wait at the end
      if (::poll(ready, 2, 100) > 0 && !((ready[0].revents | ready[1].revents) & POLLIN)) {
        usleep(1000);
      }
    }
    return true;
  }

  bool ok() const { return status == 0; }

  std::string out;
  std::string error;

 private:
  void drain() {
    char buffer[4096];
    std::string *texts[] = {&out, &error};
    for (int i = 0; i < 2; ++i) {
      ssize_t size;
      while ((size = read(fds[i], buffer, sizeof(buffer))) > 0) {
        texts[i]->append(buffer, size);
      }
    }
  }

  pid_t pid = -1;
  int fds[2] = {-1, -1};
  int status = -1;
};

namespace {

constexpr int QUICK = 10;  // seconds a question may take
constexpr int TICK_MS = 200;
constexpr int SCAN_MS = 10000;  // the page waits 15 s, as long as nmcli itself may

std::string from_hex(const std::string &hex) {
  std::string text;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    text += static_cast<char>(std::strtol(hex.substr(i, 2).c_str(), nullptr, 16));
  }
  return text;
}

std::string unquote(const std::string &quoted) {
  if (quoted.size() < 2 || quoted.front() != '"') {
    return quoted;
  }
  std::string text;
  for (size_t i = 1; i + 1 < quoted.size(); ++i) {
    if (quoted[i] == '\\' && i + 2 < quoted.size()) {
      ++i;
    }
    text += quoted[i];
  }
  return text;
}

bool has(const std::string &text, const char *part) {
  return text.find(part) != std::string::npos;
}

struct Profile {
  std::string uuid;
  std::string state;
};

}  // namespace

NetworkManager::NetworkManager(hv::EventLoopPtr loop, Emit emit)
  : loop(std::move(loop)), emit(std::move(emit)) {
  this->loop->setInterval(2000, [this](hv::TimerID) { check_link(); });
}

NetworkManager::~NetworkManager() = default;

bool NetworkManager::running() {
  Process nmcli({"-t", "-f", "RUNNING", "general"});
  return nmcli.wait(QUICK) && nmcli.ok() && nmcli.out.compare(0, 7, "running") == 0;
}

std::string NetworkManager::command(const std::string &cmd) {
  const size_t space = cmd.find(' ');
  const std::string name = cmd.substr(0, space);
  const std::string args = space == std::string::npos ? "" : cmd.substr(space + 1);

  if (name == "SCAN") {
    loop->queueInLoop([this]() { scan(); });
    return "OK\n";
  }
  if (name == "SCAN_RESULTS") {
    std::lock_guard<std::mutex> guard(lock);
    return results;
  }
  if (name == "LIST_NETWORKS") {
    return list();
  }
  if (name == "ADD_NETWORK") {
    std::lock_guard<std::mutex> guard(lock);
    networks[next_id];
    return std::to_string(next_id++) + "\n";
  }
  if (name == "SET_NETWORK") {
    return set(args);
  }
  if (name == "SELECT_NETWORK") {
    return select(std::atoi(args.c_str()));
  }
  if (name == "REMOVE_NETWORK") {
    return remove(std::atoi(args.c_str()));
  }
  if (name == "ENABLE_NETWORK") {
    if (args == "all") {
      loop->queueInLoop([this]() { restore(); });
    }
    return "OK\n";
  }
  // NetworkManager saves by itself
  return name == "SAVE_CONFIG" ? "OK\n" : "FAIL\n";
}

std::string NetworkManager::active_uuid() {
  Process nmcli({"-e", "no", "-g", "UUID,TYPE,STATE", "connection", "show", "--active"});
  if (nmcli.wait(QUICK) && nmcli.ok()) {
    for (const auto &line : KUtils::split(nmcli.out, '\n')) {
      const auto parts = KUtils::split(line, ':');
      if (parts.size() == 3 && parts[1] == "802-11-wireless" && parts[2] == "activated") {
        return parts[0];
      }
    }
  }
  return "";
}

std::string NetworkManager::list() {
  Process nmcli({"-e", "no", "-g", "UUID,TYPE,STATE", "connection", "show"});
  if (!nmcli.wait(QUICK) || !nmcli.ok()) {
    LOG_DEBUG("nmcli could not list the networks: {}", nmcli.error);
    return "";
  }
  std::vector<Profile> profiles;
  for (const auto &line : KUtils::split(nmcli.out, '\n')) {
    const auto parts = KUtils::split(line, ':');
    if (parts.size() >= 2 && parts[1] == "802-11-wireless") {
      profiles.push_back({parts[0], parts.size() > 2 ? parts[2] : ""});
    }
  }
  std::string reply = "network id / ssid / bssid / flags\n";
  if (profiles.empty()) {
    return reply;
  }

  std::vector<std::string> args = {"-e", "no", "-g", "connection.uuid,802-11-wireless.ssid", "connection", "show"};
  for (const auto &profile : profiles) {
    args.push_back(profile.uuid);
  }
  Process details(args);
  // one that was deleted just now fails the call, the others are still there
  if (!details.wait(QUICK) || (!details.ok() && details.out.empty())) {
    LOG_DEBUG("nmcli could not show the networks: {}", details.error);
    return "";
  }
  std::map<std::string, std::string> names;
  std::string uuid;
  for (const auto &line : KUtils::split(details.out, '\n')) {
    if (uuid.empty()) {
      uuid = line;
    } else {
      names[uuid] = line;
      uuid.clear();
    }
  }

  // the network in use first, a name can have more than one profile
  std::stable_partition(profiles.begin(), profiles.end(),
                        [](const Profile &profile) { return profile.state == "activated"; });
  std::lock_guard<std::mutex> guard(lock);
  for (const auto &profile : profiles) {
    const auto name = names.find(profile.uuid);
    if (name == names.end()) {
      continue;
    }
    auto known = std::find_if(networks.begin(), networks.end(),
                              [&profile](const auto &entry) { return entry.second.uuid == profile.uuid; });
    if (known == networks.end()) {
      known = networks.emplace(next_id++, Network{}).first;
      known->second.uuid = profile.uuid;
    }
    reply += std::to_string(known->first) + "\t" + ssid_encode(name->second) + "\tany\t" +
             (profile.state == "activated" ? "[CURRENT]" : "") + "\n";
  }
  return reply;
}

std::string NetworkManager::set(const std::string &args) {
  const size_t first = args.find(' ');
  const size_t second = first == std::string::npos ? first : args.find(' ', first + 1);
  if (second == std::string::npos) {
    return "FAIL\n";
  }
  const std::string key = args.substr(first + 1, second - first - 1);
  const std::string value = args.substr(second + 1);

  std::lock_guard<std::mutex> guard(lock);
  const auto network = networks.find(std::atoi(args.c_str()));
  if (network == networks.end()) {
    return "FAIL\n";
  }
  if (key == "ssid") {
    network->second.ssid = from_hex(value);
  } else if (key == "scan_ssid") {
    network->second.hidden = value == "1";
  } else if (key == "psk") {
    network->second.psk = unquote(value);
  } else if (key == "key_mgmt") {
    network->second.psk.clear();  // NONE is the only one used
  } else {
    return "FAIL\n";
  }
  return "OK\n";
}

std::string NetworkManager::select(int id) {
  Network network;
  std::string protection;
  {
    std::lock_guard<std::mutex> guard(lock);
    const auto found = networks.find(id);
    if (found == networks.end()) {
      return "FAIL\n";
    }
    network = found->second;
    const auto scanned = security.find(network.ssid);
    if (scanned != security.end()) {
      protection = scanned->second;
    }
  }

  // before a new profile exists, NetworkManager may pick that one by itself
  const std::string active = active_uuid();

  if (!network.ssid.empty()) {
    if (!network.uuid.empty()) {
      // a second try with another password
      Process({"connection", "delete", "uuid", network.uuid}).wait(QUICK);
    }
    std::vector<std::string> args = {"connection", "add", "type", "wifi", "ifname", "*",
                                     "con-name", ssid_encode(network.ssid), "ssid", network.ssid};
    if (network.hidden) {
      args.insert(args.end(), {"802-11-wireless.hidden", "yes"});
    }
    if (!network.psk.empty()) {
      const bool only_wpa3 = has(protection, "WPA3") && !has(protection, "WPA2") && !has(protection, "WPA1");
      args.insert(args.end(), {"802-11-wireless-security.key-mgmt", only_wpa3 ? "sae" : "wpa-psk",
                               "802-11-wireless-security.psk", network.psk});
    } else if (has(protection, "OWE") && !has(protection, "OWE-TM")) {
      args.insert(args.end(), {"802-11-wireless-security.key-mgmt", "owe"});
    }
    Process added(args);
    // Connection 'name' (uuid) successfully added.
    const bool done = added.wait(QUICK) && added.ok();
    const size_t end = added.out.rfind(") ");
    const size_t start = added.out.rfind(" (", end);
    if (!done || end == std::string::npos || start == std::string::npos) {
      LOG_ERROR("nmcli could not add the network: {}", added.error);
      return "FAIL\n";
    }
    network.uuid = added.out.substr(start + 2, end - start - 2);
    std::lock_guard<std::mutex> guard(lock);
    networks[id].uuid = network.uuid;
    networks[id].psk.clear();
  }

  {
    std::lock_guard<std::mutex> guard(lock);
    if (!active.empty() && active != network.uuid) {
      previous = active;
    }
  }
  loop->queueInLoop([this, uuid = network.uuid]() { connect(uuid, false); });
  return "OK\n";
}

std::string NetworkManager::remove(int id) {
  std::string uuid;
  {
    std::lock_guard<std::mutex> guard(lock);
    const auto network = networks.find(id);
    if (network == networks.end()) {
      return "FAIL\n";
    }
    uuid = network->second.uuid;
  }
  if (!uuid.empty()) {
    loop->queueInLoop([this, uuid]() {
      if (connecting_uuid == uuid) {
        connecting.reset();
        connecting_uuid.clear();
      }
    });
    Process deleted({"connection", "delete", "uuid", uuid});
    if (!deleted.wait(QUICK) || !deleted.ok()) {
      LOG_ERROR("nmcli could not delete the network: {}", deleted.error);
      return "FAIL\n";
    }
  }
  std::lock_guard<std::mutex> guard(lock);
  networks.erase(id);
  if (previous == uuid) {
    previous.clear();
  }
  return "OK\n";
}

void NetworkManager::scan(bool fresh) {
  if (!scanning) {
    scan_ticks = SCAN_MS / TICK_MS;
    scanning = std::make_unique<Process>(std::vector<std::string>{
        "-e", "no", "-t", "-f", "SSID-HEX,SIGNAL,SECURITY", "device", "wifi", "list", "--rescan", fresh ? "yes" : "no"});
    watch();
  }
}

void NetworkManager::scanned() {
  const auto process = std::move(scanning);
  if (!process->ok()) {
    LOG_ERROR("nmcli could not scan: {}", process->error);
    emit("<3>CTRL-EVENT-SCAN-FAILED");
    return;
  }
  std::string table = "bssid / frequency / signal level / flags / ssid\n";
  std::map<std::string, std::string> found;
  for (const auto &line : KUtils::split(process->out, '\n')) {
    const auto parts = KUtils::split(line, ':');
    if (parts.size() < 2) {
      continue;
    }
    const std::string ssid = from_hex(parts[0]);
    std::string flags = parts.size() > 2 && parts[2] != "--" ? parts[2] : "";
    found[ssid] = flags;
    if (has(flags, "OWE")) {
      flags.clear();  // encrypted, but without a password
    }
    table += "any\t0\t" + std::to_string(std::atoi(parts[1].c_str()) / 2 - 100) + "\t" +
             (flags.empty() ? "" : "[" + flags + "]") + "\t" + ssid_encode(ssid) + "\n";
  }
  {
    std::lock_guard<std::mutex> guard(lock);
    results = table;
    security = found;
  }
  emit("<3>CTRL-EVENT-SCAN-RESULTS");
}

void NetworkManager::connect(const std::string &uuid, bool restoring) {
  connecting = std::make_unique<Process>(
      std::vector<std::string>{"--wait", "60", "connection", "up", "uuid", uuid});
  connecting_uuid = uuid;
  this->restoring = restoring;
  watch();
}

void NetworkManager::connected() {
  const auto process = std::move(connecting);
  connecting_uuid.clear();
  link = -1;
  if (process->ok()) {
    emit("<3>CTRL-EVENT-CONNECTED");
    return;
  }
  LOG_ERROR("nmcli could not connect: {}", process->error);
  if (restoring) {
    emit("<3>CTRL-EVENT-DISCONNECTED");
  } else if (has(process->error, "Secrets were required")) {
    emit("<3>CTRL-EVENT-SSID-TEMP-DISABLED reason=WRONG_KEY");
  } else if (has(process->error, "could not be found")) {
    emit("<3>CTRL-EVENT-NETWORK-NOT-FOUND");
  } else if (has(process->error, "802.1X") || has(process->error, "association")) {
    emit("<3>CTRL-EVENT-ASSOC-REJECT");
  }
  // anything else is not the network's answer, the page stops waiting by itself
}

void NetworkManager::restore() {
  std::string uuid;
  {
    std::lock_guard<std::mutex> guard(lock);
    uuid = previous;
  }
  if (!uuid.empty() && uuid != connecting_uuid && active_uuid() != uuid) {
    connect(uuid, true);
  }
}

void NetworkManager::watch() {
  if (watching) {
    return;
  }
  watching = true;
  loop->setInterval(TICK_MS, [this](hv::TimerID timer) {
    if (scanning && scanning->finished()) {
      scanned();
    } else if (scanning && --scan_ticks == 0) {
      scanning.reset();
      scan(false);
    }
    if (connecting && connecting->finished()) {
      connected();
    }
    if (!scanning && !connecting) {
      watching = false;
      loop->killTimer(timer);
    }
  });
}

// a connection that comes or goes by itself
void NetworkManager::check_link() {
  if (connecting) {
    return;
  }
  std::string state;
  std::ifstream("/sys/class/net/" + KUtils::get_wifi_interface() + "/operstate") >> state;
  const int now = state == "up";
  if (link >= 0 && now != link) {
    emit(now ? "<3>CTRL-EVENT-CONNECTED" : "<3>CTRL-EVENT-DISCONNECTED");
  }
  link = now;
}
