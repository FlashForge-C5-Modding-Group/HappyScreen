#ifdef HAPPY_PLUGINS
#include "plugin_app.h"
#include "engine_2d.h"
#include "logger.h"
#include "message_log.h"
#include "plugin_ui.h"
#include "plugin_uses.h"
#include "theme.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <linux/memfd.h>
#include <sstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#define F_SEAL_SEAL 1
#define F_SEAL_SHRINK 2
#define F_SEAL_GROW 4
#endif

using namespace Theme;

static constexpr double PICTURES_PRINTING = 15;  // the processor is Klipper's
static constexpr double MOST_PROCESSOR = 40;     // percent of a core, unless one looks at it
static constexpr int HEAVY_FOR = 4;              // looks
static constexpr size_t MOST_WAITING = 1024 * 1024;
static constexpr size_t PALETTE = 256;

static const char HAPPYAPP_PY[] =
#include "happyapp_py.inc"
;

static double number(const nlohmann::json &props, const char *key, double usual) {
  const auto it = props.find(key);
  return it != props.end() && it->is_number() ? it->get<double>() : usual;
}

// One picture for two: the area that has both changes, or all of it
static nlohmann::json together(const nlohmann::json &one, const nlohmann::json &other) {
  double at[2][4];
  int i = 0;
  for (const auto *op : {&one, &other}) {
    const auto area = op->find("area");
    if (area == op->end() || !area->is_array() || area->size() != 4) {
      return nlohmann::json::object();
    }
    for (size_t k = 0; k < 4; k++) {
      if (!(*area)[k].is_number()) {
        return nlohmann::json::object();
      }
      at[i][k] = (*area)[k].get<double>();
    }
    i++;
  }
  const double x = std::min(at[0][0], at[1][0]), y = std::min(at[0][1], at[1][1]);
  return {{"area", {x, y, std::max(at[0][0] + at[0][2], at[1][0] + at[1][2]) - x, std::max(at[0][1] + at[0][3], at[1][1] + at[1][3]) - y}}};
}

// The 2D engine wants rows of a multiple of 16 bytes
static size_t row_of(int width) { return (static_cast<size_t>(width) + 15) & ~static_cast<size_t>(15); }

static bool is_python(const std::string &run) { return std::strcmp(app_kind(run), "python") == 0; }

// Printers have it in all kinds of places, and not on their PATH
static std::string find_python() {
  std::vector<std::string> places;
  if (const char *path = std::getenv("PATH")) {
    std::istringstream in(path);
    for (std::string folder; std::getline(in, folder, ':');) {
      places.push_back(folder + "/python3");
    }
  }
  for (const char *place : {"/usr/bin/python3", "/usr/data/python-hf/bin/python3", "/opt/bin/python3",
                            "/usr/data/moonraker/moonraker-env/bin/python3", "/usr/data/moonraker-env/bin/python3"}) {
    places.push_back(place);
  }
  const auto found = std::find_if(places.begin(), places.end(), [](const auto &place) { return access(place.c_str(), X_OK) == 0; });
  return found != places.end() ? *found : "";
}

// What "import happyapp" finds, always the one that goes with this screen
static void write_adapter(const std::string &folder) {
  const std::string file = folder + "/happyapp.py";
  std::ostringstream there;
  there << std::ifstream(file, std::ios::binary).rdbuf();
  if (there.str() == HAPPYAPP_PY) {
    return;
  }
  mkdir(folder.c_str(), 0755);
  std::ofstream(file, std::ios::binary | std::ios::trunc) << HAPPYAPP_PY;
}

std::string PluginApp::wrong_with(const json &props, const std::string &folder) {
  const auto run = props.find("run");
  if (run == props.end() || !run->is_string()) {
    return "an app needs run: its file in the plugin's folder";
  }
  const std::string file = PluginUi::file_in(folder, *run);
  if (file.empty()) {
    return "there is no " + run->get<std::string>();
  }
  if (!is_python(file) && access(file.c_str(), X_OK) != 0) {
    return run->get<std::string>() + " is not executable (chmod +x)";
  }
  return "";
}

