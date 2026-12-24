#include "spoolman_panel.h"
#include "mmu_panel.h"  // parse_colour, create_popout
#include "mmu_tools.h"  // mmu_colour_name
#include "theme.h"
#include "utils.h"
#include "logger.h"
#include "icons.h"

#include <algorithm>

using namespace Theme;

static std::string string_at(const json &j, const json::json_pointer &ptr) {
  return j.contains(ptr) && j[ptr].is_string() ? j[ptr].template get<std::string>() : "";
}

static double number_at(const json &j, const json::json_pointer &ptr) {
  return j.contains(ptr) && j[ptr].is_number() ? j[ptr].template get<double>() : 0;
}

static std::string weight_text(const SpoolRec &spool) {
  return spool.weight >= 1000 ? fmt::format("{:.2f} kg", spool.weight / 1000) : fmt::format("{:.0f} g", spool.weight);
}

// percent of the spool left, -1 when its full weight is unknown
static int percent_left(const SpoolRec &spool) {
  return spool.full > 0 ? std::clamp((int)(spool.weight * 100 / spool.full + 0.5), 0, 100) : -1;
}

SpoolmanPanel::SpoolmanPanel(KWebSocketClient &c, std::mutex &l)
  : ws(c)
  , lv_lock(l)
  , cont(create_screen(NULL))
  , header(create_row(cont))
  , back_btn(header, Icons::BACK, "", &SpoolmanPanel::on_back, this)
  , archived_btn(create_text_btn(header, "Show Archived", &SpoolmanPanel::on_archived, this))
  , sort_btn(create_text_btn(header, "", &SpoolmanPanel::on_sort, this))
  , reload_btn(header, Icons::REFRESH_IMG, "Reload", &SpoolmanPanel::on_reload, this)
  , body(create_row(cont))
  , spool_table(lv_table_create(body))
  , empty_label(lv_label_create(body))
{
  lv_obj_add_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_background(cont);
  style_subpage(cont, body);

  const int bar = scale_r(40);
  lv_obj_set_size(header, LV_PCT(100), bar);
  lv_obj_set_style_bg_color(header, col(SURFACE), 0);
  lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_right(header, gap(), 0);
  lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  back_btn.use_header("Spoolman");
  lv_obj_set_size(back_btn.get_container(), 0, LV_PCT(100));
  lv_obj_set_flex_grow(back_btn.get_container(), 1);
  const int button_h = bar - gap();
  for (lv_obj_t *b : {archived_btn, sort_btn}) {
    lv_obj_set_size(b, b == archived_btn ? scale_w(112) : scale_w(88), button_h);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), scale_font(12), 0);
  }
  reload_btn.use_plain();
  reload_btn.hide_label();
  lv_obj_set_size(reload_btn.get_container(), button_h, button_h);

  lv_obj_set_size(spool_table, LV_PCT(100), LV_PCT(100));
  lv_table_set_col_cnt(spool_table, 1);
  const lv_font_t *font = lv_obj_get_style_text_font(spool_table, LV_PART_ITEMS);
  lv_obj_set_style_pad_ver(spool_table, (scale_r(46) - lv_font_get_line_height(font)) / 2, LV_PART_ITEMS);
  manage_scroll(spool_table);
  lv_obj_add_event_cb(spool_table, [](lv_event_t *e) {
    static_cast<SpoolmanPanel *>(lv_event_get_user_data(e))->handle_row();
  }, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(spool_table, [](lv_event_t *e) {
    static_cast<SpoolmanPanel *>(lv_event_get_user_data(e))->draw_row(e);
  }, LV_EVENT_DRAW_PART_END, this);
  lv_obj_add_event_cb(spool_table, [](lv_event_t *e) {
    lv_table_set_col_width(lv_event_get_target(e), 0, lv_obj_get_content_width(lv_event_get_target(e)));
  }, LV_EVENT_SIZE_CHANGED, nullptr);

  lv_label_set_text(empty_label, "No spools");
  lv_obj_add_style(empty_label, &styles().dim_label, 0);
  lv_obj_set_style_text_font(empty_label, scale_font(16), 0);
  lv_obj_center(empty_label);
  repopulate();
}

