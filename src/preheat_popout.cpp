#include "preheat_popout.h"
#include "config.h"
#include "icons.h"
#include "i18n.h"
#include "setting_panel.h"  // create_setting_row, take_line
#include "state.h"
#include "theme.h"
#include "utils.h"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <limits>

using namespace Theme;

namespace {

// s: Klipper has no word for never. A year.
constexpr int ENDLESS = 31536000;

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
  return text;
}

// what warps without a warm chamber
int usual_chamber(const std::string &material) {
  const std::string family = lower(material.substr(0, material.find_first_of("-+ ")));
  for (const char *name : {"abs", "asa", "pc", "pa"}) {
    if (family == name) {
      return 60;
    }
  }
  return 0;
}

int state_number(const std::string &object, const char *field) {
  const json &v = State::get_instance()->get({"printer_state", object, field});
  return v.is_number() ? v.template get<int>() : 0;
}

// Klipper refuses more
int max_temp(const std::string &heater) {
  // the settings are by section in lower case, the object keeps its case
  const json &v = State::get_instance()->get({"printer_state", "configfile", "settings", lower(heater), "max_temp"});
  return v.is_number() ? v.template get<int>() : std::numeric_limits<int>::max();
}

// s after which Klipper turns the heaters off, 0 for never
int usual_timeout() {
  const json &v = State::get_instance()->get({"printer_state", "configfile", "settings", "idle_timeout", "timeout"});
  return v.is_number() ? v.template get<int>() : 600;
}

}  // namespace

std::string chamber_heater() {
  for (const std::string &heater : State::get_instance()->get_heaters()) {
    if (lower(heater).find("chamber") != std::string::npos) {
      return heater;
    }
  }
  return "";
}

std::vector<std::string> nozzle_heaters() {
  const json &known = State::get_instance()->get({"printer_state", "heaters", "available_heaters"});
  std::vector<std::string> out;
  for (const std::string &extruder : State::get_instance()->get_extruders()) {
    const bool numbered = extruder.find_first_not_of("0123456789", sizeof("extruder") - 1) == std::string::npos;
    // one that shares another's heater is not among them
    if (numbered && (!known.is_array() || std::find(known.begin(), known.end(), extruder) != known.end())) {
      out.push_back(extruder);
    }
  }
  std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) {
    return a.size() != b.size() ? a.size() < b.size() : a < b;
  });
  return out;
}

std::vector<PreheatPreset> parse_preheat_presets(const std::string &text) {
  std::vector<PreheatPreset> out;
  size_t start = 0;
  while (start < text.size()) {
    const size_t comma = std::min(text.find(',', start), text.size());
    const std::string entry = text.substr(start, comma - start);
    start = comma + 1;
    char name[24];
    int nozzle = 0;
    int bed = 0;
    int chamber = 0;
    const int read = std::sscanf(entry.c_str(), " %23s %d/%d/%d", name, &nozzle, &bed, &chamber);
    if (read >= 3 && nozzle >= 0 && bed >= 0 && chamber >= 0) {
      out.push_back({name, nozzle, bed, read == 4 ? chamber : usual_chamber(name)});
    }
  }
  return out;
}

std::string preheat_presets_text(const std::vector<PreheatPreset> &presets) {
  std::string text;
  for (const auto &p : presets) {
    text += fmt::format("{}{} {}/{}", text.empty() ? "" : ", ", p.name, p.nozzle, p.bed);
    if (p.chamber != usual_chamber(p.name)) {
      text += fmt::format("/{}", p.chamber);
    }
  }
  return text;
}

std::vector<PreheatPreset> preheat_presets() {
  // printers updated from an older version have no such line in their config
  return parse_preheat_presets(Config::get_instance()->get<std::string>(
      "/ui/preheat_presets", "PLA 220/60, PETG 240/75, ABS/ASA 250/100/60, HT 275/110/65, TPU 225/45"));
}

PreheatEditor::~PreheatEditor() {
  close();
}

