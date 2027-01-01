#ifdef HAPPY_PLUGINS
#include "plugins.h"
#include "config.h"
#include "i18n.h"
#include "logger.h"
#include "message_log.h"
#include "notify_consumer.h"  // json_at
#include "plugin_app.h"
#include "plugin_process.h"
#include "plugin_program.h"
#include "state.h"
#include "theme.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <limits.h>
#include <poll.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

constexpr int API = 2;
// what a native app has to be built for
constexpr const char *ARCH =
#if defined(__mips__)
  "mips";
#elif defined(__aarch64__)
  "arm64";
#elif defined(__arm__)
  "arm32";
#else
  "x64";
#endif
constexpr double ANSWER_IN = 5;     // s, or it hangs
constexpr double FIRST_ANSWER_IN = 15;  // it has more to do, and Klipper goes first
constexpr double LOOK_EVERY = 5;    // at what they use
constexpr long MOST_MEMORY_KB = 32 * 1024;
constexpr size_t MOST_EVENTS = 64;
constexpr size_t MOST_ANSWER = 256 * 1024;

Plugins *instance = nullptr;

double now_s() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) / 1e9;
}

bool good_id(const std::string &id) {
  return !id.empty() && id.size() <= 41 && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
}

// The ones that were turned on, each with what it is allowed: "bricks,chamber gcode,"
using TurnedOn = std::map<std::string, std::set<std::string>>;
TurnedOn turned_on() {
  TurnedOn all;
  std::istringstream in(Config::get_instance()->get<std::string>("/ui/plugins_on", ""));
  for (std::string entry; std::getline(in, entry, ',');) {
    std::istringstream words(entry);
    std::string id;
    if (words >> id) {
      all[id];
      for (std::string kind; words >> kind;) {
        all[id].insert(kind);
      }
    }
  }
  return all;
}

void save_turned_on(const TurnedOn &all) {
  std::string text;
  for (const auto &entry : all) {
    text += entry.first;
    for (const auto &kind : entry.second) {
      text += " " + kind;
    }
    text += ",";  // each: "on" alone would be read as true
  }
  Config::get_instance()->set_ui("plugins_on", text);
}

// changes when one of its files does
std::string stamp_of(const std::string &folder) {
  std::string stamp;
  DIR *dir = opendir(folder.c_str());
  if (dir == nullptr) {
    return stamp;
  }
  std::set<std::string> files;
  while (const dirent *entry = readdir(dir)) {
    const std::string name = entry->d_name;
    struct stat info;
    if (name[0] != '.' && stat((folder + "/" + name).c_str(), &info) == 0 && S_ISREG(info.st_mode)) {
      files.insert(name + ":" + std::to_string(info.st_mtime) + ":" + std::to_string(info.st_size));
    }
  }
  closedir(dir);
  for (const auto &file : files) {
    stamp += file + ";";
  }
  return stamp;
}

}  // namespace

std::vector<std::string> Plugins::folders(const std::string &folder) {
  std::vector<std::string> found;
  DIR *dir = opendir(folder.c_str());
  if (dir == nullptr) {
    return found;
  }
  while (const dirent *entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (good_id(name) && access((folder + "/" + name + "/plugin.json").c_str(), R_OK) == 0) {
      found.push_back(name);
    }
  }
  closedir(dir);
  return found;
}

std::string Plugins::default_folder() {
  const char *set = std::getenv("HAPPY_PLUGINS_DIR");
  if (set != nullptr && set[0] != '\0') {
    return set;
  }
  char path[PATH_MAX];
  const ssize_t length = readlink("/proc/self/exe", path, sizeof(path));
  const std::string program(path, static_cast<size_t>(std::max<ssize_t>(0, length)));
  return program.substr(0, program.rfind('/')) + "/plugins";
}

void Plugins::forget_all() {
  if (!turned_on().empty()) {
    save_turned_on({});
  }
}