SpoolmanPanel::~SpoolmanPanel() {
  close_sheet();
  lv_obj_del(cont);
}

void SpoolmanPanel::init() {
  // Register only when the global tab or MMU picker actually uses the list.
  if (!listening) {
    ws.register_method_callback("notify_active_spool_set", "SpoolmanPanel",
                                [this](json &d) { handle_active_id_update(d); });
    listening = true;
  }
  json param = {
    { "request_method", "GET" },
    { "path", "/v1/spool?allow_archived=true" },
  };

  ws.send_jsonrpc("server.spoolman.proxy", param, [this](json &d) {
    const auto result_ptr = "/result"_json_pointer;
    if (d.contains(result_ptr) && d[result_ptr].is_array()) {
      std::map<uint32_t, SpoolRec> fresh;
      for (auto &e : d[result_ptr]) {
        if (!e.contains("id") || !e["id"].is_number()) {
          continue;
        }
        SpoolRec r;
        r.id = e["id"].template get<uint32_t>();
        r.name = string_at(e, "/filament/vendor/name"_json_pointer);
        const std::string filament = string_at(e, "/filament/name"_json_pointer);
        r.name += (r.name.empty() || filament.empty() ? "" : " ") + filament;
        r.material = string_at(e, "/filament/material"_json_pointer);
        r.colour = string_at(e, "/filament/color_hex"_json_pointer);
        r.weight = number_at(e, "/remaining_weight"_json_pointer);
        r.full = number_at(e, "/initial_weight"_json_pointer);
        if (r.full <= 0) {
          r.full = number_at(e, "/filament/weight"_json_pointer);
        }
        r.length = number_at(e, "/remaining_length"_json_pointer) / 1000;  // mm to m
        r.archived = e.contains("archived") && e["archived"].is_boolean() && e["archived"].template get<bool>();
        fresh.insert({r.id, std::move(r)});
      }

      std::lock_guard<std::mutex> lock(this->lv_lock);
      spools.swap(fresh);
      repopulate();
    }
  });

  ws.send_jsonrpc("server.spoolman.get_spool_id", [this](json &d) {
    const auto spool_id_ptr = "/result/spool_id"_json_pointer;
    if (d.contains("/result"_json_pointer)) {
      // null: no active spool
      const bool set = d.contains(spool_id_ptr) && d[spool_id_ptr].is_number();
      std::lock_guard<std::mutex> lock(this->lv_lock);
      this->active_id = set ? d[spool_id_ptr].template get<int>() : -1;
      repopulate();
    }
  });
}

