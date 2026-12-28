// happyplugins: runs one plugin's Lua, in a process of its own, for the screen that
// started it. They talk a line of json at a time. See docs/plugins.md.
#define JSON_NO_IO  // no C++ streams here: they are half a megabyte
#include "../plugin_process.h"
#include "hv/json.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <map>
#include <poll.h>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef sigev_notify_thread_id
#define sigev_notify_thread_id _sigev_un._tid
#endif

using json = nlohmann::json;

namespace {

constexpr size_t MEMORY = 8 * 1024 * 1024;
constexpr int CALL_MS = 100;    // of the processor, for one event
constexpr int START_MS = 1000;  // and for the main file
constexpr size_t MOST_OPS = 2000;
constexpr double STORE_AFTER = 2;  // s: a value that changes a lot is not written each time

const char API[] =
#include "plugin_api.inc"
;

std::string folder;
std::string name;
std::string store_path;
json ops = json::array();
json store;
double store_due = 0;  // 0 when it is written
int dispatch = LUA_NOREF;
bool printing = false;

struct Timer {
  double due;
  double again;  // s, 0 for once
};
std::map<int, Timer> timers;

// to the screen's log
void log(const char *level, const std::string &text) {
  const time_t now = time(nullptr);
  tm at = {};
  localtime_r(&now, &at);
  char date[24];
  strftime(date, sizeof(date), "%F %T", &at);
  std::printf("%s [%s] %s\n", date, level, text.c_str());
  std::fflush(stdout);
}

// false when it is not there
bool read_file(const std::string &path, std::string *text) {
  std::FILE *file = std::fopen(path.c_str(), "re");
  if (file == nullptr) {
    return false;
  }
  char part[4096];
  size_t n;
  while ((n = std::fread(part, 1, sizeof(part), file)) > 0) {
    text->append(part, n);
  }
  const bool fine = std::ferror(file) == 0;
  std::fclose(file);
  return fine;
}

double seconds(clockid_t clock) {
  timespec t;
  clock_gettime(clock, &t);
  return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) / 1e9;
}

// --- limits -----------------------------------------------------------------

size_t memory_used = 0;
void *allocate(void *, void *block, size_t was, size_t size) {
  was = block != nullptr ? was : 0;
  if (size == 0) {
    memory_used -= was;
    std::free(block);
    return nullptr;
  }
  if (size > was && memory_used + size - was > MEMORY) {
    return nullptr;
  }
  void *now = std::realloc(block, size);
  if (now != nullptr) {
    memory_used += size - was;
  }
  return now;
}

// A loop that does not end is stopped by a signal, compiled code too: LuaJIT is
// built to look for the hook in it (LUAJIT_ENABLE_CHECKHOOK).
lua_State *volatile running = nullptr;
int guard;  // the kernel's: the C library's own are in librt, one more library for everyone

void too_long(lua_State *L, lua_Debug *) {
  lua_Debug at;
  for (int level = 0; lua_getstack(L, level, &at) != 0; level++) {
    if (lua_getinfo(L, "Sl", &at) != 0 && at.source[0] == '@' && at.currentline > 0) {  // the plugin's, not the api's
      lua_pushfstring(L, "%s:%d: took too long", at.short_src, at.currentline);
      lua_error(L);
    }
  }
  lua_pushliteral(L, "took too long");
  lua_error(L);
}

void on_guard(int) {
  if (lua_State *L = running) {
    lua_sethook(L, too_long, LUA_MASKCOUNT | LUA_MASKLINE | LUA_MASKCALL | LUA_MASKRET, 1);
  }
}

bool create_guard() {
  struct sigaction action = {};
  action.sa_handler = on_guard;
  action.sa_flags = SA_RESTART;
  sigaction(SIGRTMIN + 3, &action, nullptr);
  sigevent event = {};
  event.sigev_notify = SIGEV_THREAD_ID;
  event.sigev_signo = SIGRTMIN + 3;
  event.sigev_notify_thread_id = static_cast<int>(syscall(SYS_gettid));
  return syscall(SYS_timer_create, CLOCK_THREAD_CPUTIME_ID, &event, &guard) == 0;
}

void set_guard(int ms) {
#ifdef SYS_timer_settime32  // what musl calls it where a long has 32 bits
  constexpr long CALL = SYS_timer_settime32;
#else
  constexpr long CALL = SYS_timer_settime;
#endif
  const long at[4] = {0, 0, ms / 1000, ms % 1000 * 1000000L};  // again, and first: s and ns of each
  syscall(CALL, guard, 0, at, nullptr);
}

