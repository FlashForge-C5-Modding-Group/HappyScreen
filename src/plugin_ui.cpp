#ifdef HAPPY_PLUGINS
#include "plugin_ui.h"
#include "icons.h"
#include "plugin_app.h"
#include "plugin_stage.h"
#include "preview.h"
#include "setting_panel.h"  // create_setting_row, take_line
#include "theme.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <unistd.h>

using namespace Theme;

static constexpr int GRAPH_POINTS = 120;
static constexpr double TENTHS = 10;  // a chart has whole numbers only
static constexpr size_t MOST_LINES = 200;

static const lv_image_dsc_t *icon_of(const std::string &name) {
  static const struct {
    const char *name;
    const lv_image_dsc_t *icon;
  } icons[] = {
    {"plugin", Icons::NAV_TOOLS}, {"bed", Icons::BED}, {"nozzle", Icons::EXTRUDER}, {"heater", Icons::HEATER},
    {"cooldown", Icons::COOLDOWN_IMG}, {"fan", Icons::FAN}, {"light", Icons::LIGHT_IMG}, {"home", Icons::NAV_HOME},
    {"move", Icons::MOVE}, {"spool", Icons::NAV_SPOOL}, {"print", Icons::PRINT}, {"pause", Icons::PAUSE_IMG},
    {"resume", Icons::RESUME}, {"cancel", Icons::CANCEL}, {"layers", Icons::LAYERS_IMG}, {"clock", Icons::CLOCK_IMG},
    {"hourglass", Icons::HOURGLASS}, {"speed", Icons::SPEED_UP_IMG}, {"flow", Icons::FLOW_UP_IMG},
    {"tune", Icons::FINE_TUNE_IMG}, {"console", Icons::NAV_CONSOLE}, {"switches", Icons::NAV_SWITCHES},
    {"screen", Icons::GUI_IMG}, {"info", Icons::INFO_IMG}, {"refresh", Icons::REFRESH_IMG}, {"egg", Icons::EGG},
    {"infinity", Icons::INFINITY_IMG}, {"load", Icons::LOAD_FILAMENT_IMG}, {"unload", Icons::UNLOAD_FILAMENT_IMG},
    {"power", Icons::SHUTDOWN_IMG}, {"sd", Icons::SD_IMG}};
  for (const auto &icon : icons) {
    if (name == icon.name) {
      return icon.icon;
    }
  }
  return Icons::NAV_TOOLS;
}

// A plugin's words are not the interface's: they are not looked up in a translation.
static void show_text(lv_obj_t *label, const std::string &text) {
  if (text != lv_label_get_text(label)) {
    (lv_label_set_text)(label, text.c_str());
    lv_obj_send_event(label, LV_EVENT_REFRESH, nullptr);
  }
}

std::string PluginUi::text_of(const json &value) {
  if (value.is_string()) {
    return value.get<std::string>();
  }
  if (value.is_boolean()) {
    return value.get<bool>() ? "On" : "Off";
  }
  if (value.is_number()) {
    return fmt::format("{:.6g}", value.get<double>());
  }
  return "";
}

std::string PluginUi::format(const json &value, const std::string &format) {
  if (format.empty() || value.is_null()) {
    return value.is_null() ? "-" : text_of(value);
  }
  std::string out;
  for (size_t i = 0; i < format.size(); i++) {
    if (format[i] != '%') {
      out += format[i];
      continue;
    }
    if (++i < format.size() && format[i] == '%') {
      out += '%';
      continue;
    }
    int decimals = 0;
    while (i < format.size() && (format[i] == '.' || std::isdigit(static_cast<unsigned char>(format[i])))) {
      decimals = std::isdigit(static_cast<unsigned char>(format[i])) ? std::min(6, format[i] - '0') : 0;
      i++;
    }
    const bool figure = i < format.size() && (format[i] == 'f' || format[i] == 'd');
    out += figure && value.is_number() ? fmt::format("{:.{}f}", value.get<double>(), decimals) : text_of(value);
  }
  return out;
}

lv_color_t PluginUi::colour_of(const std::string &text, lv_color_t usual) {
  if (text.size() == 7 && text[0] == '#' && text.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos) {
    return lv_color_hex(static_cast<uint32_t>(std::stoul(text.substr(1), nullptr, 16)));
  }
  const struct {
    const char *name;
    lv_color_t colour;
  } names[] = {{"accent", theme_primary()}, {"second", theme_secondary()}, {"heat", heat_colour()}, {"text", col(TEXT)},
               {"dim", col(TEXT_DIM)}, {"danger", col(DANGER)}, {"warning", col(WARNING)}, {"success", col(SUCCESS)},
               {"info", col(INFO)}, {"card", col(RAISED)}, {"surface", col(SURFACE)}, {"page", col(BG)}};
  for (const auto &name : names) {
    if (text == name.name) {
      return name.colour;
    }
  }
  return usual;
}

