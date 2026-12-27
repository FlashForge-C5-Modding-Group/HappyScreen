#include "macro_editor.h"
#include "icons.h"
#include "simple_dialog.h"
#include "theme.h"
#include "draw.h"

#include <algorithm>

using namespace Theme;

MacroEditor::~MacroEditor() {
  close();
}

void MacroEditor::open(std::function<void()> when_changed) {
  open("Macro buttons", macro_candidates(), macro_buttons(), save_macro_buttons, std::move(when_changed));
}

void MacroEditor::open(const char *title, std::vector<MacroButton> candidates, const std::vector<MacroButton> &now,
                       Save save_chosen, std::function<void()> when_changed) {
  close();
  save = std::move(save_chosen);
  changed = std::move(when_changed);
  macros = std::move(candidates);
  for (const MacroButton &m : now) {
    chosen.push_back(m.gcode);
  }
  page = create_screen(NULL);
  header = std::make_unique<ButtonContainer>(page, Icons::BACK, "", [](lv_event_t *e) {
    // the header is what was tapped: let its event finish first
    lv_async_call([](void *p) { static_cast<MacroEditor *>(p)->close(); }, lv_event_get_user_data(e));
  }, this);
  header->use_header(title);
  auto *body = create_row(page);
  style_subpage(page, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  if (macros.empty()) {
    lv_label_set_text(lv_label_create(body), "No macros found");
    return;
  }
  list = lv_table_create(body);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_height(list, 0);
  lv_obj_set_flex_grow(list, 1);
  fill_table_width(list);
  const lv_font_t *font = lv_obj_get_style_text_font(list, LV_PART_ITEMS);
  lv_obj_set_style_pad_ver(list, (scale_r(42) - lv_font_get_line_height(font)) / 2, LV_PART_ITEMS);
  set_drawn_rows(list, macros.size());
  manage_scroll(list);
  lv_obj_add_event_cb(list, [](lv_event_t *e) {
    uint32_t row = LV_TABLE_CELL_NONE;
    uint32_t column = LV_TABLE_CELL_NONE;
    lv_table_get_selected_cell(lv_event_get_target_obj(e), &row, &column);
    static_cast<MacroEditor *>(lv_event_get_user_data(e))->toggle(row);
  }, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(list, [](lv_event_t *e) {
    static_cast<MacroEditor *>(lv_event_get_user_data(e))->draw_rows(e);
  }, LV_EVENT_DRAW_MAIN_END, this);
}

void MacroEditor::close() {
  if (page == nullptr) {
    return;
  }
  header.reset();
  lv_obj_delete(page);
  page = nullptr;
  list = nullptr;
  std::vector<MacroButton>().swap(macros);
  std::vector<std::string>().swap(chosen);
  if (edited) {
    edited = false;
    changed();
  }
}

void MacroEditor::toggle(size_t row) {
  if (row >= macros.size()) {
    return;
  }
  const auto before = chosen;
  const auto now = std::find(chosen.begin(), chosen.end(), macros[row].gcode);
  if (now != chosen.end()) {
    chosen.erase(now);
  } else {
    chosen.push_back(macros[row].gcode);
  }
  if (!save(chosen)) {
    chosen = before;
    create_simple_dialog(lv_layer_top(), "Unable to Save Setting", "The config file could not be updated.", true, true);
    return;
  }
  edited = true;
  lv_obj_invalidate(list);
}

void MacroEditor::draw_rows(lv_event_t *e) {
  Draw::rows(e, [this](lv_layer_t *ctx, uint32_t index, const lv_area_t &row) {
    if (index < macros.size()) {
      draw_row(ctx, index, row);
    }
  });
}

void MacroEditor::draw_row(lv_layer_t *ctx, uint32_t index, const lv_area_t &row) {
  const MacroButton &macro = macros[index];
  const bool on = std::find(chosen.begin(), chosen.end(), macro.gcode) != chosen.end();
  const int32_t middle = (row.y1 + row.y2) / 2;

  // a tick in the accent for one that has a button, a plus for one that has not
  const int32_t size = scale_r(24);
  const lv_area_t mark = {static_cast<int32_t>(row.x2 - 2 * gap() - size), static_cast<int32_t>(middle - size / 2),
                          static_cast<int32_t>(row.x2 - 2 * gap() - 1), static_cast<int32_t>(middle + size / 2 - 1)};
  lv_draw_rect_dsc_t disc;
  lv_draw_rect_dsc_init(&disc);
  disc.radius = LV_RADIUS_CIRCLE;
  disc.bg_color = on ? theme_primary() : col(RAISED);
  lv_draw_rect(ctx, &disc, &mark);
  const lv_font_t *symbol = scale_font(12);
  lv_area_t inside = mark;
  inside.y1 = middle - lv_font_get_line_height(symbol) / 2;
  draw_text(ctx, inside, on ? LV_SYMBOL_OK : LV_SYMBOL_PLUS, symbol, on ? col(ON_PRIMARY) : col(TEXT), LV_TEXT_ALIGN_CENTER);

  const lv_font_t *big = scale_font(14);
  const lv_font_t *small = scale_font(11);
  const int32_t top = middle - (lv_font_get_line_height(big) + lv_font_get_line_height(small)) / 2;
  const int32_t left = row.x1 + 2 * gap();
  const int32_t right = mark.x1 - 2 * gap();
  draw_text(ctx, {left, top, right, row.y2}, macro.name, big, col(on ? TEXT : TEXT_DIM));
  draw_text(ctx, {left, static_cast<int32_t>(top + lv_font_get_line_height(big)), right, row.y2}, macro.gcode, small,
            col(TEXT_DIM));
}