bool Plugins::any(const std::string &folder) {
  return !folders(folder).empty();
}
Plugins::Plugins(KWebSocketClient &w, std::mutex &lock, PluginHome h, std::string f)
  : ws(w), lv_lock(lock), home(std::move(h)), folder(std::move(f))
{
  instance = this;
}

Plugins::~Plugins() {
  {
    std::lock_guard<std::mutex> lock(lv_lock);
    stopping = true;
    wake();
  }
  if (thread.joinable()) {
    thread.join();
  }
  std::lock_guard<std::mutex> lock(lv_lock);
  alive.reset();
  instance = nullptr;
  for (const int fd : wake_pipe) {
    if (fd >= 0) {
      close(fd);
    }
  }
}

void Plugins::end_all() {
  if (instance == nullptr) {
    return;
  }
  std::vector<pid_t> pids;
  for (auto &entry : instance->plugins) {
    Plugin &plugin = *entry.second;
    if (plugin.pid != 0) {
      pids.push_back(plugin.pid);
      plugin.talk.close();  // they save what they keep, and end
      for (auto *app : plugin.ui->apps()) {
        if (app->runs()) {
          pids.push_back(app->process());
          app->talk.close();
        }
      }
    }
  }
  for (int waited = 0; waited < 50 && !pids.empty(); waited++) {
    pids.erase(std::remove_if(pids.begin(), pids.end(), [](pid_t pid) { return waitpid(pid, nullptr, WNOHANG) != 0; }), pids.end());
    usleep(pids.empty() ? 0 : 10 * 1000);
  }
  for (const pid_t pid : pids) {
    kill(pid, SIGKILL);
  }
}

// --- which there are ----------------------------------------------------------

// true when it asks now and did not before
bool Plugins::check_allowed(Plugin &plugin) {
  const bool before = plugin.asks;
  plugin.asks = plugin.enabled && plugin.problem.empty() &&
                std::any_of(plugin.uses.begin(), plugin.uses.end(), [&plugin](const auto &use) { return plugin.allowed.count(use.first) == 0; });
  if (!plugin.asks || before) {
    return false;
  }
  LOG_INFO("plugin {} asks before it runs", plugin.name);
  MessageLog::add(fmt::format(fmt::runtime(I18n::tr("{} asks before it runs. See Settings, HappyPlugins.")), plugin.name), false);
  return true;
}

void Plugins::scan() {
  auto on = turned_on();
  bool other = false;
  for (auto &entry : plugins) {
    entry.second->found = false;
  }
  for (const auto &id : folders(folder)) {
    auto &slot = plugins[id];
    const bool is_new = slot == nullptr;
    if (is_new) {
      slot = std::make_unique<Plugin>();
      slot->id = id;
    }
    Plugin &plugin = *slot;
    plugin.found = true;
    plugin.enabled = on.count(id) != 0;
    plugin.allowed = plugin.enabled ? on[id] : std::set<std::string>();
    char real[PATH_MAX];
    if (realpath((folder + "/" + id).c_str(), real) == nullptr) {
      plugin.found = false;
      continue;
    }
    const std::string stamp = std::string(real) + ";" + stamp_of(real);
    if (stamp == plugin.stamp) {
      other = check_allowed(plugin) || other;
      continue;
    }
    other = true;
    plugin.reload = !plugin.stamp.empty();
    plugin.stamp = stamp;
    plugin.folder = real;
    plugin.problem.clear();
    plugin.ends.clear();
    plugin.start_at = 0;
    const json about = json::parse(std::ifstream(plugin.folder + "/plugin.json"), nullptr, false);
    const auto text = [&about](const char *key, const char *usual) {
      const json &value = json_at(about, {key});
      return value.is_string() ? value.get<std::string>() : std::string(usual);
    };
    plugin.name = text("name", id.c_str());
    plugin.version = text("version", "");
    plugin.description = text("description", "");
    plugin.main = text("main", "main.lua");
    const json &api = json_at(about, {"api"});
    if (!about.is_object()) {
      plugin.problem = "plugin.json cannot be read";
    } else if (api.is_number() && api.get<int>() > API) {
      plugin.problem = "It needs a newer HappyScreen";
    } else if (PluginUi::file_in(plugin.folder, plugin.main).empty()) {
      plugin.problem = "There is no " + plugin.main;
    }
    plugin.uses = plugin_uses(plugin.folder, plugin.main);
    for (const auto &use : plugin.caught) {
      plugin.uses[use.first].insert(use.second.begin(), use.second.end());
    }
    check_allowed(plugin);
    if (is_new && tell_new && !plugin.enabled) {
      MessageLog::add(fmt::format(fmt::runtime(I18n::tr("{} is installed. Turn it on in Settings, HappyPlugins.")), plugin.name), false);
    }
  }
  // another one by the name of one that is gone was not turned on
  bool forgotten = false;
  for (auto it = on.begin(); it != on.end();) {
    const auto plugin = plugins.find(it->first);
    const bool gone = plugin == plugins.end() || !plugin->second->found;
    forgotten = forgotten || gone;
    it = gone ? on.erase(it) : std::next(it);
  }
  if (forgotten) {
    save_turned_on(on);
  }
  for (auto it = plugins.begin(); it != plugins.end();) {
    const bool gone = !it->second->found && it->second->pid == 0 && !active;
    other = other || !it->second->found;
    it = gone ? plugins.erase(it) : std::next(it);
  }
  if (other && changed) {
    changed();
  }
}

