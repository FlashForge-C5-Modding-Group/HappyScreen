// Plugins as they really run: in processes of their own, good and bad ones.
#include "test_display.h"

#include "config.h"
#include "home_pages.h"
#include "message_log.h"
#include "plugins.h"
#include "state.h"
#include "test_settings.h"
#include "theme.h"
#include "websocket_client.h"

#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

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
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params, NotifyConsumer *) {
  return send_jsonrpc(method, params);
}
int KWebSocketClient::send_jsonrpc(const std::string &method, const json &params) {
  return send_jsonrpc(method, params, std::function<void(json &)>{});
}
int KWebSocketClient::send_jsonrpc(const std::string &method) { return send_jsonrpc(method, json::object()); }
int KWebSocketClient::gcode_script(const std::string &code) { return send_jsonrpc("printer.gcode.script", {{"script", code}}); }
int KWebSocketClient::gcode_script(const std::string &code, std::function<void(json &)> cb) {
  return send_jsonrpc("printer.gcode.script", {{"script", code}}, std::move(cb));
}
void KWebSocketClient::set_gcode_sent_callback(std::function<void(const std::string &)>) {}
void KWebSocketClient::register_notify_update(NotifyConsumer *) {}
void KWebSocketClient::unregister_notify_update(NotifyConsumer *) {}
void KWebSocketClient::register_method_callback(std::string, std::string, std::function<void(json &)>) {}

static std::mutex lock;
static std::string folder;
static std::vector<std::string> on_home;
static std::unique_ptr<Plugins> plugins;

static size_t threads() {
  size_t count = 0;
  DIR *dir = opendir("/proc/self/task");
  while (const dirent *entry = readdir(dir)) {
    count += entry->d_name[0] != '.';
  }
  closedir(dir);
  return count;
}

static void write(const std::string &id, const std::string &source, const json &about = {{"name", "Test"}},
                  const std::string &file = "main.lua") {
  const std::string at = folder + "/" + id;
  mkdir(folder.c_str(), 0755);
  mkdir(at.c_str(), 0755);
  std::ofstream(at + "/" + file) << source;
  chmod((at + "/" + file).c_str(), 0755);
  std::ofstream(at + "/plugin.json") << about.dump();
}
static void erase(const std::string &id) {
  const std::string command = "rm -rf '" + folder + "/" + id + "'";
  assert(std::system(command.c_str()) == 0);
}

