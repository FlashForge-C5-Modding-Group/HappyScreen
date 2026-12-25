#include "tool_map_panel.h"
#include "mmu_panel.h"
#include "mmu_tools.h"
#include "theme.h"
#include "logger.h"

#include <algorithm>

using namespace Theme;

static const double ROWS_SHOWN = 5.5;  // when they do not all fit: the cut one says there are more

void ToolMapPanel::open(MmuBackend *b, const std::vector<MmuFileTool> &t,
                        const std::string &filename, std::function<void()> p) {
  close();
  backend = b;
  tools = t;
  print = p;
  title = filename;
  want = suggested();
  box = create_popout(&overlay, &ToolMapPanel::on_action, this);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  build();
  update();
  show_popout(overlay);
}

void ToolMapPanel::close() {
  backend = NULL;
  print = nullptr;
  if (overlay != NULL) {
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(overlay);  // one of its own buttons may be closing it
    overlay = NULL;
  }
}

std::string ToolMapPanel::slots_shown() const {
  std::string shown;
  for (const MmuSlot &s : backend->slots) {
    shown += mmu_has_filament(s) ? s.material + s.colour + "|" : "|";
  }
  return shown;
}

// Everything in the box, for the spools there are now.
void ToolMapPanel::build() {
  lv_obj_clean(box);
  rows.clear();
  drawn = slots_shown();
  best = suggested();
  columns.clear();
  for (size_t i = 0; i < backend->slots.size(); i++) {
    if (mmu_has_filament(backend->slots[i])) {
      columns.push_back((int)i);
    }
  }

  // the box is as wide as its spools need
  const int count = std::max<int>(1, columns.size());
  const int name_w = scale_w(tall() ? 84 : 128);
  const int room = popout_row_w() - name_w - count * gap();
  const int cell_w = std::min(scale_w(58), room / count);
  const int inner = std::min(popout_row_w(), std::max(scale_w(330), name_w + count * (cell_w + gap())));
  lv_obj_set_width(box, inner + 2 * popout_pad() + 2 * border_w());

  const auto text = [](lv_obj_t *parent, const std::string &words, int font, Colour colour) {
    lv_obj_t *label = lv_label_create(parent);
    (lv_label_set_text)(label, words.c_str());
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_font(label, scale_font(font), 0);
    lv_obj_set_style_text_color(label, col(colour), 0);
    fit_text(label);
    return label;
  };
  const auto line = [](lv_obj_t *parent, int height) {
    lv_obj_t *row = create_row(parent);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(row, LV_PCT(100), height);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
  };
  const auto cell = [](lv_obj_t *row, int width) {
    lv_obj_t *obj = create_row(row);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(obj, width, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(obj, 0, 0);
    return obj;
  };

  // the file, and what each column is
  lv_obj_t *head = line(box, LV_SIZE_CONTENT);
  text(cell(head, name_w), title, 14, TEXT);
  for (const int slot : columns) {
    const MmuSlot &s = backend->slots[slot];
    lv_obj_t *names = cell(head, cell_w);
    text(names, s.name, 12, TEXT);
    text(names, s.material.empty() ? I18n::tr("Not set") : s.material, 10, TEXT_DIM);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(names); i++) {
      lv_obj_set_style_text_align(lv_obj_get_child(names, i), LV_TEXT_ALIGN_CENTER, 0);
    }
  }

  // the rows share what the head and the buttons leave
  lv_obj_update_layout(box);
  const int button_h = scale_r(40);
  const int row_gap = scale_r(3);
  const int count_rows = tools.size();
  const int height = popout_max_h() - 2 * popout_pad() - 2 * border_w() - lv_obj_get_height(head) - button_h - 2 * gap();
  int row_h = std::min(scale_r(40), (height - (count_rows - 1) * row_gap) / count_rows);
  const bool scrolls = row_h < scale_r(26);
  if (scrolls) {
    row_h = (int)((height - (int)ROWS_SHOWN * row_gap) / ROWS_SHOWN);
  }
  lv_obj_t *list = create_row(box);
  lv_obj_set_size(list, LV_PCT(100), scrolls ? height : count_rows * row_h + (count_rows - 1) * row_gap);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, row_gap, 0);
  manage_scroll(list);
  if (scrolls) {
    lv_obj_add_style(list, &styles().list_scrollbar, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(list, scale_w(4), LV_PART_SCROLLBAR);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ON);
  }
  for (size_t t = 0; t < tools.size(); t++) {
    const MmuFileTool &tool = tools[t];
    Row row;
    lv_obj_t *across = line(list, row_h);
    // what the file wants
    lv_obj_t *wanted = line(across, LV_PCT(100));
    lv_obj_set_width(wanted, name_w);
    lv_color_t colour;
    const bool known = parse_colour(tool.colour, &colour);
    lv_obj_t *dot = create_row(wanted);
    lv_obj_set_size(dot, std::min(scale_r(24), row_h - scale_r(6)), std::min(scale_r(24), row_h - scale_r(6)));
    lv_obj_set_style_radius(dot, radius_sm(), 0);
    lv_obj_set_style_bg_color(dot, colour, 0);
    lv_obj_set_style_bg_opa(dot, known ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(dot, 1, 0);
    lv_obj_set_style_border_color(dot, col(TEXT_DIM), 0);
    lv_obj_t *words = cell(wanted, 0);
    lv_obj_set_flex_grow(words, 1);
    text(words, fmt::format("T{} {}", tool.tool, tool.material), row_h < scale_r(34) ? 12 : 14, TEXT);
    row.note = text(words, "", 10, TEXT_DIM);

    const bool mappable = backend->can_map_tool(tool.tool);
    for (size_t c = 0; c < columns.size(); c++) {
      const MmuSlot &s = backend->slots[columns[c]];
      lv_obj_t *obj = lv_obj_create(across);
      lv_obj_add_style(obj, &styles().tile, 0);
      lv_obj_add_style(obj, &styles().card_pressed, LV_STATE_PRESSED);
      lv_obj_set_style_pad_all(obj, 0, 0);
      lv_obj_set_style_border_width(obj, 0, 0);
      lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_set_size(obj, cell_w, LV_PCT(100));
      lv_color_t filament;
      const bool set = parse_colour(s.colour, &filament);
      lv_obj_t *spool = create_spool(obj, std::min(cell_w, row_h) - scale_r(row_h < scale_r(34) ? 5 : 10));
      paint_spool(spool, filament, set);
      lv_obj_center(spool);
      if (mappable) {
        lv_obj_set_user_data(obj, (void *)(intptr_t)(t << 16 | c));
        lv_obj_add_event_cb(obj, &ToolMapPanel::on_cell, LV_EVENT_CLICKED, this);
      } else {
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
      }
      row.cells.push_back(obj);
    }
    rows.push_back(row);
  }

  lv_obj_t *buttons = line(box, button_h);
  lv_obj_t *cancel = create_text_btn(buttons, "Cancel", &ToolMapPanel::on_action, this);
  auto_btn = create_text_btn(buttons, "Match colours", &ToolMapPanel::on_action, this);
  print_btn = create_text_btn(buttons, "Print", &ToolMapPanel::on_action, this);
  for (lv_obj_t *button : {cancel, auto_btn, print_btn}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }
  lv_obj_update_layout(box);
  refresh_scroll(list);
}