std::string PluginUi::file_in(const std::string &folder, const std::string &name) {
  const std::string path = folder + "/" + name;
  return name.empty() || name[0] == '/' || name.find("..") != std::string::npos || access(path.c_str(), R_OK) != 0 ? "" : path;
}

PluginUi::Item::~Item() {
  if (sampler != nullptr) {
    lv_timer_delete(sampler);
  }
  if (kind == "tile") {
    ui->home.remove(key);
    ui->home.remove_control(key);
    lv_obj_delete(twin->get_container());
  }
  stage.reset();
  app.reset();
  // what is on a page goes with it, and is destroyed after the page only when
  // everything goes: see ~PluginUi and remove()
  if (obj != nullptr) {
    lv_obj_delete(obj);
  }
}

// What a page has for something that fills it
static lv_point_t room_of(bool full) {
  const int32_t w = lv_display_get_horizontal_resolution(nullptr), h = lv_display_get_vertical_resolution(nullptr);
  return full ? lv_point_t{w, h} : lv_point_t{w - 2 * gap(), h - scale_r(34) - 2 * gap()};
}

PluginUi::PluginUi(std::string p, std::string f, PluginHome &h, Links l)
  : plugin(std::move(p)), folder(std::move(f)), home(h), links(std::move(l)) {}

PluginUi::~PluginUi() {
  while (!items.empty()) {
    items.erase(std::prev(items.end()));  // what is on something before that
  }
}

void PluginUi::tell(const Item &item, const char *event, json value) {
  if (item.events.count(event) != 0) {
    links.emit({{"e", event}, {"id", item.id}, {"value", std::move(value)}});
  }
}

std::string PluginUi::apply(const json &op) {
  const std::string what = op.value("op", "");
  const int id = op.value("id", 0);
  const auto props_at = op.find("props");
  const json props = props_at != op.end() && props_at->is_object() ? *props_at : json::object();
  if (what == "new") {
    return create(id, op.value("kind", ""), op.value("parent", 0), props);
  }
  const auto on_stage = stage_of.find(id);
  if (on_stage != stage_of.end()) {
    auto &stage = *items.at(on_stage->second)->stage;
    if (what == "set") {
      stage.set(id, props);
    } else if (what == "animate") {
      stage.animate(id, op.value("to", json::object()), op.value("ms", 300));
    } else if (what == "remove") {
      stage.remove(id);
      stage_of.erase(on_stage);
    }
    return "";
  }
  const auto it = items.find(id);
  if (it == items.end()) {
    return what == "remove" ? "" : what + " of something that is not there";
  }
  if (what == "set") {
    return set(*it->second, props);
  }
  if (it->second->app != nullptr) {
    auto &app = *it->second->app;
    if (what == "send") {
      return app.send(op.value("value", json()));
    }
    if (what == "start" || what == "stop") {
      what == "start" ? app.start() : app.stop();
      return "";
    }
  }
  if (what == "remove") {
    remove(id);
  } else if (what == "open") {
    open(*it->second);
  } else if (what == "close") {
    close(*it->second);
  } else {
    return "cannot " + what + " a " + it->second->kind;
  }
  return "";
}

void PluginUi::remove(int id) {
  std::vector<int> on_it;
  for (const auto &item : items) {
    if (item.second->parent == id) {
      on_it.push_back(item.first);
    }
  }
  for (const int child : on_it) {
    remove(child);
  }
  for (auto it = stage_of.begin(); it != stage_of.end();) {
    it = it->second == id ? stage_of.erase(it) : std::next(it);
  }
  items.erase(id);
}

// A line of a page: full width, or its share of a row.
lv_obj_t *PluginUi::line(lv_obj_t *parent) {
  auto *box = create_row(parent);
  lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, gap() / 2, 0);
  return box;
}