bool Plugins::any_to_run() const {
  return std::any_of(plugins.begin(), plugins.end(), [](const auto &entry) {
    const Plugin &p = *entry.second;
    return p.pid != 0 || (p.found && p.enabled && !p.asks && p.problem.empty());
  });
}

bool Plugins::tend() {
  scan();
  if (active) {
    wake();
  } else if (any_to_run()) {
    if (thread.joinable()) {
      thread.join();  // it had ended by itself
    }
    if (wake_pipe[0] < 0 && pipe2(wake_pipe, O_CLOEXEC | O_NONBLOCK) != 0) {
      LOG_ERROR("plugins: {}", std::strerror(errno));
      return !plugins.empty();
    }
    active = true;
    thread = std::thread([this] { run(); });
  }
  return active || !plugins.empty();
}

std::vector<Plugins::Info> Plugins::list() const {
  std::vector<Info> all;
  for (const auto &entry : plugins) {
    const Plugin &p = *entry.second;
    if (p.found) {
      Info info{p.id, p.name, p.version, p.description, p.enabled, p.pid != 0, p.problem, p.processor, p.memory_kb,
                p.ui != nullptr && p.ui->has_page(), p.asks, p.uses};
      if (p.ui != nullptr) {
        for (const auto *app : p.ui->apps()) {
          info.processor += app->processor;
          info.memory_kb += app->memory_kb;
        }
      }
      all.push_back(std::move(info));
    }
  }
  return all;
}

void Plugins::enable(const std::string &id, bool on) {
  auto all = turned_on();
  if (on) {
    all[id];
  } else {
    all.erase(id);
  }
  save_turned_on(all);
  const auto it = plugins.find(id);
  if (it != plugins.end()) {
    it->second->ends.clear();
    it->second->start_at = 0;
    it->second->stamp.clear();  // looks at it again, also at what was wrong
  }
  tend();
}

void Plugins::allow(const std::string &id, const PluginUses &uses) {
  auto on = turned_on();
  for (const auto &use : uses) {
    on[id].insert(use.first);
  }
  save_turned_on(on);
  enable(id, true);
}

void Plugins::open(const std::string &id) {
  const auto it = plugins.find(id);
  if (it != plugins.end() && it->second->ui != nullptr) {
    it->second->ui->open_first_page();
  }
}

// --- their processes ----------------------------------------------------------

void Plugins::wake() {
  if (wake_pipe[1] >= 0) {
    const ssize_t written = write(wake_pipe[1], "", 1);
    (void)written;  // full is awake enough
  }
}

