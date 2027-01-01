#include "dryer_panel.h"
#include "config.h"
#include "mmu_panel.h"  // create_popout, create_spool, parse_colour
#include "state.h"
#include "theme.h"
#include "utils.h"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <iterator>

using namespace Theme;

static constexpr uint32_t ASKED_MS = 6000;  // the VDS is asked every two seconds
static constexpr int COOLEST = 45;

// the top of each range on the VDS's own sticker
static const struct {
  const char *name;
  int temperature;
  int hours;
} MATERIALS[] = {{"PLA", 55, 8}, {"PETG", 70, 8}, {"TPU", 70, 12}, {"ABS / ASA", 80, 12}, {"PVA", 80, 12}, {"PA", 85, 12}};

static double number(const json &from, const char *key, double none = 0) {
  const auto it = from.find(key);
  return it != from.end() && it->is_number() ? it->get<double>() : none;
}

static bool yes(const json &from, const char *key) {
  const auto it = from.find(key);
  return it != from.end() && it->is_boolean() && it->get<bool>();
}

static std::string text(const json &from, const char *key) {
  const auto it = from.find(key);
  return it != from.end() && it->is_string() ? it->get<std::string>() : "";
}

static std::string ace_name(const std::string &object) {
  for (const char *kind : {"AFC_ACE ", "AFC_ACE2 "}) {
    if (object.rfind(kind, 0) == 0) {
      return object.substr(std::string(kind).size());
    }
  }
  return "";
}