// With the lock, as the screen's thread has it
static bool until(const std::function<bool()> &true_now, int ms = 5000) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (true) {
    {
      std::lock_guard<std::mutex> guard(lock);
      lv_timer_handler();
      if (true_now()) {
        return true;
      }
    }
    if (std::chrono::steady_clock::now() > end) {
      return false;
    }
    usleep(2000);
  }
}
static void tend() {
  std::lock_guard<std::mutex> guard(lock);
  plugins->tend();
}
static Plugins::Info info(const std::string &id) {
  for (const auto &one : plugins->list()) {
    if (one.id == id) {
      return one;
    }
  }
  return {};
}
static lv_obj_t *find(lv_obj_t *parent, const std::string &text) {
  if (lv_obj_check_type(parent, &lv_label_class) && text == lv_label_get_text(parent)) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
    if (auto *found = find(lv_obj_get_child(parent, static_cast<int32_t>(i)), text)) {
      return found;
    }
  }
  return nullptr;
}
static bool shows(const std::string &text) { return find(lv_screen_active(), text) != nullptr; }
static bool said(const std::string &text) {
  for (size_t i = 0; i < MessageLog::size(); i++) {
    if (MessageLog::recent(i).text.find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}
static void tap(const std::string &text) {
  std::lock_guard<std::mutex> guard(lock);
  auto *obj = find(lv_screen_active(), text);
  assert(obj != nullptr);
  while (!lv_obj_is_clickable(obj)) {
    obj = lv_obj_get_parent(obj);
  }
  lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr);
}
static void status(json now) {
  json update = {{"method", "notify_status_update"}, {"params", json::array({now})}};
  State::get_instance()->consume(update);
  std::lock_guard<std::mutex> guard(lock);
  plugins->consume(now);
}

// A plugin's or an app's, by the end of its last argument; 0 when it does not run
static pid_t process_of(const std::string &file) {
  pid_t found = 0;
  DIR *dir = opendir("/proc");
  while (const dirent *entry = readdir(dir)) {
    const pid_t pid = std::atoi(entry->d_name);
    std::ifstream in("/proc/" + std::string(entry->d_name) + "/cmdline");
    std::string last;
    bool ours = false;
    for (std::string part; pid > 0 && std::getline(in, part, '\0');) {
      ours = ours || part.find(folder) != std::string::npos;
      last = part;
    }
    if (ours && last.size() >= file.size() && last.compare(last.size() - file.size(), file.size(), file) == 0) {
      found = pid;
    }
  }
  closedir(dir);
  return found;
}

static lv_obj_t *find_image(lv_obj_t *parent) {
  if (lv_obj_check_type(parent, &lv_image_class) && lv_image_src_get_type(lv_image_get_src(parent)) == LV_IMAGE_SRC_VARIABLE &&
      static_cast<const lv_image_dsc_t *>(lv_image_get_src(parent))->header.cf == LV_COLOR_FORMAT_XRGB8888) {
    return parent;
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
    if (auto *found = find_image(lv_obj_get_child(parent, static_cast<int32_t>(i)))) {
      return found;
    }
  }
  return nullptr;
}
// of an app's picture, in parts of its size; -1 without one
static int64_t pixel(double x, double y) {
  auto *image = find_image(lv_screen_active());
  if (image == nullptr) {
    return -1;
  }
  const auto *shown = static_cast<const lv_draw_buf_t *>(lv_image_get_src(image));
  const auto *row = reinterpret_cast<const uint32_t *>(shown->data + static_cast<uint32_t>(y * shown->header.h) * shown->header.stride);
  return row[static_cast<uint32_t>(x * shown->header.w)] & 0xffffff;
}
static lv_point_t finger;
static bool finger_down = false;

static void test_none(size_t before) {
  assert(!Plugins::any(folder));
  tend();
  assert(threads() == before && plugins->list().empty());
  // one that is off does not start anything either
  write("off", "ui.tile {title = 'Off'}");
  assert(Config::get_instance()->set_ui("plugins_off", "off,"));
  tend();
  assert(Plugins::any(folder) && plugins->list().size() == 1 && !info("off").enabled && threads() == before);
  erase("off");
  Config::get_instance()->set_ui("plugins_off", "");
  tend();
  assert(plugins->list().empty());
  std::puts("nothing runs without plugins");
}

static void test_good() {
  write("good", R"(
    local taps = storage.get("taps", 0)
    local page = ui.page {title = "Good page", on_open = function() print("opened") end}
    local text = page:text "first text"
    page:button {text = "Press me", on_tap = function()
      taps = taps + 1
      storage.set("taps", taps)
      text:set("text", "taps " .. taps)
      printer.gcode("G28 X", function(result, err) text:set("text", err or "homed " .. tostring(result)) end)
    end}
    page:graph {span = 10, series = {{"heater_bed", "temperature", name = "Bed"}}}
    page:list {items = {"one", "two"}}
    page:switch {text = "A switch", value = true}
    page:slider {text = "A slider", min = 0, max = 10, value = 5}
    ui.tile {id = "a", title = "Good tile", page = page,
             bind = {value = {"heater_bed", "temperature", "%.1f°"}, progress = {"heater_bed", "temperature", of = "target"}}}
    printer.watch("heater_bed", {"target"}, function(s) page:set("title", "target " .. tostring(s.target)) end, 0.1)
    after(0.1, function() ui.tile {id = "b", title = "stored " .. taps} end)
    assert(require("other").answer == 42)
  )", {{"name", "Good"}, {"version", "1.2"}, {"description", "A test"}});
  std::ofstream(folder + "/good/other.lua") << "return {answer = 42}";
  status({{"heater_bed", {{"temperature", 21.26}, {"target", 0}}}, {"print_stats", {{"state", "standby"}}}});
  tend();
  assert(until([] { return shows("Good tile") && shows("stored 0"); }));
  assert(on_home.size() == 2 && on_home[0] == "plugin.good.a" && info("good").runs && info("good").has_page);
  status({{"heater_bed", {{"temperature", 60.04}, {"target", 60}}}});
  assert(shows("60.0°"));  // by the screen alone
  assert(until([] { return shows("target 60"); }));
  tap("Good tile");
  tap("Press me");
  assert(until([] { return shows("taps 1") && !requests.empty(); }));
  assert(requests.front().params["script"] == "G28 X");
  json ok = {{"result", "ok"}};
  requests.front().callback(ok);
  requests.clear();
  assert(until([] { return shows("homed ok"); }));

  // another version of it: it starts again, and has what it kept
  std::ofstream(folder + "/good/other.lua") << "return {answer = 42, new = true}";
  tend();
  assert(until([] { return shows("stored 1"); }));
  {
    std::lock_guard<std::mutex> guard(lock);
    plugins->enable("good", false);
  }
  assert(until([] { return !shows("Good tile") && on_home.empty() && !info("good").runs; }));
  assert(!said("Good:"));
  erase("good");
  std::puts("tiles, pages, values, taps, answers, storage, timers and modules passed");
}

// Whatever they do, the screen goes on, and says which it was.
static void test_bad() {
  Plugins::patience = 0.1;
  write("loop", "ui.tile {title = 'Loop'} after(0.05, function() while true do end end) after(0.4, function() ui.tile {id='x', title = 'went on'} end)",
        {{"name", "Loop"}});
  write("caught", "ui.tile {title = 'C'} after(0.05, function() while true do pcall(function() while true do end end) end end)",
        {{"name", "Caught"}});
  write("start", "while true do end", {{"name", "Start"}});
  write("hog", "local t = {} while true do t[#t + 1] = {('x'):rep(1000) .. #t} end", {{"name", "Hog"}});
  write("syntax", "local local", {{"name", "Syntax"}});
  write("escape", R"(
    local gone = {"io", "debug", "package", "ffi", "jit", "load", "loadstring", "loadfile", "dofile", "newproxy", "collectgarbage"}
    for _, name in ipairs(gone) do assert(_G[name] == nil, name) end
    assert(not os.execute and not os.exit and not os.remove and not string.dump)
    assert(not pcall(require, "../good/main") and not pcall(require, "/etc/passwd"))
    assert(not pcall(require, "bytecode"))
    ui.tile {title = "Contained"}
  )", {{"name", "Escape"}});
  std::ofstream(folder + "/escape/bytecode.lua") << "\x1bLJ\x02\x02";
  write("wrong", R"(
    local page = ui.page {title = "P"}
    page:text {size = {}, colour = 5, text = {1, 2}}
    page:image {file = "../../etc/passwd"}
    page:slider {min = "a", max = {}, value = "b"}
    page:graph {series = {{"a", {}, name = {}}}, height = "x"}
    ui.tile {id = "BAD ID", title = 1}
    ui.tile {title = "Still here", value = 0/0, icon = 7, cols = "x"}
    ui.tile {title = "Still here", value = 1}
  )", {{"name", "Wrong"}});
  write("crash", "", {{"name", "Crash"}});
  write("silent", "every(0.05, function() end) printer.watch('toolhead', 'x', function() end)", {{"name", "Silent"}});
  write("newer", "", {{"name", "Newer"}, {"api", 99}});
  write("missing", "", {{"name", "Missing"}, {"main", "not.lua"}});
  tend();
  assert(until([] { return said("Loop: main.lua:1: took too long"); }));
  assert(until([] { return shows("went on"); }));
  assert(until([] { return said("Caught: "); }));
  assert(until([] { return info("start").problem.find("took too long") != std::string::npos; }));
  assert(until([] { return info("hog").problem.find("not enough memory") != std::string::npos; }));
  assert(until([] { return info("syntax").problem.rfind("main.lua:1:", 0) == 0; }));
  assert(until([] { return shows("Contained"); }));
  assert(until([] { return said("Wrong: "); }) && info("wrong").runs);
  // it is started again twice, then stays off
  assert(until([] {
    if (const pid_t pid = process_of("crash/main.lua")) {
      kill(pid, SIGSEGV);
    }
    return info("crash").problem.find("crashed") != std::string::npos;
  }, 15000));
  int x = 0;
  assert(until([&x] {
    if (const pid_t pid = process_of("silent/main.lua")) {
      kill(pid, SIGSTOP);
    }
    json now = {{"toolhead", {{"x", ++x}}}};
    json update = {{"method", "notify_status_update"}, {"params", json::array({now})}};
    State::get_instance()->consume(update);
    plugins->consume(now);
    return info("silent").problem.find("stopped answering") != std::string::npos;
  }, 15000));
  assert(info("newer").problem.find("newer") != std::string::npos && info("missing").problem.find("not.lua") != std::string::npos);
  Plugins::patience = 1;
  for (const char *id : {"loop", "caught", "start", "hog", "syntax", "escape", "wrong", "crash", "silent", "newer", "missing"}) {
    erase(id);
  }
  tend();
  assert(until([] { return plugins->list().empty() && on_home.empty(); }));
  std::puts("endless loops, memory, crashes, silence and escapes are contained");
}

static void test_apps(size_t before) {
  // messages, arguments, and that it ends by itself
  write("talk", R"(
    local helper
    helper = app {run = "helper.py", args = {"--by", 3},
      on_message = function(_, value) ui.tile {title = "answer " .. value.answer} if value.answer == 12 then helper:send("bye") end end,
      on_exit = function(_, why) ui.tile {id = "end", title = "ended " .. tostring(why)} end}
    helper:send {n = 4}  -- before it runs
    after(0.5, function() helper:send {n = 4, text = "a \"quote\"\n"} end)
  )", {{"name", "Talk"}});
  std::ofstream(folder + "/talk/helper.py") << R"(import sys, happyapp
app = happyapp.connect()
assert app.width == 0 and app.pixels is None and sys.argv[1] == "--by"
open(app.data + "/kept", "w").write("x")
for event in app:
    if event["e"] == "message":
        if event["value"] == "bye":
            break
        assert event["value"]["text"] == 'a "quote"\n'
        app.send({"answer": event["value"]["n"] * int(sys.argv[2])})
)";
  tend();
  assert(until([] { return shows("answer 12") && shows("ended nil"); }, 15000));
  assert(said("Talk: helper.py does not run") && access((folder + "/.data/talk/kept").c_str(), F_OK) == 0);
  erase("talk");

  // a picture, half the size of the screen's, and touches
  write("draw", R"(
    local page = ui.page {title = "Draw"}
    local picture = page:app {run = "draw.py", width = 40, height = 20, fps = 60, on_message = function(_, v) ui.tile {id = "t" .. v, title = "touch " .. v} end}
    ui.tile {title = "Open draw", page = page}
  )", {{"name", "Draw"}});
  std::ofstream(folder + "/draw/draw.py") << R"(import happyapp
app = happyapp.connect()
app.rect(-5, -5, 100, 100, 0x102030)
app.rect(20, 10, 20, 10, 0xff8800)
for event in app:
    if event["e"] == "draw":
        app.show()
    elif event["e"] == "touch" and not event["down"]:
        app.rect(0, 0, 10, 10, 0x00ff00)
        app.show((0, 0, 10, 10))
        app.send("%d-%d" % (event["x"], event["y"]))
)";
  tend();
  assert(until([] { return shows("Open draw"); }));
  assert(process_of("draw.py") == 0);  // only with its page
  tap("Open draw");
  assert(until([] { return pixel(0.1, 0.1) == 0x102030 && pixel(0.51, 0.51) == 0xff8800 && pixel(0.99, 0.99) == 0xff8800 &&
                           pixel(0.49, 0.99) == 0x102030; }, 15000));
  {
    std::lock_guard<std::mutex> guard(lock);
    lv_area_t at;
    lv_obj_get_coords(lv_obj_get_parent(find_image(lv_screen_active())), &at);
    finger = {static_cast<int32_t>(at.x1 + lv_area_get_width(&at) * 3 / 4 + 5), static_cast<int32_t>(at.y1 + lv_area_get_height(&at) / 4 + 5)};
    finger_down = true;
  }
  assert(!until([] { return pixel(0.1, 0.1) == 0x00ff00; }, 300));
  finger_down = false;
  assert(until([] { return pixel(0.1, 0.1) == 0x00ff00 && pixel(0.3, 0.1) == 0x102030 && shows("touch 30-5"); }));
  {
    std::lock_guard<std::mutex> guard(lock);
    lv_obj_send_event(lv_obj_get_parent(find(lv_screen_active(), "Draw")), LV_EVENT_CLICKED, nullptr);
  }
  assert(until([] { return process_of("draw.py") == 0 && find_image(lv_screen_active()) == nullptr; }));
  assert(!said("Draw: "));
  erase("draw");

  // a native one, with the header
  assert(std::system(("cp -r examples/plugins/plasma " + folder + "/ && cc -std=c99 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror -I adapters -o " +
                      folder + "/plasma/plasma-x64 examples/plugins/plasma/plasma.c").c_str()) == 0);
  tend();
  assert(until([] { return shows("Plasma"); }));
  tap("Plasma");
  assert(until([] { return pixel(0.5, 0.5) > 0; }));
  const int64_t first = pixel(0.5, 0.5);
  assert(until([first] { return pixel(0.5, 0.5) != first; }));  // it goes on
  assert(until([] { return info("plasma").processor >= 0 && shows("Pictures a second"); }));
  erase("plasma");
  tend();
  assert(until([] { return on_home.empty() && plugins->list().empty() && process_of("plasma-x64") == 0; }));
  assert(until([before] { return threads() == before; }));
  std::puts("messages, pictures and touches of Python and native apps passed");
}