// What it uses on average stays under a share of one core: after more than that
// it waits, and what comes meanwhile comes together.
void rest(double spent) {
  static double debt = 0;
  static double last = seconds(CLOCK_MONOTONIC);
  constexpr double BURST = 0.1;
  const double share = printing ? 0.05 : 0.15;
  const double now = seconds(CLOCK_MONOTONIC);
  debt = std::max(0.0, debt - (now - last) * share) + spent;
  last = now;
  if (debt > BURST) {
    usleep(static_cast<useconds_t>(std::min(2.0, (debt - BURST) / share) * 1e6));
  }
}

// --- json and Lua -----------------------------------------------------------

// Nothing here may own anything: out of memory, Lua leaves it by a jump.
void push(lua_State *L, const json &value) {
  luaL_checkstack(L, 4, "too deep");
  switch (value.type()) {
    case json::value_t::boolean:
      lua_pushboolean(L, value.get<bool>());
      break;
    case json::value_t::number_integer:
    case json::value_t::number_unsigned:
    case json::value_t::number_float:
      lua_pushnumber(L, value.get<double>());
      break;
    case json::value_t::string: {
      const auto &text = value.get_ref<const std::string &>();
      lua_pushlstring(L, text.data(), text.size());
      break;
    }
    case json::value_t::array: {
      lua_createtable(L, static_cast<int>(value.size()), 0);
      int i = 0;
      for (const auto &item : value) {
        push(L, item);
        lua_rawseti(L, -2, ++i);
      }
      break;
    }
    case json::value_t::object:
      lua_createtable(L, 0, static_cast<int>(value.size()));
      for (auto it = value.begin(); it != value.end(); ++it) {
        lua_pushlstring(L, it.key().data(), it.key().size());
        push(L, it.value());
        lua_rawset(L, -3);
      }
      break;
    default:
      lua_pushnil(L);
  }
}

json number(double value) {
  if (!std::isfinite(value)) {
    return nullptr;
  }
  if (value == std::floor(value) && std::fabs(value) < 9e15) {
    return static_cast<int64_t>(value);
  }
  return value;
}

// Makes nothing in Lua, so that nothing can fail half way.
json from(lua_State *L, int index, int depth, bool *fits) {
  switch (lua_type(L, index)) {
    case LUA_TBOOLEAN:
      return lua_toboolean(L, index) != 0;
    case LUA_TNUMBER:
      return number(lua_tonumber(L, index));
    case LUA_TSTRING: {
      size_t size = 0;
      const char *text = lua_tolstring(L, index, &size);
      return std::string(text, size);
    }
    case LUA_TTABLE:
      break;
    default:
      return nullptr;
  }
  if (depth > 8 || !lua_checkstack(L, 4)) {
    *fits = false;
    return nullptr;
  }
  const size_t length = lua_objlen(L, index);
  if (length > 0) {
    json list = json::array();
    for (size_t i = 1; i <= length; i++) {
      lua_rawgeti(L, index, static_cast<int>(i));
      list.push_back(from(L, lua_gettop(L), depth + 1, fits));
      lua_pop(L, 1);
    }
    return list;
  }
  json map = json::object();
  lua_pushnil(L);
  while (lua_next(L, index) != 0) {
    const int at = lua_gettop(L);
    if (lua_type(L, at - 1) == LUA_TSTRING) {
      map[lua_tostring(L, at - 1)] = from(L, at, depth + 1, fits);
    } else if (lua_type(L, at - 1) == LUA_TNUMBER) {
      map[number(lua_tonumber(L, at - 1)).dump()] = from(L, at, depth + 1, fits);
    }
    lua_pop(L, 1);
  }
  return map;
}

// --- what plugin_api.lua calls ----------------------------------------------

int l_send(lua_State *L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  if (ops.size() >= MOST_OPS) {
    return luaL_error(L, "too many changes at once");
  }
  bool fits = true;
  {
    json op = from(L, 1, 0, &fits);
    if (fits) {
      ops.push_back(std::move(op));
    }
  }
  return fits ? 0 : luaL_error(L, "tables inside of tables, too deep");
}

int l_set_timer(lua_State *L) {
  const int id = static_cast<int>(luaL_checkinteger(L, 1));
  if (lua_isnoneornil(L, 2)) {
    timers.erase(id);
    return 0;
  }
  const double after = std::max(0.05, luaL_checknumber(L, 2));
  if (timers.size() >= 100) {
    return luaL_error(L, "too many timers");
  }
  timers[id] = {seconds(CLOCK_MONOTONIC) + after, lua_toboolean(L, 3) ? after : 0};
  return 0;
}

int l_read_store(lua_State *L) {
  push(L, store);
  return 1;
}