std::string PluginUi::create(int id, const std::string &kind, int parent_id, const json &props) {
  if (items.count(id) != 0 || stage_of.count(id) != 0) {
    return "id " + std::to_string(id) + " is there already";
  }
  if (items.size() >= MOST) {
    return "too many things on the screen";
  }
  auto item = std::make_unique<Item>();
  item->ui = this;
  item->id = id;
  item->parent = parent_id;
  Item &made = *item;
  if (kind == "tile") {
    const std::string wrong = create_tile(made, props);
    if (!wrong.empty()) {
      return wrong;
    }
    items[id] = std::move(item);
    return set(made, props);
  }
  if (kind == "page") {
    made.kind = kind;
    create_page(made, props);
    items[id] = std::move(item);
    return set(made, props);
  }
  if (kind == "app" && parent_id == 0) {
    return create_app(std::move(item), nullptr, props);
  }

  const auto on = items.find(parent_id);
  if (on == items.end()) {
    return "a " + kind + " has to be on a page";
  }
  if (on->second->stage != nullptr) {
    if (kind != "rect" && kind != "circle" && kind != "text" && kind != "image") {
      return "a " + kind + " cannot be on a stage";
    }
    const std::string wrong = on->second->stage->add(id, kind, props);
    if (wrong.empty()) {
      stage_of[id] = parent_id;
    }
    return wrong;
  }
  auto *parent = on->second->body;
  if (parent == nullptr) {
    return "a " + kind + " cannot be on a " + on->second->kind;
  }
  if (kind == "app") {
    if (on->second->kind != "page") {
      return "an app has to be on a page";
    }
    const bool open = on->second->open;
    const std::string wrong = create_app(std::move(item), on->second.get(), props);
    if (wrong.empty() && open) {
      made.app->open(true);
    }
    return wrong;
  }
  made.kind = kind;
  const bool in_row = on->second->kind == "row";
  const auto words = [&props](const char *key) { return text_of(props.value(key, json())); };
  const auto figure_line = [&](lv_obj_t *box) {  // its name, and its value at the right
    auto *line = create_row(box);
    lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    auto *name = lv_label_create(line);
    show_text(name, words("text"));
    lv_obj_set_flex_grow(name, 1);
    made.value = lv_label_create(line);
    show_text(made.value, "");
  };

  if (kind == "text") {
    made.obj = made.value = lv_label_create(parent);
    lv_obj_set_width(made.obj, LV_PCT(100));
  } else if (kind == "button") {
    made.obj = create_text_btn(parent, "", [](lv_event_t *e) {
      auto *self = static_cast<Item *>(lv_event_get_user_data(e));
      self->ui->tell(*self, "tap");
    }, &made);
    lv_obj_set_size(made.obj, LV_PCT(100), scale_r(38));
    made.value = lv_obj_get_child(made.obj, 0);
  } else if (kind == "switch") {
    const std::string detail = words("detail");
    made.obj = create_setting_row(parent, words("text").c_str(), detail.empty() ? nullptr : detail.c_str());
    made.control = lv_switch_create(made.obj);
    lv_obj_set_size(made.control, scale_r(44), scale_r(24));
    if (!in_row) {
      take_line(made.control);
    }
    lv_obj_add_event_cb(made.control, [](lv_event_t *e) {
      auto *self = static_cast<Item *>(lv_event_get_user_data(e));
      self->ui->tell(*self, "change", lv_obj_has_state(self->control, LV_STATE_CHECKED));
    }, LV_EVENT_VALUE_CHANGED, &made);
  } else if (kind == "slider" || kind == "bar") {
    made.obj = line(parent);
    lv_obj_add_style(made.obj, &styles().panel, 0);
    lv_obj_set_style_pad_all(made.obj, 2 * gap(), 0);
    figure_line(made.obj);
    made.low = props.value("min", json(0)).is_number() ? props.value("min", 0.0) : 0;
    made.high = props.value("max", json(100)).is_number() ? props.value("max", 100.0) : 100;
    if (kind == "slider") {
      made.control = lv_slider_create(made.obj);
      lv_obj_set_size(made.control, LV_PCT(100), slider_h());
      lv_slider_set_range(made.control, 0, 1000);
      for (const auto code : {LV_EVENT_VALUE_CHANGED, LV_EVENT_RELEASED}) {
        lv_obj_add_event_cb(made.control, [](lv_event_t *e) {
          auto *self = static_cast<Item *>(lv_event_get_user_data(e));
          const double part = lv_slider_get_value(self->control) / 1000.0;
          const double range = self->high - self->low;
          const double rounding = std::fabs(range) > 20 ? 1 : 100;
          const double now = std::round((self->low + part * range) * rounding) / rounding;
          show_text(self->value, format(now, self->format));
          if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
            self->ui->tell(*self, "change", now);  // once, where it was left
          }
        }, code, &made);
      }
    } else {
      made.control = lv_bar_create(made.obj);
      lv_obj_set_size(made.control, LV_PCT(100), scale_r(10));
      lv_bar_set_range(made.control, 0, 1000);
    }
  } else if (kind == "list") {
    made.obj = made.control = lv_table_create(parent);
    lv_obj_set_width(made.obj, LV_PCT(100));
    lv_table_set_column_count(made.obj, 1);
    fill_table_width(made.obj);
    lv_obj_add_event_cb(made.obj, [](lv_event_t *e) {
      auto *self = static_cast<Item *>(lv_event_get_user_data(e));
      uint32_t row = 0, column = 0;
      lv_table_get_selected_cell(self->control, &row, &column);
      if (row != LV_TABLE_CELL_NONE) {
        self->ui->tell(*self, "tap", row + 1);
      }
    }, LV_EVENT_VALUE_CHANGED, &made);
  } else if (kind == "image") {
    made.obj = create_row(parent);
    lv_obj_set_size(made.obj, LV_PCT(100), scale_r(std::clamp(props.value("height", 100), 10, 400)));
    made.control = lv_image_create(made.obj);
    lv_obj_center(made.control);
  } else if (kind == "row") {
    made.obj = made.body = create_row(parent);
    lv_obj_set_size(made.obj, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(made.obj, LV_FLEX_FLOW_ROW);
  } else if (kind == "column") {
    made.obj = made.body = create_row(parent);
    lv_obj_set_size(made.obj, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(made.obj, LV_FLEX_FLOW_COLUMN);
  } else if (kind == "graph") {
    create_graph(made, parent, props);
  } else if (kind == "stage") {
    made.stage = std::make_unique<PluginStage>(parent, room_of(on->second->full), props, folder, [this, id](json event) {
      event["id"] = id;
      links.emit(std::move(event));
    });
    made.obj = made.stage->get_container();
    made.stage->set_printing(printing);
    made.stage->run(on->second->open);
  } else {
    return "there is no " + (kind.empty() ? std::string("such thing") : kind);
  }
  if (in_row) {
    lv_obj_set_width(made.obj, 0);
    lv_obj_set_flex_grow(made.obj, 1);
  }
  items[id] = std::move(item);
  return set(made, props);
}

std::string PluginUi::create_app(std::unique_ptr<Item> item, const Item *page, const json &props) {
  const std::string wrong = PluginApp::wrong_with(props, folder);
  if (!wrong.empty()) {
    return wrong;
  }
  Item &made = *item;
  made.kind = "app";
  made.app = std::make_unique<PluginApp>(page != nullptr ? page->body : nullptr, room_of(page != nullptr && page->full), props, folder, PluginApp::Links{
      [&made](const char *event, json value) { made.ui->tell(made, event, std::move(value)); }, links.wake, links.left, links.data});
  made.obj = made.app->get_container();
  made.app->set_printing(printing);
  made.app->set_screen(screen);
  items[made.id] = std::move(item);
  links.wake();
  return set(made, props);
}

std::vector<PluginApp *> PluginUi::apps() const {
  std::vector<PluginApp *> all;
  for (const auto &item : items) {
    if (item.second->app != nullptr) {
      all.push_back(item.second->app.get());
    }
  }
  return all;
}

std::string PluginUi::create_tile(Item &item, const json &props) {
  item.name = text_of(props.value("title", json(plugin)));
  std::string key = text_of(props.value("id", json("tile")));
  if (key.empty() || key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos) {
    return "a tile's id has small letters, digits, - and _ only";
  }
  key = "plugin." + plugin + "." + key;
  for (const auto &other : items) {
    if (other.second->key == key) {
      return "two tiles with the same id: give each its own";
    }
  }
  const auto *icon = icon_of(props.value("icon", json("plugin")).is_string() ? props.value("icon", "plugin") : "plugin");
  const auto tapped = [](lv_event_t *e) {
    auto *self = static_cast<Item *>(lv_event_get_user_data(e));
    const auto page = self->ui->items.find(self->page);
    if (page != self->ui->items.end() && page->second->kind == "page") {
      self->ui->open(*page->second);
    }
    self->ui->tell(*self, "tap");
  };
  item.key = key;
  item.kind = "tile";
  for (auto *made : {&item.button, &item.twin}) {
    *made = std::make_unique<ButtonContainer>(home.shelf, icon, item.name.c_str(), tapped, &item);
    (*made)->use_widget(colour_of(text_of(props.value("colour", json())), theme_primary()));
  }
  item.obj = item.button->get_container();
  const int cols = std::clamp(props.value("cols", 1), 1, 2), rows = std::clamp(props.value("rows", 1), 1, 2);
  home.add({item.key.c_str(), item.name.c_str(), item.obj, cols, rows, icon});
  home.add_control(item.key, item.twin->get_container());
  return "";
}

void PluginUi::create_page(Item &item, const json &props) {
  item.full = props.value("full", json()) == true;
  item.obj = create_screen(NULL);
  lv_obj_set_hidden(item.obj, true);
  item.button = std::make_unique<ButtonContainer>(item.obj, Icons::BACK, "", [](lv_event_t *e) {
    auto *self = static_cast<Item *>(lv_event_get_user_data(e));
    self->ui->close(*self);
  }, &item);
  item.button->use_header(text_of(props.value("title", json(plugin))).c_str());
  item.body = create_row(item.obj);
  style_subpage(item.obj, item.body);
  lv_obj_set_flex_flow(item.body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(item.body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  manage_scroll(item.body);
  if (!item.full) {
    return;
  }
  // Nothing of the screen's own but a small way out, over whatever the plugin has there
  lv_obj_set_hidden(item.button->get_container(), true);
  lv_obj_set_style_pad_all(item.body, 0, 0);
  lv_obj_set_flex_align(item.body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *leave = create_text_btn(item.obj, LV_SYMBOL_CLOSE, [](lv_event_t *e) {
    auto *self = static_cast<Item *>(lv_event_get_user_data(e));
    self->ui->close(*self);
  }, &item);
  lv_obj_set_floating(leave, true);
  lv_obj_set_size(leave, scale_r(28), scale_r(28));
  lv_obj_align(leave, LV_ALIGN_TOP_LEFT, gap() / 2, gap() / 2);
  lv_obj_set_style_bg_opa(leave, LV_OPA_50, 0);
  lv_obj_set_ext_click_area(leave, gap());
}

// The values come by themselves and are kept here: the plugin only says which.
void PluginUi::create_graph(Item &item, lv_obj_t *parent, const json &props) {
  item.obj = line(parent);
  lv_obj_add_style(item.obj, &styles().panel, 0);
  lv_obj_set_style_pad_all(item.obj, 2 * gap(), 0);
  auto *legend = create_row(item.obj);
  lv_obj_set_size(legend, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(legend, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(legend, 3 * gap(), 0);
  item.control = lv_chart_create(item.obj);
  lv_obj_add_style(item.control, &styles().row, 0);
  lv_obj_set_size(item.control, LV_PCT(100), scale_r(std::clamp(props.value("height", 110), 30, 400)));
  lv_obj_set_style_border_side(item.control, LV_BORDER_SIDE_NONE, 0);
  lv_obj_set_style_size(item.control, 0, 0, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(item.control, 1, LV_PART_MAIN);
  lv_obj_set_style_line_color(item.control, col(RAISED), LV_PART_MAIN);
  lv_obj_set_style_line_width(item.control, scale_r(1) + 1, LV_PART_ITEMS);
  lv_obj_set_clickable(item.control, false);
  lv_chart_set_div_line_count(item.control, 4, 0);
  lv_chart_set_point_count(item.control, GRAPH_POINTS);
  item.fixed_range = props.contains("min") && props.contains("max");
  if (item.fixed_range) {
    lv_chart_set_axis_range(item.control, LV_CHART_AXIS_PRIMARY_Y, static_cast<int32_t>(props.value("min", 0.0) * TENTHS),
                            static_cast<int32_t>(props.value("max", 100.0) * TENTHS));
  }
  const lv_color_t usual[] = {theme_primary(), col(WARNING), col(SUCCESS), col(DANGER), theme_secondary(), col(INFO)};
  const json lines = props.value("series", json::array());
  for (size_t i = 0; i < std::min<size_t>(lines.size(), 6); i++) {
    const json &line = lines[i];
    const lv_color_t colour = colour_of(text_of(line.value("colour", json())), usual[i]);
    item.series.push_back(lv_chart_add_series(item.control, colour, LV_CHART_AXIS_PRIMARY_Y));
    item.latest.push_back(NAN);
    item.formats.push_back(line.value("format", "%.0f"));
    auto *figure = lv_label_create(legend);
    lv_obj_set_style_text_color(figure, colour, 0);
    show_text(figure, text_of(line.value("name", json())));
    lv_obj_set_user_data(figure, nullptr);
    item.figures.push_back(figure);
    if (line.contains("object")) {
      bind(item, "series:" + std::to_string(i), line);
    }
  }
  const double span = std::clamp(props.value("span", 300.0), 10.0, 86400.0);
  item.sampler = lv_timer_create([](lv_timer_t *t) {
    auto *self = static_cast<Item *>(lv_timer_get_user_data(t));
    self->ui->sample(*self);
  }, static_cast<uint32_t>(span * 1000 / GRAPH_POINTS), &item);
}

void PluginUi::sample(Item &item) {
  double low = INFINITY, high = -INFINITY;
  for (size_t i = 0; i < item.series.size(); i++) {
    lv_chart_set_next_value(item.control, item.series[i],
                            std::isnan(item.latest[i]) ? LV_CHART_POINT_NONE : static_cast<int32_t>(item.latest[i] * TENTHS));
    const int32_t *values = lv_chart_get_series_y_array(item.control, item.series[i]);
    for (int k = 0; !item.fixed_range && k < GRAPH_POINTS; k++) {
      if (values[k] != LV_CHART_POINT_NONE) {
        low = std::min(low, static_cast<double>(values[k]));
        high = std::max(high, static_cast<double>(values[k]));
      }
    }
  }
  if (!item.fixed_range && low <= high) {
    const double room = std::max(TENTHS, (high - low) * 0.1);
    lv_chart_set_axis_range(item.control, LV_CHART_AXIS_PRIMARY_Y, static_cast<int32_t>(low - room),
                            static_cast<int32_t>(high + room));
  }
}

void PluginUi::bind(Item &item, const std::string &property, const json &from) {
  item.bindings.erase(std::remove_if(item.bindings.begin(), item.bindings.end(),
                                     [&](const Binding &b) { return b.property == property; }), item.bindings.end());
  Binding b;
  b.property = property;
  const auto text = [&from](const char *key) { return text_of(from.value(key, json())); };
  b.object = text("object");
  b.field = text("field");
  b.of = text("of");
  b.format = text("format");
  b.scale = from.value("scale", json(1)).is_number() ? from.value("scale", 1.0) : 1;
  b.offset = from.value("offset", json(0)).is_number() ? from.value("offset", 0.0) : 0;
  if (!b.object.empty()) {
    item.bindings.push_back(std::move(b));
  }
}

void PluginUi::set_value(Item &item, const json &value) {
  if (item.kind == "switch") {
    if (value == true || (value.is_number() && value.get<double>() > 0)) {
      lv_obj_add_state(item.control, LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(item.control, LV_STATE_CHECKED);
    }
    return;
  }
  if (item.kind == "slider" || item.kind == "bar") {
    if (item.kind == "slider" && lv_slider_is_dragged(item.control)) {
      return;  // the finger's is the later one
    }
    show_text(item.value, format(value, item.format));
    if (value.is_number() && item.high != item.low) {
      const double part = std::clamp((value.get<double>() - item.low) / (item.high - item.low), 0.0, 1.0);
      if (item.kind == "slider") {
        lv_slider_set_value(item.control, static_cast<int32_t>(part * 1000), LV_ANIM_OFF);
      } else {
        lv_bar_set_value(item.control, static_cast<int32_t>(part * 1000), LV_ANIM_ON);
      }
    }
    return;
  }
  const std::string text = format(value, item.format);
  if (item.kind == "tile") {
    set_tile_text(item, text);
  } else if (item.value != nullptr) {
    show_text(item.value, text);
  }
}

void PluginUi::set_tile_text(Item &item, const std::string &text) {
  item.button->set_value(text.c_str());
  item.twin->set_value(text.c_str());
}

void PluginUi::set_progress(lv_obj_t *tile, lv_obj_t *&bar, const json &value) {
  if (bar == nullptr) {
    bar = lv_bar_create(tile);
    lv_obj_set_size(bar, LV_PCT(100), scale_r(4));
    lv_obj_align(bar, LV_ALIGN_CENTER, 0, scale_r(2));
    lv_obj_set_style_bg_color(bar, col(ON_PRIMARY), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_20, 0);
    lv_obj_set_style_bg_color(bar, col(ON_PRIMARY), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_dir(bar, LV_GRAD_DIR_NONE, LV_PART_INDICATOR);
    lv_obj_set_clickable(bar, false);
    lv_bar_set_range(bar, 0, 1000);
  }
  lv_obj_set_hidden(bar, !value.is_number());
  if (value.is_number()) {
    lv_bar_set_value(bar, static_cast<int32_t>(std::clamp(value.get<double>(), 0.0, 1.0) * 1000), LV_ANIM_ON);
  }
}

std::string PluginUi::set(Item &item, const json &props) {
  // first what the others are shown with
  if (props.contains("format")) {
    item.format = text_of(props["format"]);
  }
  for (auto it = props.begin(); it != props.end(); ++it) {
    const std::string &key = it.key();
    const json &value = it.value();
    if (key == "events") {
      for (const auto &event : value) {
        item.events.insert(text_of(event));
      }
    } else if (key == "bind") {
      for (auto b = value.begin(); b != value.end(); ++b) {
        if (b.value().is_object()) {
          bind(item, b.key(), b.value());
        }
      }
    } else if (key == "hidden") {
      if (item.kind == "page") {
        value == true ? close(item) : open(item);
      } else if (item.kind != "tile" && item.obj != nullptr) {
        lv_obj_set_hidden(item.obj, value == true);
      }
    } else if (key == "value") {
      set_value(item, value);
    } else if (key == "text" && (item.kind == "text" || item.kind == "button")) {
      show_text(item.value, text_of(value));
    } else if (key == "title" && item.kind == "page") {
      item.button->set_label(text_of(value).c_str());
    } else if (key == "page" && value.is_number_integer()) {
      item.page = value.get<int>();
    } else if (key == "colour") {
      const lv_color_t colour = colour_of(text_of(value), theme_primary());
      if (item.kind == "text") {
        lv_obj_set_style_text_color(item.obj, colour, 0);
      } else if (item.kind == "tile") {
        item.button->tint(colour);
        item.twin->tint(colour);
      } else if (item.kind == "button") {
        paint(item.obj, colour);
      } else if (item.kind == "bar" || item.kind == "slider") {
        lv_obj_set_style_bg_color(item.control, colour, LV_PART_INDICATOR);
      }
    } else if (key == "size" && item.kind == "text" && value.is_number()) {
      lv_obj_set_style_text_font(item.obj, scale_font(std::clamp(value.get<int>(), 8, 40)), 0);
    } else if (key == "align" && item.kind == "text") {
      lv_obj_set_style_text_align(item.obj, value == "center" ? LV_TEXT_ALIGN_CENTER : value == "right" ? LV_TEXT_ALIGN_RIGHT
                                                                                                        : LV_TEXT_ALIGN_LEFT, 0);
    } else if (key == "args" && item.app != nullptr) {
      item.app->set_arguments(value);
    } else if (key == "disabled" && item.kind == "button") {
      value == true ? lv_obj_add_state(item.obj, LV_STATE_DISABLED) : lv_obj_remove_state(item.obj, LV_STATE_DISABLED);
    } else if (key == "lines" && item.kind == "tile") {
      std::string names, figures;
      for (const auto &line : value) {
        if (line.is_array() && line.size() >= 2) {
          names += (names.empty() ? "" : "\n") + text_of(line[0]);
          figures += (figures.empty() ? "" : "\n") + text_of(line[1]);
        }
      }
      item.button->set_values(names, figures);
      item.twin->set_values(names, figures);
    } else if (key == "progress" && item.kind == "tile") {
      set_progress(item.obj, item.control, value);
      set_progress(item.twin->get_container(), item.twin_bar, value);
    } else if (key == "items" && item.kind == "list") {
      const auto count = static_cast<uint32_t>(std::min(value.size(), MOST_LINES));
      lv_table_set_row_count(item.obj, std::max<uint32_t>(1, count));
      for (uint32_t row = 0; row < std::max<uint32_t>(1, count); row++) {
        (lv_table_set_cell_value)(item.obj, row, 0, row < count ? text_of(value[row]).c_str() : "");
      }
    } else if (key == "file" && item.kind == "image") {
      const std::string file = file_in(folder, text_of(value));
      if (file.empty()) {
        return "there is no picture " + text_of(value);
      }
      lv_obj_update_layout(item.obj);
      Preview::show(item.control, file, lv_display_get_horizontal_resolution(nullptr) - 2 * gap(), lv_obj_get_height(item.obj));
    } else if (key == "push" && item.kind == "graph") {
      for (size_t i = 0; i < std::min(value.size(), item.latest.size()); i++) {
        item.latest[i] = value[i].is_number() ? value[i].get<double>() : static_cast<double>(NAN);
      }
    }
  }
  if (item.stage != nullptr) {
    item.stage->set(props);
  }
  return "";
}

void PluginUi::objects(Wanted &wanted) const {
  for (const auto &item : items) {
    for (const auto &b : item.second->bindings) {
      auto &fields = wanted[b.object];
      fields.insert(b.field.substr(0, b.field.find('/')));
      if (!b.of.empty()) {
        fields.insert(b.of.substr(0, b.of.find('/')));
      }
    }
  }
}

// "homing_origin/2" is the third of a list
static const nlohmann::json *field_of(const nlohmann::json &values, const std::string &path) {
  const nlohmann::json *at = &values;
  for (size_t start = 0; start <= path.size();) {
    const size_t end = std::min(path.find('/', start), path.size());
    const std::string key = path.substr(start, end - start);
    if (at->is_object()) {
      const auto it = at->find(key);
      if (it == at->end()) {
        return nullptr;
      }
      at = &*it;
    } else if (at->is_array() && !key.empty() && key.size() < 5 && key.find_first_not_of("0123456789") == std::string::npos &&
               std::stoul(key) < at->size()) {
      at = &(*at)[std::stoul(key)];
    } else {
      return nullptr;
    }
    start = end + 1;
  }
  return at;
}

void PluginUi::show_values(const std::string &object, const json &values) {
  for (const auto &entry : items) {
    Item &item = *entry.second;
    for (const auto &b : item.bindings) {
      if (b.object != object) {
        continue;
      }
      const json *found = field_of(values, b.field);
      json value = found != nullptr ? *found : json();
      if (value.is_number()) {
        double now = value.get<double>();
        if (!b.of.empty()) {
          const json *whole = field_of(values, b.of);
          now = whole != nullptr && whole->is_number() && whole->get<double>() != 0 ? now / whole->get<double>() : 0;
        }
        value = now * b.scale + b.offset;
      }
      if (b.property.rfind("series:", 0) == 0) {
        const size_t i = std::stoul(b.property.substr(7));
        item.latest[i] = value.is_number() ? value.get<double>() : static_cast<double>(NAN);
        if (lv_obj_get_user_data(item.figures[i]) == nullptr) {  // its name stays before the value
          lv_obj_set_user_data(item.figures[i], item.figures[i]);
          item.formats[i] = std::string(lv_label_get_text(item.figures[i])) + "  " + item.formats[i];
        }
        show_text(item.figures[i], format(value, item.formats[i]));
      } else if (b.property == "value" || b.property == "text") {
        const std::string text = format(value, b.format.empty() ? item.format : b.format);
        if (item.kind == "tile" || item.kind == "text" || item.kind == "button") {
          item.kind == "tile" ? set_tile_text(item, text) : show_text(item.value, text);
        } else {
          item.format = b.format.empty() ? item.format : b.format;
          set_value(item, value);
        }
      } else {
        set(item, {{b.property, value}});
      }
    }
  }
}

void PluginUi::set_printing(bool on) {
  printing = on;
  for (const auto &item : items) {
    if (item.second->stage != nullptr) {
      item.second->stage->set_printing(on);
    }
    if (item.second->app != nullptr) {
      item.second->app->set_printing(on);
    }
  }
}

void PluginUi::set_screen(const std::string &state) {
  screen = state;
  for (const auto &item : items) {
    if (item.second->app != nullptr) {
      item.second->app->set_screen(state);
    }
  }
}

bool PluginUi::has_page() const {
  return std::any_of(items.begin(), items.end(), [](const auto &item) { return item.second->kind == "page"; });
}

void PluginUi::open_first_page() {
  for (const auto &item : items) {
    if (item.second->kind == "page") {
      open(*item.second);
      return;
    }
  }
}

void PluginUi::open(Item &item) {
  if (item.kind != "page" || item.open) {
    return;
  }
  item.open = true;
  open_page(item.obj);
  refresh_scroll(item.body);
  for (const auto &other : items) {
    if (other.second->stage != nullptr && other.second->parent == item.id) {
      other.second->stage->run(true);
    }
    if (other.second->app != nullptr && other.second->parent == item.id) {
      other.second->app->open(true);
    }
  }
  tell(item, "open");
}

void PluginUi::close(Item &item) {
  if (item.kind != "page" || !item.open) {
    return;
  }
  item.open = false;
  for (const auto &other : items) {
    if (other.second->stage != nullptr && other.second->parent == item.id) {
      other.second->stage->run(false);
    }
    if (other.second->app != nullptr && other.second->parent == item.id) {
      other.second->app->open(false);
    }
  }
  close_page(item.obj);
  tell(item, "close");
}
#endif