static void test_bad_apps() {
  Plugins::patience = 0.1;
  const auto bad = [](const std::string &id, const std::string &source, const std::string &file = "run.py", const std::string &more = "") {
    write(id, "local page, count = ui.page {title = 'x'}, 0 app {run = '" + file + "', " + more +
              " on_message = function(_, v) count = count + 1 if v == 'all of it' then page:text('got ' .. count) end end, "
              "on_exit = function(_, why) page:text('" + id + ": ' .. tostring(why)) end}", {{"name", id}});
    std::ofstream(folder + "/" + id + "/" + file) << source;
  };
  bad("crash", "import os\nos.kill(os.getpid(), 11)\n");
  bad("raises", "import happyapp\nhappyapp.connect()\nraise SystemExit(3)\n");
  bad("noise", "import os, time\nos.write(3, b'hello there\\n')\ntime.sleep(100)\n");
  bad("busy", "while True: pass\n");
  bad("hog", "import time\nx = []\nwhile True:\n  x.append(bytearray(b'x' * 1000000))\n  time.sleep(0.001)\n", "run.py", "memory = 40,");
  bad("flood", "import happyapp\napp = happyapp.connect()\nfor i in range(5000): app.send('flood %d' % i)\napp.send('all of it')\nfor event in app: pass\n");
  write("deaf", R"(
    local deaf = app {run = "run.py"}
    for k = 1, 6 do after(0.5 + k / 10, function() for i = 1, 5 do deaf:send(("x"):rep(50000)) end end) end
  )", {{"name", "Deaf"}});
  std::ofstream(folder + "/deaf/run.py") << "import time\ntime.sleep(100)\n";
  write("loud", "app {run = 'run.py', args = {('x'):rep(1200000)}}", {{"name", "Loud"}});
  std::ofstream(folder + "/loud/run.py") << "";
  write("lost", "app {run = '../deaf/run.py'} app {run = 'nothing.py'} app {run = 5} app {} ui.tile {title = 'Went on'}", {{"name", "Lost"}});
  write("no-x", "app {run = 'tool'}", {{"name", "NoX"}});
  std::ofstream(folder + "/no-x/tool") << "x";
  // makes its picture smaller, says that far too much of it has changed, far too often
  write("cheat", R"(
    local page = ui.page {title = "Cheat"}
    page:app {run = "run.py", width = 64, height = 64, on_message = function(_, v) ui.tile {id = "answer", title = "cheat " .. v} end}
    ui.tile {title = "Open cheat", page = page}
  )", {{"name", "Cheat"}});
  std::ofstream(folder + "/cheat/run.py") << R"(import os, happyapp
app = happyapp.connect()
try:
    os.ftruncate(happyapp.PICTURE_FD, 0)
    app.send("cut it")
except OSError:
    app.send("could not")
for i in range(3000):
    app.show([(-1e300, -5, 1e300, 1e9), (0, 0, 0, 0), (50, 50, -90, 5), (1, 2), "x"][i % 5])
app.rect(0, 0, 64, 64, 0x123456)
app.show()
for event in app: pass
)";
  tend();
  assert(until([] { return shows("crash: It crashed (Segmentation fault)"); }, 15000));
  assert(until([] { return shows("raises: It ended with an error (3)"); }, 15000));
  assert(until([] { return shows("noise: What it says makes no sense"); }, 15000));
  assert(until([] { return shows("busy: It uses too much of the processor"); }, 15000));
  assert(until([] { return shows("hog: It uses too much memory") || shows("hog: It ended with an error (1)"); }, 20000));
  assert(until([] { return shows("got 5001"); }, 15000));
  assert(until([] { return said("Deaf: run.py does not read"); }, 15000));
  assert(until([] { return info("loud").problem == "It said too much at once"; }, 15000));
  assert(said("Lost: there is no ../deaf/run.py") && said("Lost: there is no nothing.py") && said("Lost: an app needs run") && shows("Went on"));
  assert(said("NoX: tool is not executable"));
  tap("Open cheat");
  assert(until([] { return shows("cheat could not") && pixel(0.5, 0.5) == 0x123456; }, 15000));
  Plugins::patience = 1;
  for (const char *id : {"crash", "raises", "noise", "busy", "hog", "flood", "deaf", "loud", "lost", "no-x", "cheat"}) {
    erase(id);
  }
  tend();
  assert(until([] { return plugins->list().empty() && on_home.empty() && process_of("run.py") == 0; }));
  std::puts("bad apps are contained");
}