PluginApp::PluginApp(lv_obj_t *parent, const lv_point_t &room, const json &props, std::string f, Links l)
  : folder(std::move(f))
  , run(props["run"])
  , links(std::move(l))
  , pictures(std::clamp(number(props, "fps", 30), 1.0, 60.0))
  , most_memory_kb(static_cast<long>(std::clamp(number(props, "memory", 32), 4.0, 256.0) * 1024))
  , palette(props.value("palette", json()) == true)
  , smooth(props.value("smooth", json()) == true)
  , background(parent == nullptr || props.value("background", json()) == true)
  , wanted(background)
{
  if (parent == nullptr) {
    return;
  }
  const int room_w = room.x;
  const double share = std::clamp(number(props, "share", 1), 0.1, 1.0);  // of the page's height
  const int room_h = static_cast<int>(room.y * share);
  width = static_cast<int>(std::clamp(number(props, "width", room_w), 1.0, 1920.0));
  height = static_cast<int>(std::clamp(number(props, "height", room_h), 1.0, 1920.0));
  const double scale = std::min(static_cast<double>(room_w) / width, static_cast<double>(room_h) / height);
  shown_w = std::clamp(static_cast<int>(std::lround(width * scale)), 1, room_w);
  shown_h = std::clamp(static_cast<int>(std::lround(height * scale)), 1, room_h);
  if (shown_w != width) {
    for (int x = 0; x < shown_w; x++) {
      columns.push_back(x * width / shown_w);
    }
  }
  obj = create_row(parent);
  lv_obj_set_size(obj, shown_w, shown_h);
  lv_obj_set_style_bg_color(obj, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
  lv_obj_set_clickable(obj, true);
  lv_obj_set_gesture_bubble(obj, false);  // a swipe on it is the app's
  lv_obj_set_scroll_chain(obj, false);
  hint = lv_label_create(obj);
  lv_obj_set_ignore_layout(hint, true);
  lv_obj_set_width(hint, LV_PCT(90));
  lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(hint, lv_color_white(), 0);
  lv_obj_center(hint);
  hint_text("");
  for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_EVENT_CLICKED}) {
    lv_obj_add_event_cb(obj, [](lv_event_t *event) {
      static_cast<PluginApp *>(lv_event_get_user_data(event))->touched(event);
    }, code, this);
  }
  const int most = std::clamp(static_cast<int>(number(props, "fingers", 1)), 1, 10);
  if (most > 1 && PluginFingers::all) {
    fingers = std::make_unique<PluginFingers>(obj, most, [this](int finger, const lv_point_t &at, bool down) { say_touch(finger, at, down); });
    fingers->busy = [this] { return !talk.out.empty(); };
  }
}

// The object goes with its page or by PluginUi
PluginApp::~PluginApp() {
  end();
}

void PluginApp::hint_text(const std::string &text) {
  if (hint != nullptr) {
    (lv_label_set_text)(hint, text.c_str());
  }
}

double PluginApp::period() const {
  return 1 / (printing ? std::min(pictures, PICTURES_PRINTING) : pictures);
}

void PluginApp::open(bool on) {
  if (on == visible) {
    return;
  }
  visible = on;
  if (fingers) {
    fingers->run(on);
  }
  if (!background) {
    on ? start() : stop();
  } else {
    say({{"e", on ? "open" : "close"}});
  }
  links.wake();
}

void PluginApp::start() {
  if (!wanted) {
    wanted = true;
    links.wake();
  }
}

void PluginApp::stop() {
  if (wanted) {
    wanted = false;
    links.wake();
  }
}

void PluginApp::set_arguments(const json &list) {
  arguments.clear();
  for (const auto &argument : list.is_array() ? list : json::array()) {
    arguments.push_back(PluginUi::text_of(argument));
  }
}

void PluginApp::set_screen(const std::string &state) {
  screen = state;
  say({{"e", "screen"}, {"value", state}});
}

void PluginApp::set_printing(bool on) {
  printing = on;
  say({{"e", "print"}, {"value", on}});
}

std::string PluginApp::send(json value) {
  if (pid == 0) {
    return run + " does not run";
  }
  if (talk.out.size() > MOST_WAITING) {
    return run + " does not read what it is sent";
  }
  say({{"e", "message"}, {"value", std::move(value)}});
  return "";
}

void PluginApp::say(json event) {
  if (pid == 0) {
    return;
  }
  talk.out += event.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
  if (!talk.write()) {
    links.wake();
  }
}