void PreheatEditor::open() {
  close();
  presets = preheat_presets();
  page = create_screen(NULL);
  header = std::make_unique<ButtonContainer>(page, Icons::BACK, "", [](lv_event_t *e) {
    // the header is what was tapped: let its event finish first
    lv_async_call([](void *p) { static_cast<PreheatEditor *>(p)->close(); }, lv_event_get_user_data(e));
  }, this);
  header->use_header("Preheat temperatures");
  auto *body = create_row(page);
  style_subpage(page, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  manage_scroll(body);
  static constexpr const char *NAMES[] = {"Nozzle", "Bed", "Chamber"};
  const int columns = chamber_heater().empty() ? 2 : 3;
  // an upright screen has no room for the names beside three of them
  const bool headed = tall() && columns == 3;
  if (headed) {
    auto *head = create_row(body);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(head, gap(), 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(lv_label_create(head), scale_w(50));  // over the materials
    lv_label_set_text(lv_obj_get_child(head, 0), "");
    for (const char *name : NAMES) {
      auto *label = lv_label_create(head);
      lv_label_set_text(label, name);
      lv_obj_add_style(label, &styles().dim_label, 0);
      lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_flex_grow(label, 1);
    }
  }

  for (size_t i = 0; i < presets.size(); i++) {
    auto *row = lv_obj_create(body);
    lv_obj_add_style(row, &styles().row_card, 0);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_size(row, LV_PCT(100), touch_h());
    lv_obj_set_style_pad_ver(row, gap() / 2, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto *name = lv_label_create(row);
    lv_label_set_text(name, presets[i].name.c_str());
    lv_obj_set_width(name, scale_w(headed ? 50 : 70));
    for (int column = 0; column < columns; column++) {
      const PreheatPreset &p = presets[i];
      if (!headed) {
        auto *label = lv_label_create(row);
        lv_label_set_text(label, NAMES[column]);
        lv_obj_add_style(label, &styles().dim_label, 0);
      }
      auto *button = create_text_btn(row, fmt::format("{}°", column == 0 ? p.nozzle : column == 1 ? p.bed : p.chamber).c_str(),
                                     [](lv_event_t *e) {
        static_cast<PreheatEditor *>(lv_event_get_user_data(e))->edit(e);
      }, this);
      lv_obj_set_size(button, scale_w(columns == 3 ? 56 : 70), LV_PCT(100));
      if (headed) {
        lv_obj_set_flex_grow(button, 1);
      }
      lv_obj_set_user_data(button, reinterpret_cast<void *>(i * 3 + column));
    }
  }
  numpad = std::make_unique<Numpad>(page);
  lv_obj_update_layout(page);
  numpad->cover_square_right();
}

void PreheatEditor::edit(lv_event_t *e) {
  auto *button = lv_event_get_current_target_obj(e);
  const auto which = reinterpret_cast<size_t>(lv_obj_get_user_data(button));
  const size_t column = which % 3;
  numpad->set_callback([this, button, which, column](double value) {
    auto &preset = presets[which / 3];
    (column == 0 ? preset.nozzle : column == 1 ? preset.bed : preset.chamber) = static_cast<int>(value);
    set_btn_label(button, fmt::format("{}°", static_cast<int>(value)).c_str());
    Config::get_instance()->set_ui("preheat_presets", preheat_presets_text(presets));
  }, 0, column == 0 ? 350 : column == 1 ? 130 : std::min(max_temp(chamber_heater()), 100));
  numpad->foreground_reset();
}

void PreheatEditor::close() {
  numpad.reset();
  header.reset();
  if (page != nullptr) {
    lv_obj_delete(page);
    page = nullptr;
  }
}

PreheatPopout::~PreheatPopout() {
  close();
}

void PreheatPopout::open(int navigation) {
  close();
  presets = preheat_presets();

  page = create_screen(NULL);
  clear_of_navigation(page, navigation);
  header = std::make_unique<ButtonContainer>(page, Icons::BACK, "", [](lv_event_t *e) {
    // the header is what was tapped: let its event finish first
    lv_async_call([](void *p) { static_cast<PreheatPopout *>(p)->close(); }, lv_event_get_user_data(e));
  }, this);
  header->use_header("Preheat");
  auto *body = create_row(page);
  style_subpage(page, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);

  add_heaters(body);
  if (usual_timeout() > 0) {
    add_endless(body);
  }

  const bool chamber = !chamber_heater().empty();
  auto *grid = create_row(body);
  lv_obj_set_width(grid, LV_PCT(100));
  lv_obj_set_flex_grow(grid, 1);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_update_layout(page);
  const int columns = tall() ? 2 : 3;
  const int width = (lv_obj_get_content_width(grid) - (columns - 1) * gap()) / columns;
  const int rows = std::max<int>(2, (presets.size() + 1 + columns - 1) / columns);
  const int height = std::max<int>(scale_r(64), (lv_obj_get_content_height(grid) - (rows - 1) * gap()) / rows);
  const auto add = [&](const char *name, const std::string &detail, lv_event_cb_t cb) {
    auto *card = lv_obj_create(grid);
    lv_obj_add_style(card, &styles().tile, 0);
    lv_obj_add_style(card, &styles().heat, LV_STATE_USER_1);
    lv_obj_add_style(card, &styles().card_pressed, LV_STATE_PRESSED);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_size(card, width, height);
    lv_obj_set_style_pad_all(card, gap() + gap() / 2, 0);
    lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, this);
    auto *title = lv_label_create(card);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_font(title, scale_font(18), 0);
    auto *line = lv_label_create(card);
    lv_label_set_text(line, detail.c_str());
    lv_obj_set_style_text_font(line, scale_font(chamber ? 12 : 14), 0);  // for three of them
    lv_obj_set_width(line, LV_PCT(100));
    fit_text(line);
    lv_obj_align(line, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    return card;
  };
  for (size_t i = 0; i < presets.size(); i++) {
    std::string detail = fmt::format("{}°  /  {}°", presets[i].nozzle, presets[i].bed);
    if (chamber && presets[i].chamber > 0) {
      detail += fmt::format("  /  {}°", presets[i].chamber);
    }
    auto *card = add(presets[i].name.c_str(), detail, [](lv_event_t *e) {
      static_cast<PreheatPopout *>(lv_event_get_user_data(e))->choose(
          reinterpret_cast<size_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
    });
    lv_obj_set_user_data(card, reinterpret_cast<void *>(i));
    cards.push_back(card);
  }
  // a macro of the user's own may do something else
  const bool plain = Config::get_instance()->get<std::string>("/default_macros/cooldown") == "TURN_OFF_HEATERS";
  auto *off = add("Cooldown", plain ? "All heaters off" : "", [](lv_event_t *e) {
    static_cast<PreheatPopout *>(lv_event_get_user_data(e))->cool_down();
  });
  auto *says = lv_obj_get_child(off, 1);
  lv_obj_set_size(says, LV_PCT(75), lv_font_get_line_height(scale_font(14)));  // beside the picture
  paint(off, theme_primary());
  auto *flake = lv_image_create(off);
  lv_image_set_src(flake, Icons::COOLDOWN_IMG);
  lv_obj_set_style_image_recolor_opa(flake, LV_OPA_COVER, 0);
  lv_obj_set_style_image_recolor(flake, col(ON_PRIMARY), 0);
  fit_img(flake, scale_r(32), scale_r(32));
  lv_obj_align(flake, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  manage_scroll(grid);
  update();
}

// Where the heaters are now. A tap on one says whether a material heats it.
void PreheatPopout::add_heaters(lv_obj_t *body) {
  const json &active = State::get_instance()->get({"printer_state", "toolhead", "extruder"});
  const std::string in_use = active.is_string() ? active.template get<std::string>() : "";
  const auto nozzles = nozzle_heaters();
  // what is hot already is what it is about, else the nozzle in use
  const bool any_hot = std::any_of(nozzles.begin(), nozzles.end(), [](const std::string &n) { return state_number(n, "target") > 0; });
  const std::string chamber = chamber_heater();

  auto *top = create_row(body);
  lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_update_layout(page);
  const int count = nozzles.size() + 1 + (chamber.empty() ? 0 : 1);
  const int columns = std::min(count, tall() ? 3 : count > 6 ? 5 : 6);
  const int width = (lv_obj_get_content_width(top) - (columns - 1) * gap()) / columns;
  const lv_font_t *title_font = scale_font(columns > 4 ? 10 : 12);
  const int pad = scale_r(columns > 4 ? 4 : 6);
  const auto add = [&](const std::string &id, Part part, const char *name, bool chosen) {
    auto *card = lv_obj_create(top);
    lv_obj_add_style(card, &styles().row_card, 0);
    lv_obj_add_style(card, &styles().heat, LV_STATE_USER_1);
    lv_obj_add_style(card, &styles().card_pressed, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(card, scale_r(2), 0);
    lv_obj_set_style_border_color(card, theme_primary(), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, LV_STATE_CHECKED);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_size(card, width, scale_r(46));
    lv_obj_set_style_pad_hor(card, pad, 0);
    lv_obj_set_style_pad_ver(card, scale_r(2), 0);
    auto *title = lv_label_create(card);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_font(title, title_font, 0);
    lv_obj_set_width(title, LV_PCT(100));
    fit_text(title);
    auto *value = lv_label_create(card);
    lv_label_set_text(value, "--");
    lv_obj_set_style_text_font(value, scale_font(16), 0);
    lv_obj_set_width(value, LV_PCT(100));
    fit_text(value);
    lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    for (auto *label : {title, value}) {  // left out: neither bright nor framed
      lv_obj_set_style_text_color(label, col(chosen ? TEXT : TEXT_DIM), 0);
    }
    if (chosen) {
      lv_obj_add_state(card, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(card, [](lv_event_t *e) {
      static_cast<PreheatPopout *>(lv_event_get_user_data(e))->toggle(lv_event_get_current_target_obj(e));
    }, LV_EVENT_CLICKED, this);
    heaters.push_back({id, part, card, value});
  };
  // "Nozzle T0", or "T0" where all of them would be cut to the same "Nozzle..."
  std::string prefix = fmt::format("{} ", I18n::tr("Nozzle"));
  lv_point_t size;
  lv_text_get_size(&size, (prefix + "T0").c_str(), title_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  if (size.x > width - 2 * pad - 2 * scale_r(2)) {
    prefix.clear();
  }
  for (const std::string &nozzle : nozzles) {
    const std::string number = nozzle.substr(sizeof("extruder") - 1);
    add(nozzle, Part::Nozzle,
        nozzles.size() == 1 ? "Nozzle" : fmt::format("{}T{}", prefix, number.empty() ? "0" : number).c_str(),
        any_hot ? state_number(nozzle, "target") > 0 : nozzle == in_use || nozzles.size() == 1);
  }
  add("heater_bed", Part::Bed, "Bed", true);
  if (!chamber.empty()) {
    add(chamber, Part::Chamber, "Chamber", true);
  }
}

void PreheatPopout::toggle(lv_obj_t *card) {
  const bool on = !lv_obj_has_state(card, LV_STATE_CHECKED);
  const auto chosen = std::count_if(heaters.begin(), heaters.end(), [](const Heater &h) { return lv_obj_has_state(h.card, LV_STATE_CHECKED); });
  if (!on && chosen == 1) {
    return;  // a material would do nothing
  }
  if (on) {
    lv_obj_add_state(card, LV_STATE_CHECKED);
  } else {
    lv_obj_remove_state(card, LV_STATE_CHECKED);
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(card); i++) {
    lv_obj_set_style_text_color(lv_obj_get_child(card, i), col(on ? TEXT : TEXT_DIM), 0);
  }
  update();
}

// Klipper turns the heaters off when nothing moved for a while. This is a year
// instead, so it is Klipper that knows, whichever screen or web page asks.
void PreheatPopout::add_endless(lv_obj_t *body) {
  auto *row = create_setting_row(body, "Infinite preheat", " ");
  endless_detail = lv_obj_get_child(lv_obj_get_child(row, 0), 1);
  fit_text(endless_detail);
  endless_switch = lv_switch_create(row);
  lv_obj_set_size(endless_switch, scale_r(44), scale_r(24));
  take_line(endless_switch);
  lv_obj_add_event_cb(endless_switch, [](lv_event_t *e) {
    static_cast<PreheatPopout *>(lv_event_get_user_data(e))->set_endless(
        lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
  }, LV_EVENT_VALUE_CHANGED, this);
}

void PreheatPopout::set_endless(bool on) {
  endless = on;
  asked_at = std::max<uint32_t>(lv_tick_get(), 1);
  ws.gcode_script(fmt::format("SET_IDLE_TIMEOUT TIMEOUT={}", on ? ENDLESS : usual_timeout()));
  show_endless();
}

void PreheatPopout::show_endless() {
  if (endless_switch == nullptr) {
    return;
  }
  // Klipper itself does not tell, Kalico does
  const json &timeout = State::get_instance()->get({"printer_state", "idle_timeout", "idle_timeout"});
  if (timeout.is_number()) {
    const double seconds = timeout.template get<double>();
    const bool now = seconds <= 0 || seconds >= ENDLESS;
    // it answers after what it is doing, homing for one
    if (now == endless || asked_at == 0 || lv_tick_elaps(asked_at) > 10000) {
      endless = now;
      asked_at = 0;
    }
  }
  if (endless != lv_obj_has_state(endless_switch, LV_STATE_CHECKED)) {
    if (endless) {
      lv_obj_add_state(endless_switch, LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(endless_switch, LV_STATE_CHECKED);
    }
  }
  set_label_if_changed(endless_detail, endless
      ? I18n::tr("The heaters stay on until you turn them off")
      : fmt::format(fmt::runtime(I18n::tr("The heaters turn off after {} min without use")),
                    std::max(1, usual_timeout() / 60)).c_str());
}

void PreheatPopout::reset() {
  close();
  endless = false;
  asked_at = 0;
}

void PreheatPopout::update() {
  if (page == nullptr) {
    return;
  }
  const auto mark = [](lv_obj_t *obj, bool on) {
    if (on != lv_obj_has_state(obj, LV_STATE_USER_1)) {
      if (on) {
        lv_obj_add_state(obj, LV_STATE_USER_1);
      } else {
        lv_obj_remove_state(obj, LV_STATE_USER_1);
      }
    }
  };
  for (const Heater &heater : heaters) {
    const int now = state_number(heater.id, "temperature");
    const int target = state_number(heater.id, "target");
    set_label_if_changed(heater.value, (target > 0 ? fmt::format("{}° / {}°", now, target) : fmt::format("{}°", now)).c_str());
    mark(heater.card, target > 0);
  }
  // the material the chosen heaters are set to
  for (size_t i = 0; i < cards.size(); i++) {
    bool set = true;
    bool hot = false;
    for (const Heater &heater : heaters) {
      if (lv_obj_has_state(heater.card, LV_STATE_CHECKED)) {
        const int target = state_number(heater.id, "target");
        set = set && target == wanted(heater, presets[i]);
        hot = hot || target > 0;
      }
    }
    mark(cards[i], set && hot);
  }
  show_endless();
}

int PreheatPopout::wanted(const Heater &heater, const PreheatPreset &preset) {
  return heater.part == Part::Nozzle ? preset.nozzle : heater.part == Part::Bed ? preset.bed
      : std::min(preset.chamber, max_temp(heater.id));
}

void PreheatPopout::choose(size_t index) {
  std::string script;
  // the slow ones start first; no head is picked up for this
  for (const Part part : {Part::Bed, Part::Chamber, Part::Nozzle}) {
    for (const Heater &heater : heaters) {
      if (heater.part == part && lv_obj_has_state(heater.card, LV_STATE_CHECKED)) {
        script += fmt::format("{}SET_HEATER_TEMPERATURE HEATER={} TARGET={}", script.empty() ? "" : "\n",
                              KUtils::get_obj_name(heater.id), wanted(heater, presets[index]));
      }
    }
  }
  ws.gcode_script(script);
}

void PreheatPopout::cool_down() {
  ws.gcode_script(Config::get_instance()->get<std::string>("/default_macros/cooldown"));
}

void PreheatPopout::close() {
  header.reset();
  heaters.clear();
  cards.clear();
  endless_switch = endless_detail = nullptr;
  if (page != nullptr) {
    lv_obj_delete(page);
    page = nullptr;
  }
}