// a tab has nowhere to go back to, so its title is only a title
void SpoolmanPanel::set_title() {
  const bool page = tab_parent == NULL || pick_done;
  auto *title = back_btn.get_container();
  if (page) {
    lv_obj_add_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(back_btn.get_button(), LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(back_btn.get_button(), LV_OBJ_FLAG_HIDDEN);
  }
  back_btn.set_label(pick_done ? fmt::format(I18n::tr("Spool for {}"), pick_lane).c_str() : "Spoolman");
}

void SpoolmanPanel::attach(lv_obj_t *parent) {
  tab_parent = parent;
  lv_obj_set_parent(cont, parent);
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
  set_title();
}

void SpoolmanPanel::detach() {
  end_pick();
  tab_parent = NULL;
  lv_obj_set_parent(cont, lv_scr_act());
  hide();
}

void SpoolmanPanel::hide() {
  close_sheet();
  lv_obj_add_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_background(cont);
}

void SpoolmanPanel::foreground() {
  end_pick();
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(cont);
  init();
}

void SpoolmanPanel::background() {
  end_pick();
  close_sheet();
  if (tab_parent == NULL) {
    hide();
  }
}

void SpoolmanPanel::pick(const std::string &lane, int current_spool, std::function<void(int)> done) {
  lv_obj_set_parent(cont, lv_scr_act());
  pick_done = std::move(done);
  pick_lane = lane;
  pick_current = current_spool;
  set_title();
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(cont);
  repopulate();
  init();
}

void SpoolmanPanel::end_pick() {
  pick_done = nullptr;
  pick_current = -1;
  if (tab_parent != NULL) {
    lv_obj_set_parent(cont, tab_parent);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
  }
  set_title();
}

void SpoolmanPanel::repopulate() {
  rows.clear();
  bool any_archived = false;
  for (const auto &el : spools) {
    any_archived |= el.second.archived;
    if (show_archived || !el.second.archived) {
      rows.push_back(el.first);
    }
  }
  std::stable_sort(rows.begin(), rows.end(), [this](uint32_t x, uint32_t y) {
    const SpoolRec &a = spools.at(x), &b = spools.at(y);
    switch (sort) {
      case Sort::Name:     return a.name < b.name;
      case Sort::Material: return a.material < b.material;
      case Sort::Weight:   return a.weight < b.weight;  // what is nearly empty first
      case Sort::Id:       break;
    }
    return a.id < b.id;
  });
  static const char *const SORTS[] = {"ID", "Name", "Material", "Weight"};
  set_btn_label(sort_btn, fmt::format(LV_SYMBOL_DOWN "  {}", I18n::tr(SORTS[(int)sort])).c_str());

  const auto show = [](lv_obj_t *obj, bool shown) {
    if (shown) {
      lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
  };
  show(archived_btn, any_archived);
  paint(archived_btn, show_archived ? theme_primary() : col(RAISED));
  show(sort_btn, rows.size() > 1);
  show(spool_table, !rows.empty());
  show(empty_label, rows.empty());
  if (!rows.empty()) {
    set_drawn_rows(spool_table, rows.size());
    lv_obj_invalidate(spool_table);
    refresh_scroll(spool_table);
  }
}

void SpoolmanPanel::draw_row(lv_event_t *e) {
  lv_obj_draw_part_dsc_t *part = lv_event_get_draw_part_dsc(e);
  if (part->part != LV_PART_ITEMS || part->id >= rows.size()) {
    return;
  }
  const auto found = spools.find(rows[part->id]);
  if (found == spools.end()) {
    return;
  }
  const SpoolRec &spool = found->second;
  lv_draw_ctx_t *ctx = part->draw_ctx;
  const lv_area_t &row = *part->draw_area;
  const bool chosen = pick_done ? (int)spool.id == pick_current : (int32_t)spool.id == active_id;
  const lv_coord_t middle = (row.y1 + row.y2) / 2;

  lv_draw_rect_dsc_t box;
  lv_draw_rect_dsc_init(&box);
  if (chosen) {
    // a stripe down the side of the spool in use
    box.bg_color = theme_primary();
    const lv_area_t stripe = {row.x1, row.y1, (lv_coord_t)(row.x1 + scale_r(3)), row.y2};
    lv_draw_rect(ctx, &box, &stripe);
  }

  // the spool
  lv_color_t colour;
  const bool known = parse_colour(spool.colour, &colour);
  const lv_coord_t size = scale_r(28);
  const lv_coord_t left = row.x1 + 2 * gap();
  const lv_area_t disc = {left, (lv_coord_t)(middle - size / 2), (lv_coord_t)(left + size - 1),
                          (lv_coord_t)(middle - size / 2 + size - 1)};
  box.radius = LV_RADIUS_CIRCLE;
  box.bg_color = colour;
  box.bg_opa = known ? LV_OPA_COVER : LV_OPA_TRANSP;
  box.border_color = col(TEXT_DIM);
  box.border_width = 1;
  lv_draw_rect(ctx, &box, &disc);
  const lv_coord_t hole = size / 3;
  const lv_area_t centre = {(lv_coord_t)(disc.x1 + hole), (lv_coord_t)(disc.y1 + hole),
                            (lv_coord_t)(disc.x2 - hole), (lv_coord_t)(disc.y2 - hole)};
  box.bg_color = col(BG);
  box.bg_opa = LV_OPA_COVER;
  lv_draw_rect(ctx, &box, &centre);

  // what is left, over its bar
  const lv_font_t *big = scale_font(14);
  const lv_font_t *small = scale_font(12);
  const lv_coord_t top = middle - (lv_font_get_line_height(big) + lv_font_get_line_height(small) + scale_r(2)) / 2;
  const lv_coord_t second = top + lv_font_get_line_height(big) + scale_r(2);
  const lv_area_t amount = {(lv_coord_t)(row.x2 - 2 * gap() - scale_w(80)), top, (lv_coord_t)(row.x2 - 2 * gap()), row.y2};
  draw_text(ctx, amount, weight_text(spool), big, col(TEXT), LV_TEXT_ALIGN_RIGHT);
  const int percent = percent_left(spool);
  if (percent >= 0) {
    lv_draw_rect_dsc_init(&box);
    box.radius = LV_RADIUS_CIRCLE;
    box.bg_color = col(RAISED);
    const lv_coord_t y = second + lv_font_get_line_height(small) / 2 - scale_r(2);
    lv_area_t bar = {amount.x1, y, amount.x2, (lv_coord_t)(y + scale_r(4) - 1)};
    lv_draw_rect(ctx, &box, &bar);
    if (percent > 0) {
      box.bg_color = percent <= 10 ? col(DANGER) : percent <= 25 ? col(WARNING) : col(SUCCESS);
      bar.x2 = bar.x1 + std::max<int>(scale_r(4), lv_area_get_width(&bar) * percent / 100) - 1;
      lv_draw_rect(ctx, &box, &bar);
    }
  }

  // its name, then what and where it is
  const lv_area_t name = {(lv_coord_t)(disc.x2 + 2 * gap()), top, (lv_coord_t)(amount.x1 - 2 * gap()), row.y2};
  draw_text(ctx, name, spool.name, big, col(spool.archived ? TEXT_DIM : TEXT));
  std::string about = fmt::format("#{}", spool.id);
  if (!spool.material.empty()) {
    about = spool.material + "  •  " + about;
  }
  const std::string lanes = lanes_of ? lanes_of((int)spool.id) : "";
  if (!lanes.empty()) {
    about += "  •  " + lanes;
  }
  if (chosen) {
    about += std::string("  •  ") + I18n::tr(pick_done ? "Remove" : "(active)");
  }
  const lv_area_t details = {name.x1, second, name.x2, row.y2};
  draw_text(ctx, details, about, small, chosen ? theme_primary() : col(TEXT_DIM));
}

void SpoolmanPanel::handle_active_id_update(json &j) {
  const auto spool_id_ptr = "/params/0/spool_id"_json_pointer;
  // null when the active spool was cleared
  const bool set = j.contains(spool_id_ptr) && j[spool_id_ptr].is_number();
  std::lock_guard<std::mutex> lock(lv_lock);
  active_id = set ? j[spool_id_ptr].template get<int>() : -1;
  repopulate();
}

void SpoolmanPanel::handle_row() {
  uint16_t row;
  uint16_t column;
  lv_table_get_selected_cell(spool_table, &row, &column);
  if (row >= rows.size()) {  // also LV_TABLE_CELL_NONE
    return;
  }
  const auto found = spools.find(rows[row]);
  if (found == spools.end()) {
    return;
  }
  if (pick_done) {
    const auto done = pick_done;
    const int id = found->first;
    const bool remove = id == pick_current;
    background();
    done(remove ? -1 : id);
    return;
  }
  open_sheet(found->second);
}

void SpoolmanPanel::open_sheet(const SpoolRec &spool) {
  close_sheet();
  sheet_id = spool.id;
  lv_obj_t *box = create_popout(&sheet, &SpoolmanPanel::on_sheet, this);
  lv_obj_set_width(box, LV_PCT(80));
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(box, 2 * gap(), 0);

  lv_obj_t *head = create_row(box);
  lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(head, 3 * gap(), 0);
  lv_color_t colour;
  const bool known = parse_colour(spool.colour, &colour);
  paint_spool(create_spool(head, scale_r(72)), colour, known);

  const int percent = percent_left(spool);
  std::string left = weight_text(spool);
  if (percent >= 0) {
    left += fmt::format("  •  {}%", percent);
  }
  const std::string colour_name = mmu_colour_name(spool.colour);
  std::string kind = spool.material;
  if (!colour_name.empty()) {
    kind += (kind.empty() ? "" : "  •  ") + std::string(I18n::tr(colour_name.c_str()));
  }
  lv_obj_t *words = create_row(head);
  lv_obj_set_size(words, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(words, 1);
  lv_obj_set_flex_flow(words, LV_FLEX_FLOW_COLUMN);
  const auto line = [words](const std::string &text, int font, Colour ink) {
    lv_obj_t *label = lv_label_create(words);
    (lv_label_set_text)(label, text.c_str());
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_font(label, scale_font(font), 0);
    lv_obj_set_style_text_color(label, col(ink), 0);
    fit_text(label);
  };
  line(spool.name, 16, TEXT);
  line(kind, 14, TEXT_DIM);
  line(left, 14, TEXT);

  lv_obj_t *buttons = create_row(box);
  lv_obj_set_size(buttons, LV_PCT(100), touch_h());
  lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
  const bool active = (int32_t)spool.id == active_id;
  use_btn = create_text_btn(buttons, active ? "Stop" : "Use", &SpoolmanPanel::on_sheet, this);
  archive_btn = create_text_btn(buttons, spool.archived ? "Unarchive" : "Archive", &SpoolmanPanel::on_sheet, this);
  lv_obj_t *close = create_text_btn(buttons, "Close", &SpoolmanPanel::on_sheet, this);
  set_action_btn(use_btn, !spool.archived, active ? col(RAISED) : theme_primary());
  set_action_btn(archive_btn, !active, col(RAISED));  // not the one in use
  for (lv_obj_t *b : {use_btn, archive_btn, close}) {
    lv_obj_set_height(b, LV_PCT(100));
    lv_obj_set_flex_grow(b, b == use_btn ? 3 : 2);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), scale_font(14), 0);
  }
  show_popout(sheet);
}

void SpoolmanPanel::close_sheet() {
  if (sheet != NULL) {
    lv_obj_del_async(sheet);  // one of its own buttons may be closing it
    sheet = NULL;
  }
}

void SpoolmanPanel::set_archived(uint32_t id, bool archived) {
  json param = {
    { "request_method", "PATCH" },
    { "path", fmt::format("/v1/spool/{}", id) },
    { "body", { { "archived", archived } } },
  };
  ws.send_jsonrpc("server.spoolman.proxy", param, [this](json &) { init(); });
}

void SpoolmanPanel::on_reload(lv_event_t *e) {
  static_cast<SpoolmanPanel *>(lv_event_get_user_data(e))->init();
}

void SpoolmanPanel::on_back(lv_event_t *e) {
  static_cast<SpoolmanPanel *>(lv_event_get_user_data(e))->background();
}

void SpoolmanPanel::on_sort(lv_event_t *e) {
  auto *self = static_cast<SpoolmanPanel *>(lv_event_get_user_data(e));
  self->sort = (Sort)(((int)self->sort + 1) % 4);
  self->repopulate();
  lv_obj_scroll_to_y(self->spool_table, 0, LV_ANIM_OFF);
}

void SpoolmanPanel::on_archived(lv_event_t *e) {
  auto *self = static_cast<SpoolmanPanel *>(lv_event_get_user_data(e));
  self->show_archived = !self->show_archived;
  self->repopulate();
}

void SpoolmanPanel::on_sheet(lv_event_t *e) {
  auto *self = static_cast<SpoolmanPanel *>(lv_event_get_user_data(e));
  const lv_obj_t *target = lv_event_get_current_target(e);
  const uint32_t id = self->sheet_id;
  if (target == self->use_btn) {
    if ((int32_t)id == self->active_id) {
      self->ws.send_jsonrpc("server.spoolman.post_spool_id");  // none
    } else {
      json param = {{"spool_id", id}};
      self->ws.send_jsonrpc("server.spoolman.post_spool_id", param);
    }
  } else if (target == self->archive_btn) {
    const auto found = self->spools.find(id);
    if (found != self->spools.end()) {
      self->set_archived(id, !found->second.archived);
    }
  }
  self->close_sheet();  // and for Close and a tap beside the box
}