static void test_stage() {
  write("stage", R"(
    local page = ui.page {title = "Stage"}
    local hits, edges = 0, 0
    local text = page:text "none"
    local function count() text:set("text", hits .. " hits " .. edges .. " edges") end
    local stage = page:stage {width = 100, height = 60, hits = {{"ball", "wall", "bounce"}},
      on_hit = function(_, a, b) assert(a.name == "ball" and b.name == "wall" and a.x <= 70) hits = hits + 1 count() end,
      on_edge = function(_, a, side) assert(side == "left" and a.x == 0) edges = edges + 1 count() end}
    stage:rect {x = 80, y = 0, w = 10, h = 60, group = "wall"}.name = "wall"
    stage:rect {x = 60, y = 20, w = 10, h = 10, vx = 200, group = "ball", edge = "bounce"}.name = "ball"
    ui.tile {title = "Stage tile", page = page}
  )", {{"name", "Stage"}});
  tend();
  assert(until([] { return shows("Stage tile"); }));
  usleep(300 * 1000);
  assert(until([] { return shows("none"); }) && !shows("1 hits 0 edges"));  // nothing moves on a closed page
  tap("Stage tile");
  assert(until([] { return shows("3 hits 2 edges"); }, 10000));
  assert(!said("Stage: "));
  erase("stage");
  tend();
  assert(until([] { return on_home.empty(); }));
  std::puts("a stage's moves, hits and edges passed");
}

