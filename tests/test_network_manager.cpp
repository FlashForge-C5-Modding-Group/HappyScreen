#include "network_manager.h"
#include "hv/EventLoopThread.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// A scripted nmcli: profiles are files named after their uuid with the state
// and the name in them, `up` holds what the next connection answers.
static const char *NMCLI = R"SH(#!/bin/sh
cd "$NMCLI_DIR"
echo "$LC_ALL|$*" >> log
echo "Warning: nmcli and NetworkManager versions don't match." >&2
case "$*" in
  *"RUNNING general") cat running ;;
  *"device wifi list"*) [ -e no_scan ] && { echo "Error: No Wi-Fi device found." >&2; exit 10; }
    case "$*" in *yes) [ -e slow_scan ] && sleep 30 ;; esac
    cat scan ;;
  *"UUID,TYPE,STATE connection show"*)
    echo "11111111-0000-0000-0000-000000000000:802-3-ethernet:activated"
    for f in *.profile; do
      [ -e "$f" ] || continue
      state=$(head -1 "$f")
      case "$*" in *--active) [ -n "$state" ] || continue ;; esac
      echo "${f%.profile}:802-11-wireless:$state"
    done ;;
  *"connection.uuid,802-11-wireless.ssid"*)
    shift 6
    for uuid in "$@"; do echo "$uuid"; tail -n +2 "$uuid.profile"; echo; done | sed '$d' | sed '/^$/d' ;;
  "connection add"*)
    [ -e no_add ] && { echo "Error: bad" >&2; exit 2; }
    n=$(($(cat count) + 1)); echo $n > count
    uuid=2222222$n-0000-0000-0000-000000000000
    printf '\n%s\n' "${10}" > $uuid.profile
    shift 8; printf '%s\n' "$@" > added
    echo "Connection 'name (odd) ' ($uuid) successfully added." ;;
  "connection delete uuid "*) rm "$4.profile" || exit 10 ;;
  *"connection up uuid "*)
    answer=$(cat up)
    case "$answer" in slow) sleep 30 ;; esac
    name=$(tail -n +2 "$6.profile")
    for f in *.profile; do
      other=$(tail -n +2 "$f"); printf '\n%s\n' "$other" > "$f"
    done
    echo ok > up
    [ "$answer" = ok ] || { echo "Error: Connection activation failed: $answer" >&2; exit 4; }
    printf 'activated\n%s\n' "$name" > "$6.profile" ;;
  *) exit 2 ;;
esac
)SH";

static std::string dir;

static void put(const std::string &name, const std::string &text) {
  std::ofstream(dir + "/" + name) << text;
}