// the closest filament for every tool the printer lets us map
std::vector<int> ToolMapPanel::suggested() const {
  std::vector<int> want = mmu_suggest_slots(backend->slots, tools, backend->can_share_slot());
  for (size_t t = 0; t < tools.size(); t++) {
    if (!backend->can_map_tool(tools[t].tool)) {
      want[t] = mmu_slot_for_tool(backend->slots, tools[t].tool);
    }
  }
  if (!can_share()) {
    return want;
  }
  // more colours than spools: those left over take the closest one there is
  for (size_t t = 0; t < tools.size(); t++) {
    if ((want[t] >= 0 && mmu_has_filament(backend->slots[want[t]])) || !backend->can_map_tool(tools[t].tool)) {
      continue;
    }
    double nearest = -1;
    for (size_t slot = 0; slot < backend->slots.size(); slot++) {
      const MmuSlot &s = backend->slots[slot];
      const double distance = mmu_colour_distance(tools[t].colour, s.colour);
      if (mmu_has_filament(s) && !s.material.empty() && mmu_same_family(tools[t].material, s.material) &&
          (nearest < 0 || (distance >= 0 && distance < nearest))) {
        nearest = std::max(0.0, distance);
        want[t] = (int)slot;
      }
    }
  }
  return want;
}

// a slot already picked for another row: shared where the vendor allows it,
// else the rows swap so each slot feeds one tool
void ToolMapPanel::assign(size_t t, int slot) {
  if (!can_share()) {
    for (size_t j = 0; j < want.size(); j++) {
      if (j != t && want[j] == slot) {
        want[j] = want[t];
      }
    }
  }
  want[t] = slot;
}