static void test_examples() {
  for (const char *id : {"chamber", "bricks", "paint"}) {
    assert(symlink((std::string(getcwd(nullptr, 0)) + "/examples/plugins/" + id).c_str(), (folder + "/" + id).c_str()) == 0);
  }
  tend();
  assert(until([] { return shows("Chamber") && shows("Bricks") && shows("Paint"); }));
  status({{"heater_generic chamber_heater", {{"temperature", 41.7}, {"target", 60}, {"power", 0.5}}}});
  assert(shows("42°") && shows("50%"));
  tap("Bricks");
  assert(until([] { return info("bricks").runs; }));
  usleep(200 * 1000);
  tap("Paint");
  assert(until([] { return pixel(0.5, 0.5) == 0x10151e; }, 15000));
  assert(!said("Chamber: ") && !said("Bricks: ") && !said("Paint: "));
  for (const char *id : {"chamber", "bricks", "paint"}) {
    unlink((folder + "/" + id).c_str());
  }
  tend();
  assert(until([] { return on_home.empty(); }));
  std::puts("the examples run");
}

// The place of a tile waits for it.
static void test_home() {
  auto *screen = lv_obj_create(lv_screen_active());
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  auto *home = new HomePages(screen);
  auto *a = lv_obj_create(home->shelf()), *b = lv_obj_create(home->shelf());
  home->create({{"a", "A", a, 1, 1, nullptr}}, "a@0,0 plugin.x.tile@2,1");
  assert(home->has("a") && !home->has("plugin.x.tile"));
  home->add({"plugin.x.tile", "X", b, 1, 1, nullptr});
  assert(home->has("plugin.x.tile") && lv_obj_get_style_grid_cell_column_pos(b, LV_PART_MAIN) == 2 &&
         lv_obj_get_style_grid_cell_row_pos(b, LV_PART_MAIN) == 1);
  home->remove("plugin.x.tile");
  assert(!home->has("plugin.x.tile") && lv_obj_get_parent(b) == home->shelf());
  delete home;
  lv_obj_delete(screen);
  std::puts("a plugin's tile finds its place");
}