static std::string get(const std::string &name) {
  std::ifstream file(dir + "/" + name);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

static bool contains(const std::string &text, const std::string &part) {
  return text.find(part) != std::string::npos;
}

struct Events {
  std::mutex lock;
  std::condition_variable changed;
  std::vector<std::string> list;

  void add(const std::string &event) {
    std::lock_guard<std::mutex> guard(lock);
    list.push_back(event);
    changed.notify_all();
  }
  std::string next(int ms = 5000) {
    std::unique_lock<std::mutex> guard(lock);
    if (!changed.wait_for(guard, std::chrono::milliseconds(ms), [this]() { return !list.empty(); })) {
      return "";
    }
    const std::string event = list.front();
    list.erase(list.begin());
    return event;
  }
};

int main() {
  char path[] = "/tmp/nmcli-test-XXXXXX";
  dir = mkdtemp(path);
  put("nmcli", NMCLI);
  chmod((dir + "/nmcli").c_str(), 0755);
  const std::string search = std::getenv("PATH");
  setenv("NMCLI_DIR", dir.c_str(), 1);
  setenv("LC_ALL", "de_DE.UTF-8", 1);

  setenv("PATH", "/nonexistent", 1);
  assert(!NetworkManager::running());
  setenv("PATH", (dir + ":" + search).c_str(), 1);
  put("running", "not running\n");
  assert(!NetworkManager::running());
  put("running", "running\n");
  assert(NetworkManager::running());

  put("count", "0");
  put("up", "ok");
  const std::string home = "aaaaaaaa-0000-0000-0000-000000000000";
  put(home + ".profile", "activated\nHome: Net\n");
  put("scan", "486F6D653A204E6574:90:WPA2\n"      // Home: Net
              "4F6C64:40:WPA1 WPA2\n"              // Old
              "4E6577:62:WPA3\n"                   // New
              "4D6978:62:WPA2 WPA3\n"              // Mix
              "4F70656E:10:\n"                     // Open
              "456E63:20:OWE\n"                    // Enc
              ":55:WPA2\n"
              "436166C3A9225C:70:WPA2\n");         // Café"\ in UTF-8

  hv::EventLoopThread thread;
  thread.start(true);
  {
    Events events;
    NetworkManager wifi(thread.loop(), [&events](const std::string &event) { events.add(event); });
    const auto expect = [&events](const char *part) {
      const std::string event = events.next();
      if (!contains(event, part)) {
        std::cerr << "expected " << part << ", got '" << event << "'\n";
        std::abort();
      }
    };
    const auto add = [&wifi](const char *hex, const char *key, const char *value) {
      std::string id = wifi.command("ADD_NETWORK");
      id.pop_back();
      assert(wifi.command("SET_NETWORK " + id + " ssid " + hex) == "OK\n");
      if (key != nullptr) {
        assert(wifi.command("SET_NETWORK " + id + " " + key + " " + value) == "OK\n");
      }
      return id;
    };

    // scanning
    assert(wifi.command("SCAN_RESULTS").empty());
    assert(wifi.command("SCAN") == "OK\n");
    expect("SCAN-RESULTS");
    const std::string scan = wifi.command("SCAN_RESULTS");
    assert(contains(scan, "any\t0\t-55\t[WPA2]\tHome: Net\n"));
    assert(contains(scan, "any\t0\t-95\t\tOpen\n"));
    assert(contains(scan, "any\t0\t-90\t\tEnc\n"));  // has no password
    assert(contains(scan, "\tCaf\\xc3\\xa9\\\"\\\\\n"));
    put("no_scan", "");
    wifi.command("SCAN");
    expect("SCAN-FAILED");
    unlink((dir + "/no_scan").c_str());

    // NetworkManager can take longer than the page waits
    put("slow_scan", "");
    wifi.command("SCAN");
    assert(contains(events.next(12000), "SCAN-RESULTS"));

    // the saved networks, with ids that stay
    const std::string saved = wifi.command("LIST_NETWORKS");
    assert(contains(saved, "0\tHome: Net\tany\t[CURRENT]\n"));
    assert(!contains(saved, "ethernet") && wifi.command("LIST_NETWORKS") == saved);

    // a wrong password, then the network from before again
    std::string id = add("4F6C64", "psk", "\"a \\\"b\\\\c d\"");
    put("up", "Secrets were required, but not provided.");
    assert(wifi.command("SELECT_NETWORK " + id) == "OK\n");
    expect("WRONG_KEY");
    assert(get("added") == "ssid\nOld\n802-11-wireless-security.key-mgmt\nwpa-psk\n"
                           "802-11-wireless-security.psk\na \"b\\c d\n");
    assert(!contains(wifi.command("LIST_NETWORKS"), "CURRENT"));

    // another password replaces the first try
    wifi.command("SET_NETWORK " + id + " psk \"second one\"");
    put("up", "Secrets were required, but not provided.");
    wifi.command("SELECT_NETWORK " + id);
    expect("WRONG_KEY");
    assert(contains(get("added"), "second one"));
    assert(access((dir + "/22222221-0000-0000-0000-000000000000.profile").c_str(), F_OK) != 0);
    assert(access((dir + "/22222222-0000-0000-0000-000000000000.profile").c_str(), F_OK) == 0);
    assert(wifi.command("REMOVE_NETWORK " + id) == "OK\n");
    assert(wifi.command("ENABLE_NETWORK all") == "OK\n");
    expect("EVENT-CONNECTED");
    assert(wifi.command("LIST_NETWORKS") == saved);

    // nothing to go back to when it never left
    wifi.command("ENABLE_NETWORK all");
    assert(events.next(600).empty());

    // the other answers
    put("up", "The Wi-Fi network could not be found");
    id = add("4F6C64", "psk", "\"password\"");
    wifi.command("SET_NETWORK " + id + " scan_ssid 1");
    wifi.command("SELECT_NETWORK " + id);
    expect("NETWORK-NOT-FOUND");
    assert(contains(get("added"), "802-11-wireless.hidden\nyes\n"));
    put("up", "802.1X supplicant took too long to authenticate");
    wifi.command("SELECT_NETWORK " + id);
    expect("ASSOC-REJECT");
    wifi.command("REMOVE_NETWORK " + id);

    // cancelled while it is still trying: no answer from that one
    put("up", "slow");
    id = add("4F6C64", "psk", "\"password\"");
    wifi.command("SELECT_NETWORK " + id);
    usleep(500000);
    assert(wifi.command("REMOVE_NETWORK " + id) == "OK\n");
    put("up", "ok");
    assert(events.next(600).empty());

    // how each network is protected
    id = add("4E6577", "psk", "\"password\"");
    wifi.command("SELECT_NETWORK " + id);
    expect("EVENT-CONNECTED");
    assert(contains(get("added"), "key-mgmt\nsae\n"));
    assert(contains(wifi.command("LIST_NETWORKS"), id + "\tNew\tany\t[CURRENT]\n"));
    id = add("4D6978", "psk", "\"password\"");
    wifi.command("SELECT_NETWORK " + id);
    expect("EVENT-CONNECTED");
    assert(contains(get("added"), "key-mgmt\nwpa-psk\n"));
    id = add("456E63", "key_mgmt", "NONE");
    wifi.command("SELECT_NETWORK " + id);
    expect("EVENT-CONNECTED");
    assert(contains(get("added"), "key-mgmt\nowe\n"));
    id = add("4F70656E", "key_mgmt", "NONE");
    wifi.command("SELECT_NETWORK " + id);
    expect("EVENT-CONNECTED");
    assert(get("added") == "ssid\nOpen\n");

    // a saved one needs no new profile
    put("added", "");
    wifi.command("SELECT_NETWORK 0");
    expect("EVENT-CONNECTED");
    assert(get("added").empty() && contains(wifi.command("LIST_NETWORKS"), "0\tHome: Net\tany\t[CURRENT]\n"));

    // refused
    put("no_add", "");
    id = add("4F6C64", "psk", "\"password\"");
    assert(wifi.command("SELECT_NETWORK " + id) == "FAIL\n");
    assert(wifi.command("SELECT_NETWORK 99") == "FAIL\n");
    assert(wifi.command("REMOVE_NETWORK 99") == "FAIL\n");
    assert(wifi.command("SAVE_CONFIG") == "OK\n");

    const std::string log = get("log");
    assert(contains(log, "C.UTF-8|") && !contains(log, "de_DE"));
    thread.stop(true);
  }
  assert(std::system(("rm -r " + dir).c_str()) == 0);
  std::cout << "NetworkManager tests passed\n";
  return 0;
}