void Plugins::start(Plugin &plugin, double now) {
  plugin.reload = false;
  const std::string data = folder + "/.data";
  mkdir(folder.c_str(), 0755);
  mkdir(data.c_str(), 0755);
  std::string wrong;
  const std::string program = PluginProgram::unpack(data, &wrong);
  if (program.empty()) {
    went_wrong(plugin, wrong, false);
    return;
  }
  const pid_t pid = PluginProcess::start({program, {"happyplugins", plugin.folder + "/" + plugin.main}, {},
                                          plugin.folder, -1, MOST_MEMORY_KB}, &plugin.talk);
  if (pid < 0) {
    went_wrong(plugin, std::strerror(errno), false);
    return;
  }
  plugin.pid = pid;
  plugin.events.clear();
  plugin.errors.clear();
  plugin.busy = plugin.answered = false;
  plugin.used = plugin.processor = 0;
  plugin.checked = now;
  const std::string id = plugin.id;
  plugin.ui = std::make_unique<PluginUi>(plugin.id, plugin.folder, home, PluginUi::Links{[this, id](json event) {
    const auto it = plugins.find(id);
    if (it != plugins.end()) {
      give(*it->second, std::move(event));
    }
  }, [this] { wake(); }, [this](pid_t left) {
    leaving.push_back({left, now_s() + 1});
    wake();
  }, data + "/" + plugin.id});
  plugin.ui->set_printing(printing);
  plugin.ui->set_screen(screen);
  LOG_INFO("plugin {} {} started, pid {}", plugin.name, plugin.version, pid);
  give(plugin, {{"e", "start"}, {"api", API}, {"name", plugin.name}, {"data", data + "/" + plugin.id + ".json"},
                {"width", lv_display_get_horizontal_resolution(nullptr)}, {"height", lv_display_get_vertical_resolution(nullptr)},
                {"tall", Theme::tall()}, {"printing", printing}, {"screen", screen}, {"arch", ARCH}});
}

void Plugins::end(Plugin &plugin, bool at_once) {
  if (plugin.pid == 0) {
    return;
  }
  plugin.talk.close();
  if (at_once) {
    kill(plugin.pid, SIGKILL);
  }
  leaving.push_back({plugin.pid, now_s() + 1});  // the time to save what it keeps
  plugin.pid = 0;
  plugin.processor = 0;
  plugin.memory_kb = 0;
  plugin.events.clear();
  plugin.watches.clear();
  plugin.ui.reset();
  follow_objects();
  if (changed) {
    changed();
  }
}

void Plugins::reap(double now) {
  leaving.erase(std::remove_if(leaving.begin(), leaving.end(), [now](Leaving &one) {
    if (waitpid(one.pid, nullptr, WNOHANG) != 0) {
      return true;
    }
    if (now > one.kill_at) {
      kill(one.pid, SIGKILL);
      one.kill_at = INFINITY;
    }
    return false;
  }), leaving.end());
}

void Plugins::went_wrong(Plugin &plugin, const std::string &why, bool for_good) {
  end(plugin, true);
  const double now = now_s();
  plugin.ends.push_back(now);
  while (plugin.ends.front() < now - 600) {
    plugin.ends.pop_front();
  }
  const bool stays_off = for_good || plugin.ends.size() >= 3;
  plugin.start_at = now + 2.0 * patience * static_cast<double>(plugin.ends.size());
  plugin.problem = stays_off ? why : "";
  LOG_ERROR("plugin {}: {}{}", plugin.name, why, stays_off ? ", it stays off" : ", starting it again");
  MessageLog::add(plugin.name + ": " + why, true);
  if (changed) {
    changed();
  }
}

void Plugins::check_use(Plugin &plugin, double now) {
  const double used = PluginProcess::processor_time(plugin.pid);
  plugin.processor = std::max(0.0, (used - plugin.used) / (now - plugin.checked) * 100);
  plugin.used = used;
  plugin.checked = now;
  plugin.memory_kb = PluginProcess::memory_kb(plugin.pid);
  if (plugin.memory_kb > MOST_MEMORY_KB) {
    went_wrong(plugin, "It uses too much memory", false);
  }
}