std::string PluginApp::begin() {
  PluginProcess::Start how;
  const std::string file = PluginUi::file_in(folder, run);
  if (file.empty()) {
    return "There is no " + run;
  }
  if (is_python(file)) {
    how.program = find_python();
    if (how.program.empty()) {
      return "There is no Python on this printer";
    }
    const std::string adapters = links.data.substr(0, links.data.rfind('/')) + "/.happyapp";
    write_adapter(adapters);
    how.arguments = {how.program, "-u"};
    how.environment = {"PYTHONPATH=" + adapters};
  } else {
    how.program = file;
  }
  how.arguments.push_back(file);
  how.arguments.insert(how.arguments.end(), arguments.begin(), arguments.end());
  how.folder = folder;
  how.memory_kb = most_memory_kb;
  if (obj != nullptr) {
    const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    drawn_size = palette ? PALETTE * sizeof(uint32_t) + pixels : pixels * sizeof(uint32_t);
    how.picture = static_cast<int>(syscall(SYS_memfd_create, "happyapp", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    // Sealed: were it made smaller, reading it would end the screen
    if (how.picture < 0 || ftruncate(how.picture, static_cast<off_t>(drawn_size)) != 0 ||
        fcntl(how.picture, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) != 0) {
      const std::string why = std::strerror(errno);
      if (how.picture >= 0) {
        close(how.picture);
      }
      return "No memory for its picture (" + why + ")";
    }
    void *at = mmap(nullptr, drawn_size, PROT_READ, MAP_SHARED, how.picture, 0);
    shown = Engine2D::create_picture(static_cast<uint32_t>(shown_w), static_cast<uint32_t>(shown_h), LV_COLOR_FORMAT_XRGB8888);
    if (palette && Engine2D::palettes()) {
      numbers = Engine2D::allocate(row_of(width) * static_cast<size_t>(height));
    } else if (shown_w != width && Engine2D::ready()) {
      unscaled = Engine2D::create_picture(static_cast<uint32_t>(width), static_cast<uint32_t>(height), LV_COLOR_FORMAT_XRGB8888);
    }
    if (at == MAP_FAILED || shown == nullptr) {
      close(how.picture);
      if (at != MAP_FAILED) {
        munmap(at, drawn_size);
      }
      return "Not enough memory for its picture";
    }
    drawn = static_cast<const uint32_t *>(at);
    lv_draw_buf_set_flag(shown, LV_IMAGE_FLAGS_MODIFIABLE);
  }
  pid = PluginProcess::start(how, &talk);
  if (how.picture >= 0) {
    close(how.picture);
  }
  if (pid < 0) {
    pid = 0;
    return std::strerror(errno);
  }
  mkdir(links.data.c_str(), 0755);
  asked = false;
  early = nullptr;
  next_picture = 0;
  processor = used = checked = 0;
  heavy = 0;
  last_x = last_y = -1;
  colours.clear();
  say({{"e", "start"}, {"api", 2}, {"width", width}, {"height", height}, {"printing", printing}, {"screen", screen}, {"open", visible},
       {"data", links.data}, {"palette", palette && obj != nullptr}});
  hint_text("Starting...");
  LOG_INFO("plugin app {} started, pid {}", run, pid);
  return "";
}

void PluginApp::end() {
  if (image != nullptr) {
    lv_obj_delete(image);
    image = nullptr;
  }
  Engine2D::wait();  // what it still draws in them
  for (auto **picture : {&shown, &unscaled}) {
    if (*picture != nullptr) {
      lv_draw_buf_destroy(*picture);
      *picture = nullptr;
    }
  }
  if (numbers != nullptr) {
    Engine2D::release(numbers);
    numbers = nullptr;
  }
  if (drawn != nullptr) {
    munmap(const_cast<uint32_t *>(drawn), drawn_size);
    drawn = nullptr;
  }
  talk.close();
  if (pid != 0) {
    links.left(pid);
    pid = 0;
  }
  processor = 0;
  memory_kb = 0;
}

void PluginApp::failed(const std::string &why) {
  end();
  wanted = false;
  LOG_ERROR("plugin app {}: {}", run, why);
  MessageLog::add(run + ": " + why, true);
  hint_text(why + "\nTap to start it again");
  links.tell("exit", why);
}

void PluginApp::gone(const std::string &why) {
  pid = 0;  // nothing left to end
  if (!why.empty()) {
    failed(why);
    return;
  }
  end();
  wanted = false;
  hint_text("It has ended\nTap to start it again");
  links.tell("exit", nullptr);
}

double PluginApp::tend(double now, double look_every) {
  if (!wanted && pid != 0) {
    end();
    hint_text("");
  }
  if (wanted && pid == 0) {
    const std::string wrong = begin();
    if (!wrong.empty()) {
      failed(wrong);
    }
    checked = now;
  }
  double due = INFINITY;
  if (pid == 0) {
    return due;
  }
  if (obj != nullptr && visible && (!asked || !early.is_null())) {
    if (now < next_picture) {
      due = next_picture;
    } else {
      next_picture = now + period();
      if (!early.is_null()) {
        const json op = std::move(early);
        early = nullptr;
        show(op);
        due = next_picture;
      } else {
        asked = true;
        say({{"e", "draw"}});
      }
    }
  }
  if (now - checked >= look_every) {
    const double total = PluginProcess::processor_time(pid);
    processor = std::max(0.0, (total - used) / (now - checked) * 100);
    used = total;
    checked = now;
    memory_kb = PluginProcess::memory_kb(pid);
    // Its page is what one looks at, so then it may, unless Klipper has work
    heavy = processor > MOST_PROCESSOR && (printing || !visible) ? heavy + 1 : 0;
    if (heavy >= HEAVY_FOR) {
      failed("It uses too much of the processor");
      return INFINITY;
    }
    if (memory_kb > most_memory_kb) {
      failed("It uses too much memory");
      return INFINITY;
    }
  }
  return std::min(due, checked + look_every);
}

void PluginApp::heard(const std::vector<json> &lines) {
  for (const auto &line : lines) {
    if (pid == 0) {
      return;
    }
    const auto op = line.is_object() ? line.find("op") : line.end();
    if (op == line.end()) {
      failed("What it says makes no sense");
    } else if (*op == "show") {
      // At most so many a second: one that it was not asked for waits for its turn
      if (asked && early.is_null()) {
        asked = false;
        show(line);
      } else {
        early = early.is_null() ? line : together(early, line);
      }
    } else if (*op == "message") {
      links.tell("message", line.value("value", json()));
    }
  }
}

// Copies what is new, at the size of the screen
void PluginApp::show(const json &op) {
  if (shown == nullptr) {
    return;
  }
  int x1 = 0, y1 = 0, x2 = shown_w, y2 = shown_h;
  // other colours change all of it
  const bool recoloured = palette && !std::equal(colours.begin(), colours.end(), drawn, drawn + PALETTE);
  if (recoloured) {
    colours.assign(drawn, drawn + PALETTE);
  }
  const auto area = op.find("area");
  if (image != nullptr && !recoloured && area != op.end() && area->is_array() && area->size() == 4 &&
      std::all_of(area->begin(), area->end(), [](const json &v) { return v.is_number(); })) {
    const auto at = [&area](size_t i) { return std::clamp((*area)[i].get<double>(), -1e5, 1e5); };
    const double sx = static_cast<double>(shown_w) / width, sy = static_cast<double>(shown_h) / height;
    x1 = std::clamp(static_cast<int>(std::floor(at(0) * sx)), 0, shown_w);
    y1 = std::clamp(static_cast<int>(std::floor(at(1) * sy)), 0, shown_h);
    x2 = std::clamp(static_cast<int>(std::ceil((at(0) + at(2)) * sx)), x1, shown_w);
    y2 = std::clamp(static_cast<int>(std::ceil((at(1) + at(3)) * sy)), y1, shown_h);
  }
  if (x1 == x2 || y1 == y2) {
    return;
  }
  Engine2D::wait();  // the last one may still be on its way from here to there
  if (!enlarge()) {
    copy(x1, y1, x2, y2);
  }
  if (image == nullptr) {
    image = lv_image_create(obj);
    lv_obj_set_clickable(image, false);
    lv_obj_set_ignore_layout(image, true);
    lv_image_set_src(image, shown);
    hint_text("");
    return;
  }
  lv_area_t changed = {image->coords.x1 + x1, image->coords.y1 + y1, image->coords.x1 + x2 - 1, image->coords.y1 + y2 - 1};
  lv_obj_invalidate_area(image, &changed);
}

// By the 2D engine, all of it: a part would take no less of the processor's time
bool PluginApp::enlarge() {
  if (numbers != nullptr) {
    const auto *from = reinterpret_cast<const uint8_t *>(drawn + PALETTE);
    const size_t row = row_of(width);
    for (int y = 0; y < height; y++) {
      std::memcpy(numbers + static_cast<size_t>(y) * row, from + static_cast<size_t>(y) * static_cast<size_t>(width), static_cast<size_t>(width));
    }
    if (Engine2D::scale(numbers, width, height, static_cast<uint32_t>(row), colours.data(), shown)) {
      return true;
    }
    Engine2D::release(numbers);
    numbers = nullptr;
  }
  if (unscaled == nullptr) {
    return false;
  }
  for (int y = 0; y < height; y++) {
    read_row(y, reinterpret_cast<uint32_t *>(unscaled->data + static_cast<size_t>(y) * unscaled->header.stride));
  }
  if (Engine2D::scale(unscaled, shown, smooth)) {
    return true;
  }
  lv_draw_buf_destroy(unscaled);
  unscaled = nullptr;
  return false;
}

void PluginApp::read_row(int y, uint32_t *to) const {
  const size_t w = static_cast<size_t>(width), at = static_cast<size_t>(y) * w;
  if (palette) {
    const auto *from = reinterpret_cast<const uint8_t *>(drawn + PALETTE) + at;
    std::transform(from, from + w, to, [this](uint8_t number) { return colours[number]; });
  } else {
    std::memcpy(to, drawn + at, w * sizeof(uint32_t));
  }
}

void PluginApp::copy(int x1, int y1, int x2, int y2) {
  int before = -1;
  const uint32_t *made = nullptr;
  std::vector<uint32_t> coloured(palette ? static_cast<size_t>(width) : 0);
  for (int y = y1; y < y2; y++) {
    const int row = shown_h == height ? y : y * height / shown_h;
    const uint32_t *from = palette ? coloured.data() : drawn + static_cast<size_t>(row) * static_cast<size_t>(width);
    auto *to = reinterpret_cast<uint32_t *>(shown->data + static_cast<size_t>(y) * shown->header.stride);
    if (palette && row != before) {
      read_row(row, coloured.data());
    }
    if (row == before) {
      std::memcpy(to + x1, made + x1, static_cast<size_t>(x2 - x1) * sizeof(uint32_t));
    } else if (columns.empty()) {
      std::memcpy(to + x1, from + x1, static_cast<size_t>(x2 - x1) * sizeof(uint32_t));
    } else {
      for (int x = x1; x < x2; x++) {
        to[x] = from[columns[static_cast<size_t>(x)]];
      }
    }
    before = row;
    made = to;
  }
}

void PluginApp::touched(lv_event_t *e) {
  const auto code = lv_event_get_code(e);
  if (pid == 0) {
    if (code == LV_EVENT_CLICKED) {
      start();
    }
    return;
  }
  if (code == LV_EVENT_CLICKED || fingers) {
    return;
  }
  lv_point_t finger;
  lv_indev_get_point(lv_indev_active(), &finger);
  const lv_point_t at = in_picture(finger);
  if (code == LV_EVENT_PRESSING && ((at.x == last_x && at.y == last_y) || !talk.out.empty())) {
    return;  // held, or it has not read where the finger was before
  }
  last_x = at.x;
  last_y = at.y;
  say_touch(0, finger, code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING);
}

lv_point_t PluginApp::in_picture(const lv_point_t &at) const {
  return {std::clamp((at.x - obj->coords.x1) * width / shown_w, 0, width - 1),
          std::clamp((at.y - obj->coords.y1) * height / shown_h, 0, height - 1)};
}

void PluginApp::say_touch(int finger, const lv_point_t &on_screen, bool down) {
  const lv_point_t at = in_picture(on_screen);
  say({{"e", "touch"}, {"finger", finger}, {"x", at.x}, {"y", at.y}, {"down", down}});
}
#endif