int l_write_store(lua_State *L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  bool fits = true;
  store = from(L, 1, 0, &fits);
  if (!store.is_object()) {
    store = json::object();
  }
  if (store_due == 0) {
    store_due = seconds(CLOCK_MONOTONIC) + STORE_AFTER;
  }
  return fits ? 0 : luaL_error(L, "tables inside of tables, too deep");
}

void save_store() {
  if (store_due == 0) {
    return;
  }
  store_due = 0;
  const std::string half = store_path + ".new";
  bool written = false;
  if (std::FILE *out = std::fopen(half.c_str(), "we")) {
    const std::string text = store.dump(1, ' ', false, json::error_handler_t::replace) + "\n";
    written = std::fwrite(text.data(), 1, text.size(), out) == text.size();
    written = std::fclose(out) == 0 && written;
  }
  if (!written || rename(half.c_str(), store_path.c_str()) != 0) {
    log("ERROR", "plugin " + name + ": could not save " + store_path);
  }
}

// only text: made up bytecode can crash LuaJIT
int load_file(lua_State *L, const std::string &path, const std::string &chunk) {
  std::string source;
  if (!read_file(path, &source)) {
    lua_pushfstring(L, "could not read %s", chunk.c_str());
    return LUA_ERRFILE;
  }
  return luaL_loadbufferx(L, source.data(), source.size(), ("@" + chunk).c_str(), "t");
}

int l_load_module(lua_State *L) {
  const char *module = luaL_checkstring(L, 1);
  for (const char *c = module; *c != '\0'; c++) {
    if (!std::isalnum(static_cast<unsigned char>(*c)) && *c != '_' && *c != '-' && *c != '/') {
      return luaL_error(L, "a module's name has letters, digits, - and / only");
    }
  }
  int result;
  {
    const std::string file = std::string(module) + ".lua";
    result = load_file(L, folder + "/" + file, file);
  }
  return result == 0 ? 1 : lua_error(L);
}

int l_log(lua_State *L) {
  log("INFO ", "plugin " + name + ": " + luaL_checkstring(L, 1));
  return 0;
}

// --- running it -------------------------------------------------------------

void report(const char *what, bool fatal) {
  ops.push_back({{"op", "error"}, {"text", what != nullptr ? what : "unknown error"}, {"fatal", fatal}});
}

// The function and its arguments are on the stack. "" when all went well.
bool call(lua_State *L, int arguments, int results, int ms) {
  const double before = seconds(CLOCK_THREAD_CPUTIME_ID);
  running = L;
  set_guard(ms);
  const int result = lua_pcall(L, arguments, results, 0);
  set_guard(0);
  running = nullptr;
  if (lua_gethookmask(L) != 0) {
    lua_sethook(L, nullptr, 0, 0);
  }
  if (result == LUA_ERRMEM) {
    lua_gc(L, LUA_GCCOLLECT, 0);
  }
  rest(ms == CALL_MS ? seconds(CLOCK_THREAD_CPUTIME_ID) - before : 0);
  return result == 0;
}

int call_event(lua_State *L) {
  const auto *event = static_cast<const json *>(lua_touserdata(L, 1));
  lua_rawgeti(L, LUA_REGISTRYINDEX, dispatch);
  push(L, *event);
  lua_call(L, 1, 0);
  return 0;
}

void handle(lua_State *L, const json &event) {
  if (event.value("e", "") == "print") {
    printing = event.value("value", false);
  }
  lua_pushcfunction(L, call_event);
  lua_pushlightuserdata(L, const_cast<json *>(&event));
  if (!call(L, 1, 0, CALL_MS)) {
    report(lua_tostring(L, -1), false);
    lua_settop(L, 0);
  }
}

