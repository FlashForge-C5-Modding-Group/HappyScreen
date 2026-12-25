#include "preheat_popout.h"
#include "config.h"
#include "icons.h"
#include "i18n.h"
#include "state.h"
#include "theme.h"

#include <fmt/core.h>

#include <algorithm>
#include <cstdio>

using namespace Theme;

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
    if (std::sscanf(entry.c_str(), " %23s %d/%d", name, &nozzle, &bed) == 3 && nozzle >= 0 && bed >= 0) {
      out.push_back({name, nozzle, bed});
    }
  }
  return out;
}

std::string preheat_presets_text(const std::vector<PreheatPreset> &presets) {
  std::string text;
  for (const auto &p : presets) {
    text += fmt::format("{}{} {}/{}", text.empty() ? "" : ", ", p.name, p.nozzle, p.bed);
  }
  return text;
}

std::vector<PreheatPreset> preheat_presets() {
  // printers updated from an older version have no such line in their config
  return parse_preheat_presets(Config::get_instance()->get<std::string>(
      "/ui/preheat_presets", "PLA 220/60, PETG 240/75, ABS 250/100, ASA 255/100, TPU 225/45"));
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

  for (size_t i = 0; i < presets.size(); i++) {
    auto *row = lv_obj_create(body);
    lv_obj_add_style(row, &styles().row_card, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, LV_PCT(100), touch_h());
    lv_obj_set_style_pad_ver(row, gap() / 2, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto *name = lv_label_create(row);
    lv_label_set_text(name, presets[i].name.c_str());
    lv_obj_set_width(name, scale_w(70));
    for (const bool bed : {false, true}) {
      auto *label = lv_label_create(row);
      lv_label_set_text(label, bed ? "Bed" : "Nozzle");
      lv_obj_add_style(label, &styles().dim_label, 0);
      auto *button = create_text_btn(row, fmt::format("{}°", bed ? presets[i].bed : presets[i].nozzle).c_str(),
                                     [](lv_event_t *e) {
        static_cast<PreheatEditor *>(lv_event_get_user_data(e))->edit(e);
      }, this);
      lv_obj_set_size(button, scale_w(70), LV_PCT(100));
      lv_obj_set_user_data(button, reinterpret_cast<void *>(i * 2 + (bed ? 1 : 0)));
    }
  }
  numpad = std::make_unique<Numpad>(page);
  lv_obj_update_layout(page);
  numpad->cover_square_right();
}

void PreheatEditor::edit(lv_event_t *e) {
  auto *button = lv_event_get_current_target(e);
  const auto which = reinterpret_cast<size_t>(lv_obj_get_user_data(button));
  const bool bed = which % 2 == 1;
  numpad->set_callback([this, button, which, bed](double value) {
    auto &preset = presets[which / 2];
    (bed ? preset.bed : preset.nozzle) = static_cast<int>(value);
    set_btn_label(button, fmt::format("{}°", static_cast<int>(value)).c_str());
    Config::get_instance()->set_ui("preheat_presets", preheat_presets_text(presets));
  }, 0, bed ? 130 : 350);
  numpad->foreground_reset();
}

void PreheatEditor::close() {
  numpad.reset();
  header.reset();
  if (page != nullptr) {
    lv_obj_del(page);
    page = nullptr;
  }
}

namespace {

enum Part { BOTH, NOZZLE, BED_ONLY };

int state_number(const std::string &object, const char *field) {
  const auto &v = State::get_instance()->get_data(
      json::json_pointer("/printer_state/" + object + "/" + field));
  return v.is_number() ? v.template get<int>() : 0;
}

}  // namespace

PreheatPopout::~PreheatPopout() {
  close();
}

std::string PreheatPopout::extruder() const {
  const auto &active = State::get_instance()->get_data("/printer_state/toolhead/extruder"_json_pointer);
  return active.is_string() ? active.template get<std::string>() : "";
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

  // where the heaters are now, and which of them to heat
  auto *top = create_row(body);
  lv_obj_set_size(top, LV_PCT(100), scale_r(62));
  lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
  const auto reading = [top](const char *name) {
    auto *card = lv_obj_create(top);
    lv_obj_add_style(card, &styles().row_card, 0);
    lv_obj_add_style(card, &styles().heat, LV_STATE_USER_1);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(card, 0, LV_PCT(100));
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_pad_ver(card, scale_r(4), 0);
    auto *title = lv_label_create(card);
    lv_label_set_text(title, name);
    lv_obj_add_style(title, &styles().dim_label, 0);
    lv_obj_set_style_text_color(title, col(TEXT), 0);
    auto *value = lv_label_create(card);
    lv_label_set_text(value, "--");
    lv_obj_set_style_text_font(value, scale_font(18), 0);
    lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    return value;
  };
  nozzle_label = reading("Nozzle");
  bed_label = reading("Bed");
  auto *choice = create_row(top);
  lv_obj_set_size(choice, LV_PCT(46), LV_PCT(100));
  static const char *const english[] = {"Both", "Nozzle", "Bed", ""};
  std::vector<const char *> names;
  for (const char **text = I18n::map(english); (*text)[0] != '\0'; text++) {
    names.push_back(*text);
  }
  names.push_back("");
  parts = std::make_unique<Selector>(choice, "Heat", names, BOTH, [](lv_event_t *e) {
    auto *self = static_cast<PreheatPopout *>(lv_event_get_user_data(e));
    self->parts->set_selected_idx(lv_btnmatrix_get_selected_btn(lv_event_get_target(e)));
    self->update();
  }, this);
  lv_obj_set_height(parts->get_container(), LV_PCT(100));
  lv_obj_set_style_pad_all(parts->get_container(), 0, 0);
  lv_obj_set_style_bg_opa(parts->get_container(), LV_OPA_TRANSP, 0);
  lv_obj_set_style_min_height(parts->get_selector(), 0, 0);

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
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(card, width, height);
    lv_obj_set_style_pad_all(card, gap() + gap() / 2, 0);
    lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, this);
    auto *title = lv_label_create(card);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_font(title, scale_font(18), 0);
    auto *line = lv_label_create(card);
    lv_label_set_text(line, detail.c_str());
    lv_obj_set_style_text_font(line, scale_font(14), 0);
    lv_obj_align(line, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    return card;
  };
  for (size_t i = 0; i < presets.size(); i++) {
    auto *card = add(presets[i].name.c_str(), fmt::format("{}°  /  {}°", presets[i].nozzle, presets[i].bed),
                     [](lv_event_t *e) {
      static_cast<PreheatPopout *>(lv_event_get_user_data(e))->choose(
          reinterpret_cast<size_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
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
  fit_text(says);
  paint(off, theme_primary());
  auto *flake = lv_img_create(off);
  lv_img_set_src(flake, Icons::COOLDOWN_IMG);
  lv_obj_set_style_img_recolor_opa(flake, LV_OPA_COVER, 0);
  lv_obj_set_style_img_recolor(flake, col(ON_PRIMARY), 0);
  fit_img(flake, scale_r(32), scale_r(32));
  lv_obj_align(flake, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  manage_scroll(grid);
  update();
}

void PreheatPopout::update() {
  if (page == nullptr) {
    return;
  }
  const std::string tool = extruder();
  const int nozzle = tool.empty() ? 0 : state_number(tool, "target");
  const int bed = state_number("heater_bed", "target");
  const auto mark = [](lv_obj_t *obj, bool on) {
    if (on != lv_obj_has_state(obj, LV_STATE_USER_1)) {
      if (on) {
        lv_obj_add_state(obj, LV_STATE_USER_1);
      } else {
        lv_obj_clear_state(obj, LV_STATE_USER_1);
      }
    }
  };
  const auto show = [&mark](lv_obj_t *label, int now, int target) {
    set_label_if_changed(label, (target > 0 ? fmt::format("{}° / {}°", now, target) : fmt::format("{}°", now)).c_str());
    mark(lv_obj_get_parent(label), target > 0);
  };
  show(nozzle_label, tool.empty() ? 0 : state_number(tool, "temperature"), nozzle);
  show(bed_label, state_number("heater_bed", "temperature"), bed);
  // the material the heaters are set to, as far as the chosen ones go
  const auto part = parts->get_selected_idx();
  for (size_t i = 0; i < cards.size(); i++) {
    const bool nozzle_set = nozzle > 0 && nozzle == presets[i].nozzle;
    const bool bed_set = bed > 0 && bed == presets[i].bed;
    mark(cards[i], part == NOZZLE ? nozzle_set : part == BED_ONLY ? bed_set : nozzle_set && bed_set);
  }
}

void PreheatPopout::choose(size_t index) {
  const auto part = parts->get_selected_idx();
  const std::string tool = extruder();
  std::string script;
  if (part != NOZZLE) {
    // the bed is slow, so it starts first
    script = fmt::format("SET_HEATER_TEMPERATURE HEATER=heater_bed TARGET={}", presets[index].bed);
  }
  if (part != BED_ONLY && !tool.empty()) {
    script += fmt::format("{}SET_HEATER_TEMPERATURE HEATER={} TARGET={}", script.empty() ? "" : "\n", tool,
                          presets[index].nozzle);
  }
  if (!script.empty()) {
    ws.gcode_script(script);
  }
}

void PreheatPopout::cool_down() {
  ws.gcode_script(Config::get_instance()->get<std::string>("/default_macros/cooldown"));
}

void PreheatPopout::close() {
  parts.reset();
  header.reset();
  cards.clear();
  if (page != nullptr) {
    lv_obj_del(page);
    page = nullptr;
  }
}