// what is in the slots of a unit, as AFC has it, or in all of them
static std::vector<DryerPanel::Box::Spool> spools_of(const json &printer, const std::string *unit) {
  std::vector<std::pair<int, DryerPanel::Box::Spool>> found;  // by the number on the unit: lane10 comes before lane9
  for (auto lane = printer.begin(); lane != printer.end(); ++lane) {
    if (lane.key().rfind("AFC_lane ", 0) == 0 && lane->is_object() && (unit == nullptr || text(*lane, "unit") == *unit)) {
      found.push_back({static_cast<int>(number(*lane, "lane")),
                       {text(*lane, "material"), text(*lane, "spool_vendor"), text(*lane, "color"), yes(*lane, "prep") || yes(*lane, "load")}});
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  std::vector<DryerPanel::Box::Spool> spools;
  for (auto &spool : found) {
    spools.push_back(std::move(spool.second));
  }
  return spools;
}

// The units as AFC lists them ("ACE2 ACE_1"), which is how the filament page counts them.
static std::vector<std::string> aces_in_order(const json &printer) {
  std::vector<std::string> names;
  const auto afc = printer.find("AFC");
  if (afc != printer.end() && afc->is_object() && afc->contains("units") && (*afc)["units"].is_array()) {
    for (const json &unit : (*afc)["units"]) {
      const std::string name = unit.is_string() ? unit.get<std::string>() : "";
      const size_t space = name.find(' ');
      if (name.rfind("ACE", 0) == 0 && space != std::string::npos) {
        names.push_back(name.substr(space + 1));
      }
    }
  }
  return names;
}

void DryerPanel::detect() {
  kept_dry.assign(2, false);
  read();
}

void DryerPanel::read() {
  State *state = State::get_instance();
  const json &printer = state->get_data("/printer_state"_json_pointer);
  std::vector<Box> units;
  if (printer.is_object()) {
    const json &settings = state->get_data("/printer_state/configfile/settings"_json_pointer);
    for (auto it = printer.begin(); it != printer.end(); ++it) {
      const std::string unit = ace_name(it.key());
      if (unit.empty() || !it->is_object()) {
        continue;
      }
      const json &ace = *it;
      Box box;
      box.name = unit;
      box.connected = yes(ace, "ace_connected");
      if (box.connected) {
        answered.insert(it.key());
      } else if (answered.count(it.key()) == 0) {
        continue;
      }
      const std::string dryer = text(ace, "ace_dryer");
      box.drying = box.connected && !dryer.empty() && dryer != "idle" && dryer != "off" && dryer != "none" &&
                   dryer.rfind("stop", 0) != 0;
      box.temperature = std::lround(number(ace, "ace_temp"));
      box.humidity = std::lround(number(ace, "ace_humidity", -1));
      box.target = box.drying ? std::lround(number(ace, "ace_dryer_target")) : 0;
      // The ACE 2 counts in seconds. It is not said what the first one does, but
      // more left than the whole cycle, which is in minutes, can only be seconds.
      const bool ace2 = it.key().rfind("AFC_ACE2", 0) == 0;
      const double left = number(ace, "ace_dryer_remain");
      if (!box.drying) {
        ace_seconds.erase(unit);
      } else if (ace2 || left > number(ace, "ace_dryer_duration")) {
        ace_seconds.insert(unit);
      }
      box.minutes_left = box.drying ? static_cast<int>(std::ceil(ace_seconds.count(unit) ? left / 60 : left)) : 0;
      const double duration = number(ace, "ace_dryer_duration") / (ace2 ? 60 : 1);
      if (box.drying && duration > 0) {
        box.percent = std::clamp(static_cast<int>(100 - box.minutes_left * 100 / duration), 0, 100);
      }
      box.hottest = ace2 ? 70 : 55;
      box.dry_from = std::lround(number(ace, "ace_auto_dry_humidity"));
      box.dry_at = std::lround(number(ace, "ace_auto_dry_temperature", -1));
      box.dries_itself = box.dry_from > 0 && yes(ace, "ace_auto_dry");
      box.gave_up = box.dries_itself && text(ace, "ace_auto_dry_state") == "gave_up";
      if (settings.is_object()) {
        std::string section = it.key();
        std::transform(section.begin(), section.end(), section.begin(), [](unsigned char c) { return std::tolower(c); });
        const auto config = settings.find(section);
        if (config != settings.end() && config->is_object()) {
          box.hottest = static_cast<int>(number(*config, "max_dryer_temperature", box.hottest));
        }
      }
      box.spools = spools_of(printer, &unit);
      units.push_back(box);
    }
  }
  const std::vector<std::string> order = printer.is_object() ? aces_in_order(printer) : std::vector<std::string>();
  const auto place = [&order](const Box &box) { return std::find(order.begin(), order.end(), box.name) - order.begin(); };
  std::stable_sort(units.begin(), units.end(), [&](const Box &a, const Box &b) { return place(a) < place(b); });
  for (size_t i = 0; i < units.size(); i++) {
    const size_t at = place(units[i]) < static_cast<long>(order.size()) ? place(units[i]) : i;
    units[i].title = std::max(units.size(), order.size()) > 1 ? fmt::format("ACE {}", at + 1) : "ACE";
  }
  aces = std::move(units);

  chambers.clear();
  loaded.clear();
  if (!aces.empty()) {
    return;
  }
  const json &vds = printer.is_object() ? state->get_data("/printer_state/creator5_dryer"_json_pointer) : printer;
  if (!vds.is_object()) {
    return;
  }
  if (yes(vds, "connected")) {
    answered.insert("creator5_dryer");
  } else if (answered.count("creator5_dryer") == 0) {
    return;
  }
  loaded = spools_of(printer, nullptr);
  for (const char *name : {"A", "B"}) {
    Box box;
    box.name = box.title = name;
    box.connected = yes(vds, "connected");
    if (box.connected && yes(vds, "in_bootloader")) {
      box.problem = "Needs a firmware update";
    }
    const auto all = vds.find("chambers");
    if (all != vds.end() && all->is_object() && all->contains(name) && (*all)[name].is_object()) {
      const json &chamber = (*all)[name];
      box.drying = box.connected && yes(chamber, "drying");
      box.temperature = std::lround(number(chamber, "temperature"));
      box.humidity = std::lround(number(chamber, "humidity", -1));
      box.minutes_left = static_cast<int>(number(chamber, "remaining_minutes"));
      if (box.connected && !box.drying) {
        whole[name] = 0;
      } else if (box.drying && whole.count(name) > 0) {
        whole[name] = std::max(whole[name], box.minutes_left);
        if (whole[name] > 0) {
          box.percent = 100 - box.minutes_left * 100 / whole[name];
        }
      }
    }
    chambers.push_back(box);
  }
}

void DryerPanel::consume(const json &update) {
  const auto params = update.find("params");
  if (params == update.end() || !params->is_array() || params->empty() || !(*params)[0].is_object()) {
    return;
  }
  const json &changed = (*params)[0];
  bool ours = !asked.empty();
  for (auto it = changed.begin(); it != changed.end() && !ours; ++it) {
    ours = it.key() == "creator5_dryer" || !ace_name(it.key()).empty() || it.key().rfind("AFC_lane ", 0) == 0;
  }
  if (!ours) {
    return;
  }
  const std::vector<Box> before = aces;
  const size_t chambers_before = chambers.size();
  read();
  if (aces.size() != before.size() || chambers.size() != chambers_before) {
    if (found) {
      found();
    }
    return;
  }
  if (page == Page::Filament || body == nullptr) {
    return;
  }
  if (page == Page::Ace && !std::equal(aces.begin(), aces.end(), before.begin(),
                                       [](const Box &a, const Box &b) { return a.spools == b.spools; })) {
    open(page);  // other spools: the cards are built with them
    return;
  }
  refresh();
}

void DryerPanel::attach(lv_obj_t *on, bool filament) {
  const Page before = page;
  close_sheet();
  open(Page::Filament);
  if (strip != nullptr) {
    lv_obj_delete(strip);
    strip = nullptr;
    lv_obj_set_style_pad_top(tab, 0, 0);
  }
  tab = on;
  if (tab == nullptr || !available()) {
    return;
  }
  pages.clear();
  names.clear();
  if (filament) {
    pages.push_back(Page::Filament);
    names.push_back(I18n::tr("Filament"));
  }
  if (!aces.empty()) {
    pages.push_back(Page::Ace);
    names.push_back("ACE");
  } else if (!chambers.empty()) {
    pages.push_back(Page::Vds);
    names.push_back("VDS");
  }
  map.clear();
  for (const std::string &name : names) {
    map.push_back(name.c_str());
  }
  map.push_back("");

  // Over the top of the tab's own panels, which fill what is left of it
  const int32_t height = scale_r(30);
  lv_obj_set_scrollable(tab, false);
  lv_obj_set_style_pad_top(tab, height + gap(), 0);
  strip = lv_buttonmatrix_create(tab);
  lv_buttonmatrix_set_map(strip, map.data());
  lv_buttonmatrix_set_button_ctrl_all(strip, static_cast<lv_buttonmatrix_ctrl_t>(LV_BUTTONMATRIX_CTRL_CHECKABLE | LV_BUTTONMATRIX_CTRL_CLICK_TRIG));
  lv_buttonmatrix_set_one_checked(strip, true);
  style_tab_strip(strip);
  lv_obj_set_width(strip, LV_PCT(100));
  lv_obj_set_height(strip, height);
  lv_obj_set_pos(strip, 0, -height - gap() / 2);
  lv_obj_add_event_cb(strip, [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    const uint16_t button = lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e));
    if (button < self->pages.size()) {
      self->open(self->pages[button]);
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  open(std::find(pages.begin(), pages.end(), before) != pages.end() ? before : pages.front());
}

void DryerPanel::show_filament() {
  if (strip != nullptr && pages.front() == Page::Filament) {
    open(Page::Filament);
  }
}

void DryerPanel::show(bool vds) {
  open(vds ? Page::Vds : Page::Ace);
}

void DryerPanel::open(Page next) {
  page = next;
  if (strip != nullptr) {
    const auto at = std::find(pages.begin(), pages.end(), page);
    lv_buttonmatrix_set_button_ctrl(strip, at - pages.begin(), LV_BUTTONMATRIX_CTRL_CHECKED);
  }
  if (body != nullptr) {
    lv_obj_delete(body);
    body = nullptr;
  }
  cards.clear();
  dry_both = nullptr;
  stop_both = nullptr;
  if (page != Page::Filament) {
    read();
    build();
    refresh();
  }
}

void DryerPanel::build() {
  body = create_screen(tab);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  auto *list = create_row(body);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  const bool pairs = compact() && !tall();
  lv_obj_set_flex_flow(list, pairs ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
  lv_obj_update_layout(body);  // half of the height, for the cards of a pair
  for (size_t i = 0; i < shown().size(); i++) {
    add_card(i);
  }
  manage_scroll(list);
  if (page != Page::Vds) {
    return;
  }
  auto *row = create_row(body);
  lv_obj_set_size(row, LV_PCT(100), touch_h());
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  dry_both = create_text_btn(row, "Dry both", [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    self->open_sheet(self->both());
  }, this);
  stop_both = create_text_btn(row, "Stop both", [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    self->stop(self->both());
  }, this);
  for (auto *button : {dry_both, stop_both}) {
    lv_obj_set_height(button, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }
}

DryerPanel::Box DryerPanel::both() const {
  Box box;
  box.name = "AB";
  box.title = "A + B";
  return box;
}

void DryerPanel::add_card(size_t index) {
  const Box &box = shown()[index];
  Card card;
  const bool small = compact(), pair = page == Page::Ace && aces.size() == 2;
  auto *list = lv_obj_get_child(body, 0);
  auto *frame = lv_obj_create(list);
  lv_obj_add_style(frame, &styles().row_card, 0);
  lv_obj_set_scrollable(frame, false);
  if (small && !tall()) {
    lv_obj_set_size(frame, (lv_obj_get_content_width(list) - gap()) / 2,
                    std::max<int32_t>(scale_r(90), (lv_obj_get_content_height(list) - gap()) / 2));
  } else {
    lv_obj_set_width(frame, LV_PCT(100));
    lv_obj_set_style_min_height(frame, scale_r(box.spools.empty() ? 72 : small ? 90 : pair ? 112 : 130), 0);
    lv_obj_set_style_max_height(frame, scale_r(box.spools.empty() ? 110 : 220), 0);
    lv_obj_set_flex_grow(frame, 1);
  }
  lv_obj_set_flex_flow(frame, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(frame, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(frame, (small ? 1 : 2) * gap(), 0);
  if (small) {
    lv_obj_set_style_pad_ver(frame, scale_r(3), 0);
    lv_obj_set_style_pad_row(frame, scale_r(2), 0);
  }

  auto *row = create_row(frame);
  lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, (small ? 1 : 2) * gap(), 0);

  auto *column = create_row(row);
  lv_obj_set_size(column, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(column, 3);
  lv_obj_set_flex_flow(column, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(column, 0, 0);
  auto *title = lv_label_create(column);
  (lv_label_set_text)(title, box.title.c_str());
  lv_obj_set_style_text_font(title, scale_font(small ? 14 : 20), 0);
  card.status = lv_label_create(column);
  lv_obj_set_width(card.status, LV_PCT(100));
  lv_obj_set_style_text_font(card.status, scale_font(12), 0);
  fit_text(card.status);

  const auto value = [&](const char *name) {
    auto *box = create_row(row);
    lv_obj_set_size(box, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(box, 2);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box, 0, 0);
    auto *label = lv_label_create(box);
    lv_label_set_text(label, name);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_add_style(label, &styles().dim_label, 0);
    fit_text(label);
    auto *figure = lv_label_create(box);
    lv_obj_set_width(figure, LV_PCT(100));
    lv_obj_set_style_text_font(figure, scale_font(20), 0);
    fit_text(figure);
    return figure;
  };
  if (small) {  // the figures say what they are by their signs
    auto *figures = create_row(row);
    lv_obj_set_size(figures, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(figures, 2);
    lv_obj_set_flex_flow(figures, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(figures, 0, 0);
    const auto figure = [&] {
      auto *label = lv_label_create(figures);
      lv_obj_set_width(label, LV_PCT(100));
      lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
      lv_obj_set_style_text_font(label, scale_font(12), 0);
      fit_text(label);
      return label;
    };
    card.temperature = figure();
    card.humidity = box.humidity < 0 ? nullptr : figure();
  } else {
    card.humidity = box.humidity < 0 ? nullptr : value("Humidity");
    card.temperature = value("Temperature");
  }

  card.button = create_text_btn(row, "Dry", [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    for (size_t i = 0; i < self->cards.size(); i++) {
      if (self->cards[i].button == lv_event_get_current_target_obj(e)) {
        self->press(i);
        return;
      }
    }
  }, this);
  lv_obj_set_size(card.button, scale_w(small ? 64 : 86), touch_h());

  card.progress = create_row(frame);
  lv_obj_set_size(card.progress, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(card.progress, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(card.progress, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(card.progress, 2 * gap(), 0);
  card.bar = lv_bar_create(card.progress);
  lv_obj_set_height(card.bar, scale_r(4));
  lv_obj_set_flex_grow(card.bar, 1);
  style_progress(card.bar);
  card.finish = lv_label_create(card.progress);
  lv_label_set_text(card.finish, "");
  lv_obj_set_style_text_font(card.finish, scale_font(12), 0);
  card.finish_at = 0;

  if (!box.spools.empty()) {
    auto *spools = create_row(frame);
    lv_obj_set_size(spools, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(spools, LV_FLEX_FLOW_ROW);
    for (const Box::Spool &spool : box.spools) {
      auto *slot = create_row(spools);
      lv_obj_set_size(slot, 0, LV_SIZE_CONTENT);
      lv_obj_set_flex_grow(slot, 1);
      lv_obj_set_flex_flow(slot, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_flex_align(slot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_row(slot, scale_r(3), 0);
      lv_color_t colour;
      const bool known = parse_colour(spool.colour, &colour) && spool.filled;
      paint_spool(create_spool(slot, scale_r(small ? 22 : pair ? 30 : 38)), colour, known);
      auto *label = lv_label_create(slot);
      (lv_label_set_text)(label, !spool.filled ? I18n::tr("Empty") : spool.material.empty() ? I18n::tr("Not set") : spool.material.c_str());
      auto *vendor = lv_label_create(slot);
      (lv_label_set_text)(vendor, spool.filled ? spool.vendor.c_str() : "");
      lv_obj_set_hidden(vendor, small);
      for (auto *line : {label, vendor}) {
        lv_obj_set_width(line, LV_PCT(100));
        lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_style(line, &styles().dim_label, 0);
        fit_text(line);
      }
      if (spool.filled) {
        lv_obj_set_style_text_color(label, col(TEXT), 0);
      }
    }
  }
  cards.push_back(card);
}

// LVGL draws and lays it out again for a flag it already has
static void show_if(lv_obj_t *obj, bool shown) {
  if (shown != lv_obj_is_hidden(obj)) {
    return;
  }
  if (shown) {
    lv_obj_set_hidden(obj, false);
  } else {
    lv_obj_set_hidden(obj, true);
  }
}

// How far it is and, once the printer knows its time zone, when it is done.
void DryerPanel::show_progress(Card &card, const Box &box) {
  Config *conf = Config::get_instance();
  const int offset = KUtils::clock_offset();
  const bool timed = box.drying && box.minutes_left > 0 && offset != KUtils::CLOCK_OFF;
  if (timed) {
    const int64_t now = std::time(nullptr);
    // what is left comes in whole minutes: without this the time would go back and forth
    if (std::abs(now + box.minutes_left * 60 - card.finish_at) > 90) {
      card.finish_at = now + box.minutes_left * 60;
    }
    set_label_if_changed(card.finish, fmt::format(I18n::tr("Done at {}"),
        KUtils::finish_text(now + offset * 60, card.finish_at + offset * 60, conf->get<bool>("/ui/clock_24h", true))).c_str());
  }
  lv_bar_set_value(card.bar, box.percent, LV_ANIM_OFF);
  // hidden with the row alone, the time keeps its place at the right
  const lv_opa_t opa = box.percent < 0 ? LV_OPA_TRANSP : LV_OPA_COVER;
  if (lv_obj_get_style_opa(card.bar, LV_PART_MAIN) != opa) {
    lv_obj_set_style_opa(card.bar, opa, 0);
  }
  show_if(card.finish, timed);
  show_if(card.progress, timed || box.percent >= 0);
}

void DryerPanel::refresh() {
  const bool done = std::all_of(shown().begin(), shown().end(), [this](const Box &box) {
    return (asked != "AB" && asked != box.name) || box.drying == asked_to_dry;
  });
  if (done || lv_tick_elaps(asked_at) > ASKED_MS) {
    asked.clear();
  }
  bool ready = false;
  bool any = false;
  for (size_t i = 0; i < cards.size() && i < shown().size(); i++) {
    const Box &box = shown()[i];
    Card &card = cards[i];
    const bool usable = box.connected && box.problem.empty();
    ready = ready || usable;
    any = any || box.drying;
    std::string status = I18n::tr(!box.connected ? "Not connected" : !usable ? box.problem.c_str() : box.drying ? "Drying" : "Idle");
    if (box.drying && box.minutes_left > 0) {
      const std::string left = box.minutes_left < 60 ? fmt::format("{}m", box.minutes_left)
                                                     : fmt::format("{}h {}m", box.minutes_left / 60, box.minutes_left % 60);
      status = compact() ? left : status + "  " + left;
    } else if (usable && !box.drying && box.gave_up) {
      status = I18n::tr("Still humid after drying");
    } else if (usable && !box.drying && box.dries_itself) {
      status = fmt::format(I18n::tr("Dries by itself from {}%"), box.dry_from);
    }
    set_label_if_changed(card.status, status.c_str());
    lv_obj_set_style_text_color(card.status, box.drying || (usable && box.gave_up) ? col(WARNING) : usable ? col(SUCCESS) : col(TEXT_DIM), 0);
    if (card.humidity != nullptr) {
      set_label_if_changed(card.humidity, usable ? fmt::format("{}%", box.humidity).c_str() : "--");
    }
    show_progress(card, box);
    set_label_if_changed(card.temperature, !usable ? "--" : (box.target > 0 ? fmt::format("{}° / {}°", box.temperature, box.target)
                                                                             : fmt::format("{}°", box.temperature)).c_str());
    set_btn_label(card.button, box.drying ? "Stop" : "Dry");
    // until it does what it was told, or did not
    const bool waiting = asked == "AB" || asked == box.name;
    set_action_btn(card.button, usable && !waiting, box.drying ? col(RAISED) : theme_primary());
  }
  if (dry_both != nullptr) {
    set_action_btn(dry_both, ready && asked.empty(), theme_primary());
    set_action_btn(stop_both, any && asked.empty(), col(RAISED));
  }
}

void DryerPanel::press(size_t index) {
  if (index >= shown().size()) {
    return;
  }
  const Box box = shown()[index];
  if (box.drying) {
    stop(box);
  } else {
    open_sheet(box);
  }
}

void DryerPanel::stop(const Box &box) {
  send(page == Page::Vds ? "C5_DRYER_STOP CHAMBER=" + box.name : "AFC_ACE_DRY_STOP UNIT=" + box.name);
  asked = box.name;
  asked_to_dry = false;
  asked_at = lv_tick_get();
  refresh();
}

void DryerPanel::start(const Box &box, int degrees, int time, bool keep_dry) {
  if (page == Page::Vds) {
    std::string script = fmt::format("C5_DRYER_START CHAMBER={} TEMP={} HOURS={}", box.name, degrees, time);
    // only told to forget it when it was told to keep it
    bool was_kept = false;
    for (size_t i = 0; i < kept_dry.size() && i < chambers.size(); i++) {
      if (box.name == "AB" || box.name == chambers[i].name) {
        was_kept = was_kept || kept_dry[i];
        kept_dry[i] = keep_dry;
      }
    }
    if (keep_dry || was_kept) {
      script += fmt::format("\nC5_DRYER_DEHUMIDIFY CHAMBER={} ENABLE={}", box.name, keep_dry ? 1 : 0);
    }
    send(script);
  } else {
    send(fmt::format("AFC_ACE_DRY UNIT={} TEMP={} DURATION={}", box.name, degrees, time * 60));
  }
  asked = box.name;
  asked_to_dry = true;
  asked_at = lv_tick_get();
  refresh();
}

// its place in MATERIALS, -1 for one that is not there
static int kind_of(const std::string &material) {
  std::string name;
  std::transform(material.begin(), material.end(), std::back_inserter(name), [](unsigned char c) { return std::toupper(c); });
  // "PLA Silk", "PLA+" and "PLA-CF" are PLA; PA is last, as other names start with it
  static const struct {
    const char *start;
    const char *as;
  } KINDS[] = {{"PLA", "PLA"}, {"PET", "PETG"}, {"PCTG", "PETG"}, {"TPU", "TPU"}, {"TPE", "TPU"}, {"ABS", "ABS / ASA"},
               {"ASA", "ABS / ASA"}, {"PVA", "PVA"}, {"PA", "PA"}};
  for (const auto &kind : KINDS) {
    if (name.rfind(kind.start, 0) != 0) {
      continue;
    }
    for (size_t i = 0; i < std::size(MATERIALS); i++) {
      if (std::string(MATERIALS[i].name) == kind.as) {
        return i;
      }
    }
  }
  return -1;
}

int DryerPanel::limit_of(const std::string &material) {
  const int kind = kind_of(material);
  return kind < 0 ? 0 : MATERIALS[kind].temperature;
}

const std::vector<DryerPanel::Box::Spool> &DryerPanel::inside(const Box &box) const {
  const auto unit = std::find_if(aces.begin(), aces.end(), [&](const Box &ace) { return ace.name == box.name; });
  return page == Page::Vds || unit == aces.end() ? loaded : unit->spools;
}

const DryerPanel::Box::Spool *DryerPanel::most_delicate(const Box &box) const {
  const Box::Spool *least = nullptr;
  int kind = -1;
  for (const Box::Spool &spool : inside(box)) {
    const int its = spool.filled ? kind_of(spool.material) : -1;
    // of two that take the same heat, the one that needs longer
    if (its >= 0 && (kind < 0 || MATERIALS[its].temperature < MATERIALS[kind].temperature ||
                     (MATERIALS[its].temperature == MATERIALS[kind].temperature && MATERIALS[its].hours > MATERIALS[kind].hours))) {
      kind = its;
      least = &spool;
    }
  }
  return least;
}

void DryerPanel::ask(const Box &box, int degrees, int time, bool keep) {
  const Box::Spool *least = most_delicate(box);
  const std::string material = least == nullptr ? "" : least->material;
  const int limit = limit_of(material);
  close_sheet();
  if (limit == 0 || degrees <= limit) {
    start(box, degrees, time, keep);
    return;
  }
  chosen = box;
  temperature = degrees;
  hours = time;
  keep_dry = keep;
  warn(material, limit);
}

void DryerPanel::warn(const std::string &material, int limit) {
  auto *box = create_popout(&sheet, [](lv_event_t *e) {
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
      static_cast<DryerPanel *>(lv_event_get_user_data(e))->close_sheet();
    }
  }, this);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  auto *title = lv_label_create(box);
  (lv_label_set_text)(title, fmt::format(I18n::tr("{}° is too hot for {}"), temperature, material).c_str());
  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  lv_obj_set_style_text_color(title, col(WARNING), 0);
  fit_text(title);
  auto *why = lv_label_create(box);
  (lv_label_set_text)(why, fmt::format(I18n::tr(page == Page::Vds
                                         ? "{} is loaded. If it is in this chamber, above {}° it can go soft and stick together."
                                         : "There is {} inside. Above {}° it can go soft and stick together."),
                                       material, limit).c_str());
  lv_obj_set_width(why, LV_PCT(100));
  lv_label_set_long_mode(why, LV_LABEL_LONG_MODE_WRAP);

  const auto add = [&](const std::string &text, int degrees, bool primary) {
    auto *button = create_text_btn(box, "", [](lv_event_t *e) {
      auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
      const int at = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      self->close_sheet();
      if (at > 0) {
        self->start(self->chosen, at, self->hours, self->keep_dry);
      }
    }, this);
    lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<intptr_t>(degrees)));
    lv_obj_set_size(button, LV_PCT(100), touch_h());
    (lv_label_set_text)(lv_obj_get_child(button, 0), text.c_str());
    set_action_btn(button, true, primary ? theme_primary() : col(RAISED));
  };
  add(fmt::format(I18n::tr("Dry at {}°"), limit), limit, true);
  add(fmt::format(I18n::tr("Dry at {}° anyway"), temperature), temperature, false);
  add(I18n::tr("Cancel"), 0, false);
  show_popout(sheet);
}

// A material starts it; anything else has its numbers set below.
void DryerPanel::open_sheet(const Box &box) {
  close_sheet();
  chosen = box;
  const Box::Spool *least = most_delicate(box);
  const int suggested = least == nullptr ? -1 : kind_of(least->material);
  temperature = std::min(chosen.hottest, suggested < 0 ? 55 : MATERIALS[suggested].temperature);
  hours = suggested < 0 ? 8 : MATERIALS[suggested].hours;
  auto *sheet_box = create_popout(&sheet, [](lv_event_t *e) {
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
      static_cast<DryerPanel *>(lv_event_get_user_data(e))->close_sheet();
    }
  }, this);
  lv_obj_set_flex_flow(sheet_box, LV_FLEX_FLOW_ROW_WRAP);
  auto *title = lv_label_create(sheet_box);
  (lv_label_set_text)(title, fmt::format("{}: {}", I18n::tr("Dry"), box.title).c_str());
  lv_obj_set_style_text_font(title, scale_font(16), 0);

  // why one of the materials is lit up
  const int32_t third = (popout_row_w() - 2 * gap()) / 3;
  std::string materials;
  for (const Box::Spool &spool : inside(box)) {
    if (spool.filled && !spool.material.empty() && (", " + materials + ", ").find(", " + spool.material + ", ") == std::string::npos) {
      materials += (materials.empty() ? "" : ", ") + spool.material;
    }
  }
  lv_obj_set_width(title, materials.empty() ? LV_PCT(100) : third);
  fit_text(title);
  if (!materials.empty()) {
    auto *what = lv_label_create(sheet_box);
    (lv_label_set_text)(what, fmt::format(I18n::tr("Loaded: {}"), materials).c_str());
    lv_obj_set_width(what, 2 * third);
    lv_obj_set_style_text_align(what, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_style(what, &styles().dim_label, 0);
    fit_text(what);
  }

  bool lit = false;
  for (size_t i = 0; i < sizeof(MATERIALS) / sizeof(MATERIALS[0]); i++) {
    if (MATERIALS[i].temperature > chosen.hottest) {
      continue;  // drying it cooler would not do it
    }
    auto *button = create_text_btn(sheet_box, "", [](lv_event_t *e) {
      auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
      const auto &material = MATERIALS[reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)))];
      self->ask(self->chosen, material.temperature, material.hours, self->keep_switch != nullptr &&
                lv_obj_has_state(self->keep_switch, LV_STATE_CHECKED));
    }, this);
    lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
    lv_obj_set_size(button, third, scale_r(44));
    auto *label = lv_obj_get_child(button, 0);
    (lv_label_set_text)(label, fmt::format("{}\n{}°  {}h", MATERIALS[i].name, MATERIALS[i].temperature, MATERIALS[i].hours).c_str());
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    if (static_cast<int>(i) == suggested) {
      set_action_btn(button, true, theme_primary());
      lit = true;
    }
  }

  // minus, the number, plus
  const auto stepper = [&](lv_event_cb_t cb) {
    auto *row = create_row(sheet_box);
    lv_obj_set_size(row, third, touch_h());
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *label = nullptr;
    for (const int step : {-1, 0, 1}) {
      if (step == 0) {
        label = lv_label_create(row);
        lv_obj_set_flex_grow(label, 1);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        continue;
      }
      auto *button = create_text_btn(row, step < 0 ? LV_SYMBOL_MINUS : LV_SYMBOL_PLUS, cb, this);
      lv_obj_add_event_cb(button, cb, LV_EVENT_LONG_PRESSED_REPEAT, this);
      lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<intptr_t>(step)));
      lv_obj_set_size(button, scale_r(38), LV_PCT(100));
    }
    return label;
  };
  temperature_label = stepper([](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    const int step = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
    self->temperature = std::max(std::min(COOLEST, self->chosen.hottest), std::min(self->chosen.hottest, self->temperature + step * 5));
    self->show_numbers();
  });
  hours_label = stepper([](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    const int step = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
    self->hours = std::max(1, std::min(48, self->hours + step));
    self->show_numbers();
  });
  show_numbers();
  auto *go = create_text_btn(sheet_box, "Start drying", [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    self->ask(self->chosen, self->temperature, self->hours, self->keep_switch != nullptr &&
              lv_obj_has_state(self->keep_switch, LV_STATE_CHECKED));
  }, this);
  lv_obj_set_size(go, third, touch_h());
  set_action_btn(go, true, lit ? col(RAISED) : theme_primary());

  keep_switch = nullptr;
  if (box.dry_from > 0) {
    add_automatic(sheet_box, third);
  }
  if (page == Page::Vds) {
    auto *row = create_row(sheet_box);
    lv_obj_set_size(row, LV_PCT(100), scale_r(30));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto *label = lv_label_create(row);
    lv_label_set_text(label, "Keep it dry afterwards");
    lv_obj_set_flex_grow(label, 1);
    fit_text(label);
    keep_switch = lv_switch_create(row);
    lv_obj_set_size(keep_switch, scale_r(44), scale_r(24));
    for (size_t i = 0; i < kept_dry.size() && i < chambers.size(); i++) {
      if (kept_dry[i] && (box.name == "AB" || box.name == chambers[i].name)) {
        lv_obj_add_state(keep_switch, LV_STATE_CHECKED);
      }
    }
  }
  show_popout(sheet);
}

// All of this is Kalico's to keep: it is sent as it is touched.
void DryerPanel::add_automatic(lv_obj_t *on, int32_t third) {
  auto *row = create_row(on);
  lv_obj_set_size(row, LV_PCT(100), scale_r(26));
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *label = lv_label_create(row);
  lv_label_set_text(label, "Dry when humid");
  lv_obj_set_flex_grow(label, 1);
  fit_text(label);
  automatic_switch = lv_switch_create(row);
  lv_obj_set_size(automatic_switch, scale_r(44), scale_r(24));
  if (chosen.dries_itself) {
    lv_obj_add_state(automatic_switch, LV_STATE_CHECKED);
  }
  lv_obj_add_event_cb(automatic_switch, [](lv_event_t *e) {
    static_cast<DryerPanel *>(lv_event_get_user_data(e))->set_automatic();
  }, LV_EVENT_VALUE_CHANGED, this);

  // from what humidity on, and how hot
  const auto stepper = [&](const char *name, lv_event_cb_t cb) {
    auto *part = create_row(on);
    lv_obj_set_size(part, (3 * third + gap()) / 2, scale_r(34));
    lv_obj_set_flex_flow(part, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(part, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *value = nullptr;
    for (const int step : {-1, 0, 1}) {
      if (step != 0) {
        auto *button = create_text_btn(part, step < 0 ? LV_SYMBOL_MINUS : LV_SYMBOL_PLUS, cb, this);
        lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<intptr_t>(step)));
        lv_obj_set_size(button, scale_r(38), LV_PCT(100));
        continue;
      }
      auto *middle = create_row(part);
      lv_obj_set_size(middle, 0, LV_SIZE_CONTENT);
      lv_obj_set_flex_grow(middle, 1);
      lv_obj_set_flex_flow(middle, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_row(middle, 0, 0);
      value = lv_label_create(middle);
      auto *what = lv_label_create(middle);
      lv_label_set_text(what, name);
      lv_obj_add_style(what, &styles().dim_label, 0);
      for (auto *line : {value, what}) {
        lv_obj_set_width(line, LV_PCT(100));
        lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
        fit_text(line);
      }
    }
    return value;
  };
  automatic_humidity = stepper("Humidity", [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    const int step = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
    self->chosen.dry_from = std::clamp(self->chosen.dry_from + step * 5, 10, 90);
    self->set_automatic();
  });
  automatic_temperature = chosen.dry_at < 0 ? nullptr : stepper("Temperature", [](lv_event_t *e) {
    auto *self = static_cast<DryerPanel *>(lv_event_get_user_data(e));
    const int step = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
    const int now = self->chosen.dry_at;
    // below the coolest it goes by the material
    const int next = now == 0 ? (step > 0 ? COOLEST : 0) : now + step * 5;
    self->chosen.dry_at = next < COOLEST ? 0 : std::min(next, self->chosen.hottest);
    self->set_automatic();
  });
  show_automatic();
}

void DryerPanel::show_automatic() {
  (lv_label_set_text)(automatic_humidity, fmt::format("{}%", chosen.dry_from).c_str());
  if (automatic_temperature != nullptr) {
    (lv_label_set_text)(automatic_temperature, chosen.dry_at == 0 ? I18n::tr("Auto") : fmt::format("{}°", chosen.dry_at).c_str());
  }
}

void DryerPanel::set_automatic() {
  show_automatic();
  send(fmt::format("AFC_ACE_AUTO_DRY UNIT={} ENABLE={} HUMIDITY={}{}", chosen.name,
                   lv_obj_has_state(automatic_switch, LV_STATE_CHECKED) ? 1 : 0, chosen.dry_from,
                   chosen.dry_at < 0 ? "" : fmt::format(" TEMP={}", chosen.dry_at)));
}

void DryerPanel::show_numbers() {
  (lv_label_set_text)(temperature_label, fmt::format("{}°", temperature).c_str());
  (lv_label_set_text)(hours_label, fmt::format("{}h", hours).c_str());
}

void DryerPanel::close_sheet() {
  if (sheet != nullptr) {
    lv_obj_delete_async(sheet);  // from a button on it
    sheet = nullptr;
    keep_switch = nullptr;
  }
}