int open_api(lua_State *L) {
  const struct {
    const char *name;
    lua_CFunction open;
  } libraries[] = {{"", luaopen_base}, {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string},
                   {LUA_MATHLIBNAME, luaopen_math}, {LUA_BITLIBNAME, luaopen_bit}, {LUA_OSLIBNAME, luaopen_os},
                   {LUA_JITLIBNAME, luaopen_jit}};  // this one starts the compiler
  for (const auto &library : libraries) {
    lua_pushcfunction(L, library.open);
    lua_pushstring(L, library.name);
    lua_call(L, 1, 0);
  }
  // What could take this process down or leave it. The processor's and the
  // memory's limits are above.
  for (const char *gone : {"load", "loadstring", "loadfile", "dofile", "jit", "newproxy", "collectgarbage", "gcinfo"}) {
    lua_pushnil(L);
    lua_setglobal(L, gone);
  }
  lua_getglobal(L, LUA_STRLIBNAME);
  lua_pushnil(L);
  lua_setfield(L, -2, "dump");
  lua_getglobal(L, LUA_OSLIBNAME);
  for (const char *gone : {"execute", "exit", "getenv", "remove", "rename", "tmpname", "setlocale"}) {
    lua_pushnil(L);
    lua_setfield(L, -2, gone);
  }
  lua_settop(L, 0);
  if (luaL_loadbufferx(L, API, sizeof(API) - 1, "=api", "t") != 0) {
    return lua_error(L);
  }
  for (const lua_CFunction f : {l_send, l_set_timer, l_read_store, l_write_store, l_load_module, l_log}) {
    lua_pushcfunction(L, f);
  }
  lua_call(L, 6, 1);
  dispatch = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

bool write_all(const std::string &text) {
  size_t sent = 0;
  while (sent < text.size()) {
    const ssize_t n = write(PluginProcess::TALK_FD, text.data() + sent, text.size() - sent);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
}

bool flush(bool done) {
  if (done) {
    ops.push_back({{"op", "done"}});
  }
  if (ops.empty()) {
    return true;
  }
  const bool sent = write_all(ops.dump(-1, ' ', false, json::error_handler_t::replace) + "\n");
  ops = json::array();
  return sent;
}

bool start(lua_State *L, const json &event, const std::string &main_file) {
  name = event.value("name", "");
  store_path = event.value("data", "");
  printing = event.value("printing", false);
  std::string kept;
  read_file(store_path, &kept);
  store = json::parse(kept, nullptr, false);
  if (!store.is_object()) {
    store = json::object();
  }
  handle(L, event);
  const size_t slash = main_file.rfind('/');
  folder = main_file.substr(0, slash);
  if (load_file(L, main_file, main_file.substr(slash + 1)) != 0 || !call(L, 0, 0, START_MS)) {
    report(lua_tostring(L, -1), true);
    return false;
  }
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 2 || fcntl(PluginProcess::TALK_FD, F_GETFD) < 0) {
    std::fputs("HappyScreen starts this by itself, for a plugin\n", stderr);
    return 2;
  }
  const char *main_file = argv[1];
  lua_State *L = lua_newstate(allocate, nullptr);
  if (L == nullptr || !create_guard()) {
    log("ERROR", "could not start a plugin's process");
    return 1;
  }
  lua_pushcfunction(L, open_api);
  if (lua_pcall(L, 0, 0, 0) != 0) {
    log("ERROR", std::string("plugin api: ") + lua_tostring(L, -1));
    return 1;
  }

  std::string incoming;
  bool started = false;
  while (true) {
    double due = store_due != 0 ? store_due : INFINITY;
    for (const auto &timer : timers) {
      due = std::min(due, timer.second.due);
    }
    const double wait = due - seconds(CLOCK_MONOTONIC);
    pollfd screen = {PluginProcess::TALK_FD, POLLIN, 0};
    const int ready = poll(&screen, 1, std::isinf(wait) ? -1 : static_cast<int>(std::max(0.0, std::ceil(wait * 1000))));
    if (ready < 0 && errno != EINTR) {
      break;
    }
    if (ready > 0) {
      char part[4096];
      const ssize_t n = read(PluginProcess::TALK_FD, part, sizeof(part));
      if (n == 0 || (n < 0 && errno != EINTR)) {
        break;  // the screen has ended, or wants this to
      }
      incoming.append(part, std::max<ssize_t>(0, n));
    }
    size_t end;
    while ((end = incoming.find('\n')) != std::string::npos) {
      const json events = json::parse(incoming.begin(), incoming.begin() + static_cast<std::ptrdiff_t>(end), nullptr, false);
      incoming.erase(0, end + 1);
      for (const auto &event : events) {
        if (!started) {
          started = true;
          if (!start(L, event, main_file)) {
            flush(true);
            return 1;
          }
          continue;
        }
        handle(L, event);
      }
      if (!flush(true)) {
        save_store();
        return 0;
      }
    }

    const double now = seconds(CLOCK_MONOTONIC);
    std::vector<int> rung;
    for (auto &timer : timers) {
      if (timer.second.due <= now) {
        rung.push_back(timer.first);
      }
    }
    for (const int id : rung) {
      const auto timer = timers.find(id);
      if (timer == timers.end()) {
        continue;  // stopped by the one before
      }
      if (timer->second.again > 0) {
        timer->second.due = std::max(timer->second.due + timer->second.again, now);
      } else {
        timers.erase(timer);
      }
      handle(L, {{"e", "timer"}, {"id", id}});
    }
    if (!rung.empty() && !flush(false)) {
      break;
    }
    if (store_due != 0 && store_due <= now) {
      save_store();
    }
  }
  save_store();
  return 0;
}