void Plugins::run() {
  std::unique_lock<std::mutex> lock(lv_lock);
  std::vector<pollfd> fds;
  struct Source {
    PluginProcess::Talk *talk;
    pid_t pid;
    Plugin *plugin;
    PluginApp *app;  // or it is the plugin itself
    std::vector<json> said;
    bool gone;
    std::string why;
  };
  std::vector<Source> sources;
  while (!stopping) {
    double now = now_s();
    double due = now + LOOK_EVERY * patience;
    for (auto it = plugins.begin(); it != plugins.end();) {
      Plugin &p = *it->second;
      if (p.pid != 0 && (!p.found || !p.enabled || p.asks || p.reload || !p.problem.empty())) {
        end(p, false);
      }
      if (!p.found) {
        it = plugins.erase(it);
        continue;
      }
      if (p.pid == 0 && p.enabled && !p.asks && p.problem.empty()) {
        if (p.start_at <= now) {
          start(p, now);
          if (changed) {
            changed();
          }
        } else {
          due = std::min(due, p.start_at);
        }
      }
      if (p.pid != 0) {
        const double limit = (p.answered ? ANSWER_IN : FIRST_ANSWER_IN) * patience;
        if (p.busy && now - p.asked > limit) {
          went_wrong(p, "It stopped answering", false);
        } else if (now - p.checked >= LOOK_EVERY * patience) {
          check_use(p, now);
        }
      }
      if (p.pid != 0) {
        for (auto &watch : p.watches) {
          if (watch.second.waiting) {
            offer(p, watch.first, watch.second, now);
            due = watch.second.waiting ? std::min(due, watch.second.due) : due;
          }
        }
        for (auto *app : p.ui->apps()) {
          due = std::min(due, app->tend(now, LOOK_EVERY * patience));
        }
      }
      ++it;
    }
    reap(now);
    if (!leaving.empty()) {
      due = std::min(due, now + 0.05);
    }
    if (!any_to_run() && leaving.empty()) {
      break;  // until one is turned on
    }

    fds.assign(1, {wake_pipe[0], POLLIN, 0});
    sources.clear();
    const auto listen = [&](PluginProcess::Talk &talk, pid_t pid, Plugin *plugin, PluginApp *app) {
      fds.push_back({talk.fd, static_cast<short>(talk.out.empty() ? POLLIN : POLLIN | POLLOUT), 0});
      sources.push_back({&talk, pid, plugin, app, {}, false, {}});
    };
    for (const auto &entry : plugins) {
      Plugin &p = *entry.second;
      if (p.pid == 0) {
        continue;
      }
      listen(p.talk, p.pid, &p, nullptr);
      for (auto *app : p.ui->apps()) {
        // while Lua has a lot to read, its apps wait
        if (app->runs() && p.events.size() < MOST_EVENTS / 2) {
          listen(app->talk, app->process(), &p, app);
        }
      }
    }
    lock.unlock();
    poll(fds.data(), fds.size(), static_cast<int>(std::max(0.0, std::ceil((due - now) * 1000))));
    // Only this thread starts and ends them, so what is read needs no lock, nor
    // does making sense of it.
    char nothing[64];
    if (fds[0].revents != 0) {
      while (read(wake_pipe[0], nothing, sizeof(nothing)) > 0) {
      }
    }
    for (size_t i = 0; i < sources.size(); i++) {
      Source &source = sources[i];
      if ((fds[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        source.said = source.talk->read(&source.gone);
        if (source.gone) {
          source.why = PluginProcess::how_it_ended(source.pid, *source.talk);
        }
      }
    }
    lock.lock();
    // The apps first: what a plugin says can remove one
    for (auto &source : sources) {
      if (source.app != nullptr && source.app->process() == source.pid && !stopping) {
        source.app->heard(source.said);
        if (source.gone) {
          source.app->gone(source.why);
        } else if (source.app->runs()) {
          source.talk->write();
        }
      }
    }
    for (auto &source : sources) {
      Plugin &p = *source.plugin;
      if (source.app != nullptr || stopping) {
        continue;
      }
      for (const auto &ops : source.said) {
        if (p.pid != 0) {
          apply(p, ops);
        }
      }
      if (source.gone && p.pid != 0) {
        went_wrong(p, source.why.empty() ? "It ended by itself" : source.why, false);
      } else if (p.pid != 0) {
        p.talk.write();
        pump(p);
      }
    }
  }
  if (stopping) {
    for (auto &entry : plugins) {
      end(*entry.second, false);
    }
    lock.unlock();
    while (!leaving.empty()) {
      reap(now_s());
      usleep(5 * 1000);
    }
    lock.lock();
  }
  active = false;
}

// --- what they are told -------------------------------------------------------

// What came since a plugin was last ready comes together, and of what goes on
// all the time only the last. So a slow one falls behind nothing.
void Plugins::give(Plugin &plugin, json event) {
  if (plugin.pid == 0) {
    return;
  }
  const std::string kind = event.value("e", "");
  if (kind == "watch" || kind == "touch" || kind == "frame" || kind == "change" || kind == "print") {
    for (auto it = plugin.events.rbegin(); it != plugin.events.rend(); ++it) {
      if (it->value("e", "") != kind || it->value("id", 0) != event.value("id", 0)) {
        continue;
      }
      if (kind == "touch" && (*it)["finger"] != event["finger"]) {
        continue;
      }
      if (kind == "touch" && (*it)["down"] != event["down"]) {
        break;
      }
      if (kind == "frame") {
        event["value"] = event["value"].get<double>() + (*it)["value"].get<double>();
      }
      *it = std::move(event);
      pump(plugin);
      return;
    }
  }
  // an app is not read while there are many of its messages, so none is lost
  if (plugin.events.size() < MOST_EVENTS || kind == "reply" || kind == "message" || kind == "exit" ||
      kind == "screen") {
    plugin.events.push_back(std::move(event));
  }
  pump(plugin);
}

void Plugins::pump(Plugin &plugin) {
  if (plugin.pid == 0 || plugin.busy || plugin.events.empty() || !plugin.talk.out.empty()) {
    return;
  }
  json all = json::array();
  for (auto &event : plugin.events) {
    all.push_back(std::move(event));
  }
  plugin.events.clear();
  plugin.talk.out = all.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
  plugin.busy = true;
  plugin.asked = now_s();
  if (!plugin.talk.write()) {
    wake();
  }
}

void Plugins::offer(Plugin &plugin, int id, Watch &watch, double now) {
  const json &object = json_at(values, {watch.object});
  json fields = json::object();
  for (const auto &field : watch.fields) {
    fields[field] = json_at(object, {field});
  }
  if (fields == watch.last) {
    watch.waiting = false;
    return;
  }
  if (now < watch.due) {
    if (!watch.waiting) {
      watch.waiting = true;
      wake();
    }
    return;
  }
  watch.waiting = false;
  watch.due = now + watch.every;
  watch.last = fields;
  give(plugin, {{"e", "watch"}, {"id", id}, {"value", std::move(fields)}});
}

void Plugins::set_screen(const std::string &state) {
  screen = state;
  for (const auto &entry : plugins) {
    if (entry.second->ui != nullptr) {
      entry.second->ui->set_screen(state);
      give(*entry.second, {{"e", "screen"}, {"value", state}});
    }
  }
}

PluginUi::Wanted Plugins::wanted() const {
  PluginUi::Wanted all;
  for (const auto &entry : plugins) {
    if (entry.second->ui != nullptr) {
      all["print_stats"].insert("state");
      entry.second->ui->objects(all);
      for (const auto &watch : entry.second->watches) {
        all[watch.second.object].insert(watch.second.fields.begin(), watch.second.fields.end());
      }
    }
  }
  return all;
}

void Plugins::follow_objects() {
  std::set<std::string> now;
  for (const auto &object : wanted()) {
    now.insert(object.first);
  }
  for (const auto &object : now) {
    if (followed.count(object) == 0) {
      fresh.insert(object);
    }
  }
  for (const auto &object : followed) {
    if (now.count(object) == 0) {
      values.erase(object);
      fresh.erase(object);
    }
  }
  followed = std::move(now);
}

void Plugins::show_to(Plugin &plugin, const std::string &object) {
  const json &now = json_at(values, {object});
  if (plugin.ui == nullptr || now.is_null()) {
    return;
  }
  plugin.ui->show_values(object, now);
  const double at = now_s();
  for (auto &watch : plugin.watches) {
    if (watch.second.object == object) {
      offer(plugin, watch.first, watch.second, at);
    }
  }
}

void Plugins::show(const std::string &object) {
  if (object == "print_stats") {
    const json &state = json_at(values, {object, "state"});
    const bool now = state == "printing" || state == "paused";
    if (now != printing) {
      printing = now;
      for (const auto &entry : plugins) {
        if (entry.second->ui != nullptr) {
          entry.second->ui->set_printing(now);
          give(*entry.second, {{"e", "print"}, {"value", now}});
        }
      }
    }
  }
  for (const auto &entry : plugins) {
    show_to(*entry.second, object);
  }
}

// On the network's thread, which is the one that writes State
void Plugins::refresh() {
  const auto objects = std::move(fresh);
  fresh.clear();
  for (const auto &object : objects) {
    const json &now = State::get_instance()->get({"printer_state", object});
    if (now.is_null()) {
      continue;  // the printer has none
    }
    values[object] = now;
    show(object);
  }
}

void Plugins::klipper_ready() {
  fresh = followed;
  values = json::object();
  refresh();
}

void Plugins::consume(const json &status) {
  if (followed.empty() || !status.is_object()) {
    return;
  }
  for (auto it = status.begin(); it != status.end(); ++it) {
    if (followed.count(it.key()) != 0 && fresh.count(it.key()) == 0) {
      values[it.key()].merge_patch(it.value());
      show(it.key());
    }
  }
  if (!fresh.empty()) {
    refresh();
  }
}

// --- what they say ------------------------------------------------------------

void Plugins::apply(Plugin &plugin, const json &ops) {
  if (!ops.is_array()) {
    went_wrong(plugin, "What it says is not a list of json", false);
    return;
  }
  bool follows = false;
  for (const auto &op : ops) {
    std::string wrong;
    bool fatal = false;
    try {
      if (op.value("op", "") == "error") {
        wrong = op.value("text", "");
        fatal = op.value("fatal", false);
      } else {
        wrong = apply_one(plugin, op, &follows);
        if (plugin.asks) {
          return;  // run() ends it
        }
      }
    } catch (const json::exception &) {
      wrong = "a value of the wrong kind in " + op.dump(-1, ' ', false, json::error_handler_t::replace).substr(0, 120);
    }
    if (wrong.empty()) {
      continue;
    }
    if (fatal) {
      went_wrong(plugin, wrong, true);
      return;
    }
    LOG_ERROR("plugin {}: {}", plugin.name, wrong);
    const double now = now_s();
    plugin.errors.push_back(now);
    while (plugin.errors.front() < now - 60) {
      plugin.errors.pop_front();
    }
    if (plugin.errors.size() >= 10) {
      went_wrong(plugin, wrong, false);
      return;
    }
    MessageLog::add(plugin.name + ": " + wrong, true);
  }
  if (follows) {
    follow_objects();
    for (const auto &object : followed) {
      if (fresh.count(object) == 0) {
        show_to(plugin, object);
      }
    }
  }
}

// Whether it was allowed this. When not, it stops until it is.
bool Plugins::may(Plugin &plugin, const std::string &kind, const std::string &name) {
  if (plugin.allowed.count(kind) != 0) {
    return true;
  }
  LOG_ERROR("plugin {}: stopped before {}, which its code did not show: {}", plugin.name, kind, name.substr(0, 120));
  for (auto *uses : {&plugin.uses, &plugin.caught}) {
    auto &names = (*uses)[kind];
    if (!name.empty()) {
      names.insert(name.substr(0, std::min<size_t>(48, name.find_first_of(" \r\n\t"))));
    }
  }
  check_allowed(plugin);
  return false;
}

std::string Plugins::apply_one(Plugin &plugin, const json &op, bool *follows) {
  const std::string what = op.value("op", "");
  const int id = op.value("id", 0);
  if (what == "done") {
    plugin.busy = false;
    if (!plugin.answered) {
      plugin.answered = true;
      if (changed) {
        changed();  // its page can be opened now
      }
    }
    return "";
  }
  if (what == "notify") {
    MessageLog::add(plugin.name + ": " + op.value("text", ""), op.value("error", false));
    return "";
  }
  if (what == "watch") {
    if (plugin.watches.size() >= 50) {
      return "too many watches";
    }
    Watch watch;
    watch.object = op.value("object", "");
    for (const auto &field : op.value("fields", json::array())) {
      watch.fields.push_back(field.get<std::string>());
    }
    if (watch.object.empty() || watch.fields.empty()) {
      return "a watch needs an object and its fields";
    }
    watch.every = std::clamp(json_at(op, {"every"}).is_number() ? op.value("every", 0.5) : 0.5, 0.1, 3600.0);
    plugin.watches[id] = std::move(watch);
    *follows = true;
    return "";
  }
  if (what == "remove" && plugin.watches.erase(id) != 0) {
    *follows = true;
    return "";
  }
  if (what == "gcode" || what == "call") {
    if (!may(plugin, what == "gcode" ? "gcode" : "moonraker", op.value(what == "gcode" ? "text" : "method", ""))) {
      return "";
    }
    std::function<void(json &)> done;
    if (id != 0) {
      const std::weak_ptr<int> still = alive;
      const std::string who = plugin.id;
      const pid_t pid = plugin.pid;
      auto &lock_of = lv_lock;
      done = [this, still, who, pid, id, &lock_of](json &data) {
        std::lock_guard<std::mutex> lock(lock_of);
        if (still.lock() != nullptr) {
          answer(who, pid, id, data);
        }
      };
    }
    if (what == "gcode") {
      const std::string text = op.value("text", "");
      LOG_INFO("plugin {}: {}", plugin.name, text);
      done ? ws.gcode_script(text, std::move(done)) : ws.gcode_script(text);
    } else {
      const std::string method = op.value("method", "");
      const json params = op.value("params", json::object());
      done ? ws.send_jsonrpc(method, params, std::move(done)) : ws.send_jsonrpc(method, params);
    }
    return "";
  }
  if (what == "new" && op.value("kind", "") == "app") {
    const json &run = json_at(op, {"props", "run"});
    if (run.is_string() && !may(plugin, app_kind(run.get<std::string>()), run.get<std::string>())) {
      return "";
    }
  }
  *follows = *follows || what == "new" || what == "set" || what == "remove";
  return plugin.ui->apply(op);
}

void Plugins::answer(const std::string &id, pid_t pid, int reply, json &data) {
  const auto it = plugins.find(id);
  if (it == plugins.end() || it->second->pid != pid) {
    return;  // another start of it
  }
  json event = {{"e", "reply"}, {"id", reply}};
  const json &error = json_at(data, {"error", "message"});
  if (!error.is_null()) {
    event["error"] = error;
  } else {
    event["result"] = json_at(data, {"result"});
    if (event.dump(-1, ' ', false, json::error_handler_t::replace).size() > MOST_ANSWER) {
      event["result"] = nullptr;
      event["error"] = "the answer is too long";
    }
  }
  give(*it->second, std::move(event));
}
#endif