// What is wrong with a match, the worst first. Only a slot without filament
// blocks Print; the rest is the user's to judge.
void ToolMapPanel::update() {
  if (!is_open() || backend == NULL) {
    return;
  }
  if (slots_shown() != drawn) {
    build();  // a spool went in or came out
  }
  const std::vector<MmuSlot> &slots = backend->slots;
  bool blocked = false;
  bool doubtful = false;
  for (size_t t = 0; t < tools.size(); t++) {
    const MmuFileTool &tool = tools[t];
    const MmuSlot *slot = want[t] >= 0 && (size_t)want[t] < slots.size() ? &slots[want[t]] : NULL;
    const bool missing = slot == NULL || !mmu_has_filament(*slot);
    blocked = blocked || missing;
    // as on the MMU tab; without Spoolman the weight is the printer's estimate
    const bool weighed = (backend->spoolman || backend->weight_tracked) && !missing && slot->weight > 0;

    const char *problem = nullptr;
    if (missing) {
      problem = backend->can_map_tool(tool.tool) ? "Pick a spool" : "Empty";
    } else if (weighed && slot->weight < tool.grams) {
      problem = "Not enough filament left";
    } else if (slot->material.empty()) {
      problem = "Material not set";
    } else if (!tool.material.empty() && !mmu_same_family(tool.material, slot->material)) {
      problem = "Different material";
    } else if (mmu_colour_distance(tool.colour, slot->colour) > MMU_COLOUR_MISMATCH) {
      problem = "Different colour";
    }
    doubtful = doubtful || problem != nullptr;
    Row &row = rows[t];
    set_label_if_changed(row.note, problem != nullptr ? problem : fmt::format("{:.1f} g", tool.grams).c_str());
    lv_obj_set_style_text_color(row.note, col(missing ? DANGER : problem != nullptr ? WARNING : TEXT_DIM), 0);
    for (size_t c = 0; c < columns.size(); c++) {
      paint(row.cells[c], columns[c] == want[t] ? theme_primary() : col(RAISED));
      lv_obj_set_style_bg_opa(row.cells[c], columns[c] == want[t] ? LV_OPA_COVER : LV_OPA_40, 0);
    }
  }
  // lit only while it would change something
  set_action_btn(auto_btn, want != best, theme_primary());
  set_btn_label(print_btn, doubtful && !blocked ? "Print anyway" : "Print");
  set_action_btn(print_btn, !blocked, col(doubtful ? WARNING : SUCCESS));
}

void ToolMapPanel::on_cell(lv_event_t *e) {
  auto *self = static_cast<ToolMapPanel *>(lv_event_get_user_data(e));
  const auto at = (intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
  const size_t t = at >> 16;
  const size_t c = at & 0xFFFF;
  if (self->backend != NULL && t < self->tools.size() && c < self->columns.size()) {
    self->assign(t, self->columns[c]);
    self->update();
  }
}

void ToolMapPanel::on_action(lv_event_t *e) {
  auto *self = static_cast<ToolMapPanel *>(lv_event_get_user_data(e));
  const lv_obj_t *target = lv_event_get_current_target(e);
  MmuBackend *backend = self->backend;
  if (backend == NULL) {
    return;
  }
  if (target == self->auto_btn) {
    self->want = self->best;
    self->update();
    return;
  }
  std::function<void()> start;
  if (target == self->print_btn) {
    if (!backend->can_share_slot()) {
      std::vector<int> picks = self->want;
      std::sort(picks.begin(), picks.end());
      if (std::adjacent_find(picks.begin(), picks.end()) != picks.end()) {
        backend->allow_sharing();
      }
    }
    // one map command per changed tool, queued ahead of the print. In file
    // order is safe where the vendor swaps (AFC): no two rows share a slot
    for (size_t t = 0; t < self->tools.size(); t++) {
      const int tool = self->tools[t].tool;
      const int slot = self->want[t];
      if (slot >= 0 && slot != mmu_slot_for_tool(backend->slots, tool) && backend->can_map_tool(tool)) {
        backend->map_tool(tool, slot);
      }
    }
    start = self->print;
  }
  self->close();  // and for Cancel and a tap beside the box
  if (start) {
    start();
  }
}