int main() {
  assert(load_shipped_config());
  lv_init();
  static std::vector<uint8_t> pixels(800 * 480 * 4);
  auto *display = create_test_display(800, 480, [](lv_display_t *d, const lv_area_t *, uint8_t *) { lv_display_flush_ready(d); });
  lv_display_set_theme(display, lv_theme_default_init(display, Theme::cfg_col("primary_colour"), Theme::cfg_col("secondary_colour"),
                                                       true, Theme::scale_font(12)));
  auto *touch = lv_indev_create();
  lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(touch, [](lv_indev_t *, lv_indev_data_t *data) {
    data->point = finger;
    data->state = finger_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  });
  test_home();
  KWebSocketClient ws(nullptr);
  new State(lock);
  auto *shelf = lv_obj_create(lv_screen_active());
  folder = "/tmp/happyplugins-test-" + std::to_string(getpid());
  const size_t before = threads();
  plugins = std::make_unique<Plugins>(ws, lock, PluginHome{shelf,
      [](const HomeWidget &w) { on_home.push_back(w.id); },
      [](const std::string &id) { on_home.erase(std::remove(on_home.begin(), on_home.end(), id), on_home.end()); }}, folder);
  test_none(before);
  const std::string program = folder + "/.data/happyplugins";
  assert(access(program.c_str(), F_OK) != 0);  // only for a plugin that runs
  mkdir((folder + "/.data").c_str(), 0755);
  std::ofstream(program) << "of an older version";
  test_good();
  test_bad();
  test_apps(before);
  test_bad_apps();
  test_stage();
  test_examples();
  assert(until([before] { return threads() == before; }));  // and it is all gone again
  plugins.reset();
  assert(std::system(("rm -rf " + folder).c_str()) == 0);
  std::puts("plugin tests passed");
}
